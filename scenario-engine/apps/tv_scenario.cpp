// tv-scenario: command-line front end to the scenario engine.
//
//   tv-scenario list
//   tv-scenario predict <corridor|all> [request.json]       print the prediction as JSON
//   tv-scenario dataset --n 20000 --seed 7 --out data.csv  labelled synthetic training data
//   tv-scenario render <corridor> --out dir [--width 1280 --height 720 --fps 24 --seconds 10] [request.json]
//   tv-scenario showcase --out dir                         render every showcase corridor
//   tv-scenario routes                                     mountain routes
//   tv-scenario ahead <route> [request.json]               road-ahead hazards for a truck on a route

#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>

#include "tv/scenario/cost.hpp"
#include "tv/scenario/dataset.hpp"
#include "tv/scenario/scenario_json.hpp"
#include "tv/scenario/scene.hpp"
#ifdef TV_WITH_VULKAN
#include "tv/render/director.hpp"
#endif

using namespace tv::scenario;
using nlohmann::json;

namespace {

std::map<std::string, std::string> flags(int argc, char** argv, int from, std::vector<std::string>& positional) {
    std::map<std::string, std::string> f;
    for (int i = from; i < argc; ++i) {
        if (std::strncmp(argv[i], "--", 2) == 0 && i + 1 < argc) {
            f[argv[i] + 2] = argv[i + 1];
            ++i;
        } else {
            positional.push_back(argv[i]);
        }
    }
    return f;
}

json readJson(const std::string& path) {
    std::ifstream in(path);
    if (!in) throw std::runtime_error("cannot open " + path);
    return json::parse(in);
}

json predictOne(const std::string& id, const json& req) {
    const auto scene = loadScene(id);
    const ScenarioRequest r = parseRequest(req, *scene);
    ScenarioResult res = predict(scene->road, r.input);
    groundActors(*scene, res.actors);
    const CostEstimate cost = estimateCost(res, r.input.truck, r.cost);
    return resultToJson(*scene, r, res, cost);
}

int usage() {
    std::cerr << "usage: tv-scenario list | predict <corridor|all> [req.json] | dataset --n N --out f.csv"
#ifdef TV_WITH_VULKAN
                 " | render <corridor> --out dir | showcase --out dir"
#endif
              << "\n";
    return 2;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) return usage();
    const std::string cmd = argv[1];
    std::vector<std::string> pos;
    auto f = flags(argc, argv, 2, pos);
    try {
        if (cmd == "list") {
            for (const auto& id : corridorIds()) std::cout << id << "  " << loadScene(id)->name << "\n";
            return 0;
        }
        if (cmd == "predict") {
            if (pos.empty()) return usage();
            const json req = pos.size() > 1 ? readJson(pos[1]) : json::object();
            if (pos[0] == "all") {
                json all = json::array();
                for (const auto& id : corridorIds()) all.push_back(predictOne(id, req));
                std::cout << all.dump(2) << "\n";
            } else {
                std::cout << predictOne(pos[0], req).dump(2) << "\n";
            }
            return 0;
        }
        if (cmd == "routes") {
            for (const auto& id : routeIds()) {
                const auto r = loadRoute(id);
                std::cout << id << "  " << r->name << "  (" << r->length() / 1609.344 << " mi, " << r->segments.size()
                          << " segments)\n";
            }
            return 0;
        }
        if (cmd == "ahead") {
            if (pos.empty()) return usage();
            const auto route = loadRoute(pos[0]);
            const json req = pos.size() > 1 ? readJson(pos[1]) : json::object();
            const AheadRequest q = parseAheadRequest(req, *route);
            const auto t0 = std::chrono::steady_clock::now();
            const AheadResult r = assessRoadAhead(*route, q);
            std::cerr << "assessed in " << std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count()
                      << " ms\n";
            std::cout << aheadToJson(*route, r, q).dump(2) << "\n";
            return 0;
        }
        if (cmd == "dataset") {
            DatasetOptions o;
            if (f.count("n")) o.count = std::stoi(f["n"]);
            if (f.count("seed")) o.seed = static_cast<uint32_t>(std::stoul(f["seed"]));
            const std::string out = f.count("out") ? f["out"] : "scenarios.csv";
            std::ofstream file(out);
            const auto t0 = std::chrono::steady_clock::now();
            const DatasetSummary s = writeDataset(file, o);
            const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            std::cerr << "wrote " << s.rows << " rows to " << out << " in " << secs << " s\n";
            for (int i = 0; i < 6; ++i)
                std::cerr << "  " << toString(static_cast<IncidentType>(i)) << ": " << s.byOutcome[i] << "\n";
            return 0;
        }
#ifdef TV_WITH_VULKAN
        if (cmd == "render" || cmd == "showcase") {
            tv::render::ClipOptions o;
            if (f.count("width")) o.width = std::stoi(f["width"]);
            if (f.count("height")) o.height = std::stoi(f["height"]);
            if (f.count("fps")) o.fps = std::stod(f["fps"]);
            if (f.count("seconds")) o.maxSeconds = std::stod(f["seconds"]);
            if (f.count("supersample")) o.supersample = std::stoi(f["supersample"]);
            const std::string outDir = f.count("out") ? f["out"] : "renders";
            std::vector<std::string> ids;
            if (cmd == "showcase") ids = corridorIds();
            else if (!pos.empty()) ids = {pos[0]};
            else return usage();
            const json req = (cmd == "render" && pos.size() > 1) ? readJson(pos[1]) : json::object();

            tv::render::Director director;
            std::cerr << "Vulkan device: " << director.deviceName() << "\n";
            for (const auto& id : ids) {
                const auto scene = loadScene(id);
                const ScenarioRequest r = parseRequest(req, *scene);
                ScenarioResult res = predict(scene->road, r.input);
                groundActors(*scene, res.actors);
                const CostEstimate cost = estimateCost(res, r.input.truck, r.cost);
                const std::filesystem::path dir = std::filesystem::path(outDir) / id;
                std::filesystem::create_directories(dir);
                const auto t0 = std::chrono::steady_clock::now();
                const auto clip = director.renderClip(*scene, r.input, res, dir.string(), o,
                                                      [](int done, int total) {
                                                          if (done % 24 == 0 || done == total)
                                                              std::cerr << "\r  frame " << done << "/" << total << std::flush;
                                                      });
                const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
                std::ofstream(dir / "scenario.json") << resultToJson(*scene, r, res, cost).dump(2);
                std::cerr << "\n" << id << ": " << toString(res.mostLikely.type) << " -> " << clip.videoPath << " ("
                          << clip.frames << " frames, " << secs << " s)\n";
            }
            return 0;
        }
#endif
        return usage();
    } catch (const std::exception& e) {
        std::cerr << "error: " << e.what() << "\n";
        return 1;
    }
}
