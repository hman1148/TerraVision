#include <gtest/gtest.h>

#include <vector>

#include "tv/vision/yolo_decoder.hpp"

using namespace tv::vision;

namespace {
// Builds a channels-first YOLOv8 head [1, 4+nc, anchors] with the given boxes.
struct Fake {
    int nc, anchors;
    std::vector<float> data;
    Fake(int nc_, int anchors_) : nc(nc_), anchors(anchors_), data((4 + nc_) * anchors_, 0.f) {}
    void set(int a, float cx, float cy, float w, float h, int cls, float score) {
        data[0 * anchors + a] = cx;
        data[1 * anchors + a] = cy;
        data[2 * anchors + a] = w;
        data[3 * anchors + a] = h;
        data[(4 + cls) * anchors + a] = score;
    }
};
}  // namespace

TEST(ClassMap, Coco80MapsDrivingClasses) {
    const auto m = ClassMap::coco80();
    ASSERT_EQ(m.size(), 80u);
    EXPECT_EQ(m.map(0), ObjectClass::Person);
    EXPECT_EQ(m.map(2), ObjectClass::Car);
    EXPECT_EQ(m.map(7), ObjectClass::Truck);
    EXPECT_EQ(m.map(11), ObjectClass::StopSign);
    EXPECT_EQ(m.map(19), ObjectClass::Animal);
    EXPECT_EQ(m.map(41), ObjectClass::Unspecified);  // cup
}

TEST(YoloDecoder, DecodesUnletterboxesAndSuppressesDuplicates) {
    const auto lb = Letterbox::compute(1280, 720, 640, 640);  // scale 0.5, padY 140
    Fake f(80, 6);
    f.set(0, 320, 320, 100, 50, 2, 0.90f);   // car
    f.set(1, 322, 321, 100, 50, 2, 0.80f);   // duplicate car -> suppressed
    f.set(2, 322, 321, 100, 50, 7, 0.70f);   // same box, different class -> kept
    f.set(3, 100, 300, 20, 40, 0, 0.10f);    // below threshold
    f.set(4, 500, 300, 20, 20, 41, 0.95f);   // cup -> irrelevant class, dropped

    YoloDecoder dec(ClassMap::coco80(), {0.25f, 0.45f, 300});
    const auto dets = dec.decode(f.data.data(), 84, 6, lb);

    ASSERT_EQ(dets.size(), 2u);
    EXPECT_EQ(dets[0].cls, ObjectClass::Car);
    EXPECT_FLOAT_EQ(dets[0].confidence, 0.90f);
    EXPECT_NEAR(dets[0].box.x1, (320 - 50) / 0.5f, 1e-3);
    EXPECT_NEAR(dets[0].box.y1, (320 - 25 - 140) / 0.5f, 1e-3);
    EXPECT_EQ(dets[1].cls, ObjectClass::Truck);
}

TEST(YoloDecoder, AcceptsTransposedLayout) {
    const auto lb = Letterbox::compute(640, 640, 640, 640);
    Fake f(80, 3);
    f.set(1, 200, 200, 40, 40, 2, 0.6f);
    // transpose to [anchors, 84]
    std::vector<float> t(f.data.size());
    for (int a = 0; a < 3; ++a)
        for (int c = 0; c < 84; ++c) t[a * 84 + c] = f.data[c * 3 + a];

    YoloDecoder dec(ClassMap::coco80(), {});
    const auto dets = dec.decode(t.data(), 3, 84, lb);
    ASSERT_EQ(dets.size(), 1u);
    EXPECT_NEAR(dets[0].box.cx(), 200, 1e-3);
}

TEST(YoloDecoder, RejectsShapeThatDoesNotMatchLabels) {
    YoloDecoder dec(ClassMap::coco80(), {});
    std::vector<float> junk(10 * 5);
    EXPECT_THROW(dec.decode(junk.data(), 10, 5, Letterbox::compute(10, 10, 10, 10)), std::runtime_error);
}

TEST(Nms, KeepsHighestAndRespectsLimit) {
    std::vector<Detection> d(3);
    for (int i = 0; i < 3; ++i) {
        d[i].rawClassId = 2;
        d[i].box = {float(i * 100), 0, float(i * 100 + 50), 50};
        d[i].confidence = 0.5f + 0.1f * i;
    }
    const auto keep = nonMaxSuppression(d, 0.45f, 2);
    ASSERT_EQ(keep.size(), 2u);
    EXPECT_FLOAT_EQ(keep[0].confidence, 0.7f);
}
