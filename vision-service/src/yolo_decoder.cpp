#include "tv/vision/yolo_decoder.hpp"

#include <algorithm>
#include <fstream>
#include <stdexcept>
#include <unordered_map>

namespace tv::vision {

float iou(const Box& a, const Box& b) {
    const Box inter{std::max(a.x1, b.x1), std::max(a.y1, b.y1), std::min(a.x2, b.x2),
                    std::min(a.y2, b.y2)};
    const float i = inter.area();
    const float u = a.area() + b.area() - i;
    return u > 0.f ? i / u : 0.f;
}

namespace {

ObjectClass labelToClass(const std::string& raw) {
    std::string l;
    l.reserve(raw.size());
    for (char c : raw) l.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));

    static const std::unordered_map<std::string, ObjectClass> table = {
        {"car", ObjectClass::Car},
        {"truck", ObjectClass::Truck},
        {"bus", ObjectClass::Bus},
        {"motorcycle", ObjectClass::Motorcycle},
        {"motorbike", ObjectClass::Motorcycle},
        {"bicycle", ObjectClass::Bicycle},
        {"person", ObjectClass::Person},
        {"pedestrian", ObjectClass::Person},
        {"traffic light", ObjectClass::TrafficLight},
        {"stop sign", ObjectClass::StopSign},
        {"debris", ObjectClass::Debris},
        {"road debris", ObjectClass::Debris},
        {"animal", ObjectClass::Animal},
        {"bird", ObjectClass::Animal},
        {"cat", ObjectClass::Animal},
        {"dog", ObjectClass::Animal},
        {"horse", ObjectClass::Animal},
        {"sheep", ObjectClass::Animal},
        {"cow", ObjectClass::Animal},
        {"deer", ObjectClass::Animal},
        {"elephant", ObjectClass::Animal},
        {"bear", ObjectClass::Animal},
    };
    const auto it = table.find(l);
    return it == table.end() ? ObjectClass::Unspecified : it->second;
}

const char* const kCoco80[] = {
    "person",        "bicycle",      "car",           "motorcycle",    "airplane",
    "bus",           "train",        "truck",         "boat",          "traffic light",
    "fire hydrant",  "stop sign",    "parking meter", "bench",         "bird",
    "cat",           "dog",          "horse",         "sheep",         "cow",
    "elephant",      "bear",         "zebra",         "giraffe",       "backpack",
    "umbrella",      "handbag",      "tie",           "suitcase",      "frisbee",
    "skis",          "snowboard",    "sports ball",   "kite",          "baseball bat",
    "baseball glove", "skateboard",  "surfboard",     "tennis racket", "bottle",
    "wine glass",    "cup",          "fork",          "knife",         "spoon",
    "bowl",          "banana",       "apple",         "sandwich",      "orange",
    "broccoli",      "carrot",       "hot dog",       "pizza",         "donut",
    "cake",          "chair",        "couch",         "potted plant",  "bed",
    "dining table",  "toilet",       "tv",            "laptop",        "mouse",
    "remote",        "keyboard",     "cell phone",    "microwave",     "oven",
    "toaster",       "sink",         "refrigerator",  "book",          "clock",
    "vase",          "scissors",     "teddy bear",    "hair drier",    "toothbrush",
};

}  // namespace

ClassMap ClassMap::fromLabels(std::vector<std::string> labels) {
    ClassMap m;
    m.labels_ = std::move(labels);
    m.mapped_.reserve(m.labels_.size());
    for (const auto& l : m.labels_) m.mapped_.push_back(labelToClass(l));
    return m;
}

ClassMap ClassMap::coco80() {
    return fromLabels(std::vector<std::string>(std::begin(kCoco80), std::end(kCoco80)));
}

ClassMap ClassMap::fromLabelsFile(const std::string& path) {
    std::ifstream in(path);
    if (!in) throw std::runtime_error("cannot open labels file: " + path);
    std::vector<std::string> labels;
    for (std::string line; std::getline(in, line);) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (!line.empty()) labels.push_back(line);
    }
    return fromLabels(std::move(labels));
}

ObjectClass ClassMap::map(int classId) const {
    if (classId < 0 || classId >= static_cast<int>(mapped_.size())) return ObjectClass::Unspecified;
    return mapped_[classId];
}

std::vector<Detection> nonMaxSuppression(std::vector<Detection> dets, float iouThreshold,
                                         int maxDetections) {
    std::sort(dets.begin(), dets.end(),
              [](const Detection& a, const Detection& b) { return a.confidence > b.confidence; });
    std::vector<Detection> keep;
    std::vector<bool> removed(dets.size(), false);
    for (size_t i = 0; i < dets.size() && static_cast<int>(keep.size()) < maxDetections; ++i) {
        if (removed[i]) continue;
        keep.push_back(dets[i]);
        for (size_t j = i + 1; j < dets.size(); ++j) {
            if (!removed[j] && dets[j].rawClassId == dets[i].rawClassId &&
                iou(dets[i].box, dets[j].box) > iouThreshold) {
                removed[j] = true;
            }
        }
    }
    return keep;
}

std::vector<Detection> YoloDecoder::decode(const float* out, int dim1, int dim2,
                                           const Letterbox& lb) const {
    const int numClasses = static_cast<int>(classes_.size());
    const int channels = 4 + numClasses;

    // Work out the layout from the shape rather than trusting the exporter.
    bool channelsFirst;
    int anchors;
    if (dim1 == channels) {
        channelsFirst = true;
        anchors = dim2;
    } else if (dim2 == channels) {
        channelsFirst = false;
        anchors = dim1;
    } else {
        throw std::runtime_error("YOLO output shape [" + std::to_string(dim1) + "," +
                                 std::to_string(dim2) + "] does not match " +
                                 std::to_string(numClasses) + " labels");
    }

    auto at = [&](int anchor, int ch) {
        return channelsFirst ? out[ch * anchors + anchor] : out[anchor * channels + ch];
    };

    std::vector<Detection> candidates;
    for (int a = 0; a < anchors; ++a) {
        int best = -1;
        float bestScore = cfg_.confThreshold;
        for (int c = 0; c < numClasses; ++c) {
            const float s = at(a, 4 + c);
            if (s > bestScore) {
                bestScore = s;
                best = c;
            }
        }
        if (best < 0) continue;
        const ObjectClass cls = classes_.map(best);
        if (cls == ObjectClass::Unspecified) continue;  // classes irrelevant to driving risk

        const float cx = at(a, 0), cy = at(a, 1), w = at(a, 2), h = at(a, 3);
        Detection d;
        d.cls = cls;
        d.rawClassId = best;
        d.confidence = bestScore;
        d.box.x1 = std::clamp(lb.unmapX(cx - 0.5f * w), 0.f, static_cast<float>(lb.srcW));
        d.box.y1 = std::clamp(lb.unmapY(cy - 0.5f * h), 0.f, static_cast<float>(lb.srcH));
        d.box.x2 = std::clamp(lb.unmapX(cx + 0.5f * w), 0.f, static_cast<float>(lb.srcW));
        d.box.y2 = std::clamp(lb.unmapY(cy + 0.5f * h), 0.f, static_cast<float>(lb.srcH));
        if (d.box.area() <= 1.f) continue;
        candidates.push_back(d);
    }
    return nonMaxSuppression(std::move(candidates), cfg_.iouThreshold, cfg_.maxDetections);
}

}  // namespace tv::vision
