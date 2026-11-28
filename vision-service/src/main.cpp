// terravision-vision: gRPC server exposing YOLO-based dashcam analysis.
//
//   terravision-vision --model models/yolo11s.engine --listen 0.0.0.0:50051 --pool 2
//
// Every flag can also be set by environment variable (TV_MODEL, TV_LISTEN, TV_BACKEND,
// TV_LABELS, TV_POOL, TV_CONF, TV_IOU, TV_INPUT, TV_DEVICE, TV_MODEL_VERSION).

#include <grpcpp/grpcpp.h>
#include <grpcpp/health_check_service_interface.h>

#include <csignal>
#include <cstdlib>
#include <iostream>
#include <map>
#include <string>
#include <thread>

#include <opencv2/imgcodecs.hpp>

#include "terravision/vision/v1/vision.grpc.pb.h"
#include "tv/vision/frame_analyzer.hpp"

namespace pb = terravision::vision::v1;
using namespace tv::vision;

namespace {

struct Options {
    std::string listen = "0.0.0.0:50051";
    EngineConfig engine;
    std::string labels;  // empty = COCO-80
    std::string modelVersion;
    size_t pool = 1;
    DecoderConfig decoder;
};

std::string envOr(const char* name, const std::string& fallback) {
    const char* v = std::getenv(name);
    return v && *v ? std::string(v) : fallback;
}

Options parseOptions(int argc, char** argv) {
    std::map<std::string, std::string> kv;
    for (int i = 1; i + 1 < argc; i += 2) kv[argv[i]] = argv[i + 1];
    auto get = [&](const char* flag, const char* env, const std::string& def) {
        const auto it = kv.find(flag);
        return it != kv.end() ? it->second : envOr(env, def);
    };
    Options o;
    o.listen = get("--listen", "TV_LISTEN", o.listen);
    o.engine.modelPath = get("--model", "TV_MODEL", "");
    o.engine.backend = get("--backend", "TV_BACKEND", "auto");
    o.engine.inputW = o.engine.inputH = std::stoi(get("--input", "TV_INPUT", "640"));
    o.engine.deviceId = std::stoi(get("--device", "TV_DEVICE", "0"));
    o.labels = get("--labels", "TV_LABELS", "");
    o.pool = std::stoul(get("--pool", "TV_POOL", "1"));
    o.decoder.confThreshold = std::stof(get("--conf", "TV_CONF", "0.25"));
    o.decoder.iouThreshold = std::stof(get("--iou", "TV_IOU", "0.45"));
    o.modelVersion = get("--model-version", "TV_MODEL_VERSION", o.engine.modelPath);
    if (o.engine.modelPath.empty()) throw std::invalid_argument("--model (or TV_MODEL) is required");
    return o;
}

pb::ObjectClass toProto(ObjectClass c) { return static_cast<pb::ObjectClass>(static_cast<int>(c)); }

FrameInput toInput(const pb::FrameRequest& req) {
    FrameInput in;
    in.vehicleId = req.vehicle_id();
    in.capturedAtUnixMs = req.captured_at_unix_ms();
    in.sequence = req.sequence();
    in.vehicleSpeedMps = req.vehicle_speed_mps();
    if (req.has_camera()) {
        if (req.camera().focal_length_px() > 0) in.camera.focalLengthPx = req.camera().focal_length_px();
        if (req.camera().mount_height_m() > 0) in.camera.mountHeightM = req.camera().mount_height_m();
        const double h = req.camera().horizon_y_frac();
        if (h > 0 && h < 1) in.camera.horizonYFrac = h;
    }
    return in;
}

class VisionServiceImpl final : public pb::VisionService::Service {
public:
    VisionServiceImpl(FrameAnalyzer& analyzer, std::string modelVersion)
        : analyzer_(analyzer), modelVersion_(std::move(modelVersion)) {}

    grpc::Status AnalyzeFrame(grpc::ServerContext*, const pb::FrameRequest* req,
                              pb::FrameAnalysis* resp) override {
        process(*req, *resp);
        return grpc::Status::OK;
    }

    grpc::Status AnalyzeStream(grpc::ServerContext* ctx,
                               grpc::ServerReaderWriter<pb::FrameAnalysis, pb::FrameRequest>* stream) override {
        pb::FrameRequest req;
        while (!ctx->IsCancelled() && stream->Read(&req)) {
            pb::FrameAnalysis resp;
            process(req, resp);
            if (!stream->Write(resp)) break;
        }
        return grpc::Status::OK;
    }

    grpc::Status Health(grpc::ServerContext*, const pb::HealthRequest*, pb::HealthResponse* resp) override {
        resp->set_ready(true);
        resp->set_backend(analyzer_.engines().any().backendName());
        resp->set_device(analyzer_.engines().any().device());
        resp->set_model_version(modelVersion_);
        return grpc::Status::OK;
    }

private:
    // Per-frame failures are reported in-band (FrameAnalysis.error) so one bad JPEG does not
    // tear down a long-lived stream.
    void process(const pb::FrameRequest& req, pb::FrameAnalysis& resp) {
        resp.set_vehicle_id(req.vehicle_id());
        resp.set_captured_at_unix_ms(req.captured_at_unix_ms());
        resp.set_sequence(req.sequence());
        resp.set_model_version(modelVersion_);
        try {
            const auto& bytes = req.image();
            const cv::Mat buf(1, static_cast<int>(bytes.size()), CV_8UC1,
                              const_cast<char*>(bytes.data()));
            const cv::Mat bgr = cv::imdecode(buf, cv::IMREAD_COLOR);
            if (bgr.empty()) {
                resp.set_error("could not decode image");
                return;
            }
            const FrameResult r = analyzer_.analyze(bgr, toInput(req));
            for (const auto& d : r.detections) {
                auto* pd = resp.add_detections();
                pd->set_object_class(toProto(d.cls));
                pd->set_confidence(d.confidence);
                pd->set_track_id(d.trackId);
                pd->set_in_ego_lane(d.inEgoLane);
                auto* b = pd->mutable_box();
                b->set_x1(d.box.x1);
                b->set_y1(d.box.y1);
                b->set_x2(d.box.x2);
                b->set_y2(d.box.y2);
            }
            auto* lead = resp.mutable_lead_vehicle();
            lead->set_present(r.lead.present);
            lead->set_track_id(r.lead.trackId);
            lead->set_distance_m(r.lead.distanceM);
            lead->set_closing_speed_mps(r.lead.closingSpeedMps);
            lead->set_ttc_s(r.lead.ttcS);
            lead->set_headway_s(r.lead.headwayS);
            lead->set_confidence(r.lead.confidence);
            resp.set_vulnerable_road_user_in_path(r.vruInPath);
            resp.set_inference_ms(r.inferenceMs);
        } catch (const std::exception& e) {
            resp.set_error(e.what());
        }
    }

    FrameAnalyzer& analyzer_;
    std::string modelVersion_;
};

std::unique_ptr<grpc::Server>* g_server = nullptr;

}  // namespace

int main(int argc, char** argv) {
    try {
        const Options opt = parseOptions(argc, argv);
        ClassMap classes = opt.labels.empty() ? ClassMap::coco80() : ClassMap::fromLabelsFile(opt.labels);
        auto pool = std::make_unique<EnginePool>(opt.pool, [&] { return createEngine(opt.engine); });
        // Warm-up: fail at boot, not on the first truck's frame, if the backend cannot run this model
        // (e.g. OpenCV < 4.8 DNN cannot execute YOLOv8/YOLO11 graphs). Also primes kernels/allocations.
        {
            auto engine = pool->acquire();
            try {
                const EngineOutput out = engine->infer(cv::Mat(720, 1280, CV_8UC3, cv::Scalar(114, 114, 114)));
                YoloDecoder probe(classes, opt.decoder);
                probe.decode(out.data.data(), out.dim1, out.dim2, out.letterbox);  // validates output shape vs labels
            } catch (const std::exception& e) {
                throw std::runtime_error(std::string("model warm-up failed on backend '") + engine->backendName() +
                                         "': " + e.what() +
                                         "\nhint: the OpenCV DNN backend needs OpenCV >= 4.8 for YOLOv8/YOLO11; "
                                         "use the TensorRT backend or build a newer OpenCV (see Dockerfile.cpu)");
            }
        }
        FrameAnalyzer analyzer(std::move(pool), YoloDecoder(std::move(classes), opt.decoder));
        VisionServiceImpl service(analyzer, opt.modelVersion);

        grpc::EnableDefaultHealthCheckService(true);
        grpc::ServerBuilder builder;
        builder.AddListeningPort(opt.listen, grpc::InsecureServerCredentials());
        builder.SetMaxReceiveMessageSize(16 * 1024 * 1024);
        builder.RegisterService(&service);
        std::unique_ptr<grpc::Server> server = builder.BuildAndStart();
        if (!server) throw std::runtime_error("failed to listen on " + opt.listen);
        g_server = &server;

        std::signal(SIGTERM, [](int) { if (g_server && *g_server) std::thread([] { (*g_server)->Shutdown(); }).detach(); });
        std::signal(SIGINT, [](int) { if (g_server && *g_server) std::thread([] { (*g_server)->Shutdown(); }).detach(); });

        std::cout << "terravision-vision listening on " << opt.listen << " backend="
                  << analyzer.engines().any().backendName() << " device="
                  << analyzer.engines().any().device() << " pool=" << opt.pool << std::endl;
        server->Wait();
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "fatal: " << e.what() << std::endl;
        return 1;
    }
}
