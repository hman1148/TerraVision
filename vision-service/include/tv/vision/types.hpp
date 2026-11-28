#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace tv::vision {

// Mirrors terravision.vision.v1.ObjectClass. Kept separate from the generated
// protobuf type so the core library has no gRPC/protobuf dependency.
enum class ObjectClass : int {
    Unspecified = 0,
    Car = 1,
    Truck = 2,
    Bus = 3,
    Motorcycle = 4,
    Bicycle = 5,
    Person = 6,
    TrafficLight = 7,
    StopSign = 8,
    Debris = 9,
    Animal = 10,
};

struct Box {
    float x1 = 0, y1 = 0, x2 = 0, y2 = 0;

    float width() const { return x2 - x1; }
    float height() const { return y2 - y1; }
    float area() const { return (x2 > x1 && y2 > y1) ? width() * height() : 0.f; }
    float cx() const { return 0.5f * (x1 + x2); }
};

float iou(const Box& a, const Box& b);

struct Detection {
    ObjectClass cls = ObjectClass::Unspecified;
    int rawClassId = -1;     // index into the model's label list
    float confidence = 0.f;
    Box box;                 // original-image pixel coordinates
    int trackId = -1;
    bool inEgoLane = false;
};

inline bool isVehicle(ObjectClass c) {
    return c == ObjectClass::Car || c == ObjectClass::Truck || c == ObjectClass::Bus ||
           c == ObjectClass::Motorcycle;
}

inline bool isVulnerableRoadUser(ObjectClass c) {
    return c == ObjectClass::Person || c == ObjectClass::Bicycle || c == ObjectClass::Motorcycle;
}

struct CameraModel {
    double focalLengthPx = 0;   // 0 = derive from default horizontal FOV
    double mountHeightM = 2.2;  // typical windshield-mounted dashcam in a Class 8 cab
    double horizonYFrac = 0.45;
};

struct LeadVehicle {
    bool present = false;
    int trackId = -1;
    double distanceM = 0;
    double closingSpeedMps = 0;
    double ttcS = 0;            // 0 = not closing / unknown
    double headwayS = 0;        // 0 = ego speed unknown
    float confidence = 0;
};

struct FrameInput {
    std::string vehicleId;
    int64_t capturedAtUnixMs = 0;
    uint64_t sequence = 0;
    double vehicleSpeedMps = 0;
    CameraModel camera;
};

struct FrameResult {
    std::vector<Detection> detections;
    LeadVehicle lead;
    bool vruInPath = false;
    float inferenceMs = 0;
};

}  // namespace tv::vision
