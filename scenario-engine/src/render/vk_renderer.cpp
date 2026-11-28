#include "tv/render/vk_renderer.hpp"

#include <vulkan/vulkan.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <unordered_map>
#include <stdexcept>
#include <string>

#include "scene_frag.h"
#include "scene_vert.h"

namespace tv::render {

namespace {

#define VK_CHECK(expr)                                                                        \
    do {                                                                                      \
        const VkResult _r = (expr);                                                           \
        if (_r != VK_SUCCESS) throw std::runtime_error(std::string(#expr " failed: ") + std::to_string(_r)); \
    } while (0)

struct Buffer {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    void* mapped = nullptr;
    VkDeviceSize size = 0;
};

struct GpuMesh {
    Buffer vertices, indices;
    uint32_t indexCount = 0;
    bool live = false;
    glm::vec3 bmin{0}, bmax{0};  // model-space bounds, for culling
};

/** True if the model-space box is entirely outside the clip volume of `mvp` (Vulkan 0..1 depth). */
bool outsideFrustum(const glm::mat4& mvp, const glm::vec3& mn, const glm::vec3& mx) {
    int out[6] = {0, 0, 0, 0, 0, 0};
    for (int i = 0; i < 8; ++i) {
        const glm::vec4 c = mvp * glm::vec4(i & 1 ? mx.x : mn.x, i & 2 ? mx.y : mn.y, i & 4 ? mx.z : mn.z, 1);
        out[0] += c.x < -c.w;
        out[1] += c.x > c.w;
        out[2] += c.y < -c.w;
        out[3] += c.y > c.w;
        out[4] += c.z < 0;
        out[5] += c.z > c.w;
    }
    for (int k : out)
        if (k == 8) return true;
    return false;
}

struct FrameUbo {
    glm::mat4 viewProj;
    glm::mat4 lightViewProj;
    glm::vec4 camPos, sunDir, sunColor, skyAmbient, groundAmbient, fogColor, params, look;
};

struct PushBlock {
    glm::mat4 model;
    glm::vec4 tint;
    glm::vec4 extra;
};
static_assert(sizeof(PushBlock) == 96, "push constant layout");

}  // namespace

struct VkRenderer::Impl {
    int width, height;
    std::string deviceName;
    bool software = false;

    VkInstance instance = VK_NULL_HANDLE;
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    uint32_t queueFamily = 0;
    VkPhysicalDeviceMemoryProperties memProps{};

    VkImage colorImage = VK_NULL_HANDLE, depthImage = VK_NULL_HANDLE;
    VkDeviceMemory colorMem = VK_NULL_HANDLE, depthMem = VK_NULL_HANDLE;
    VkImageView colorView = VK_NULL_HANDLE, depthView = VK_NULL_HANDLE;
    VkFormat depthFormat = VK_FORMAT_D32_SFLOAT;
    VkRenderPass renderPass = VK_NULL_HANDLE;
    VkFramebuffer framebuffer = VK_NULL_HANDLE;

    VkDescriptorSetLayout setLayout = VK_NULL_HANDLE, shadowSetLayout = VK_NULL_HANDLE;
    VkDescriptorPool descPool = VK_NULL_HANDLE;
    VkDescriptorSet descSet = VK_NULL_HANDLE, shadowDescSet = VK_NULL_HANDLE;
    VkPipelineLayout pipelineLayout = VK_NULL_HANDLE, shadowPipelineLayout = VK_NULL_HANDLE;
    VkPipeline pipelines[3] = {VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE};
    VkPipeline shadowPipeline = VK_NULL_HANDLE;

    // Sun shadow map.
    int shadowSize = 2048;
    VkImage shadowImage = VK_NULL_HANDLE;
    VkDeviceMemory shadowMem = VK_NULL_HANDLE;
    VkImageView shadowView = VK_NULL_HANDLE;
    VkSampler shadowSampler = VK_NULL_HANDLE;
    VkRenderPass shadowPass = VK_NULL_HANDLE;
    VkFramebuffer shadowFramebuffer = VK_NULL_HANDLE;
    Buffer shadowUbo;
    // Cache of the static casters' depth (see FrameParams::staticShadowKey) and a pass that keeps it.
    VkImage shadowCache = VK_NULL_HANDLE;
    VkDeviceMemory shadowCacheMem = VK_NULL_HANDLE;
    VkImageView shadowCacheView = VK_NULL_HANDLE;
    VkRenderPass shadowPassLoad = VK_NULL_HANDLE;
    uint64_t cachedShadowKey = 0;

    VkCommandPool cmdPool = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;

    Buffer ubo, readback;
    std::vector<GpuMesh> meshes;

    Impl(int w, int h, int shadow) : width(w), height(h), shadowSize(shadow) {
        createInstance();
        pickDevice();
        createDevice();
        createTargets();
        createRenderPass();
        createShadowTargets();
        createPipelines();
        createCommands();
        ubo = createBuffer(sizeof(FrameUbo), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
        shadowUbo = createBuffer(sizeof(FrameUbo), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
        readback = createBuffer(static_cast<VkDeviceSize>(w) * h * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
        writeDescriptor();
    }

    ~Impl() {
        if (!device) return;
        vkDeviceWaitIdle(device);
        for (auto& m : meshes)
            if (m.live) {
                destroyBuffer(m.vertices);
                destroyBuffer(m.indices);
            }
        destroyBuffer(ubo);
        destroyBuffer(shadowUbo);
        destroyBuffer(readback);
        vkDestroyPipeline(device, shadowPipeline, nullptr);
        vkDestroyPipelineLayout(device, shadowPipelineLayout, nullptr);
        vkDestroyDescriptorSetLayout(device, shadowSetLayout, nullptr);
        vkDestroySampler(device, shadowSampler, nullptr);
        vkDestroyFramebuffer(device, shadowFramebuffer, nullptr);
        vkDestroyRenderPass(device, shadowPass, nullptr);
        vkDestroyRenderPass(device, shadowPassLoad, nullptr);
        vkDestroyImageView(device, shadowCacheView, nullptr);
        vkDestroyImage(device, shadowCache, nullptr);
        vkFreeMemory(device, shadowCacheMem, nullptr);
        vkDestroyImageView(device, shadowView, nullptr);
        vkDestroyImage(device, shadowImage, nullptr);
        vkFreeMemory(device, shadowMem, nullptr);
        vkDestroyFence(device, fence, nullptr);
        vkDestroyCommandPool(device, cmdPool, nullptr);
        for (auto p : pipelines) vkDestroyPipeline(device, p, nullptr);
        vkDestroyPipelineLayout(device, pipelineLayout, nullptr);
        vkDestroyDescriptorPool(device, descPool, nullptr);
        vkDestroyDescriptorSetLayout(device, setLayout, nullptr);
        vkDestroyFramebuffer(device, framebuffer, nullptr);
        vkDestroyRenderPass(device, renderPass, nullptr);
        vkDestroyImageView(device, colorView, nullptr);
        vkDestroyImageView(device, depthView, nullptr);
        vkDestroyImage(device, colorImage, nullptr);
        vkDestroyImage(device, depthImage, nullptr);
        vkFreeMemory(device, colorMem, nullptr);
        vkFreeMemory(device, depthMem, nullptr);
        vkDestroyDevice(device, nullptr);
        vkDestroyInstance(instance, nullptr);
    }

    // ---------------------------------------------------------------- setup

    void createInstance() {
        VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
        app.pApplicationName = "terravision-scenario";
        app.apiVersion = VK_API_VERSION_1_1;
        VkInstanceCreateInfo ci{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
        ci.pApplicationInfo = &app;
        VK_CHECK(vkCreateInstance(&ci, nullptr, &instance));
    }

    void pickDevice() {
        uint32_t n = 0;
        vkEnumeratePhysicalDevices(instance, &n, nullptr);
        if (n == 0) throw std::runtime_error("no Vulkan devices (install a GPU driver or mesa-vulkan-drivers)");
        std::vector<VkPhysicalDevice> devs(n);
        vkEnumeratePhysicalDevices(instance, &n, devs.data());
        auto rank = [](VkPhysicalDeviceType t) {
            switch (t) {
                case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU: return 4;
                case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: return 3;
                case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU: return 2;
                case VK_PHYSICAL_DEVICE_TYPE_CPU: return 1;
                default: return 0;
            }
        };
        int best = -1;
        for (auto d : devs) {
            VkPhysicalDeviceProperties p;
            vkGetPhysicalDeviceProperties(d, &p);
            uint32_t qn = 0;
            vkGetPhysicalDeviceQueueFamilyProperties(d, &qn, nullptr);
            std::vector<VkQueueFamilyProperties> qs(qn);
            vkGetPhysicalDeviceQueueFamilyProperties(d, &qn, qs.data());
            for (uint32_t i = 0; i < qn; ++i) {
                if ((qs[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) && rank(p.deviceType) > best) {
                    best = rank(p.deviceType);
                    physical = d;
                    queueFamily = i;
                    deviceName = p.deviceName;
                    software = p.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU;
                    break;
                }
            }
        }
        if (!physical) throw std::runtime_error("no Vulkan device with a graphics queue");
        vkGetPhysicalDeviceMemoryProperties(physical, &memProps);
    }

    void createDevice() {
        const float prio = 1.0f;
        VkDeviceQueueCreateInfo q{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        q.queueFamilyIndex = queueFamily;
        q.queueCount = 1;
        q.pQueuePriorities = &prio;
        VkDeviceCreateInfo ci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
        ci.queueCreateInfoCount = 1;
        ci.pQueueCreateInfos = &q;
        VK_CHECK(vkCreateDevice(physical, &ci, nullptr, &device));
        vkGetDeviceQueue(device, queueFamily, 0, &queue);
    }

    uint32_t memoryType(uint32_t bits, VkMemoryPropertyFlags props) const {
        for (uint32_t i = 0; i < memProps.memoryTypeCount; ++i)
            if ((bits & (1u << i)) && (memProps.memoryTypes[i].propertyFlags & props) == props) return i;
        throw std::runtime_error("no suitable Vulkan memory type");
    }

    Buffer createBuffer(VkDeviceSize size, VkBufferUsageFlags usage) {
        Buffer b;
        b.size = std::max<VkDeviceSize>(size, 16);
        VkBufferCreateInfo ci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        ci.size = b.size;
        ci.usage = usage;
        VK_CHECK(vkCreateBuffer(device, &ci, nullptr, &b.buffer));
        VkMemoryRequirements req;
        vkGetBufferMemoryRequirements(device, b.buffer, &req);
        VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        ai.allocationSize = req.size;
        // Host-visible keeps uploads simple; fine for this workload on both GPUs and lavapipe.
        ai.memoryTypeIndex = memoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        VK_CHECK(vkAllocateMemory(device, &ai, nullptr, &b.memory));
        VK_CHECK(vkBindBufferMemory(device, b.buffer, b.memory, 0));
        VK_CHECK(vkMapMemory(device, b.memory, 0, b.size, 0, &b.mapped));
        return b;
    }

    void destroyBuffer(Buffer& b) {
        if (!b.buffer) return;
        vkUnmapMemory(device, b.memory);
        vkDestroyBuffer(device, b.buffer, nullptr);
        vkFreeMemory(device, b.memory, nullptr);
        b = {};
    }

    void createImage(VkFormat fmt, VkImageUsageFlags usage, VkImageAspectFlags aspect, VkImage& img, VkDeviceMemory& mem,
                     VkImageView& view, int w = 0, int h = 0) {
        VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        ci.imageType = VK_IMAGE_TYPE_2D;
        ci.format = fmt;
        ci.extent = {static_cast<uint32_t>(w ? w : width), static_cast<uint32_t>(h ? h : height), 1};
        ci.mipLevels = 1;
        ci.arrayLayers = 1;
        ci.samples = VK_SAMPLE_COUNT_1_BIT;
        ci.tiling = VK_IMAGE_TILING_OPTIMAL;
        ci.usage = usage;
        ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        VK_CHECK(vkCreateImage(device, &ci, nullptr, &img));
        VkMemoryRequirements req;
        vkGetImageMemoryRequirements(device, img, &req);
        VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        ai.allocationSize = req.size;
        ai.memoryTypeIndex = memoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        VK_CHECK(vkAllocateMemory(device, &ai, nullptr, &mem));
        VK_CHECK(vkBindImageMemory(device, img, mem, 0));
        VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vi.image = img;
        vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vi.format = fmt;
        vi.subresourceRange = {aspect, 0, 1, 0, 1};
        VK_CHECK(vkCreateImageView(device, &vi, nullptr, &view));
    }

    void createTargets() {
        VkFormatProperties fp;
        vkGetPhysicalDeviceFormatProperties(physical, VK_FORMAT_D32_SFLOAT, &fp);
        if (!(fp.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT)) depthFormat = VK_FORMAT_D24_UNORM_S8_UINT;
        createImage(VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                    VK_IMAGE_ASPECT_COLOR_BIT, colorImage, colorMem, colorView);
        createImage(depthFormat, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, VK_IMAGE_ASPECT_DEPTH_BIT, depthImage, depthMem,
                    depthView);
    }

    void createRenderPass() {
        VkAttachmentDescription att[2]{};
        att[0].format = VK_FORMAT_R8G8B8A8_UNORM;
        att[0].samples = VK_SAMPLE_COUNT_1_BIT;
        att[0].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        att[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        att[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        att[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        att[0].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        att[0].finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        att[1].format = depthFormat;
        att[1].samples = VK_SAMPLE_COUNT_1_BIT;
        att[1].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        att[1].storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        att[1].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        att[1].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        att[1].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        att[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        VkAttachmentReference colorRef{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkAttachmentReference depthRef{1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
        VkSubpassDescription sub{};
        sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        sub.colorAttachmentCount = 1;
        sub.pColorAttachments = &colorRef;
        sub.pDepthStencilAttachment = &depthRef;
        VkSubpassDependency deps[2]{};
        deps[0].srcSubpass = VK_SUBPASS_EXTERNAL;
        deps[0].dstSubpass = 0;
        deps[0].srcStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT;
        deps[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
        deps[0].srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        deps[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        deps[1].srcSubpass = 0;
        deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
        deps[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        deps[1].dstStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT;
        deps[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        deps[1].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        VkRenderPassCreateInfo ci{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
        ci.attachmentCount = 2;
        ci.pAttachments = att;
        ci.subpassCount = 1;
        ci.pSubpasses = &sub;
        ci.dependencyCount = 2;
        ci.pDependencies = deps;
        VK_CHECK(vkCreateRenderPass(device, &ci, nullptr, &renderPass));

        VkImageView views[2] = {colorView, depthView};
        VkFramebufferCreateInfo fi{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        fi.renderPass = renderPass;
        fi.attachmentCount = 2;
        fi.pAttachments = views;
        fi.width = static_cast<uint32_t>(width);
        fi.height = static_cast<uint32_t>(height);
        fi.layers = 1;
        VK_CHECK(vkCreateFramebuffer(device, &fi, nullptr, &framebuffer));
    }

    void createShadowTargets() {
        createImage(VK_FORMAT_D32_SFLOAT,
                    VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                        VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                    VK_IMAGE_ASPECT_DEPTH_BIT, shadowImage, shadowMem, shadowView, shadowSize, shadowSize);
        createImage(VK_FORMAT_D32_SFLOAT,
                    VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                    VK_IMAGE_ASPECT_DEPTH_BIT, shadowCache, shadowCacheMem, shadowCacheView, shadowSize, shadowSize);
        VkAttachmentDescription att{};
        att.format = VK_FORMAT_D32_SFLOAT;
        att.samples = VK_SAMPLE_COUNT_1_BIT;
        att.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        att.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        att.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        att.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        att.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        VkAttachmentReference ref{0, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
        VkSubpassDescription sub{};
        sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        sub.pDepthStencilAttachment = &ref;
        VkSubpassDependency deps[2]{};
        deps[0].srcSubpass = VK_SUBPASS_EXTERNAL;
        deps[0].dstSubpass = 0;
        deps[0].srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        deps[0].dstStageMask = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
        deps[0].srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
        deps[0].dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        deps[1].srcSubpass = 0;
        deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
        deps[1].srcStageMask = VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
        deps[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        deps[1].srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        deps[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        VkRenderPassCreateInfo ci{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
        ci.attachmentCount = 1;
        ci.pAttachments = &att;
        ci.subpassCount = 1;
        ci.pSubpasses = &sub;
        ci.dependencyCount = 2;
        ci.pDependencies = deps;
        VK_CHECK(vkCreateRenderPass(device, &ci, nullptr, &shadowPass));
        // Same pass, but it keeps the depth already in the map (static casters copied from the cache).
        att.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
        att.initialLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        deps[0].srcStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT;
        deps[0].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        deps[0].dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT;
        VK_CHECK(vkCreateRenderPass(device, &ci, nullptr, &shadowPassLoad));
        VkFramebufferCreateInfo fi{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        fi.renderPass = shadowPass;
        fi.attachmentCount = 1;
        fi.pAttachments = &shadowView;
        fi.width = fi.height = static_cast<uint32_t>(shadowSize);
        fi.layers = 1;
        VK_CHECK(vkCreateFramebuffer(device, &fi, nullptr, &shadowFramebuffer));
        VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        si.magFilter = si.minFilter = VK_FILTER_LINEAR;
        si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
        si.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE;
        si.compareEnable = VK_TRUE;
        si.compareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
        VK_CHECK(vkCreateSampler(device, &si, nullptr, &shadowSampler));
    }

    VkShaderModule shader(const unsigned char* code, size_t size) {
        VkShaderModuleCreateInfo ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        ci.codeSize = size;
        ci.pCode = reinterpret_cast<const uint32_t*>(code);
        VkShaderModule m;
        VK_CHECK(vkCreateShaderModule(device, &ci, nullptr, &m));
        return m;
    }

    void createPipelines() {
        VkDescriptorSetLayoutBinding b[2]{};
        b[0].binding = 0;
        b[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        b[0].descriptorCount = 1;
        b[0].stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
        b[1].binding = 1;
        b[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        b[1].descriptorCount = 1;
        b[1].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        li.bindingCount = 2;
        li.pBindings = b;
        VK_CHECK(vkCreateDescriptorSetLayout(device, &li, nullptr, &setLayout));
        li.bindingCount = 1;
        VK_CHECK(vkCreateDescriptorSetLayout(device, &li, nullptr, &shadowSetLayout));

        VkPushConstantRange pr{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(PushBlock)};
        VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        pl.setLayoutCount = 1;
        pl.pSetLayouts = &setLayout;
        pl.pushConstantRangeCount = 1;
        pl.pPushConstantRanges = &pr;
        VK_CHECK(vkCreatePipelineLayout(device, &pl, nullptr, &pipelineLayout));
        pl.pSetLayouts = &shadowSetLayout;
        VK_CHECK(vkCreatePipelineLayout(device, &pl, nullptr, &shadowPipelineLayout));

        VkShaderModule vs = shader(scene_vert_spv, scene_vert_spv_size);
        VkShaderModule fs = shader(scene_frag_spv, scene_frag_spv_size);
        VkPipelineShaderStageCreateInfo stages[2]{};
        stages[0] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, vs, "main", nullptr};
        stages[1] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fs, "main", nullptr};

        VkVertexInputBindingDescription bind{0, sizeof(Vertex), VK_VERTEX_INPUT_RATE_VERTEX};
        VkVertexInputAttributeDescription attrs[3] = {
            {0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex, pos)},
            {1, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex, normal)},
            {2, 0, VK_FORMAT_R8G8B8A8_UNORM, offsetof(Vertex, color)}};
        VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        vi.vertexBindingDescriptionCount = 1;
        vi.pVertexBindingDescriptions = &bind;
        vi.vertexAttributeDescriptionCount = 3;
        vi.pVertexAttributeDescriptions = attrs;
        VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
        ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        VkViewport vp{0, 0, static_cast<float>(width), static_cast<float>(height), 0, 1};
        VkRect2D sc{{0, 0}, {static_cast<uint32_t>(width), static_cast<uint32_t>(height)}};
        VkPipelineViewportStateCreateInfo vps{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
        vps.viewportCount = 1;
        vps.pViewports = &vp;
        vps.scissorCount = 1;
        vps.pScissors = &sc;
        VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        rs.polygonMode = VK_POLYGON_MODE_FILL;
        rs.cullMode = VK_CULL_MODE_NONE;  // procedural meshes mix windings; shading handles back faces
        rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
        rs.lineWidth = 1;
        VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
        ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

        for (int pass = 0; pass < 3; ++pass) {
            VkPipelineDepthStencilStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
            ds.depthTestEnable = pass != 0;
            ds.depthWriteEnable = pass == 1;
            ds.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
            VkPipelineColorBlendAttachmentState blend{};
            blend.colorWriteMask = 0xF;
            if (pass == 2) {
                blend.blendEnable = VK_TRUE;
                blend.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
                blend.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
                blend.colorBlendOp = VK_BLEND_OP_ADD;
                blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
                blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
                blend.alphaBlendOp = VK_BLEND_OP_ADD;
            }
            VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
            cb.attachmentCount = 1;
            cb.pAttachments = &blend;
            VkGraphicsPipelineCreateInfo gp{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
            gp.stageCount = 2;
            gp.pStages = stages;
            gp.pVertexInputState = &vi;
            gp.pInputAssemblyState = &ia;
            gp.pViewportState = &vps;
            gp.pRasterizationState = &rs;
            gp.pMultisampleState = &ms;
            gp.pDepthStencilState = &ds;
            gp.pColorBlendState = &cb;
            gp.layout = pipelineLayout;
            gp.renderPass = renderPass;
            VK_CHECK(vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &gp, nullptr, &pipelines[pass]));
        }
        {
            // Depth-only pipeline for the sun's shadow map (vertex stage only, slope-scaled bias).
            VkViewport svp{0, 0, static_cast<float>(shadowSize), static_cast<float>(shadowSize), 0, 1};
            VkRect2D ssc{{0, 0}, {static_cast<uint32_t>(shadowSize), static_cast<uint32_t>(shadowSize)}};
            VkPipelineViewportStateCreateInfo svps{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
            svps.viewportCount = 1;
            svps.pViewports = &svp;
            svps.scissorCount = 1;
            svps.pScissors = &ssc;
            VkPipelineRasterizationStateCreateInfo srs = rs;
            srs.depthBiasEnable = VK_TRUE;
            srs.depthBiasConstantFactor = 1.5f;
            srs.depthBiasSlopeFactor = 2.0f;
            VkPipelineDepthStencilStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
            ds.depthTestEnable = VK_TRUE;
            ds.depthWriteEnable = VK_TRUE;
            ds.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
            VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
            VkGraphicsPipelineCreateInfo gp{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
            gp.stageCount = 1;
            gp.pStages = stages;
            gp.pVertexInputState = &vi;
            gp.pInputAssemblyState = &ia;
            gp.pViewportState = &svps;
            gp.pRasterizationState = &srs;
            gp.pMultisampleState = &ms;
            gp.pDepthStencilState = &ds;
            gp.pColorBlendState = &cb;
            gp.layout = shadowPipelineLayout;
            gp.renderPass = shadowPass;
            VK_CHECK(vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &gp, nullptr, &shadowPipeline));
        }
        vkDestroyShaderModule(device, vs, nullptr);
        vkDestroyShaderModule(device, fs, nullptr);

        VkDescriptorPoolSize ps[2] = {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 2}, {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1}};
        VkDescriptorPoolCreateInfo dp{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        dp.maxSets = 2;
        dp.poolSizeCount = 2;
        dp.pPoolSizes = ps;
        VK_CHECK(vkCreateDescriptorPool(device, &dp, nullptr, &descPool));
        VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        ai.descriptorPool = descPool;
        ai.descriptorSetCount = 1;
        ai.pSetLayouts = &setLayout;
        VK_CHECK(vkAllocateDescriptorSets(device, &ai, &descSet));
        ai.pSetLayouts = &shadowSetLayout;
        VK_CHECK(vkAllocateDescriptorSets(device, &ai, &shadowDescSet));
    }

    void writeDescriptor() {
        VkDescriptorBufferInfo bi{ubo.buffer, 0, sizeof(FrameUbo)};
        VkDescriptorBufferInfo sbi{shadowUbo.buffer, 0, sizeof(FrameUbo)};
        VkDescriptorImageInfo ii{shadowSampler, shadowView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet w[3]{};
        for (auto& x : w) x.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w[0].dstSet = descSet;
        w[0].dstBinding = 0;
        w[0].descriptorCount = 1;
        w[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        w[0].pBufferInfo = &bi;
        w[1].dstSet = descSet;
        w[1].dstBinding = 1;
        w[1].descriptorCount = 1;
        w[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        w[1].pImageInfo = &ii;
        w[2].dstSet = shadowDescSet;
        w[2].dstBinding = 0;
        w[2].descriptorCount = 1;
        w[2].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        w[2].pBufferInfo = &sbi;
        vkUpdateDescriptorSets(device, 3, w, 0, nullptr);
    }

    void drawItem(VkPipelineLayout layout, const DrawItem& it, float skyFlag) {
        const GpuMesh& m = meshes[it.mesh];
        PushBlock pb{it.model, it.tint, {it.specular, it.emissive, skyFlag, static_cast<float>(static_cast<int>(it.material))}};
        vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof pb, &pb);
        VkDeviceSize off = 0;
        vkCmdBindVertexBuffers(cmd, 0, 1, &m.vertices.buffer, &off);
        vkCmdBindIndexBuffer(cmd, m.indices.buffer, 0, VK_INDEX_TYPE_UINT32);
        vkCmdDrawIndexed(cmd, m.indexCount, 1, 0, 0, 0);
    }

    bool drawable(const DrawItem& it) const {
        return it.mesh >= 0 && it.mesh < static_cast<int>(meshes.size()) && meshes[it.mesh].live && meshes[it.mesh].indexCount > 0;
    }

    /** Frustum and draw-distance culling (Background items are never culled). */
    bool visible(const DrawItem& it, const glm::mat4& viewProj, const glm::vec3& eye, bool useDistance) const {
        if (it.pass == Pass::Background || !it.cull) return true;
        const GpuMesh& m = meshes[it.mesh];
        if (outsideFrustum(viewProj * it.model, m.bmin, m.bmax)) return false;
        if (useDistance && it.maxDistance > 0) {
            // Distance from the eye to the box (boxes of static items are in world space; model = identity).
            const glm::vec3 c = glm::vec3(it.model * glm::vec4((m.bmin + m.bmax) * 0.5f, 1));
            const float r = glm::length(m.bmax - m.bmin) * 0.5f;
            if (glm::length(c - eye) - r > it.maxDistance) return false;
        }
        return true;
    }

    void createCommands() {
        VkCommandPoolCreateInfo ci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        ci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        ci.queueFamilyIndex = queueFamily;
        VK_CHECK(vkCreateCommandPool(device, &ci, nullptr, &cmdPool));
        VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        ai.commandPool = cmdPool;
        ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        ai.commandBufferCount = 1;
        VK_CHECK(vkAllocateCommandBuffers(device, &ai, &cmd));
        VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        VK_CHECK(vkCreateFence(device, &fi, nullptr, &fence));
    }

    // ---------------------------------------------------------------- per frame

    RenderStats stats;

    std::vector<uint8_t> render(const FrameParams& f, const std::vector<DrawItem>& items) {
        FrameUbo u;
        u.viewProj = f.viewProj;
        u.camPos = glm::vec4(f.cameraPos, 1);
        u.sunDir = glm::vec4(glm::normalize(f.sunDir), 0);
        u.sunColor = glm::vec4(f.sunColor, 0);
        u.skyAmbient = glm::vec4(f.skyAmbient, 0);
        u.groundAmbient = glm::vec4(f.groundAmbient, 0);
        u.fogColor = glm::vec4(f.fogColor, 1);
        u.lightViewProj = f.lightViewProj;
        u.params = {f.fogDensity, f.exposure, f.shadows ? 1.f : 0.f, f.timeS};
        u.look = f.look;
        std::memcpy(ubo.mapped, &u, sizeof u);
        FrameUbo su = u;
        su.viewProj = f.lightViewProj;
        std::memcpy(shadowUbo.mapped, &su, sizeof su);

        stats = {};
        VK_CHECK(vkResetCommandBuffer(cmd, 0));
        VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        VK_CHECK(vkBeginCommandBuffer(cmd, &bi));

        // Pass 1: sun shadow map (cleared even when shadows are off, so the sampler reads "lit").
        // With a staticShadowKey, static casters are rendered once and copied from a cache on later
        // frames; only dynamic items (vehicles) are drawn each frame.
        {
            const bool useCache = f.shadows && f.staticShadowKey != 0;
            const bool hit = useCache && f.staticShadowKey == cachedShadowKey;
            auto beginShadow = [&](VkRenderPass pass) {
                VkClearValue sc;
                sc.depthStencil = {1, 0};
                VkRenderPassBeginInfo sp{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
                sp.renderPass = pass;
                sp.framebuffer = shadowFramebuffer;
                sp.renderArea = {{0, 0}, {static_cast<uint32_t>(shadowSize), static_cast<uint32_t>(shadowSize)}};
                sp.clearValueCount = 1;
                sp.pClearValues = &sc;
                vkCmdBeginRenderPass(cmd, &sp, VK_SUBPASS_CONTENTS_INLINE);
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, shadowPipeline);
                vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, shadowPipelineLayout, 0, 1, &shadowDescSet, 0, nullptr);
            };
            auto drawCasters = [&](int which) {  // 0 all, 1 static only, 2 dynamic only
                for (const auto& it : items)
                    if (it.pass == Pass::Opaque && it.castsShadow && drawable(it) &&
                        (which == 0 || (which == 1) != it.dynamic) && visible(it, f.lightViewProj, f.cameraPos, false)) {
                        drawItem(shadowPipelineLayout, it, 0);
                        stats.shadowTriangles += meshes[it.mesh].indexCount / 3;
                    }
            };
            auto barrier = [&](VkImage img, VkImageLayout from, VkImageLayout to, VkAccessFlags srcA, VkAccessFlags dstA,
                               VkPipelineStageFlags srcS, VkPipelineStageFlags dstS) {
                VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
                b.oldLayout = from;
                b.newLayout = to;
                b.srcAccessMask = srcA;
                b.dstAccessMask = dstA;
                b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                b.image = img;
                b.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
                vkCmdPipelineBarrier(cmd, srcS, dstS, 0, 0, nullptr, 0, nullptr, 1, &b);
            };
            VkImageCopy region{};
            region.srcSubresource = region.dstSubresource = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1};
            region.extent = {static_cast<uint32_t>(shadowSize), static_cast<uint32_t>(shadowSize), 1};
            const auto T = VK_PIPELINE_STAGE_TRANSFER_BIT;
            const auto FS = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
            const auto LF = VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
            const auto EF = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
            const auto DW = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
            const auto DRW = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | DW;

            if (!useCache) {
                beginShadow(shadowPass);
                if (f.shadows) drawCasters(0);
                vkCmdEndRenderPass(cmd);
            } else {
                if (!hit) {
                    // Static casters into the map, then keep a copy.
                    beginShadow(shadowPass);
                    drawCasters(1);
                    vkCmdEndRenderPass(cmd);  // -> SHADER_READ_ONLY
                    barrier(shadowImage, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, 0,
                            VK_ACCESS_TRANSFER_READ_BIT, FS, T);
                    barrier(shadowCache, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0,
                            VK_ACCESS_TRANSFER_WRITE_BIT, T, T);
                    vkCmdCopyImage(cmd, shadowImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, shadowCache,
                                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
                    barrier(shadowCache, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                            VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, T, T);
                    barrier(shadowImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                            VK_ACCESS_TRANSFER_READ_BIT, DRW, T, EF);
                    cachedShadowKey = f.staticShadowKey;
                } else {
                    barrier(shadowImage, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_ACCESS_SHADER_READ_BIT,
                            VK_ACCESS_TRANSFER_WRITE_BIT, FS, T);
                    vkCmdCopyImage(cmd, shadowCache, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, shadowImage,
                                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
                    barrier(shadowImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                            VK_ACCESS_TRANSFER_WRITE_BIT, DRW, T, EF);
                }
                beginShadow(shadowPassLoad);
                drawCasters(2);
                vkCmdEndRenderPass(cmd);  // -> SHADER_READ_ONLY
                (void)LF;
                (void)DW;
            }
        }

        VkClearValue clears[2];
        clears[0].color = {{f.fogColor.r, f.fogColor.g, f.fogColor.b, 1}};
        clears[1].depthStencil = {1, 0};
        VkRenderPassBeginInfo rp{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        rp.renderPass = renderPass;
        rp.framebuffer = framebuffer;
        rp.renderArea = {{0, 0}, {static_cast<uint32_t>(width), static_cast<uint32_t>(height)}};
        rp.clearValueCount = 2;
        rp.pClearValues = clears;
        vkCmdBeginRenderPass(cmd, &rp, VK_SUBPASS_CONTENTS_INLINE);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout, 0, 1, &descSet, 0, nullptr);

        for (int pass = 0; pass < 3; ++pass) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines[pass]);
            for (const auto& it : items)
                if (static_cast<int>(it.pass) == pass && drawable(it) && visible(it, f.viewProj, f.cameraPos, true)) {
                    drawItem(pipelineLayout, it, pass == 0 ? 1.f : 0.f);
                    stats.triangles += meshes[it.mesh].indexCount / 3;
                    ++stats.draws;
                }
        }
        vkCmdEndRenderPass(cmd);

        VkBufferImageCopy region{};
        region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.imageExtent = {static_cast<uint32_t>(width), static_cast<uint32_t>(height), 1};
        vkCmdCopyImageToBuffer(cmd, colorImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.buffer, 1, &region);
        VkBufferMemoryBarrier bar{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
        bar.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        bar.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        bar.srcQueueFamilyIndex = bar.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        bar.buffer = readback.buffer;
        bar.size = VK_WHOLE_SIZE;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 0, nullptr, 1, &bar, 0, nullptr);
        VK_CHECK(vkEndCommandBuffer(cmd));

        VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        si.commandBufferCount = 1;
        si.pCommandBuffers = &cmd;
        VK_CHECK(vkResetFences(device, 1, &fence));
        VK_CHECK(vkQueueSubmit(queue, 1, &si, fence));
        VK_CHECK(vkWaitForFences(device, 1, &fence, VK_TRUE, UINT64_MAX));

        std::vector<uint8_t> px(static_cast<size_t>(width) * height * 4);
        std::memcpy(px.data(), readback.mapped, px.size());
        return px;
    }
};

VkRenderer::VkRenderer(int w, int h, int shadow) : impl_(std::make_unique<Impl>(w, h, shadow)) {}
VkRenderer::~VkRenderer() = default;
const std::string& VkRenderer::deviceName() const { return impl_->deviceName; }
bool VkRenderer::isSoftware() const { return impl_->software; }
int VkRenderer::width() const { return impl_->width; }
int VkRenderer::height() const { return impl_->height; }

int VkRenderer::upload(const MeshData& mesh) {
    GpuMesh g;
    const VkDeviceSize vb = mesh.vertices.size() * sizeof(Vertex), ib = mesh.indices.size() * sizeof(uint32_t);
    g.vertices = impl_->createBuffer(vb, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    g.indices = impl_->createBuffer(ib, VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
    if (vb) std::memcpy(g.vertices.mapped, mesh.vertices.data(), vb);
    if (ib) std::memcpy(g.indices.mapped, mesh.indices.data(), ib);
    g.indexCount = static_cast<uint32_t>(mesh.indices.size());
    g.live = true;
    if (!mesh.vertices.empty()) {
        g.bmin = g.bmax = glm::vec3(mesh.vertices[0].pos[0], mesh.vertices[0].pos[1], mesh.vertices[0].pos[2]);
        for (const auto& v : mesh.vertices) {
            const glm::vec3 p(v.pos[0], v.pos[1], v.pos[2]);
            g.bmin = glm::min(g.bmin, p);
            g.bmax = glm::max(g.bmax, p);
        }
    }
    impl_->meshes.push_back(g);
    return static_cast<int>(impl_->meshes.size() - 1);
}

void VkRenderer::release(int h) {
    if (h < 0 || h >= static_cast<int>(impl_->meshes.size()) || !impl_->meshes[h].live) return;
    vkDeviceWaitIdle(impl_->device);
    impl_->destroyBuffer(impl_->meshes[h].vertices);
    impl_->destroyBuffer(impl_->meshes[h].indices);
    impl_->meshes[h].live = false;
}

std::vector<uint8_t> VkRenderer::render(const FrameParams& f, const std::vector<DrawItem>& items) {
    return impl_->render(f, items);
}

const RenderStats& VkRenderer::lastStats() const { return impl_->stats; }

std::vector<int> VkRenderer::uploadChunked(const MeshData& mesh, float tileM) {
    std::vector<int> out;
    if (mesh.indices.empty()) return out;
    // Bucket triangles by the xy tile of their centroid; vertices are re-indexed per tile.
    std::map<std::pair<int, int>, MeshData> tiles;
    std::map<std::pair<int, int>, std::unordered_map<uint32_t, uint32_t>> remap;
    for (size_t t = 0; t + 2 < mesh.indices.size(); t += 3) {
        glm::vec3 c(0);
        for (int k = 0; k < 3; ++k) {
            const Vertex& v = mesh.vertices[mesh.indices[t + k]];
            c += glm::vec3(v.pos[0], v.pos[1], v.pos[2]);
        }
        c /= 3.f;
        const std::pair<int, int> key{static_cast<int>(std::floor(c.x / tileM)), static_cast<int>(std::floor(c.y / tileM))};
        MeshData& dst = tiles[key];
        auto& rm = remap[key];
        for (int k = 0; k < 3; ++k) {
            const uint32_t src = mesh.indices[t + k];
            auto [it, inserted] = rm.try_emplace(src, static_cast<uint32_t>(dst.vertices.size()));
            if (inserted) dst.vertices.push_back(mesh.vertices[src]);
            dst.indices.push_back(it->second);
        }
    }
    for (auto& [key, m] : tiles) out.push_back(upload(m));
    return out;
}

}  // namespace tv::render
