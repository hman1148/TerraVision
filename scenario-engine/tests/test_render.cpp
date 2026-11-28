// Renderer checks (needs a Vulkan device; Mesa lavapipe is enough).
#include <gtest/gtest.h>

#include <cstdlib>

#include <glm/gtc/matrix_transform.hpp>

#include "tv/render/mesh.hpp"
#include "tv/render/vk_renderer.hpp"

using namespace tv::render;

namespace {

MeshData groundAndBoxes() {
    MeshData m;
    m.quad({-300, -300, 0}, {300, -300, 0}, {300, 300, 0}, {-300, 300, 0}, {0.5f, 0.55f, 0.45f, 1});
    for (int i = -4; i <= 4; ++i) m.box(glm::translate(glm::mat4(1), {i * 40.f, 30, 0}), {-4, -4, 0}, {4, 4, 18}, {0.7f, 0.7f, 0.72f, 1});
    return m;
}

FrameParams frame() {
    FrameParams f;
    glm::mat4 proj = glm::perspectiveRH_ZO(glm::radians(50.f), 16.f / 9.f, 0.5f, 5000.f);
    proj[1][1] *= -1;
    f.cameraPos = {0, -120, 50};
    f.viewProj = proj * glm::lookAtRH(f.cameraPos, glm::vec3(0, 0, 0), glm::vec3(0, 0, 1));
    const glm::vec3 sun = glm::normalize(f.sunDir);
    f.lightViewProj = glm::orthoRH_ZO(-250.f, 250.f, -250.f, 250.f, -2000.f, 2000.f) *
                      glm::lookAtRH(sun * 800.f, glm::vec3(0), glm::vec3(0, 0, 1));
    return f;
}

double meanAbsDiff(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b) {
    double s = 0;
    for (size_t i = 0; i < a.size(); ++i) s += std::abs(int(a[i]) - int(b[i]));
    return s / a.size();
}

}  // namespace

TEST(Render, CachedStaticShadowsMatchFullShadowPass) {
    VkRenderer r(320, 180, 1024);
    const int ground = r.upload(groundAndBoxes());
    MeshData truck;
    truck.box(glm::mat4(1), {-8, -1.3f, 0}, {8, 1.3f, 4}, {0.9f, 0.9f, 0.9f, 1});
    const int hTruck = r.upload(truck);
    auto items = [&](float x) {
        std::vector<DrawItem> v(2);
        v[0].mesh = ground;
        v[1].mesh = hTruck;
        v[1].model = glm::translate(glm::mat4(1), {x, 0, 0});
        v[1].dynamic = true;
        return v;
    };
    FrameParams f = frame();
    const auto ref0 = r.render(f, items(0));
    const auto ref1 = r.render(f, items(25));
    f.staticShadowKey = 4242;
    const auto c0 = r.render(f, items(0));   // fills the cache
    const auto c1 = r.render(f, items(25));  // static depth from the cache, truck re-rendered
    EXPECT_LT(meanAbsDiff(ref0, c0), 0.01);
    EXPECT_LT(meanAbsDiff(ref1, c1), 0.01);
    EXPECT_GT(meanAbsDiff(c0, c1), 0.05);  // the truck (and its shadow) moved
}

TEST(Render, FrustumCullingSkipsTilesBehindTheCamera) {
    VkRenderer r(160, 90, 512);
    MeshData big;
    for (int i = -10; i <= 10; ++i)
        for (int j = -10; j <= 10; ++j)
            big.quad({i * 100.f, j * 100.f, 0}, {i * 100.f + 90, j * 100.f, 0}, {i * 100.f + 90, j * 100.f + 90, 0},
                     {i * 100.f, j * 100.f + 90, 0}, {0.5f, 0.5f, 0.5f, 1});
    const auto tiles = r.uploadChunked(big, 200);
    EXPECT_GT(tiles.size(), 50u);
    std::vector<DrawItem> items;
    for (int h : tiles) {
        DrawItem d;
        d.mesh = h;
        items.push_back(d);
    }
    FrameParams f = frame();
    f.shadows = false;
    r.render(f, items);
    EXPECT_LT(r.lastStats().draws, static_cast<int>(tiles.size()));
    EXPECT_GT(r.lastStats().draws, 0);
}
