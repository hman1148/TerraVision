#pragma once

#include <functional>
#include <map>
#include <memory>
#include <string>

#include "tv/render/vk_renderer.hpp"
#include "tv/scenario/physics.hpp"
#include "tv/scenario/scene.hpp"

namespace tv::render {

struct ClipOptions {
    int width = 1280;
    int height = 720;
    int supersample = 2;     // render at N x resolution and box-filter down (anti-aliasing)
    double fps = 24;
    double maxSeconds = 10;  // clip length cap
    bool encodeVideo = true; // needs ffmpeg on PATH
    bool keepFrames = false;
};

struct ClipResult {
    std::string videoPath;   // empty if not encoded
    std::string posterPath;  // frame just after the event
    int frames = 0;
    double seconds = 0;
    double eventAtSeconds = 0;  // position of the event within the clip
};

using Progress = std::function<void(int done, int total)>;

/** Turns a scenario prediction into a short cinematic clip of the scene. Not thread-safe. */
class Director {
public:
    Director();
    ~Director();

    std::string deviceName() const;
    bool softwareRenderer() const;

    ClipResult renderClip(const tv::scenario::Scene& scene, const tv::scenario::ScenarioInput& input,
                          const tv::scenario::ScenarioResult& result, const std::string& outDir, const ClipOptions& opt,
                          const Progress& progress = {});

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace tv::render
