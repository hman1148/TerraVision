#pragma once

#include <string>
#include <vector>

#include "tv/vision/preprocess.hpp"
#include "tv/vision/types.hpp"

namespace tv::vision {

// Maps model label indices (e.g. COCO-80, or a custom fleet model's names file)
// onto the service's ObjectClass. Labels that map to Unspecified are dropped.
class ClassMap {
public:
    static ClassMap coco80();
    static ClassMap fromLabelsFile(const std::string& path);  // one label per line
    static ClassMap fromLabels(std::vector<std::string> labels);

    ObjectClass map(int classId) const;
    size_t size() const { return mapped_.size(); }
    const std::string& label(int classId) const { return labels_.at(classId); }

private:
    std::vector<std::string> labels_;
    std::vector<ObjectClass> mapped_;
};

struct DecoderConfig {
    float confThreshold = 0.25f;
    float iouThreshold = 0.45f;
    int maxDetections = 300;
};

// Decodes the anchor-free YOLOv8 / YOLO11 head: one output tensor shaped
// [1, 4 + numClasses, numAnchors] (channels-first) with boxes as cx, cy, w, h in letterbox
// pixels and per-class sigmoid scores (no objectness). Also accepts the transposed
// [1, numAnchors, 4 + numClasses] layout that some exporters produce.
class YoloDecoder {
public:
    YoloDecoder(ClassMap classes, DecoderConfig cfg) : classes_(std::move(classes)), cfg_(cfg) {}

    std::vector<Detection> decode(const float* output, int dim1, int dim2,
                                  const Letterbox& lb) const;

    const ClassMap& classes() const { return classes_; }

private:
    ClassMap classes_;
    DecoderConfig cfg_;
};

// Class-aware greedy NMS, highest confidence first. Exposed for tests.
std::vector<Detection> nonMaxSuppression(std::vector<Detection> dets, float iouThreshold,
                                         int maxDetections);

}  // namespace tv::vision
