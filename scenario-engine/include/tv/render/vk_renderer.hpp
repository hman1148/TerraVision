#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include <glm/glm.hpp>

#include "tv/render/mesh.hpp"

namespace tv::render {

struct FrameParams {
    glm::mat4 viewProj{1};
    glm::mat4 lightViewProj{1};   // sun shadow map projection
    bool shadows = true;
    glm::vec4 look{0};            // overcast, night, wetness, snow (0..1)
    float timeS = 0;
    glm::vec3 cameraPos{0};
    glm::vec3 sunDir{0.4f, 0.3f, 0.85f};
    glm::vec3 sunColor{2.6f, 2.45f, 2.2f};
    glm::vec3 skyAmbient{0.55f, 0.65f, 0.8f};
    glm::vec3 groundAmbient{0.25f, 0.23f, 0.2f};
    glm::vec3 fogColor{0.72f, 0.8f, 0.88f};
    float fogDensity = 0.00012f;
    float exposure = 1.25f;
};

enum class Pass { Background, Opaque, Transparent };

/** Shader material ids (see scene.frag). */
enum class Material : int { Generic = 0, Terrain = 1, Road = 2, Marking = 3, Building = 4, Foliage = 5, Concrete = 6,
                            Sky = 7, Water = 8, Paint = 9, Glass = 10 };

struct DrawItem {
    int mesh = -1;            // handle from upload()
    glm::mat4 model{1};
    glm::vec4 tint{1};
    float specular = 0;
    float emissive = 0;
    Pass pass = Pass::Opaque;
    Material material = Material::Generic;
    bool castsShadow = true;      // opaque items only
};

/**
 * Headless Vulkan renderer: draws into an offscreen colour + depth target and reads the pixels
 * back. No window or swapchain, so it runs on servers, in CI and on CPU-only Vulkan (Mesa
 * lavapipe) as well as on GPUs.
 */
class VkRenderer {
public:
    VkRenderer(int width, int height, int shadowMapSize = 2048);
    ~VkRenderer();
    VkRenderer(const VkRenderer&) = delete;
    VkRenderer& operator=(const VkRenderer&) = delete;

    const std::string& deviceName() const;
    bool isSoftware() const;
    int width() const;
    int height() const;

    int upload(const MeshData& mesh);
    void release(int handle);

    /** Renders and returns tightly packed RGBA8 pixels, top row first. */
    std::vector<uint8_t> render(const FrameParams& frame, const std::vector<DrawItem>& items);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace tv::render
