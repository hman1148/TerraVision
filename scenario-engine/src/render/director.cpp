#include <chrono>
#include <thread>
#include <mutex>
#include <deque>
#include <condition_variable>
#include <atomic>
#include "tv/render/director.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <stdexcept>

#include <glm/gtc/matrix_transform.hpp>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb/stb_image_write.h>

#include "tv/render/mesh.hpp"

namespace tv::render {

using namespace tv::scenario;
namespace fs = std::filesystem;

namespace {

constexpr float kPi = 3.14159265f;

struct Look {
    FrameParams frame;
    glm::vec4 lookVec{0};
    glm::vec3 skyHorizon, skyZenith, skyGround;
    float roadSpecular = 0;
};

Look lookFor(const Conditions& c) {
    Look l;
    auto& f = l.frame;
    l.skyHorizon = {0.78f, 0.85f, 0.92f};
    l.skyZenith = {0.30f, 0.52f, 0.82f};
    l.skyGround = {0.55f, 0.55f, 0.52f};
    f.fogColor = l.skyHorizon;
    f.sunDir = {0.55f, -0.42f, 0.55f};  // mid-afternoon: long enough shadows to give form
    const bool overcast = c.surface != Surface::Dry || c.visibilityM < 2000;
    if (overcast) {
        f.sunColor = {1.2f, 1.22f, 1.25f};
        f.skyAmbient = {0.85f, 0.9f, 0.98f};
        f.groundAmbient = {0.35f, 0.35f, 0.36f};
        l.skyHorizon = l.skyZenith = f.fogColor = {0.66f, 0.70f, 0.75f};
        l.skyZenith = {0.52f, 0.57f, 0.64f};
    }
    if (c.surface == Surface::Snow || c.surface == Surface::Ice) {
        f.fogColor = l.skyHorizon = {0.80f, 0.84f, 0.89f};
        l.skyZenith = {0.62f, 0.68f, 0.76f};
    }
    if (c.surface == Surface::Wet) l.roadSpecular = 0.9f;
    if (c.surface == Surface::Ice) l.roadSpecular = 1.2f;
    // Fog density so that visibility V reaches ~95% fog: (d V)^2 = -ln(0.05).
    // Visual fog is capped (visibility >= 260 m) so a viewer can still see the scene; the physics uses
    // the real visibility. The look still reads as fog.
    f.fogDensity = std::max(0.00011f, 1.73f / static_cast<float>(std::max(c.visibilityM, 260.0)));
    l.lookVec = {overcast ? 1.f : 0.f, c.night ? 1.f : 0.f, c.surface == Surface::Wet ? 1.f : 0.f,
                 (c.surface == Surface::Snow || c.surface == Surface::Ice) ? 1.f : 0.f};
    if (c.night) {
        f.sunDir = {-0.3f, 0.4f, 0.55f};
        f.sunColor = {0.32f, 0.38f, 0.55f};
        f.skyAmbient = {0.14f, 0.17f, 0.26f};
        f.groundAmbient = {0.05f, 0.05f, 0.06f};
        f.fogColor = l.skyHorizon = {0.07f, 0.09f, 0.14f};
        l.skyZenith = {0.01f, 0.02f, 0.05f};
        l.skyGround = {0.03f, 0.03f, 0.04f};
        f.exposure = 1.5f;
    }
    return l;
}

Pose poseAt(const ActorTrack& track, double t) {
    const auto& p = track.poses;
    if (p.empty()) return {};
    if (t <= p.front().t) return p.front();
    if (t >= p.back().t) return p.back();
    const double dt = p.size() > 1 ? p[1].t - p[0].t : 1;
    const size_t i = std::min(static_cast<size_t>((t - p.front().t) / dt), p.size() - 2);
    const double f = (t - p[i].t) / dt;
    Pose r = p[i];
    auto lerpAngle = [](double a, double b, double w) {
        double d = std::fmod(b - a + 3 * kPi, 2 * kPi) - kPi;
        return a + d * w;
    };
    r.t = t;
    r.pos = glm::mix(p[i].pos, p[i + 1].pos, f);
    r.yaw = lerpAngle(p[i].yaw, p[i + 1].yaw, f);
    r.trailerYaw = lerpAngle(p[i].trailerYaw, p[i + 1].trailerYaw, f);
    r.pitch = p[i].pitch + (p[i + 1].pitch - p[i].pitch) * f;
    r.roll = p[i].roll + (p[i + 1].roll - p[i].roll) * f;
    r.trailerRoll = p[i].trailerRoll + (p[i + 1].trailerRoll - p[i].trailerRoll) * f;
    r.speedMps = p[i].speedMps + (p[i + 1].speedMps - p[i].speedMps) * f;
    return r;
}

/** Body transform. Rolling pivots about the wheel line on the side it falls toward. */
glm::mat4 bodyMatrix(const glm::vec3& pos, float yaw, float pitch, float roll, float halfTrack) {
    glm::mat4 m = glm::translate(glm::mat4(1), pos);
    m = glm::rotate(m, yaw, {0, 0, 1});
    m = glm::rotate(m, -pitch, {0, 1, 0});
    const float pivot = roll > 0 ? -halfTrack : halfTrack;
    m = glm::translate(m, {0, pivot, 0});
    m = glm::rotate(m, roll, {1, 0, 0});
    m = glm::translate(m, {0, -pivot, 0});
    return m;
}

float smooth(float e0, float e1, float x) {
    const float t = std::clamp((x - e0) / (e1 - e0), 0.f, 1.f);
    return t * t * (3 - 2 * t);
}

struct Shot {
    glm::vec3 eye, target;
};

/**
 * Raises the eye until the line of sight to the target clears terrain (and buildings) by a margin.
 * Positions are relative to `origin`.
 */
glm::vec3 clearSightLine(const Scene& sc, const glm::dvec3& origin, glm::vec3 eye, const glm::vec3& target, float margin) {
    float need = eye.z;
    for (int i = 0; i <= 48; ++i) {
        const float f = i / 48.f;
        if (f > 0.92f) break;  // the last stretch is the target's own surroundings
        const glm::vec3 p = glm::mix(eye, target, f);
        const glm::dvec3 w = glm::dvec3(p) + origin;
        double h = sc.terrain.heightAt(w.x, w.y) - origin.z;
        for (const auto& b : sc.buildings) {
            if (std::abs(w.x - b.center.x) < b.width / 2 + 2 && std::abs(w.y - b.center.y) < b.depth / 2 + 2) {
                const double bz = sc.terrain.heightAt(b.center.x, b.center.y) - origin.z + b.height;
                h = std::max(h, bz);
            }
        }
        // Eye height needed so the segment passes h + margin at fraction f.
        need = std::max(need, static_cast<float>((h + margin - target.z * f) / (1 - f)));
    }
    eye.z = std::min(need, eye.z + 700.f);
    return eye;
}

std::string shellQuote(const std::string& s) {
    std::string r = "'";
    for (char ch : s) r += ch == '\'' ? std::string("'\\''") : std::string(1, ch);
    return r + "'";
}

/**
 * Takes rendered frames off the render thread: box-filters the supersampled frame down and streams
 * raw RGB into an ffmpeg process (no per-frame PNG compression). Runs on its own thread so
 * downsampling and H.264 encoding overlap with rendering the next frame. Without ffmpeg it falls back
 * to numbered PNGs. The poster frame is written as a PNG either way.
 */
class FrameSink {
public:
    struct Output {
        std::string videoPath, posterPath;
    };

    FrameSink(const std::string& outDir, const ClipOptions& opt, int w, int h, int ss, int posterFrame)
        : dir_(outDir), w_(w), h_(h), ss_(ss), posterFrame_(posterFrame), keepFrames_(opt.keepFrames) {
        fs::create_directories(dir_);
        const int ow = w / ss, oh = h / ss;
        if (opt.encodeVideo && std::system("command -v ffmpeg > /dev/null 2>&1") == 0) {
            video_ = (dir_ / "clip.mp4").string();
            char cmd[1024];
            std::snprintf(cmd, sizeof cmd,
                          "ffmpeg -y -loglevel error -f rawvideo -pix_fmt rgb24 -s %dx%d -framerate %g -i - "
                          "-c:v libx264 -preset veryfast -crf %d -pix_fmt yuv420p -movflags +faststart %s",
                          ow, oh, opt.fps, opt.crf, shellQuote(video_ + ".part.mp4").c_str());
            pipe_ = popen(cmd, "w");
        }
        if (!pipe_ || keepFrames_) fs::create_directories(dir_ / "frames");
        worker_ = std::thread([this] { run(); });
    }
    ~FrameSink() {
        if (worker_.joinable()) finish();
    }

    void push(int index, std::vector<uint8_t> rgba) {
        std::unique_lock<std::mutex> lk(mu_);
        // Bounded queue: at most two frames in flight keeps memory flat for long clips.
        cv_.wait(lk, [&] { return queue_.size() < 2; });
        queue_.push_back({index, std::move(rgba)});
        cv_.notify_all();
    }

    Output finish() {
        {
            std::lock_guard<std::mutex> lk(mu_);
            done_ = true;
        }
        cv_.notify_all();
        if (worker_.joinable()) worker_.join();
        Output o;
        o.posterPath = poster_;
        if (pipe_) {
            const int rc = pclose(pipe_);
            pipe_ = nullptr;
            if (rc == 0 && !failed_) {
                fs::rename(video_ + ".part.mp4", video_);  // appears atomically for the HTTP server
                o.videoPath = video_;
            }
        }
        if (!keepFrames_ && !o.videoPath.empty()) fs::remove_all(dir_ / "frames");
        return o;
    }

private:
    void run() {
        const int ow = w_ / ss_, oh = h_ / ss_;
        std::vector<uint8_t> rgb(static_cast<size_t>(ow) * oh * 3);
        for (;;) {
            std::pair<int, std::vector<uint8_t>> job;
            {
                std::unique_lock<std::mutex> lk(mu_);
                cv_.wait(lk, [&] { return done_ || !queue_.empty(); });
                if (queue_.empty()) return;
                job = std::move(queue_.front());
                queue_.pop_front();
                cv_.notify_all();
            }
            const std::vector<uint8_t>& px = job.second;
            const int ss = ss_, w = w_;
            const int norm = ss * ss;
            for (int y = 0; y < oh; ++y) {
                uint8_t* out = &rgb[static_cast<size_t>(y) * ow * 3];
                for (int x = 0; x < ow; ++x) {
                    int r = 0, g = 0, b = 0;
                    for (int dy = 0; dy < ss; ++dy) {
                        const uint8_t* src = &px[(static_cast<size_t>(y * ss + dy) * w + x * ss) * 4];
                        for (int dx = 0; dx < ss; ++dx, src += 4) {
                            r += src[0];
                            g += src[1];
                            b += src[2];
                        }
                    }
                    out[x * 3] = static_cast<uint8_t>(r / norm);
                    out[x * 3 + 1] = static_cast<uint8_t>(g / norm);
                    out[x * 3 + 2] = static_cast<uint8_t>(b / norm);
                }
            }
            if (pipe_ && !failed_ && std::fwrite(rgb.data(), 1, rgb.size(), pipe_) != rgb.size()) failed_ = true;
            if (!pipe_ || keepFrames_) {
                char name[32];
                std::snprintf(name, sizeof name, "%05d.png", job.first);
                stbi_write_png((dir_ / "frames" / name).string().c_str(), ow, oh, 3, rgb.data(), ow * 3);
            }
            if (job.first == posterFrame_) {
                poster_ = (dir_ / "poster.png").string();
                if (!stbi_write_png(poster_.c_str(), ow, oh, 3, rgb.data(), ow * 3)) poster_.clear();
            }
        }
    }

    fs::path dir_;
    int w_, h_, ss_, posterFrame_;
    bool keepFrames_;
    std::string video_, poster_;
    FILE* pipe_ = nullptr;
    bool failed_ = false;
    std::mutex mu_;
    std::condition_variable cv_;
    std::deque<std::pair<int, std::vector<uint8_t>>> queue_;
    bool done_ = false;
    std::thread worker_;
};

/** How far (m) the eye would have to rise for a clear view; lower is a better camera position. */
float liftNeeded(const Scene& sc, const glm::dvec3& origin, const glm::vec3& eye, const glm::vec3& target) {
    return clearSightLine(sc, origin, eye, target, 3.f).z - eye.z;
}

/**
 * Picks a witness position around the event: tries 16 bearings x 2 distances and keeps the one
 * needing the least lift, preferring a view from the outside of the curve and slightly behind.
 */
glm::vec3 bestWitness(const Scene& sc, const glm::dvec3& origin, const glm::vec3& roadDir, float outside) {
    const glm::vec3 target(0, 0, 1.5f);
    const glm::vec3 preferred = glm::normalize(glm::vec3(-roadDir.y, roadDir.x, 0) * outside - roadDir * 0.6f);
    glm::vec3 best(0);
    float bestScore = 1e9f;
    for (int i = 0; i < 16; ++i) {
        const float a = 2 * kPi * i / 16;
        const glm::vec3 dir(std::cos(a), std::sin(a), 0);
        for (float dist : {55.f, 85.f}) {
            const float h = dist * 0.32f;
            glm::vec3 eye = dir * dist + glm::vec3(0, 0, h);
            const glm::dvec3 w = glm::dvec3(eye) + origin;
            eye.z = std::max(eye.z, static_cast<float>(sc.terrain.heightAt(w.x, w.y) - origin.z) + 4.f);
            const float score = liftNeeded(sc, origin, eye, target) * 2.f + (1.f - glm::dot(dir, preferred)) * 12.f + dist * 0.05f;
            if (score < bestScore) {
                bestScore = score;
                best = eye;
            }
        }
    }
    return best;
}

/** Orbit start bearing with the clearest views over the shot. */
float bestOrbitStart(const Scene& sc, const glm::dvec3& origin, const glm::vec3& center) {
    float bestA = 0.9f, bestLift = 1e9f;
    for (int i = 0; i < 12; ++i) {
        const float a0 = 2 * kPi * i / 12;
        float lift = 0;
        for (float u : {0.f, 0.5f, 1.f}) {
            const float a = a0 + u * 0.8f;
            lift += liftNeeded(sc, origin, center + glm::vec3(std::cos(a) * 210, std::sin(a) * 210, 95), center);
        }
        if (lift < bestLift) {
            bestLift = lift;
            bestA = a0;
        }
    }
    return bestA;
}

}  // namespace

struct Director::Impl {
    std::unique_ptr<VkRenderer> renderer;
    int width = 0, height = 0;

    VkRenderer& rendererFor(int w, int h) {
        if (!renderer || width != w || height != h) {
            renderer.reset();
            renderer = std::make_unique<VkRenderer>(w, h);
            width = w;
            height = h;
        }
        return *renderer;
    }
};

Director::Director() : impl_(std::make_unique<Impl>()) { impl_->rendererFor(64, 64); }
Director::~Director() = default;
std::string Director::deviceName() const { return impl_->renderer->deviceName(); }
bool Director::softwareRenderer() const { return impl_->renderer->isSoftware(); }

ClipResult Director::renderClip(const Scene& scene, const ScenarioInput& input, const ScenarioResult& result,
                                const std::string& outDir, const ClipOptions& opt, const Progress& progress) {
    if (result.actors.empty() || result.actors[0].poses.empty()) throw std::invalid_argument("scenario has no trajectory");
    const int ss = std::clamp(opt.supersample, 1, 3);
    VkRenderer& r = impl_->rendererFor(opt.width * ss, opt.height * ss);
    const ActorTrack& truck = result.actors[0];

    // Clip window: up to ~70% before the event, ~3.5 s after.
    const double tEvent = std::clamp(result.eventTimeS, truck.poses.front().t, truck.poses.back().t);
    const double post = std::min(3.5, truck.poses.back().t - tEvent);
    const double pre = std::min(tEvent - truck.poses.front().t, opt.maxSeconds - post);
    const double t0 = tEvent - pre, t1 = tEvent + post;
    const int frames = std::max(2, static_cast<int>((t1 - t0) * opt.fps));

    const glm::dvec3 origin = result.eventPos;
    const Look look = lookFor(input.conditions);
    LookOptions lo{input.conditions.surface, input.conditions.night};

    // Static scene and models.
    const StaticScene st = buildStaticScene(scene, origin, 1800, lo);
    std::vector<int> owned;
    auto up = [&](const MeshData& m) {
        const int h = m.empty() ? -1 : r.upload(m);
        if (h >= 0) owned.push_back(h);
        return h;
    };
    // Static meshes are split into tiles so the renderer can frustum-cull them, per pass (camera and
    // sun shadow box). On a CPU Vulkan driver the scene is vertex-bound, so this is the main speed-up.
    auto upTiles = [&](const MeshData& m, float tile) {
        std::vector<int> hs = r.uploadChunked(m, tile);
        owned.insert(owned.end(), hs.begin(), hs.end());
        return hs;
    };
    const auto hTerrainC = upTiles(st.terrainCoarse, 600), hTerrainF = upTiles(st.terrainFine, 160),
               hRoad = upTiles(st.road, 120), hMarks = upTiles(st.markings, 120), hStruct = upTiles(st.structures, 160),
               hSteel = upTiles(st.steel, 120), hBuild = upTiles(st.buildings, 200), hRoof = upTiles(st.rooftop, 200),
               hConifer = upTiles(st.conifers, 120), hBroad = upTiles(st.broadleaf, 120), hWater = upTiles(st.water, 400);
    const int hTractorPaint = up(tractorPaint()), hTractorTrim = up(tractorTrim()), hTractorLights = up(tractorLights());
    const int hTrailer = up(trailerMesh(input.truck.cargo)), hTrailerLights = up(trailerLights());
    const glm::vec4 carColors[] = {{0.62f, 0.08f, 0.08f, 1}, {0.82f, 0.83f, 0.86f, 1}, {0.12f, 0.17f, 0.28f, 1},
                                   {0.22f, 0.24f, 0.27f, 1}};
    std::vector<int> hCars;
    for (size_t i = 1; i < result.actors.size(); ++i) hCars.push_back(up(carMesh(carColors[(i - 1) % 4])));
    const int hCarLights = up(carLights());
    const int hMarker = up(markerMesh(10));
    const int hShadowTractor = up(shadowQuad(-1.8f, 6.0f, 1.3f)), hShadowTrailer = up(shadowQuad(-16.3f, 0.5f, 1.35f)),
              hShadowCar = up(shadowQuad(-2.4f, 2.4f, 0.95f));
    const int hSky = up(skyDome(look.skyHorizon, look.skyZenith, look.skyGround));
    std::vector<glm::vec3> pathPts;
    for (const auto& p : truck.poses)
        if (p.t >= t0 && p.t <= tEvent + 0.5) pathPts.push_back(glm::vec3(p.pos - origin));
    const int hPath = up(pathRibbon(pathPts, 1.6f, {0.96f, 0.65f, 0.14f, 0.55f}));

    // Camera shots.
    const RoadPoint evRoad = scene.road.at(result.mostLikely.stationM);
    const glm::vec3 roadDir(std::cos(evRoad.heading), std::sin(evRoad.heading), 0);
    const glm::vec3 roadLeft(-roadDir.y, roadDir.x, 0);
    const float outside = evRoad.curvature >= 0 ? -1.f : 1.f;  // camera on the outside of curves
    auto truckFrame = [&](double t) {
        const Pose p = poseAt(truck, t);
        return std::make_pair(glm::vec3(p.pos - origin), glm::vec3(std::cos(p.yaw), std::sin(p.yaw), 0));
    };
    const glm::vec3 witness = bestWitness(scene, origin, roadDir, outside);
    const glm::vec3 orbitCenter = glm::vec3(poseAt(truck, t0).pos - origin) * 0.5f;
    const float orbitStart = bestOrbitStart(scene, origin, orbitCenter);
    auto shotAt = [&](double t) {
        const float u = static_cast<float>((t - t0) / std::max(1e-6, t1 - t0));
        const auto [tp, tf] = truckFrame(t);
        // A: establishing orbit around the stretch between truck and event.
        const float ang = orbitStart + u * 0.8f;
        const glm::vec3 mid = glm::mix(orbitCenter, tp * 0.5f, 0.5f);
        Shot a{mid + glm::vec3(std::cos(ang) * 210, std::sin(ang) * 210, 95), mid};
        // B: chase cam.
        Shot b{tp - tf * 30.f + glm::vec3(0, 0, 10) + glm::vec3(-tf.y, tf.x, 0) * 7.f, tp + tf * 25.f + glm::vec3(0, 0, 2)};
        // C: witness position beside the event, outside the curve.
        Shot c{witness, glm::mix(tp, glm::vec3(0, 0, 1.5f), 0.35f)};
        const float wAB = smooth(0.22f, 0.36f, u), wBC = smooth(0.62f, 0.76f, u);
        Shot s{glm::mix(glm::mix(a.eye, b.eye, wAB), c.eye, wBC), glm::mix(glm::mix(a.target, b.target, wAB), c.target, wBC)};
        // Keep the camera above the ground with a clear line of sight to the subject.
        s.eye = clearSightLine(scene, origin, s.eye, s.target, 3.f);
        return s;
    };

    fs::create_directories(outDir);
    const float aspect = static_cast<float>(opt.width) / opt.height;
    glm::mat4 proj = glm::perspectiveRH_ZO(glm::radians(48.f), aspect, 0.5f, 30000.f);
    proj[1][1] *= -1;  // Vulkan clip space has +y down

    ClipResult res;
    res.frames = frames;
    res.seconds = frames / opt.fps;
    res.eventAtSeconds = pre;
    const int posterFrame = std::min(frames - 1, static_cast<int>((pre + std::min(1.2, post)) * opt.fps));

    // Sun shadow camera: one orthographic box for the whole clip, covering everything the truck does
    // on screen. Fixed light + static scene means the static casters' shadow depth is rendered once
    // and cached by the renderer; each frame only re-renders the vehicles into it.
    glm::mat4 lightViewProj(1);
    {
        const glm::vec3 sun = glm::normalize(look.frame.sunDir);
        const glm::mat4 lightView = glm::lookAtRH(sun * 1500.f, glm::vec3(0), glm::vec3(0, 0, 1));
        glm::vec3 lo(1e9f), hi(-1e9f);
        for (double t = t0; t <= t1 + 1e-6; t += 0.25) {
            const glm::vec3 p = glm::vec3(lightView * glm::vec4(glm::vec3(poseAt(truck, t).pos - origin), 1));
            lo = glm::min(lo, p);
            hi = glm::max(hi, p);
        }
        const glm::vec3 c = (lo + hi) * 0.5f;
        const float radius = std::clamp(0.5f * std::max(hi.x - lo.x, hi.y - lo.y) + 90.f, 230.f, 420.f);
        const glm::mat4 lightProj =
            glm::orthoRH_ZO(c.x - radius, c.x + radius, c.y - radius, c.y + radius, -c.z - 2500.f, -c.z + 2500.f);
        lightViewProj = lightProj * lightView;
    }
    static std::atomic<uint64_t> clipCounter{0};
    const uint64_t shadowKey = ++clipCounter;

    FrameSink sink(outDir, opt, r.width(), r.height(), ss, posterFrame);
    for (int fi = 0; fi < frames; ++fi) {
        const double t = t0 + fi / opt.fps;
        const Shot shot = shotAt(t);
        FrameParams fp = look.frame;
        fp.viewProj = proj * glm::lookAtRH(shot.eye, shot.target, glm::vec3(0, 0, 1));
        fp.cameraPos = shot.eye;
        fp.look = look.lookVec;
        fp.timeS = static_cast<float>(t);
        fp.lightViewProj = lightViewProj;
        fp.shadows = !input.conditions.night && !std::getenv("TV_NOSHADOW");
        fp.staticShadowKey = shadowKey;

        std::vector<DrawItem> items;
        auto add = [&](int h, const glm::mat4& m, Material mat, float spec = 0, float emissive = 0, Pass pass = Pass::Opaque,
                       glm::vec4 tint = glm::vec4(1), bool shadow = true) {
            if (h < 0) return;
            DrawItem d;
            d.mesh = h;
            d.model = m;
            d.material = mat;
            d.specular = spec;
            d.emissive = emissive;
            d.pass = pass;
            d.tint = tint;
            d.castsShadow = shadow;
            items.push_back(d);
        };
        const glm::mat4 I(1);
        auto addTiles = [&](const std::vector<int>& hs, Material mat, float spec, float emissive, bool shadow,
                            float maxDist) {
            for (int h : hs) {
                add(h, I, mat, spec, emissive, Pass::Opaque, glm::vec4(1), shadow);
                if (h >= 0) items.back().maxDistance = maxDist;
            }
        };
        add(hSky, glm::scale(glm::translate(I, shot.eye), glm::vec3(20000)), Material::Sky, 0, 0, Pass::Background);
        // Draw distances: beyond these, fog and distance make small detail invisible at clip resolution.
        addTiles(hTerrainC, Material::Terrain, 0.05f, 0, false, 0);
        addTiles(hTerrainF, Material::Terrain, 0.05f, 0, true, 0);
        addTiles(hWater, Material::Water, 1.5f, 0, false, 0);
        addTiles(hBuild, Material::Building, 0.2f, 0, true, 2500);
        addTiles(hRoof, Material::Concrete, 0.1f, 0, true, 1200);
        addTiles(hConifer, Material::Foliage, 0.02f, 0, true, 1300);
        addTiles(hBroad, Material::Foliage, 0.02f, 0, true, 1300);
        addTiles(hStruct, Material::Concrete, 0.08f, 0, true, 1800);
        addTiles(hSteel, Material::Generic, 0.9f, 0, true, 700);
        addTiles(hRoad, Material::Road, look.roadSpecular + 0.15f, 0, false, 0);
        addTiles(hMarks, Material::Marking, look.roadSpecular * 0.5f, input.conditions.night ? 0.25f : 0, false, 900);

        const size_t firstDynamic = items.size();
        const float lightGlow = input.conditions.night ? 3.0f : 0.9f;
        const Pose tp = poseAt(truck, t);
        const glm::mat4 tractor = bodyMatrix(glm::vec3(tp.pos - origin), static_cast<float>(tp.yaw),
                                             static_cast<float>(tp.pitch), static_cast<float>(tp.roll), 1.25f);
        add(hTractorPaint, tractor, Material::Paint, 0.9f);
        add(hTractorTrim, tractor, Material::Generic, 0.6f);
        add(hTractorLights, tractor, Material::Generic, 0, lightGlow);
        const glm::vec3 hitchGround = glm::vec3(tractor * glm::vec4(kHitchX, 0, 0, 1));
        const glm::mat4 trailer = bodyMatrix(hitchGround, static_cast<float>(tp.trailerYaw), static_cast<float>(tp.pitch),
                                             static_cast<float>(tp.trailerRoll), 1.3f);
        add(hTrailer, trailer, Material::Paint, 0.5f);
        add(hTrailerLights, trailer, Material::Generic, 0, lightGlow);
        // Contact shadows (ambient occlusion under the body) follow position and heading, not roll.
        auto ground = [&](const glm::dvec3& p, double yaw) {
            return glm::rotate(glm::translate(I, glm::vec3(p - origin)), static_cast<float>(yaw), {0, 0, 1});
        };
        const glm::vec4 ao(1, 1, 1, 0.55f);
        add(hShadowTractor, ground(tp.pos, tp.yaw), Material::Generic, 0, 0, Pass::Transparent, ao);
        add(hShadowTrailer,
            glm::rotate(glm::translate(I, glm::vec3(hitchGround.x, hitchGround.y, static_cast<float>(tp.pos.z - origin.z))),
                        static_cast<float>(tp.trailerYaw), {0, 0, 1}),
            Material::Generic, 0, 0, Pass::Transparent, ao);
        for (size_t i = 0; i < hCars.size(); ++i) {
            const Pose cp = poseAt(result.actors[i + 1], t);
            const glm::mat4 m = bodyMatrix(glm::vec3(cp.pos - origin), static_cast<float>(cp.yaw), 0, 0, 0.9f);
            add(hCars[i], m, Material::Paint, 1.0f);
            add(hCarLights, m, Material::Generic, 0, lightGlow);
            add(hShadowCar, ground(cp.pos, cp.yaw), Material::Generic, 0, 0, Pass::Transparent, ao);
        }
        for (size_t i = firstDynamic; i < items.size(); ++i) items[i].dynamic = true;
        // Event marker pulses; the predicted path fades once the event has happened.
        const float pulse = 0.75f + 0.25f * std::sin(static_cast<float>(t) * 5.f);
        add(hMarker, I, Material::Generic, 0, 0.6f, Pass::Transparent, {1, 1, 1, pulse});
        const float pathAlpha = 1.f - smooth(static_cast<float>(tEvent), static_cast<float>(tEvent + 1.0), static_cast<float>(t));
        if (pathAlpha > 0.01f) add(hPath, I, Material::Generic, 0, 0.5f, Pass::Transparent, {1, 1, 1, pathAlpha});

        const auto pt0 = std::chrono::steady_clock::now();
        std::vector<uint8_t> px = r.render(fp, items);
        const auto pt1 = std::chrono::steady_clock::now();
        sink.push(fi, std::move(px));
        if (std::getenv("TV_PROFILE"))
            std::fprintf(stderr, "frame %d draws %d tris %lld shadow %lld render %.0f ms\n", fi, r.lastStats().draws,
                         r.lastStats().triangles, r.lastStats().shadowTriangles,
                         std::chrono::duration<double, std::milli>(pt1 - pt0).count());
        if (progress) progress(fi + 1, frames);
    }

    for (int h : owned) r.release(h);
    const FrameSink::Output o = sink.finish();
    res.videoPath = o.videoPath;
    res.posterPath = o.posterPath;
    return res;
}

}  // namespace tv::render
