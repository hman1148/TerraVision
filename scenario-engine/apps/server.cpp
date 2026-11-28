// tv-scenario-server: HTTP front end to the scenario engine and the Vulkan renderer.
//
//   tv-scenario-server --listen 0.0.0.0:8090 --renders ./renders [--width 960 --height 540 --prerender]
//
//   GET  /health
//   GET  /corridors                     showcase corridors with defaults
//   GET  /corridors/{id}/geometry?step=25
//   POST /predict                       body: request JSON (see scenario_json.hpp); returns prediction +
//                                       render job (queued unless "render": false)
//   GET  /routes                        mountain routes (I-70, I-5 Grapevine, I-80 Donner)
//   GET  /routes/{id}?step=400           segments and profile
//   POST /routes/{id}/ahead              road-ahead hazards for a truck (see parseAheadRequest)
//   GET  /renders/{key}                 job status (previewUrl appears first, then clipUrl)
//   GET  /files/{key}/clip.mp4 | poster.png
//
// Prediction is fast and runs on the request thread. Rendering is queued to one worker thread that
// owns the Vulkan device; results are cached on disk by request hash.

#include <httplib.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <mutex>
#include <thread>

#include "tv/render/director.hpp"
#include "tv/scenario/cost.hpp"
#include "tv/scenario/scenario_json.hpp"

using namespace tv::scenario;
using nlohmann::json;
namespace fs = std::filesystem;

namespace
{

    struct Job
    {
        std::string key, status = "queued", error;
        int done = 0, total = 0;
        ScenarioRequest request;
        bool previewDone = false;
        double previewSeconds = 0, fullSeconds = 0;
    };

    /** Render passes: a quick low-resolution preview first, then the full-quality clip. */
    enum class Quality
    {
        Preview,
        Full
    };

    class RenderQueue
    {
    public:
        RenderQueue(fs::path dir, tv::render::ClipOptions opt) : dir_(std::move(dir)), opt_(opt)
        {
            fs::create_directories(dir_);
            worker_ = std::thread([this]
                                  { run(); });
        }
        ~RenderQueue()
        {
            {
                std::lock_guard<std::mutex> lk(mu_);
                stop_ = true;
            }
            cv_.notify_all();
            worker_.join();
        }

        json status(const std::string &key)
        {
            std::lock_guard<std::mutex> lk(mu_);
            auto it = jobs_.find(key);
            if (it == jobs_.end())
            {
                if (fs::exists(dir_ / key / "clip.mp4"))
                    return statusJson(key, "done", 1, 1, "");
                return nullptr;
            }
            return jobJson(it->second);
        }

        /** Queues a preview (ahead of all full renders) and a full-quality render; cached on disk by key. */
        json enqueue(const ScenarioRequest &req, bool preview = true)
        {
            const std::string key = requestKey(req);
            std::lock_guard<std::mutex> lk(mu_);
            if (fs::exists(dir_ / key / "clip.mp4"))
                return statusJson(key, "done", 1, 1, "");
            auto it = jobs_.find(key);
            if (it != jobs_.end() && it->second.status != "failed")
                return jobJson(it->second);
            Job j;
            j.key = key;
            j.request = req;
            j.previewDone = fs::exists(dir_ / key / "preview" / "clip.mp4");
            jobs_[key] = j;
            if (preview && !j.previewDone)
            {
                // Previews go before queued full renders: the dispatcher sees something within seconds.
                auto pos = std::find_if(queue_.begin(), queue_.end(), [](const auto &e)
                                        { return e.second == Quality::Full; });
                queue_.insert(pos, {key, Quality::Preview});
            }
            queue_.push_back({key, Quality::Full});
            cv_.notify_one();
            return jobJson(jobs_[key]);
        }

        std::string device()
        {
            std::lock_guard<std::mutex> lk(mu_);
            return device_;
        }
        bool software()
        {
            std::lock_guard<std::mutex> lk(mu_);
            return software_;
        }

    private:
        json jobJson(const Job &j)
        {
            json out = statusJson(j.key, j.status, j.done, j.total, j.error);
            if (j.previewDone || fs::exists(dir_ / j.key / "preview" / "clip.mp4"))
            {
                out["previewUrl"] = "/files/" + j.key + "/preview/clip.mp4";
                out["previewPosterUrl"] = "/files/" + j.key + "/preview/poster.png";
            }
            if (j.previewSeconds > 0)
                out["previewRenderSeconds"] = std::round(j.previewSeconds * 10) / 10;
            if (j.fullSeconds > 0)
                out["renderSeconds"] = std::round(j.fullSeconds * 10) / 10;
            return out;
        }

        json statusJson(const std::string &key, const std::string &st, int done, int total, const std::string &err)
        {
            json j{{"key", key}, {"status", st}, {"progress", total ? double(done) / total : 0.0}};
            if (st == "done")
            {
                j["clipUrl"] = "/files/" + key + "/clip.mp4";
                j["posterUrl"] = "/files/" + key + "/poster.png";
            }
            if (!err.empty())
                j["error"] = err;
            return j;
        }

        void run()
        {
            std::unique_ptr<tv::render::Director> director;
            try
            {
                director = std::make_unique<tv::render::Director>();
                std::lock_guard<std::mutex> lk(mu_);
                device_ = director->deviceName();
                software_ = director->softwareRenderer();
            }
            catch (const std::exception &e)
            {
                std::cerr << "renderer unavailable: " << e.what() << "\n";
            }
            for (;;)
            {
                std::string key;
                Quality quality;
                ScenarioRequest req;
                {
                    std::unique_lock<std::mutex> lk(mu_);
                    cv_.wait(lk, [&]
                             { return stop_ || !queue_.empty(); });
                    if (stop_)
                        return;
                    key = queue_.front().first;
                    quality = queue_.front().second;
                    queue_.pop_front();
                    Job &j = jobs_[key];
                    if (j.status == "failed" || (quality == Quality::Preview && j.previewDone))
                        continue;
                    j.status = quality == Quality::Preview ? "rendering_preview" : "rendering";
                    j.done = 0;
                    req = j.request;
                }
                const auto t0 = std::chrono::steady_clock::now();
                try
                {
                    if (!director)
                        throw std::runtime_error("no Vulkan device available");
                    const auto scene = loadScene(req.corridorId);
                    ScenarioResult res = predict(scene->road, req.input);
                    groundActors(*scene, res.actors);
                    const bool pv = quality == Quality::Preview;
                    const fs::path out = pv ? dir_ / key / "preview" : dir_ / key;
                    const auto o = pv ? tv::render::ClipOptions::preview(opt_) : opt_;
                    const auto clip = director->renderClip(*scene, req.input, res, out.string(), o, [&](int d, int t)
                                                           {
                    std::lock_guard<std::mutex> lk(mu_);
                    jobs_[key].done = d;
                    jobs_[key].total = t; });
                    if (clip.videoPath.empty())
                        throw std::runtime_error("video encoding failed (is ffmpeg installed?)");
                    const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
                    std::lock_guard<std::mutex> lk(mu_);
                    Job &j = jobs_[key];
                    if (pv)
                    {
                        j.previewDone = true;
                        j.previewSeconds = secs;
                        j.status = "preview_ready";
                    }
                    else
                    {
                        j.fullSeconds = secs;
                        j.status = "done";
                    }
                    std::cerr << (pv ? "preview " : "rendered ") << req.corridorId << " (" << key << ") in " << secs << " s\n";
                }
                catch (const std::exception &e)
                {
                    std::lock_guard<std::mutex> lk(mu_);
                    jobs_[key].status = "failed";
                    jobs_[key].error = e.what();
                    std::cerr << "render failed for " << key << ": " << e.what() << "\n";
                }
            }
        }

        fs::path dir_;
        tv::render::ClipOptions opt_;
        std::mutex mu_;
        std::condition_variable cv_;
        std::deque<std::pair<std::string, Quality>> queue_;
        std::map<std::string, Job> jobs_;
        std::string device_ = "initialising";
        bool software_ = false;
        bool stop_ = false;
        std::thread worker_;
    };

    /**
     * Renders are cached per ~200 m of start position, ~1 mph of speed and 0.5 s of headway: a moving
     * truck would otherwise queue a new clip every few seconds for a visually identical scene.
     */
    ScenarioRequest renderRequest(ScenarioRequest r)
    {
        r.input.startStationM = std::round(r.input.startStationM / 200.0) * 200.0;
        r.input.driver.speedMps = std::round(r.input.driver.speedMps / kMphToMps) * kMphToMps;
        r.input.driver.headwayS = std::round(r.input.driver.headwayS * 2) / 2;
        return r;
    }

    std::map<std::string, std::string> parseFlags(int argc, char **argv)
    {
        std::map<std::string, std::string> f;
        for (int i = 1; i < argc; ++i)
        {
            std::string k = argv[i];
            if (k.rfind("--", 0) != 0)
                continue;
            if (i + 1 < argc && std::string(argv[i + 1]).rfind("--", 0) != 0)
                f[k.substr(2)] = argv[++i];
            else
                f[k.substr(2)] = "1";
        }
        return f;
    }

    void sendJson(httplib::Response &res, const json &j, int status = 200)
    {
        res.status = status;
        res.set_content(j.dump(), "application/json");
    }

} // namespace

int main(int argc, char **argv)
{
    auto f = parseFlags(argc, argv);
    const std::string listen = f.count("listen") ? f["listen"] : "0.0.0.0:8090";
    const auto colon = listen.rfind(':');
    const std::string host = listen.substr(0, colon);
    const int port = std::stoi(listen.substr(colon + 1));
    const fs::path renders = f.count("renders") ? f["renders"] : "renders";

    tv::render::ClipOptions opt;
    opt.width = f.count("width") ? std::stoi(f["width"]) : 960;
    opt.height = f.count("height") ? std::stoi(f["height"]) : 540;
    opt.fps = f.count("fps") ? std::stod(f["fps"]) : 24;
    opt.maxSeconds = f.count("seconds") ? std::stod(f["seconds"]) : 10;
    opt.supersample = f.count("supersample") ? std::stoi(f["supersample"]) : 2;
    RenderQueue queue(renders, opt);

    // Warm the corridor cache (terrain generation takes a moment per corridor).
    for (const auto &id : corridorIds())
        loadScene(id);
    if (f.count("prerender"))
        for (const auto &id : corridorIds())
            queue.enqueue(renderRequest(parseRequest(json::object(), *loadScene(id))));

    httplib::Server svr;
    svr.set_mount_point("/files", renders.string());
    svr.set_exception_handler([](const httplib::Request &, httplib::Response &res, std::exception_ptr ep)
                              {
        std::string msg = "internal error";
        try {
            std::rethrow_exception(ep);
        } catch (const std::exception& e) {
            msg = e.what();
        }
        sendJson(res, {{"error", msg}}, 500); });

    svr.Get("/health", [&](const httplib::Request &, httplib::Response &res)
            { sendJson(res, {{"status", "ok"}, {"device", queue.device()}, {"softwareRenderer", queue.software()}}); });

    svr.Get("/corridors", [](const httplib::Request &, httplib::Response &res)
            {
        json out = json::array();
        for (const auto& id : corridorIds()) out.push_back(sceneSummary(*loadScene(id)));
        sendJson(res, out); });

    svr.Get(R"(/corridors/([a-z0-9\-]+)/geometry)", [](const httplib::Request &req, httplib::Response &res)
            {
        try {
            const double step = req.has_param("step") ? std::clamp(std::stod(req.get_param_value("step")), 2.0, 500.0) : 25.0;
            sendJson(res, sceneGeometry(*loadScene(req.matches[1]), step));
        } catch (const std::out_of_range&) {
            sendJson(res, {{"error", "unknown corridor"}}, 404);
        } });

    svr.Post("/predict", [&](const httplib::Request &req, httplib::Response &res)
             {
        json body;
        try {
            body = json::parse(req.body.empty() ? "{}" : req.body);
        } catch (const std::exception& e) {
            return sendJson(res, {{"error", std::string("invalid JSON: ") + e.what()}}, 400);
        }
        const std::string id = body.value("corridorId", "");
        std::shared_ptr<const Scene> scene;
        try {
            scene = loadScene(id);
        } catch (const std::out_of_range&) {
            return sendJson(res, {{"error", "unknown corridorId: " + id}}, 404);
        }
        ScenarioRequest r;
        try {
            r = parseRequest(body, *scene);
        } catch (const std::exception& e) {
            return sendJson(res, {{"error", e.what()}}, 400);
        }
        ScenarioResult result = predict(scene->road, r.input);
        groundActors(*scene, result.actors);
        const CostEstimate cost = estimateCost(result, r.input.truck, r.cost);
        json out = resultToJson(*scene, r, result, cost);
        out["requestKey"] = requestKey(r);
        if (body.value("render", true) && result.mostLikely.type != IncidentType::None)
            out["render"] = queue.enqueue(renderRequest(r));
        sendJson(res, out); });

    // ---------------------------------------------------------------- mountain routes, road ahead
    svr.Get("/routes", [](const httplib::Request &, httplib::Response &res)
            {
        json out = json::array();
        for (const auto& id : routeIds()) out.push_back(routeSummary(*loadRoute(id)));
        sendJson(res, out); });

    svr.Get(R"(/routes/([a-z0-9\-]+))", [](const httplib::Request &req, httplib::Response &res)
            {
        try {
            const double step = req.has_param("step") ? std::clamp(std::stod(req.get_param_value("step")), 50.0, 5000.0) : 400.0;
            sendJson(res, routeDetail(*loadRoute(req.matches[1]), step));
        } catch (const std::out_of_range&) {
            sendJson(res, {{"error", "unknown route"}}, 404);
        } });

    // Body: see parseAheadRequest. With "render": true the first hazard's 3D clip is queued (preview
    // then full quality) and its status returned under hazards[0].render.
    svr.Post(R"(/routes/([a-z0-9\-]+)/ahead)", [&](const httplib::Request &req, httplib::Response &res)
             {
        std::shared_ptr<const Route> route;
        try {
            route = loadRoute(req.matches[1]);
        } catch (const std::out_of_range&) {
            return sendJson(res, {{"error", "unknown route"}}, 404);
        }
        json body;
        try {
            body = json::parse(req.body.empty() ? "{}" : req.body);
        } catch (const std::exception& e) {
            return sendJson(res, {{"error", std::string("invalid JSON: ") + e.what()}}, 400);
        }
        AheadRequest q;
        try {
            q = parseAheadRequest(body, *route);
        } catch (const std::exception& e) {
            return sendJson(res, {{"error", e.what()}}, 400);
        }
        const AheadResult r = assessRoadAhead(*route, q, body.value("hazardThreshold", 0.15));
        json out = aheadToJson(*route, r, q);
        // Each hazard carries a ready-made /predict request for its 3D scene.
        for (size_t i = 0; i < r.hazards.size(); ++i) {
            const Hazard& h = r.hazards[i];
            json driver = body.value("driver", json::object());
            {
                // Same posted-limit adjustment the road-ahead scoring applies on this segment.
                const double lim = route->segments[h.segment.index].truckSpeedLimitMph * kMphToMps;
                double v = q.base.driver.speedMps;
                if (lim > 0 && v > lim) v -= std::clamp(q.base.driver.curveSpeedCompliance, 0.0, 1.0) * (v - lim);
                driver["speedMps"] = v;
            }
            json p = {{"corridorId", h.sceneId},
                      {"startStationM", h.sceneStartStationM},
                      {"horizonM", 5800},
                      {"initialBrakeTempC", h.sceneInitialBrakeTempC},
                      {"conditions", {{"surface", toString(h.segment.surface)}, {"visibilityM", q.conditions.visibilityM},
                                      {"night", q.conditions.night}}},
                      {"truck", body.value("truck", json::object())},
                      {"driver", driver}};
            out["hazards"][i]["predictRequest"] = p;
            if (i == 0 && body.value("render", false)) {
                try {
                    const auto scene = loadScene(h.sceneId);
                    const ScenarioRequest sr = parseRequest(p, *scene);
                    const ScenarioResult pr = predict(scene->road, sr.input);
                    if (pr.mostLikely.type != IncidentType::None) out["hazards"][i]["render"] = queue.enqueue(renderRequest(sr));
                } catch (const std::exception& e) {
                    out["hazards"][i]["render"] = {{"status", "failed"}, {"error", e.what()}};
                }
            }
        }
        sendJson(res, out); });

    svr.Get(R"(/renders/([0-9a-f]+))", [&](const httplib::Request &req, httplib::Response &res)
            {
        const json s = queue.status(req.matches[1]);
        if (s.is_null()) return sendJson(res, {{"error", "unknown render"}}, 404);
        sendJson(res, s); });

    std::cerr << "tv-scenario-server listening on " << listen << ", renders in " << fs::absolute(renders) << "\n";
    if (!svr.listen(host, port))
    {
        std::cerr << "failed to listen on " << listen << "\n";
        return 1;
    }
    return 0;
}
