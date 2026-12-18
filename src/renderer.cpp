#include "renderer.hpp"
#include "assets.hpp"
#include "frame.hpp"
#include "lights.hpp"
#include "surface.hpp"
#include "probes.hpp"
#include <chrono>
#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_vulkan.h>

#include <vulkan/vulkan.h>
#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>

#include <array>
#include <cstddef>
#include <cstring>
#include <fstream>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace {
void check(VkResult result, std::string_view operation) {
    if (result != VK_SUCCESS)
        throw std::runtime_error(std::string(operation) + " failed (VkResult " + std::to_string(result) + ')');
}

[[noreturn]] void failSDL(std::string_view operation) {
    throw std::runtime_error(std::string(operation) + ": " + SDL_GetError());
}

template<class T, class Query>
std::vector<T> enumerate(Query query) {
    for (;;) {
        uint32_t count{};
        check(query(&count, static_cast<T*>(nullptr)), "Query Vulkan list size");
        if (count == 0) return {};
        std::vector<T> list(count);
        const auto result = query(&count, list.data());
        if (result == VK_INCOMPLETE) continue;
        check(result, "Query Vulkan list");
        list.resize(count);
        return list;
    }
}

[[maybe_unused]] VKAPI_ATTR VkBool32 VKAPI_CALL debugLog(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
    VkDebugUtilsMessageTypeFlagsEXT, const VkDebugUtilsMessengerCallbackDataEXT* data, void*) {
    std::cerr << (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT ? "Vulkan error: " : "Vulkan warning: ")
              << data->pMessage << '\n';
    return VK_FALSE;
}

struct Buffer {
    VkBuffer handle{};
    VkDeviceMemory memory{};
    void* mapped{};
    VkDeviceSize bytes{};

    void destroy(VkDevice device) {
        if (mapped) vkUnmapMemory(device, memory);
        if (handle) vkDestroyBuffer(device, handle, nullptr);
        if (memory) vkFreeMemory(device, memory, nullptr);
        *this = {};
    }
};

struct Image {
    VkImage handle{};
    VkDeviceMemory memory{};
    VkImageView view{};
    VkDeviceSize bytes{};

    void destroy(VkDevice device) {
        if (view) vkDestroyImageView(device, view, nullptr);
        if (handle) vkDestroyImage(device, handle, nullptr);
        if (memory) vkFreeMemory(device, memory, nullptr);
        *this = {};
    }
};

struct GpuTexture {
    Image image;
    bool bc5{};
    VkSampler sampler{};
    VkDescriptorImageInfo info() const { return {sampler, image.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}; }
};

struct SwapImage {
    VkImage image{};
    VkImageView view{};
    VkSemaphore rendered{}; // Reuse only when this image is acquired again.
};

struct Push {
    Mat4 model;
    Vec4 baseColor, emission, factors;
    uint32_t flags;
    uint32_t splatBase, splatStride; // In 16-byte blocks relative to binding 13.
    float splatDepthTolerance;
};
// splat.vert reads the same blocks as the polygon vertex fetch.
static_assert(sizeof(Vertex)==96 && offsetof(Vertex,color)==32 && offsetof(Vertex,normalUV)==64);
static_assert(sizeof(PackedVertex)==32 && offsetof(PackedVertex,color)==20);
static_assert(sizeof(Mat4) == 64 && offsetof(Push, flags) == 112 && sizeof(Push) <= 128);
constexpr VkFormat hdrFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
constexpr VkExtent2D shadowSize{4096,4096};
constexpr uint32_t skyTile = 1024;
constexpr VkExtent2D skySize{3*skyTile, 2*skyTile};
constexpr auto sampled = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
constexpr auto attachment = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL;
constexpr auto fragmentStage = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
constexpr auto readSample = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;

constexpr VkDeviceSize whole = VK_WHOLE_SIZE;
constexpr VkMemoryPropertyFlags hostMemory = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
constexpr VkMemoryPropertyFlags gpuMemory = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
constexpr auto vertAndFrag = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
constexpr VkPipelineStageFlags2 depthStages = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
constexpr VkPipelineStageFlags2 colorStage = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;

void imageBarrier(VkCommandBuffer cmd, VkImage image, VkImageAspectFlags aspect, VkImageLayout before, VkImageLayout after,
                  VkPipelineStageFlags2 srcStage, VkAccessFlags2 srcAccess,
                  VkPipelineStageFlags2 dstStage, VkAccessFlags2 dstAccess) {
    const VkImageMemoryBarrier2 barrier{
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
        .srcStageMask = srcStage, .srcAccessMask = srcAccess, .dstStageMask = dstStage, .dstAccessMask = dstAccess,
        .oldLayout = before, .newLayout = after,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = image, .subresourceRange = {aspect, 0, VK_REMAINING_MIP_LEVELS, 0, 1},
    };
    const VkDependencyInfo dep{
        .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &barrier,
    };
    vkCmdPipelineBarrier2(cmd, &dep);
}

VkSamplerAddressMode address(Texture::Wrap wrap) {
    switch (wrap) {
    case Texture::Wrap::clamp: return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    case Texture::Wrap::mirroredRepeat: return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
    default: return VK_SAMPLER_ADDRESS_MODE_REPEAT;
    }
}

std::vector<uint32_t> readShader(const char* name) {
    const auto path = std::filesystem::path(VIEWER_SHADER_DIR) / name;
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    const auto size = static_cast<std::streamoff>(file.tellg());
    if (size <= 0 || size % 4 != 0) throw std::runtime_error("Cannot open SPIR-V shader: " + path.string());
    std::vector<uint32_t> spv(static_cast<size_t>(size) / sizeof(uint32_t));
    file.seekg(0);
    if (!file.read(reinterpret_cast<char*>(spv.data()), size)) throw std::runtime_error("Cannot read shader: " + path.string());
    return spv;
}

std::optional<VkSurfaceFormatKHR> chooseSurfaceFormat(const std::vector<VkSurfaceFormatKHR>& formats) {
    constexpr std::array candidates{VK_FORMAT_B8G8R8A8_SRGB, VK_FORMAT_R8G8B8A8_SRGB,
                                    VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_R8G8B8A8_UNORM};
    for (const auto format : candidates) {
        for (const auto available : formats) {
            if (available.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR &&
                (available.format == format || available.format == VK_FORMAT_UNDEFINED))
                return VkSurfaceFormatKHR{format, available.colorSpace};
        }
    }
    return std::nullopt;
}

struct Queues { uint32_t graphics{}, present{}; };

std::optional<Queues> queueFamilies(VkPhysicalDevice gpu, VkSurfaceKHR surface) {
    uint32_t count{};
    vkGetPhysicalDeviceQueueFamilyProperties(gpu, &count, nullptr);
    std::vector<VkQueueFamilyProperties> families(count);
    vkGetPhysicalDeviceQueueFamilyProperties(gpu, &count, families.data());
    std::optional<uint32_t> graphics, present;
    for (uint32_t i = 0; i < count; ++i) {
        if (families[i].queueCount == 0) continue;
        VkBool32 canPresent{};
        check(vkGetPhysicalDeviceSurfaceSupportKHR(gpu, i, surface, &canPresent), "Query queue presentation support");
        const bool canDraw = families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT;
        if (canDraw && canPresent) return Queues{i, i};
        if (canDraw && !graphics) graphics = i;
        if (canPresent && !present) present = i;
    }
    if (graphics && present) return Queues{*graphics, *present};
    return std::nullopt;
}
} // namespace

struct Renderer::Impl {
    SDL_Window* window{};
    VkInstance instance{};
    VkDebugUtilsMessengerEXT messenger{};
    VkSurfaceKHR surface{};
    VkPhysicalDevice gpu{};
    VkPhysicalDeviceMemoryProperties memoryProperties{};
    uint32_t maxTextureSize{}, lampTile{}, maxStorageRange{};
    VkDeviceSize storageAlignment{};
    Queues families;
    VkDevice device{};
    VkQueue graphicsQueue{}, presentQueue{};
    VkCommandPool commandPool{};
    VkCommandBuffer command{};
    VkSemaphore acquired{};
    VkFence frameDone{};

    VkDescriptorSetLayout descriptorLayout{};
    VkDescriptorPool descriptorPool{};
    VkPipelineLayout pipelineLayout{};
    enum Shader { sceneVert, sceneFrag, shadowVert, shadowFrag, fullscreenVert, resolveFrag, postFrag, bloomFrag,
                  splatVert, splatDepthFrag, splatFrag, splatBlendFrag, normalizeFrag, ssgiFrag, shaderCount };
    std::array<VkShaderModule, shaderCount> shaders{};
    enum Pipeline { opaque = 0, blended = 4, caster = 8, resolve, post, downsample, normalizeSplats, screenGI,
                    splatDepth, splatOpaque=splatDepth+4, splatBlend=splatOpaque+4, passCount=splatBlend+4 };
    std::array<VkPipeline, passCount> pipelines{};
    std::vector<VkDescriptorSet> descriptors;
    VkDescriptorSet resolveSet{}, postSet{}, normalizeSet{}, screenSets[2]{}, resolveHistory{};
    Buffer probeBuffer;
    Image normals, diffuse, accum[4], history[2];
    int historyIndex{};
    Mat4 previous{};
    bool historyReady{}, historyValid{};
    Lighting lastLight{};
    struct HistoryKey {
        int debug{}, lod{};
        float scale{};
        bool shadows{}, normals{}, blend{}, foliage{};
        bool operator==(const HistoryKey&) const = default;
    } lastKey;
    struct Cloud { Buffer buffer; std::array<uint32_t,3> counts{}; uint32_t vertexBase{}; bool ready{}; };
    std::vector<Cloud> clouds;
    std::vector<Vertex> sourceVertices;
    std::vector<uint32_t> sourceIndices;
    std::vector<uint8_t> cachedModes;
    bool hasSplats{};
    static constexpr int timerCount=6;
    std::array<Image,5> bloomLevels{};
    std::array<VkDescriptorSet,4> bloomSets{};
    bool bloomReady{};
    VkSampler linear{}, nearest{};
    VkQueryPool timestamps{};
    float timestampPeriod{}, anisotropy{1};
    bool measured{}, uiReady{}, shadowReady{}, blockCompression{}, packedVertices{};
    Mat4 cachedSun{};
    Image lampDepth;
    std::vector<Vec3> cachedLamps;
    std::vector<uint8_t> cachedVisibility;
    Stats stats;
    Bounds bounds;
    VkFormat pipelineFormat{VK_FORMAT_UNDEFINED};
    Buffer vertexBuffer, indexBuffer, viewBuffer, staging;
    std::vector<GpuTexture> textures;
    std::vector<Primitive> primitives;
    std::vector<Draw> draws;

    VkSwapchainKHR swapchain{};
    std::vector<SwapImage> swapImages;
    VkExtent2D extent{};
    VkFormat depthFormat{};
    Image depth, shadow, skyDepth, direct, indirect, resolved;
    Buffer lightBuffer, lightUpload;
    LightGrid grid;
    std::vector<Light> lights;
    bool swapchainDirty{true};
    bool encodeSrgb{}, canCapture{};
    Buffer readback;

    ~Impl() {
        if (device) {
            (void)vkDeviceWaitIdle(device);
            if (uiReady) ImGui_ImplVulkan_Shutdown();
            if (ImGui::GetCurrentContext()) {
                if (ImGui::GetIO().BackendPlatformUserData) ImGui_ImplSDL3_Shutdown();
                ImGui::DestroyContext();
            }
            destroySwapchain();
            destroyPipelines();
            shadow.destroy(device);
            skyDepth.destroy(device);
            lampDepth.destroy(device);
            if (linear) vkDestroySampler(device, linear, nullptr);
            if (nearest) vkDestroySampler(device, nearest, nullptr);
            if (timestamps) vkDestroyQueryPool(device, timestamps, nullptr);
            for (auto module : shaders) if (module) vkDestroyShaderModule(device, module, nullptr);
            if (pipelineLayout) vkDestroyPipelineLayout(device, pipelineLayout, nullptr);
            if (descriptorPool) vkDestroyDescriptorPool(device, descriptorPool, nullptr);
            if (descriptorLayout) vkDestroyDescriptorSetLayout(device, descriptorLayout, nullptr);
            for (auto& texture : textures) {
                if (texture.sampler) vkDestroySampler(device, texture.sampler, nullptr);
                texture.image.destroy(device);
            }
            for (auto& c:clouds) c.buffer.destroy(device);
            probeBuffer.destroy(device);
            lightBuffer.destroy(device);
            lightUpload.destroy(device);
            viewBuffer.destroy(device);
            vertexBuffer.destroy(device);
            indexBuffer.destroy(device);
            staging.destroy(device);
            readback.destroy(device);
            if (frameDone) vkDestroyFence(device, frameDone, nullptr);
            if (acquired) vkDestroySemaphore(device, acquired, nullptr);
            if (commandPool) vkDestroyCommandPool(device, commandPool, nullptr);
            vkDestroyDevice(device, nullptr);
        }
        if (surface) SDL_Vulkan_DestroySurface(instance, surface, nullptr);
        if (messenger) {
            const auto destroy = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT"));
            if (destroy) destroy(instance, messenger, nullptr);
        }
        if (instance) vkDestroyInstance(instance, nullptr);
    }

    void createInstance() {
        uint32_t loaderVersion{};
        check(vkEnumerateInstanceVersion(&loaderVersion), "Query Vulkan loader version");
        if (loaderVersion < VK_API_VERSION_1_4) throw std::runtime_error("Vulkan loader 1.4 or newer is required");
        Uint32 count{};
        const char* const* names = SDL_Vulkan_GetInstanceExtensions(&count);
        if (!names) failSDL("Get SDL Vulkan extensions");
        std::vector<const char*> extensions(names, names + count);
        std::vector<const char*> layers;
        VkDebugUtilsMessengerCreateInfoEXT debugInfo{.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
#ifndef NDEBUG
        const auto availableLayers = enumerate<VkLayerProperties>(vkEnumerateInstanceLayerProperties);
        const auto availableExtensions = enumerate<VkExtensionProperties>([](auto* n, auto* p) {
            return vkEnumerateInstanceExtensionProperties(nullptr, n, p);
        });
        constexpr std::string_view validation = "VK_LAYER_KHRONOS_validation";
        if (std::ranges::any_of(availableLayers, [&](const auto& p) { return p.layerName == validation; })) {
            layers.push_back(validation.data());
            if (std::ranges::any_of(availableExtensions, [](const auto& p) {
                return std::string_view(p.extensionName) == VK_EXT_DEBUG_UTILS_EXTENSION_NAME;
            })) {
                extensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
                debugInfo.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
                debugInfo.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                                        VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
                debugInfo.pfnUserCallback = debugLog;
            }
        } else {
            std::cerr << "Warning: VK_LAYER_KHRONOS_validation not installed\n";
        }
#endif
        const VkApplicationInfo app{
            .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "glTF Viewer", .apiVersion = VK_API_VERSION_1_4,
        };
        const VkInstanceCreateInfo info{
            .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pNext = debugInfo.pfnUserCallback ? &debugInfo : nullptr,
            .pApplicationInfo = &app, .enabledLayerCount = static_cast<uint32_t>(layers.size()), .ppEnabledLayerNames = layers.data(),
            .enabledExtensionCount = static_cast<uint32_t>(extensions.size()), .ppEnabledExtensionNames = extensions.data(),
        };
        check(vkCreateInstance(&info, nullptr, &instance), "Create Vulkan 1.4 instance");
        if (debugInfo.pfnUserCallback) {
            const auto create = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(vkGetInstanceProcAddr(instance, "vkCreateDebugUtilsMessengerEXT"));
            if (create) check(create(instance, &debugInfo, nullptr, &messenger), "Create Vulkan debug messenger");
        }
        if (!SDL_Vulkan_CreateSurface(window, instance, nullptr, &surface)) failSDL("Create SDL Vulkan surface");
    }

    std::vector<VkSurfaceFormatKHR> surfaceFormats(VkPhysicalDevice physical) const {
        return enumerate<VkSurfaceFormatKHR>([&](auto* n, auto* p) { return vkGetPhysicalDeviceSurfaceFormatsKHR(physical, surface, n, p); });
    }

    void createDevice() {
        const auto devices = enumerate<VkPhysicalDevice>([&](auto* n, auto* p) { return vkEnumeratePhysicalDevices(instance, n, p); });
        VkPhysicalDeviceProperties chosen{};
        int best = -1;
        for (const auto physical : devices) {
            VkPhysicalDeviceProperties properties{};
            vkGetPhysicalDeviceProperties(physical, &properties);
            if (properties.apiVersion < VK_API_VERSION_1_4) continue;
            VkPhysicalDeviceVulkan13Features f13{.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
            VkPhysicalDeviceFeatures2 features{.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &f13};
            vkGetPhysicalDeviceFeatures2(physical, &features);
            if (!f13.synchronization2 || !f13.dynamicRendering || !f13.shaderDemoteToHelperInvocation) continue;
            const auto extensions = enumerate<VkExtensionProperties>([&](auto* n, auto* p) {
                return vkEnumerateDeviceExtensionProperties(physical, nullptr, n, p);
            });
            if (!std::ranges::any_of(extensions, [](const auto& ext) {
                return std::string_view(ext.extensionName) == VK_KHR_SWAPCHAIN_EXTENSION_NAME;
            })) continue;
            const auto queues = queueFamilies(physical, surface);
            if (!queues || !chooseSurfaceFormat(surfaceFormats(physical))) continue;
            VkFormat candidateDepth = VK_FORMAT_UNDEFINED;
            for (const auto format : {VK_FORMAT_D32_SFLOAT, VK_FORMAT_D16_UNORM}) {
                VkFormatProperties props{};
                vkGetPhysicalDeviceFormatProperties(physical, format, &props);
                constexpr auto required = VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
                if ((props.optimalTilingFeatures & required) == required) { candidateDepth = format; break; }
            }
            VkFormatProperties hdr{};
            vkGetPhysicalDeviceFormatProperties(physical, hdrFormat, &hdr);
            constexpr auto required = VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT |
                                      VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
            if (candidateDepth == VK_FORMAT_UNDEFINED || (hdr.optimalTilingFeatures & required) != required) continue;
            const int score = properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ? 2 :
                              properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU ? 0 : 1;
            if (score <= best) continue;
            best = score;
            gpu = physical;
            chosen = properties;
            blockCompression = features.features.textureCompressionBC;
            anisotropy = features.features.samplerAnisotropy ? std::min(8.f, properties.limits.maxSamplerAnisotropy) : 1.f;
            timestampPeriod = properties.limits.timestampComputeAndGraphics ? properties.limits.timestampPeriod : 0;
            families = *queues;
            depthFormat = candidateDepth;
        }
        if (!gpu) throw std::runtime_error("No Vulkan 1.4 device supports graphics and presentation on this SDL window");
        vkGetPhysicalDeviceMemoryProperties(gpu, &memoryProperties);
        maxTextureSize = chosen.limits.maxImageDimension2D;
        maxStorageRange = chosen.limits.maxStorageBufferRange;
        storageAlignment = chosen.limits.minStorageBufferOffsetAlignment;
        const auto atlasLimit = std::min({maxTextureSize, chosen.limits.maxFramebufferWidth, chosen.limits.maxFramebufferHeight});
        lampTile = atlasLimit >= 6144 ? 512 : 320;
        const float priority = 1;
        const std::array queueInfos{
            VkDeviceQueueCreateInfo{.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = families.graphics,
                                    .queueCount = 1, .pQueuePriorities = &priority},
            VkDeviceQueueCreateInfo{.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = families.present,
                                    .queueCount = 1, .pQueuePriorities = &priority},
        };
        const VkPhysicalDeviceVulkan13Features f13{
            .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,
            .shaderDemoteToHelperInvocation = VK_TRUE, // SPIR-V 1.6 fragment discard for alpha masks.
            .synchronization2 = VK_TRUE, .dynamicRendering = VK_TRUE,
        };
        VkPhysicalDeviceFeatures features{};
        features.samplerAnisotropy = anisotropy > 1;
        features.textureCompressionBC = blockCompression;
        const char* extension = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
        const VkDeviceCreateInfo info{
            .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = &f13,
            .queueCreateInfoCount = families.graphics == families.present ? 1u : 2u, .pQueueCreateInfos = queueInfos.data(),
            .enabledExtensionCount = 1, .ppEnabledExtensionNames = &extension, .pEnabledFeatures = &features,
        };
        check(vkCreateDevice(gpu, &info, nullptr, &device), "Create Vulkan device");
        vkGetDeviceQueue(device, families.graphics, 0, &graphicsQueue);
        vkGetDeviceQueue(device, families.present, 0, &presentQueue);
        const auto version = chosen.apiVersion;
        std::cout << "Driver version: " << chosen.driverVersion << '\n';
        std::cout << "Vulkan device: " << chosen.deviceName << " (" << VK_API_VERSION_MAJOR(version) << '.'
                  << VK_API_VERSION_MINOR(version) << '.' << VK_API_VERSION_PATCH(version) << ")\n";
    }

    uint32_t memoryType(uint32_t types, VkMemoryPropertyFlags flags) const {
        for (uint32_t i = 0; i < memoryProperties.memoryTypeCount; ++i) {
            if ((types & (1u << i)) && (memoryProperties.memoryTypes[i].propertyFlags & flags) == flags) return i;
        }
        throw std::runtime_error("No compatible Vulkan memory type");
    }

    void allocate(VkMemoryRequirements req, VkMemoryPropertyFlags flags, VkDeviceMemory& memory) const {
        const VkMemoryAllocateInfo info{
            .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = req.size,
            .memoryTypeIndex = memoryType(req.memoryTypeBits, flags),
        };
        check(vkAllocateMemory(device, &info, nullptr, &memory), "Allocate Vulkan memory");
    }

    void makeBuffer(Buffer& buffer, VkDeviceSize size, VkBufferUsageFlags usage, VkMemoryPropertyFlags memoryFlags) const {
        const VkBufferCreateInfo info{
            .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = size, .usage = usage, .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        };
        check(vkCreateBuffer(device, &info, nullptr, &buffer.handle), "Create Vulkan buffer");
        VkMemoryRequirements req{};
        vkGetBufferMemoryRequirements(device, buffer.handle, &req);
        buffer.bytes=req.size;
        allocate(req, memoryFlags, buffer.memory);
        check(vkBindBufferMemory(device, buffer.handle, buffer.memory, 0), "Bind buffer memory");
        if (memoryFlags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT)
            check(vkMapMemory(device, buffer.memory, 0, whole, 0, &buffer.mapped), "Map buffer memory");
    }

    void makeView(VkImage image, VkFormat format, VkImageAspectFlags aspect, VkImageView& view) const {
        const VkImageViewCreateInfo info{
            .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = image, .viewType = VK_IMAGE_VIEW_TYPE_2D,
            .format = format, .subresourceRange = {aspect, 0, VK_REMAINING_MIP_LEVELS, 0, 1},
        };
        check(vkCreateImageView(device, &info, nullptr, &view), "Create Vulkan image view");
    }

    void makeImage(Image& image, VkExtent2D size, VkFormat format, VkImageUsageFlags usage, VkImageAspectFlags aspect,
                   uint32_t levels = 1) const {
        const VkImageCreateInfo info{
            .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = format,
            .extent = {size.width, size.height, 1}, .mipLevels = levels, .arrayLayers = 1,
            .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = usage,
            .sharingMode = VK_SHARING_MODE_EXCLUSIVE, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        };
        check(vkCreateImage(device, &info, nullptr, &image.handle), "Create Vulkan image");
        VkMemoryRequirements req{};
        vkGetImageMemoryRequirements(device, image.handle, &req);
        image.bytes=req.size;
        allocate(req, gpuMemory, image.memory);
        check(vkBindImageMemory(device, image.handle, image.memory, 0), "Bind image memory");
        makeView(image.handle, format, aspect, image.view);
    }

    void makeSemaphore(VkSemaphore& semaphore) const {
        const VkSemaphoreCreateInfo info{.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        check(vkCreateSemaphore(device, &info, nullptr, &semaphore), "Create Vulkan semaphore");
    }

    void createCommands() {
        const VkCommandPoolCreateInfo poolInfo{
            .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
            .queueFamilyIndex = families.graphics,
        };
        check(vkCreateCommandPool(device, &poolInfo, nullptr, &commandPool), "Create command pool");
        const VkCommandBufferAllocateInfo cmdInfo{
            .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = commandPool,
            .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1,
        };
        check(vkAllocateCommandBuffers(device, &cmdInfo, &command), "Allocate command buffer");
        makeSemaphore(acquired);
        const VkFenceCreateInfo fenceInfo{.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, .flags = VK_FENCE_CREATE_SIGNALED_BIT};
        check(vkCreateFence(device, &fenceInfo, nullptr, &frameDone), "Create frame fence");
    }

    void beginCommands() const {
        check(vkResetCommandBuffer(command, 0), "Reset command buffer");
        const VkCommandBufferBeginInfo info{
            .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
        };
        check(vkBeginCommandBuffer(command, &info), "Begin command buffer");
    }

    void submit(const VkSemaphoreSubmitInfo* wait, const VkSemaphoreSubmitInfo* signal, VkFence fence) const {
        check(vkEndCommandBuffer(command), "End command buffer");
        const VkCommandBufferSubmitInfo cmdInfo{.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO, .commandBuffer = command};
        const VkSubmitInfo2 info{
            .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2, .waitSemaphoreInfoCount = wait ? 1u : 0u, .pWaitSemaphoreInfos = wait,
            .commandBufferInfoCount = 1, .pCommandBufferInfos = &cmdInfo,
            .signalSemaphoreInfoCount = signal ? 1u : 0u, .pSignalSemaphoreInfos = signal,
        };
        check(vkQueueSubmit2(graphicsQueue, 1, &info, fence), "Submit graphics commands");
    }

    void upload(Scene& scene) {
        VkFormatProperties properties{};
        vkGetPhysicalDeviceFormatProperties(gpu,VK_FORMAT_A2B10G10R10_SNORM_PACK32,&properties);
        std::vector<PackedVertex> compact;
        if (properties.bufferFeatures & VK_FORMAT_FEATURE_VERTEX_BUFFER_BIT) compact = packVertices(scene);
        packedVertices = !compact.empty();
        const auto vertices = packedVertices ? std::as_bytes(std::span(compact)) : std::as_bytes(std::span(scene.vertices));
        const VkDeviceSize vertexSize = vertices.size();
        const VkDeviceSize indexSize = scene.indices.size() * sizeof(uint32_t);
        VkDeviceSize total = vertexSize + indexSize;
        for (const auto& texture : scene.textures) {
            if (!blockCompression && texture.encoding != Texture::Encoding::rgba8) throw Renderer::NoBlockCompression{};
            if (texture.width > maxTextureSize || texture.height > maxTextureSize)
                throw std::runtime_error("Texture exceeds the device's maximum 2D image size");
            total += texture.rgba.size();
            for (const auto& mip : texture.mips) total += mip.size();
        }
        stats.geometryMiB = float(vertexSize + indexSize) / (1024*1024);
        stats.textureMiB = float(total - vertexSize - indexSize) / (1024*1024);
        stats.total = uint32_t(scene.draws.size());
        std::cout << "Mesh " << stats.geometryMiB << " MiB, textures " << stats.textureMiB << " MiB, "
                  << (packedVertices ? sizeof(PackedVertex) : sizeof(Vertex)) << " bytes/vertex\n";
        // Bound the temporary upload memory independently of the scene size.
        constexpr VkDeviceSize stagingLimit = 64ull * 1024 * 1024;
        const auto capacity = std::min(total, stagingLimit);
        makeBuffer(staging, capacity, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, hostMemory);
        makeBuffer(vertexBuffer, vertexSize, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                   VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, gpuMemory);
        makeBuffer(indexBuffer, indexSize, VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, gpuMemory);
        makeBuffer(viewBuffer, sizeof(Frame), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, hostMemory);
        auto* bytes = static_cast<std::byte*>(staging.mapped);
        VkDeviceSize used{};
        auto finishBatch = [&] {
            submit(nullptr, nullptr, VK_NULL_HANDLE);
            check(vkQueueWaitIdle(graphicsQueue), "Wait for scene upload batch");
            used = 0;
        };
        auto stage = [&](const void* src, VkDeviceSize size, VkDeviceSize alignment = 4) {
            used = (used + alignment-1) & ~(alignment-1);
            if (used + size > capacity) {
                finishBatch();
                beginCommands();
            }
            const VkDeviceSize offset = used;
            std::memcpy(bytes + offset, src, size);
            used += size;
            return offset;
        };
        auto uploadBuffer = [&](VkBuffer buffer, const void* src, VkDeviceSize size) {
            const auto* data = static_cast<const std::byte*>(src);
            for (VkDeviceSize written = 0; written < size;) {
                const auto chunk = std::min(capacity, size - written);
                const VkBufferCopy region{stage(data + written, chunk), written, chunk};
                vkCmdCopyBuffer(command, staging.handle, buffer, 1, &region);
                written += chunk;
            }
        };
        beginCommands();
        uploadBuffer(vertexBuffer.handle, vertices.data(), vertexSize);
        uploadBuffer(indexBuffer.handle, scene.indices.data(), indexSize);
        const VkMemoryBarrier2 geometry{
            .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, .srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
            .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
            .dstStageMask = VK_PIPELINE_STAGE_2_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT,
            .dstAccessMask = VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_2_INDEX_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT,
        };
        const VkDependencyInfo dep{.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &geometry};
        vkCmdPipelineBarrier2(command, &dep);

        textures.resize(scene.textures.size());
        for (size_t i = 0; i < textures.size(); ++i) {
            const auto& source = scene.textures[i];
            auto& texture = textures[i];
            const bool srgb = source.role == Texture::Role::color;
            const bool bc = source.encoding != Texture::Encoding::rgba8;
            texture.bc5 = source.encoding == Texture::Encoding::bc5;
            const auto format = texture.bc5 ? VK_FORMAT_BC5_UNORM_BLOCK :
                bc ? (srgb ? VK_FORMAT_BC7_SRGB_BLOCK : VK_FORMAT_BC7_UNORM_BLOCK) :
                     (srgb ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM);
            makeImage(texture.image, {source.width, source.height}, format,
                      VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_COLOR_BIT,
                      uint32_t(1+source.mips.size()));
            imageBarrier(command, texture.image.handle, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_2_NONE, 0,
                         VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
            for (uint32_t level = 0; level <= source.mips.size(); ++level) {
                const auto& data = level ? source.mips[level-1] : source.rgba;
                const auto width = std::max(1u, source.width >> level), height = std::max(1u, source.height >> level);
                // Staging offsets are in bytes. Vulkan image extents stay in
                // texels even for partial 4x4 blocks at the end of a mip.
                const uint32_t block = bc ? 4 : 1;
                const VkDeviceSize blockBytes = bc ? 16 : 4;
                const VkDeviceSize rowBytes = ((width+block-1)/block)*blockBytes;
                const auto rowCount = (height+block-1)/block;
                const auto rowsPerCopy = uint32_t(capacity/rowBytes);
                if (!rowsPerCopy || data.size()!=rowCount*rowBytes) throw std::runtime_error("Invalid texture upload size");
                for (uint32_t row = 0; row < rowCount;) {
                    const auto rows = std::min(rowsPerCopy, rowCount-row);
                    const VkBufferImageCopy copy{
                        .bufferOffset = stage(data.data()+row*rowBytes, rows*rowBytes, blockBytes),
                        .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level, 0, 1},
                        .imageOffset = {0, int32_t(row*block), 0}, .imageExtent = {width, std::min(rows*block,height-row*block), 1},
                    };
                    vkCmdCopyBufferToImage(command, staging.handle, texture.image.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
                    row += rows;
                }
            }
            imageBarrier(command, texture.image.handle, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                         VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                         VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
            const VkSamplerCreateInfo sampler{
                .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
                .magFilter = source.linearMag ? VK_FILTER_LINEAR : VK_FILTER_NEAREST,
                .minFilter = source.linearMin ? VK_FILTER_LINEAR : VK_FILTER_NEAREST,
                .mipmapMode = source.linearMips ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST,
                .addressModeU = address(source.wrapU), .addressModeV = address(source.wrapV),
                .addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT,
                .anisotropyEnable = VkBool32(anisotropy > 1 && source.linearMin && source.linearMag && !source.mips.empty()),
                .maxAnisotropy = anisotropy, .maxLod = source.mips.empty() ? .25f : float(source.mips.size()),
            };
            check(vkCreateSampler(device, &sampler, nullptr, &texture.sampler), "Create texture sampler");
        }
        finishBatch();
        staging.destroy(device);
    }

    void createDescriptors() {
        const auto depthUsage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        makeImage(shadow, shadowSize, depthFormat, depthUsage, VK_IMAGE_ASPECT_DEPTH_BIT);
        makeImage(skyDepth, skySize, depthFormat, depthUsage, VK_IMAGE_ASPECT_DEPTH_BIT);
        VkSamplerCreateInfo sampler{.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
            .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
            .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE};
        check(vkCreateSampler(device, &sampler, nullptr, &nearest), "Create depth sampler");
        sampler.minFilter = sampler.magFilter = VK_FILTER_LINEAR;
        check(vkCreateSampler(device, &sampler, nullptr, &linear), "Create HDR sampler");
        if (timestampPeriod > 0) {
            const VkQueryPoolCreateInfo info{.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,
                .queryType = VK_QUERY_TYPE_TIMESTAMP, .queryCount = timerCount};
            check(vkCreateQueryPool(device, &info, nullptr, &timestamps), "Create GPU timer");
        }
        makeBuffer(lightBuffer,LightGrid::bytes,VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,gpuMemory);
        std::array<VkDescriptorSetLayoutBinding, 14> bindings{};
        bindings[13]={13,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_VERTEX_BIT,nullptr};
        bindings[11]={11,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr};
        bindings[12]={12,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr};
        bindings[0] = {0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, vertAndFrag, nullptr};
        bindings[10] = {10,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr};
        for (uint32_t i = 1; i < 10; ++i)
            bindings[i] = {i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
        const VkDescriptorSetLayoutCreateInfo layout{
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
            .bindingCount = static_cast<uint32_t>(bindings.size()), .pBindings = bindings.data(),
        };
        check(vkCreateDescriptorSetLayout(device, &layout, nullptr, &descriptorLayout), "Create descriptor set layout");
        const auto count = uint32_t(primitives.size()+bloomSets.size()+6);
        const std::array sizes{VkDescriptorPoolSize{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, count},
                               VkDescriptorPoolSize{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, count*3},
                               VkDescriptorPoolSize{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, count*10}};
        const VkDescriptorPoolCreateInfo pool{
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = count,
            .poolSizeCount = static_cast<uint32_t>(sizes.size()), .pPoolSizes = sizes.data(),
        };
        check(vkCreateDescriptorPool(device, &pool, nullptr, &descriptorPool), "Create descriptor pool");
        std::vector<VkDescriptorSetLayout> layouts(count, descriptorLayout);
        descriptors.resize(count);
        const VkDescriptorSetAllocateInfo alloc{
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = descriptorPool,
            .descriptorSetCount = count, .pSetLayouts = layouts.data(),
        };
        check(vkAllocateDescriptorSets(device, &alloc, descriptors.data()), "Allocate scene descriptor sets");
        std::copy_n(descriptors.begin()+primitives.size(),bloomSets.size(),bloomSets.begin());
        normalizeSet=descriptors[count-6];
        screenSets[0]=descriptors[count-5];
        screenSets[1]=descriptors[count-4];
        resolveHistory=descriptors[count-3];
        resolveSet = descriptors[count-2];
        postSet = descriptors[count-1];
        for (size_t i = 0; i < primitives.size(); ++i) {
            const auto& m = primitives[i].material;
            updateSet(descriptors[i], {textures[m.texture].info(), textures[m.normal].info(), textures[m.metalRough].info(),
                textures[m.emissive].info(), textures[m.occlusion].info(), {nearest, shadow.view, sampled}, textures.back().info(),
                {nearest, skyDepth.view, sampled}, {nearest, skyDepth.view, sampled}}); // lamp atlas allocated on first use
        }
    }

    void updateSet(VkDescriptorSet set, std::initializer_list<VkDescriptorImageInfo> images) {
        const VkDescriptorBufferInfo view{viewBuffer.handle, 0, sizeof(Frame)};
        const VkDescriptorBufferInfo storage{lightBuffer.handle,0,whole}, probes{probeBuffer.handle,0,whole};
        const std::array writes{
            VkWriteDescriptorSet{.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,.dstSet=set,.dstBinding=11,
                .descriptorCount=1,.descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,.pBufferInfo=&probes},
            VkWriteDescriptorSet{.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet=set, .dstBinding=10,
                .descriptorCount=1, .descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo=&storage},
            VkWriteDescriptorSet{.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set,
                .dstBinding = 0, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, .pBufferInfo = &view},
            // Consecutive bindings have identical type, stage mask and descriptor count.
            VkWriteDescriptorSet{.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set,
                .dstBinding = 1, .descriptorCount = uint32_t(images.size()), .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                .pImageInfo = images.begin()},
        };
        vkUpdateDescriptorSets(device, uint32_t(writes.size()), writes.data(), 0, nullptr);
    }

    void createShaders() {
        const VkPushConstantRange range{vertAndFrag, 0, sizeof(Push)};
        const VkPipelineLayoutCreateInfo layout{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
            .setLayoutCount = 1, .pSetLayouts = &descriptorLayout, .pushConstantRangeCount = 1, .pPushConstantRanges = &range,
        };
        check(vkCreatePipelineLayout(device, &layout, nullptr, &pipelineLayout), "Create pipeline layout");
        auto module = [&](const char* name, VkShaderModule& out) {
            const auto code = readShader(name);
            const VkShaderModuleCreateInfo info{
                .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = code.size() * sizeof(uint32_t), .pCode = code.data(),
            };
            check(vkCreateShaderModule(device, &info, nullptr, &out), "Create shader module");
        };
        module("splat.vert.spv", shaders[splatVert]);
        module("splat-depth.frag.spv", shaders[splatDepthFrag]);
        module("splat.frag.spv", shaders[splatFrag]);
        module("splat-blend.frag.spv", shaders[splatBlendFrag]);
        module("normalize.frag.spv", shaders[normalizeFrag]);
        module("ssgi.frag.spv", shaders[ssgiFrag]);
        module("scene.vert.spv", shaders[sceneVert]);
        module("scene.frag.spv", shaders[sceneFrag]);
        module("shadow.vert.spv", shaders[shadowVert]);
        module("shadow.frag.spv", shaders[shadowFrag]);
        module("fullscreen.vert.spv", shaders[fullscreenVert]);
        module("resolve.frag.spv", shaders[resolveFrag]);
        module("post.frag.spv", shaders[postFrag]);
        module("bloom.frag.spv", shaders[bloomFrag]);
    }

    void destroyPipelines() {
        for (auto& pipeline : pipelines) {
            if (pipeline) vkDestroyPipeline(device, pipeline, nullptr);
            pipeline = VK_NULL_HANDLE;
        }
    }

    void createPipelines(VkFormat format) {
        std::array stages{
            VkPipelineShaderStageCreateInfo{.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = shaders[sceneVert], .pName = "main"},
            VkPipelineShaderStageCreateInfo{.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = shaders[sceneFrag], .pName = "main"},
        };
        VkVertexInputBindingDescription binding{0, sizeof(Vertex), VK_VERTEX_INPUT_RATE_VERTEX};
        std::array attributes{
            VkVertexInputAttributeDescription{0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex, position)},
            VkVertexInputAttributeDescription{2, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(Vertex, uv)},
            VkVertexInputAttributeDescription{3, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(Vertex, color)},
            VkVertexInputAttributeDescription{1, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex, normal)},
            VkVertexInputAttributeDescription{4, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(Vertex, tangent)},
            VkVertexInputAttributeDescription{5, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(Vertex, normalUV)},
            VkVertexInputAttributeDescription{6, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(Vertex, metalUV)},
            VkVertexInputAttributeDescription{7, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(Vertex, emissiveUV)},
            VkVertexInputAttributeDescription{8, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(Vertex, occlusionUV)},
        };
        if (packedVertices) {
            binding.stride = sizeof(PackedVertex);
            attributes[0].offset = offsetof(PackedVertex,position);
            attributes[1].offset = offsetof(PackedVertex,uv);
            attributes[2] = {3,0,VK_FORMAT_R8G8B8A8_UNORM,offsetof(PackedVertex,color)};
            attributes[3] = {1,0,VK_FORMAT_A2B10G10R10_SNORM_PACK32,offsetof(PackedVertex,normal)};
            attributes[4] = {4,0,VK_FORMAT_A2B10G10R10_SNORM_PACK32,offsetof(PackedVertex,tangent)};
            for (size_t i=5; i<attributes.size(); ++i) attributes[i].offset = offsetof(PackedVertex,uv);
        }
        VkPipelineVertexInputStateCreateInfo vertexInput{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
            .vertexBindingDescriptionCount = 1, .pVertexBindingDescriptions = &binding,
            .vertexAttributeDescriptionCount = static_cast<uint32_t>(attributes.size()), .pVertexAttributeDescriptions = attributes.data(),
        };
        VkPipelineInputAssemblyStateCreateInfo assembly{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
        };
        const VkPipelineViewportStateCreateInfo viewport{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1, .scissorCount = 1,
        };
        VkPipelineRasterizationStateCreateInfo raster{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .polygonMode = VK_POLYGON_MODE_FILL, .lineWidth = 1,
        };
        const VkPipelineMultisampleStateCreateInfo samples{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT,
        };
        VkPipelineDepthStencilStateCreateInfo depthState{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
            .depthTestEnable = VK_TRUE, .depthWriteEnable = VK_TRUE, .depthCompareOp = VK_COMPARE_OP_LESS,
        };
        std::array<VkPipelineColorBlendAttachmentState, 4> colors{};
        for (auto& color : colors) {
            color.colorWriteMask = 0xf;
            color.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
            color.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            color.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
            color.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        }
        VkPipelineColorBlendStateCreateInfo blend{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 2, .pAttachments = colors.data(),
        };
        const std::array dynamicStates{VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
        const VkPipelineDynamicStateCreateInfo dynamic{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
            .dynamicStateCount = static_cast<uint32_t>(dynamicStates.size()), .pDynamicStates = dynamicStates.data(),
        };
        const VkFormat targets[]{hdrFormat,hdrFormat,hdrFormat,hdrFormat};
        VkPipelineRenderingCreateInfo rendering{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO, .colorAttachmentCount = 2,
            .pColorAttachmentFormats = targets, .depthAttachmentFormat = depthFormat,
        };
        const VkGraphicsPipelineCreateInfo info{
            .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .pNext = &rendering,
            .stageCount = static_cast<uint32_t>(stages.size()), .pStages = stages.data(), .pVertexInputState = &vertexInput,
            .pInputAssemblyState = &assembly, .pViewportState = &viewport, .pRasterizationState = &raster,
            .pMultisampleState = &samples, .pDepthStencilState = &depthState, .pColorBlendState = &blend,
            .pDynamicState = &dynamic, .layout = pipelineLayout,
        };
        auto create = [&](int i, Shader vs, Shader fs) {
            stages[0].module = shaders[vs]; stages[1].module = shaders[fs];
            check(vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &info, nullptr, &pipelines[i]), "Create graphics pipeline");
        };
        rendering.colorAttachmentCount=blend.attachmentCount=4;
        for (int i = 0; i < caster; ++i) {
            const bool alpha = i >= blended;
            for (auto& c : colors) c.blendEnable = alpha;
            depthState.depthWriteEnable = !alpha;
            depthState.depthCompareOp = alpha ? VK_COMPARE_OP_LESS_OR_EQUAL : VK_COMPARE_OP_LESS;
            raster.cullMode = i & 1 ? VK_CULL_MODE_NONE : VK_CULL_MODE_BACK_BIT;
            raster.frontFace = i & 2 ? VK_FRONT_FACE_CLOCKWISE : VK_FRONT_FACE_COUNTER_CLOCKWISE;
            create(i, sceneVert, sceneFrag);
        }
        vertexInput.vertexAttributeDescriptionCount = 3;
        rendering.colorAttachmentCount = blend.attachmentCount = 0;
        depthState.depthWriteEnable = VK_TRUE;
        raster.cullMode = VK_CULL_MODE_NONE;
        raster.depthBiasEnable = VK_TRUE;
        raster.depthBiasConstantFactor = 1.5f;
        raster.depthBiasSlopeFactor = 1.6f;
        create(caster, shadowVert, shadowFrag);

        raster.depthBiasEnable = VK_FALSE;
        assembly.topology=VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
        binding={0,sizeof(Splat),VK_VERTEX_INPUT_RATE_INSTANCE};
        const std::array splatAttributes{
            VkVertexInputAttributeDescription{0,0,VK_FORMAT_R32G32B32_UINT,offsetof(Splat,a)},
            VkVertexInputAttributeDescription{1,0,VK_FORMAT_R8G8B8A8_UINT,offsetof(Splat,i)},
        };
        vertexInput.pVertexAttributeDescriptions=splatAttributes.data();
        vertexInput.vertexAttributeDescriptionCount=uint32_t(splatAttributes.size());
        const auto alphaColors=colors;
        for (int i=0;i<4;++i) {
            raster.cullMode=i&1?VK_CULL_MODE_NONE:VK_CULL_MODE_BACK_BIT;
            raster.frontFace=i&2?VK_FRONT_FACE_CLOCKWISE:VK_FRONT_FACE_COUNTER_CLOCKWISE;
            depthState.depthTestEnable=depthState.depthWriteEnable=VK_TRUE;
            rendering.colorAttachmentCount=blend.attachmentCount=0;
            rendering.depthAttachmentFormat=depthFormat;
            create(splatDepth+i,splatVert,splatDepthFrag);
            depthState.depthWriteEnable=VK_FALSE;
            rendering.colorAttachmentCount=blend.attachmentCount=4;
            colors=alphaColors;
            create(splatBlend+i,splatVert,splatBlendFrag);
            depthState.depthTestEnable=VK_FALSE;
            rendering.depthAttachmentFormat=VK_FORMAT_UNDEFINED;
            for (auto& c:colors) {
                c.blendEnable=VK_TRUE;
                c.srcColorBlendFactor=c.dstColorBlendFactor=c.srcAlphaBlendFactor=c.dstAlphaBlendFactor=VK_BLEND_FACTOR_ONE;
            }
            create(splatOpaque+i,splatVert,splatFrag);
        }
        assembly.topology=VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        raster.cullMode=VK_CULL_MODE_NONE;
        for (auto& c:colors) c.blendEnable=VK_FALSE;
        vertexInput.vertexAttributeDescriptionCount = vertexInput.vertexBindingDescriptionCount = 0;
        depthState.depthTestEnable = depthState.depthWriteEnable = VK_FALSE;
        rendering.depthAttachmentFormat=depthFormat;
        create(normalizeSplats,fullscreenVert,normalizeFrag);
        rendering.depthAttachmentFormat = VK_FORMAT_UNDEFINED;
        rendering.colorAttachmentCount = blend.attachmentCount = 1;
        create(screenGI,fullscreenVert,ssgiFrag);
        colors[0].blendEnable = VK_FALSE;
        create(resolve, fullscreenVert, resolveFrag);
        create(downsample, fullscreenVert, bloomFrag);
        rendering.pColorAttachmentFormats = &format;
        create(post, fullscreenVert, postFrag);
        pipelineFormat = format;
    }

    void initUi() {
        ImGui_ImplVulkan_InitInfo info{};
        info.ApiVersion = VK_API_VERSION_1_4;
        info.Instance = instance;
        info.PhysicalDevice = gpu;
        info.Device = device;
        info.QueueFamily = families.graphics;
        info.Queue = graphicsQueue;
        info.DescriptorPoolSize = 32;
        info.MinImageCount = 2;
        info.ImageCount = uint32_t(swapImages.size());
        info.UseDynamicRendering = true;
        info.PipelineInfoMain.PipelineRenderingCreateInfo = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO, .colorAttachmentCount = 1,
            .pColorAttachmentFormats = &pipelineFormat};
        if (!ImGui_ImplVulkan_Init(&info)) throw std::runtime_error("ImGui Vulkan initialization failed");
        uiReady = true;
    }

    void destroySwapchain() {
        depth.destroy(device);
        normals.destroy(device); diffuse.destroy(device);
        for (auto& a:accum) a.destroy(device);
        for (auto& h:history) h.destroy(device);
        historyReady=historyValid=false;
        direct.destroy(device);
        indirect.destroy(device);
        resolved.destroy(device);
        for (auto& level : bloomLevels) level.destroy(device);
        bloomReady = false;
        for (const auto& image : swapImages) {
            if (image.view) vkDestroyImageView(device, image.view, nullptr);
            if (image.rendered) vkDestroySemaphore(device, image.rendered, nullptr);
        }
        swapImages.clear();
        if (swapchain) vkDestroySwapchainKHR(device, swapchain, nullptr);
        swapchain = VK_NULL_HANDLE;
    }

    bool prepare() {
        if (SDL_GetWindowFlags(window) & (SDL_WINDOW_MINIMIZED | SDL_WINDOW_OCCLUDED)) return false;
        if (!swapchainDirty) return true;
        int width{}, height{};
        if (!SDL_GetWindowSizeInPixels(window, &width, &height)) failSDL("Get drawable pixel size");
        if (width <= 0 || height <= 0) return false;
        VkSurfaceCapabilitiesKHR caps{};
        check(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(gpu, surface, &caps), "Query surface capabilities");
        const auto size = caps.currentExtent.width != UINT32_MAX ? caps.currentExtent : VkExtent2D{
            std::clamp(static_cast<uint32_t>(width), caps.minImageExtent.width, caps.maxImageExtent.width),
            std::clamp(static_cast<uint32_t>(height), caps.minImageExtent.height, caps.maxImageExtent.height),
        };
        if (size.width == 0 || size.height == 0) return false;
        const auto format = chooseSurfaceFormat(surfaceFormats(gpu));
        if (!format) throw std::runtime_error("No supported SDR swapchain format");
        if (!(caps.supportedUsageFlags & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT))
            throw std::runtime_error("This surface cannot be rendered to directly");
        check(vkDeviceWaitIdle(device), "Wait before swapchain recreation");
        const auto oldCount = swapImages.size();
        destroySwapchain();

        uint32_t count = caps.minImageCount + 1;
        if (caps.maxImageCount) count = std::min(count, caps.maxImageCount);
        auto compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
        for (const auto mode : {VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR, VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR,
                                VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR, VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR}) {
            if (caps.supportedCompositeAlpha & mode) { compositeAlpha = mode; break; }
        }
        const bool split = families.graphics != families.present;
        const std::array queueIndices{families.graphics, families.present};
        canCapture = caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        const VkSwapchainCreateInfoKHR info{
            .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR, .surface = surface, .minImageCount = count,
            .imageFormat = format->format, .imageColorSpace = format->colorSpace, .imageExtent = size,
            .imageArrayLayers = 1, .imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT),
            .imageSharingMode = split ? VK_SHARING_MODE_CONCURRENT : VK_SHARING_MODE_EXCLUSIVE,
            .queueFamilyIndexCount = split ? 2u : 0u, .pQueueFamilyIndices = queueIndices.data(),
            .preTransform = caps.currentTransform, .compositeAlpha = compositeAlpha,
            .presentMode = VK_PRESENT_MODE_FIFO_KHR, .clipped = VK_TRUE,
        };
        check(vkCreateSwapchainKHR(device, &info, nullptr, &swapchain), "Create swapchain");
        const auto images = enumerate<VkImage>([&](auto* n, auto* p) { return vkGetSwapchainImagesKHR(device, swapchain, n, p); });
        swapImages.resize(images.size());
        for (size_t i = 0; i < images.size(); ++i) {
            swapImages[i].image = images[i];
            makeView(images[i], format->format, VK_IMAGE_ASPECT_COLOR_BIT, swapImages[i].view);
            makeSemaphore(swapImages[i].rendered);
        }
        makeImage(depth, size, depthFormat, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                  VK_IMAGE_ASPECT_DEPTH_BIT);
        for (auto* image : {&direct, &indirect, &resolved, &normals, &diffuse})
            makeImage(*image, size, hdrFormat, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
        for (auto& h:history) makeImage(h,{(size.width+1)/2,(size.height+1)/2},hdrFormat,
            VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT|VK_IMAGE_USAGE_SAMPLED_BIT,VK_IMAGE_ASPECT_COLOR_BIT);
        for (int i=0;i<2;++i) {
            updateSet(screenSets[i],{{nearest,direct.view,sampled},{nearest,normals.view,sampled},
                {nearest,depth.view,sampled},{linear,history[1-i].view,sampled}});
            updateSet(i?resolveHistory:resolveSet,{{linear,direct.view,sampled},{linear,indirect.view,sampled},
                {nearest,depth.view,sampled},{nearest,history[i].view,sampled},{nearest,diffuse.view,sampled}});
        }
        const VkDescriptorImageInfo front{nearest,depth.view,sampled};
        for (size_t i=0;i<primitives.size();++i) {
            const VkWriteDescriptorSet write{.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,.dstSet=descriptors[i],
                .dstBinding=12,.descriptorCount=1,.descriptorType=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,.pImageInfo=&front};
            vkUpdateDescriptorSets(device,1,&write,0,nullptr);
        }
        auto levelSize = size;
        for (size_t i=0; i<bloomLevels.size(); ++i) {
            levelSize = {(levelSize.width+1)/2,(levelSize.height+1)/2};
            makeImage(bloomLevels[i],levelSize,hdrFormat,VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                      VK_IMAGE_ASPECT_COLOR_BIT);
            if (i) updateSet(bloomSets[i-1], {{linear,bloomLevels[i-1].view,sampled}});
        }
        updateSet(postSet, {{linear,resolved.view,sampled}, {linear,bloomLevels[0].view,sampled},
            {linear,bloomLevels[1].view,sampled}, {linear,bloomLevels[2].view,sampled},
            {linear,bloomLevels[3].view,sampled}, {linear,bloomLevels[4].view,sampled}});
        if (uiReady && (pipelineFormat != format->format || oldCount != images.size())) {
            ImGui_ImplVulkan_Shutdown();
            uiReady = false;
        }
        if (pipelineFormat != format->format) {
            destroyPipelines();
            createPipelines(format->format);
        }
        if (!uiReady) initUi();
        extent = size;
        std::cout << "Framebuffer: " << size.width << 'x' << size.height << std::endl;
        encodeSrgb = format->format == VK_FORMAT_B8G8R8A8_UNORM || format->format == VK_FORMAT_R8G8B8A8_UNORM;
        swapchainDirty = false;
        return true;
    }

    void beginPass(VkExtent2D size, std::initializer_list<VkImageView> views, const Image* z = nullptr, bool loadZ=false) {
        std::array<VkRenderingAttachmentInfo, 4> colors{};
        size_t i = 0;
        for (auto view : views) colors[i++] = {
            .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = view, .imageLayout = attachment,
            .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE};
        const VkRenderingAttachmentInfo depthAttachment{
            .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = z ? z->view : VK_NULL_HANDLE,
            .imageLayout = attachment, .loadOp = loadZ ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_CLEAR,
            .storeOp = VK_ATTACHMENT_STORE_OP_STORE, .clearValue = {.depthStencil = {1.0f, 0}},
        };
        const VkRect2D area{{0,0},size};
        const VkRenderingInfo rendering{
            .sType = VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea = area, .layerCount = 1,
            .colorAttachmentCount = uint32_t(i), .pColorAttachments = colors.data(), .pDepthAttachment = z ? &depthAttachment : nullptr,
        };
        vkCmdBeginRendering(command, &rendering);
        const VkViewport viewport{0, 0, float(size.width), float(size.height), 0, 1};
        vkCmdSetViewport(command, 0, 1, &viewport);
        vkCmdSetScissor(command, 0, 1, &area);
    }

    // One frame in flight: previous reads are complete when the frame fence signals.
    void writeTarget(const Image& image, bool z = false) {
        imageBarrier(command, image.handle, z ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT,
                     VK_IMAGE_LAYOUT_UNDEFINED, attachment, VK_PIPELINE_STAGE_2_NONE, 0, z ? depthStages : colorStage,
                     z ? VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT :
                         VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT);
    }

    void readTarget(const Image& image, bool z = false) {
        imageBarrier(command, image.handle, z ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT,
                     attachment, sampled, z ? depthStages : colorStage,
                     z ? VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT : VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                     fragmentStage, readSample);
    }

    void prepareSplats(const RenderSettings& s) {
        using Clock=std::chrono::steady_clock;
        std::vector<bool> needed(primitives.size());
        hasSplats=false;
        for (auto& d:draws) if (s.shown(d) && s.gaussian(d)) {
            hasSplats=true;
            needed[d.primitive]=true;
        }
        if (hasSplats && !accum[0].handle) {
            for (auto& a:accum) makeImage(a,extent,hdrFormat,VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT|VK_IMAGE_USAGE_SAMPLED_BIT,
                                         VK_IMAGE_ASPECT_COLOR_BIT);
            updateSet(normalizeSet,{{nearest,accum[0].view,sampled},{nearest,accum[1].view,sampled},
                                    {nearest,accum[2].view,sampled},{nearest,accum[3].view,sampled}});
        }
        stats.splatMiB=0;
        for (size_t i=0;i<clouds.size();++i) {
            auto& cloud=clouds[i];
            if (!needed[i]) {
                cloud.buffer.destroy(device);
                cloud.ready=false;
                continue;
            }
            if (!cloud.ready) {
                const auto start=Clock::now();
                const MeshView mesh(sourceVertices,sourceIndices,primitives[i]);
                auto data=::surface(mesh,s.surfaceCache);
                const auto converted=Clock::now();
                stats.conversionMs+=std::chrono::duration<double,std::milli>(converted-start).count();
                stats.cacheHits+=data.cached;
                cloud.counts=data.counts;
                cloud.ready=true;
                if (data.samples.empty()) continue;
                // Bind only this chart's vertex range, not the entire scene. The
                // offset within the aligned descriptor is passed to splat.vert.
                const VkDeviceSize stride=packedVertices ? sizeof(PackedVertex) : sizeof(Vertex);
                const VkDeviceSize vertexOffset=primitives[i].vertexOffset*stride;
                const VkDeviceSize padding=vertexOffset%storageAlignment;
                const VkDeviceSize range=padding+mesh.vertices.size()*stride;
                if (range>maxStorageRange) throw std::runtime_error("Gaussian primitive exceeds maxStorageBufferRange");
                cloud.vertexBase=uint32_t(padding/16);
                const VkDescriptorBufferInfo vertices{vertexBuffer.handle,vertexOffset-padding,range};
                const VkWriteDescriptorSet write{.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,.dstSet=descriptors[i],
                    .dstBinding=13,.descriptorCount=1,.descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,.pBufferInfo=&vertices};
                vkUpdateDescriptorSets(device,1,&write,0,nullptr);
                const auto size=data.samples.size()*sizeof(Splat);
                makeBuffer(staging,size,VK_BUFFER_USAGE_TRANSFER_SRC_BIT,hostMemory);
                std::memcpy(staging.mapped,data.samples.data(),size);
                makeBuffer(cloud.buffer,size,VK_BUFFER_USAGE_VERTEX_BUFFER_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT,gpuMemory);
                beginCommands();
                const VkBufferCopy copy{0,0,size};
                vkCmdCopyBuffer(command,staging.handle,cloud.buffer.handle,1,&copy);
                const VkMemoryBarrier2 barrier{.sType=VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
                    .srcStageMask=VK_PIPELINE_STAGE_2_COPY_BIT,.srcAccessMask=VK_ACCESS_2_TRANSFER_WRITE_BIT,
                    .dstStageMask=VK_PIPELINE_STAGE_2_VERTEX_INPUT_BIT,.dstAccessMask=VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT};
                const VkDependencyInfo dep{.sType=VK_STRUCTURE_TYPE_DEPENDENCY_INFO,.memoryBarrierCount=1,.pMemoryBarriers=&barrier};
                vkCmdPipelineBarrier2(command,&dep);
                submit(nullptr,nullptr,VK_NULL_HANDLE);
                check(vkQueueWaitIdle(graphicsQueue),"Upload surface");
                staging.destroy(device);
                stats.uploadMs+=std::chrono::duration<double,std::milli>(Clock::now()-converted).count();
            }
            stats.splatMiB+=float(cloud.buffer.bytes)/1048576;
        }
    }

    void memoryStats() {
        VkDeviceSize targets=0;
        for (auto* a:{&direct,&indirect,&depth,&resolved,&normals,&diffuse,&shadow,&skyDepth,&lampDepth}) targets+=a->bytes;
        for (auto& a:accum) targets+=a.bytes;
        for (auto& a:history) targets+=a.bytes;
        for (auto& a:bloomLevels) targets+=a.bytes;
        stats.targetMiB=float(targets)/1048576;
        for (auto& t:textures) targets+=t.image.bytes;
        for (auto* b:{&vertexBuffer,&indexBuffer,&probeBuffer,&lightBuffer,&lightUpload,&viewBuffer}) targets+=b->bytes;
        stats.allocationMiB=float(targets)/1048576+stats.splatMiB;
    }

    void geometry(const Frame& frame, const RenderSettings& s, const Mat4* shadowView = nullptr, uint32_t lamp = maxLamps,
                  Pipeline mode=opaque) {
        const bool shadowPass = shadowView != nullptr;
        const auto& projection = shadowPass ? *shadowView : frame.viewProjection;
        const VkDeviceSize zero{};
        vkCmdBindIndexBuffer(command, indexBuffer.handle, 0, VK_INDEX_TYPE_UINT32);
        VkPipeline boundPipeline{};
        VkDescriptorSet boundTexture{};
        std::vector<std::pair<float,const Draw*>> translucent;
        auto emit = [&](const Draw& draw) {
            const auto& primitive = primitives[draw.primitive];
            const auto& material = primitive.material;
            const int variant = (material.doubleSided ? 1 : 0) | (draw.mirrored ? 2 : 0);
            const bool gaussian=!shadowPass && s.gaussian(draw);
            const auto& cloud=clouds[draw.primitive];
            if (gaussian && !cloud.buffer.handle) return;
            const int base=gaussian ? (material.blend ? splatBlend : mode) : (material.blend ? blended : opaque);
            const auto pipeline = pipelines[shadowPass ? int(caster) : base+variant];
            if (boundPipeline != pipeline) {
                vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
                boundPipeline = pipeline;
            }
            const auto descriptor = descriptors[draw.primitive];
            if (boundTexture != descriptor) {
                vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout, 0, 1, &descriptor, 0, nullptr);
                boundTexture = descriptor;
            }
            const auto& e = material.emission;
            const uint32_t fixture = draw.fixture == Draw::Fixture::glass ? 64u : draw.fixture == Draw::Fixture::bulb ? 128u : 0u;
            const Push push{shadowPass ? projection*draw.world : draw.world, material.baseColor, {e.x,e.y,e.z,material.normalScale},
                {material.metallic,material.roughness,material.occlusionStrength,material.alphaCutoff},
                (textures[material.normal].bc5 ? 65536u : 0u) | (draw.lampIndex << 8) | fixture | (material.unlit ? 1u : 0u) | (material.normal && s.normals ? 2u : 0u) | (draw.mirrored ? 4u : 0u) |
                (material.blend ? 8u : 0u) | (material.foliage && s.foliage ? 16u : 0u) | (material.fabric && s.foliage ? 32u : 0u),
                cloud.vertexBase, packedVertices ? 2u : 6u, depthFormat==VK_FORMAT_D16_UNORM ? .51f/65535.f : 2.e-7f};
            vkCmdPushConstants(command, pipelineLayout, vertAndFrag, 0, sizeof(Push), &push);
            if (gaussian) {
                const auto& b=s.models.instances[draw.layer].bounds;
                const Vec3 eye{frame.eye.x,frame.eye.y,frame.eye.z};
                const float pixels=b.radius()*frame.screen.y/std::max(.0001f,length(eye-b.center())*std::abs(frame.viewUp.w));
                const int level=s.lod ? s.lod-1 : pixels<60?2:pixels<200?1:0;
                uint32_t first=0;
                for (int j=0;j<level;++j) first+=cloud.counts[j];
                vkCmdBindVertexBuffers(command,0,1,&cloud.buffer.handle,&zero);
                vkCmdDraw(command,4,cloud.counts[level],0,first);
                if (mode!=splatDepth) { stats.splats+=cloud.counts[level]; ++stats.splatDraws; ++stats.draws; }
            } else {
                vkCmdBindVertexBuffers(command,0,1,&vertexBuffer.handle,&zero);
                vkCmdDrawIndexed(command, primitive.indexCount, 1, primitive.firstIndex, primitive.vertexOffset, 0);
                if (!shadowPass) { ++stats.draws; stats.triangles += primitive.indexCount/3; }
            }
        };
        for (const auto& draw : draws) {
            if (!s.shown(draw)) continue;
            if (!shadowPass) {
                const bool transparent=primitives[draw.primitive].material.blend;
                if (transparent && mode!=opaque) continue;
                if (!transparent && s.gaussian(draw)!=(mode!=opaque)) continue;
            }
            // The diffuser and cap are already in the lamp's angular profile.
            // Projecting its own shell again would block the source from within.
            if (lamp != maxLamps && draw.fixture != Draw::Fixture::none &&
                (draw.lampIndex == lamp || draw.fixture == Draw::Fixture::glass)) continue;
            const auto& p = primitives[draw.primitive];
            if (!inFrustum(projection * draw.world, p.bounds)) continue;
            if (p.material.blend) {
                if (shadowPass || !s.blend) continue;
                const auto center = transformPoint(draw.world, p.bounds.center());
                const Vec3 eye{frame.eye.x,frame.eye.y,frame.eye.z};
                translucent.emplace_back(dot(center-eye,center-eye), &draw);
            } else emit(draw);
        }
        std::stable_sort(translucent.begin(), translucent.end(), [](auto a, auto b) { return a.first > b.first; });
        for (const auto& item : translucent) emit(*item.second);
    }

    // One static cube per lamp, packed as two lamps (12 faces) per row.
    // Allocate only when the scene actually enables lamp shadows.
    void lampShadows(const Frame& frame, const RenderSettings& s, bool visibilityChanged) {
        if (visibilityChanged) cachedLamps.clear();
        if (!s.shadows || frame.lampInfo.x == 0) return;
        const auto count = size_t(frame.lampInfo.x);
        if (cachedLamps.size() == count && std::equal(cachedLamps.begin(), cachedLamps.end(), s.lamps.begin(),
            [](Vec3 a, Vec3 b) { return a.x == b.x && a.y == b.y && a.z == b.z; })) return;
        const uint32_t tile = lampTile;
        const VkExtent2D size{12*tile,uint32_t((maxLamps+1)/2)*tile};
        if (!lampDepth.view) {
            makeImage(lampDepth,size,depthFormat,VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                      VK_IMAGE_ASPECT_DEPTH_BIT);
            const VkDescriptorImageInfo atlas{nearest,lampDepth.view,sampled};
            for (size_t i=0; i<primitives.size(); ++i) {
                const VkWriteDescriptorSet write{.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,.dstSet=descriptors[i],
                    .dstBinding=9,.descriptorCount=1,.descriptorType=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,.pImageInfo=&atlas};
                vkUpdateDescriptorSets(device,1,&write,0,nullptr);
            }
        }
        writeTarget(lampDepth,true);
        beginPass(size,{},&lampDepth);
        for (uint32_t id=0; id<count*6; ++id) {
            const VkRect2D rect{{int32_t(id%12*tile),int32_t(id/12*tile)},{tile,tile}};
            const VkViewport vp{float(rect.offset.x),float(rect.offset.y),float(tile),float(tile),0,1};
            vkCmdSetViewport(command,0,1,&vp);
            vkCmdSetScissor(command,0,1,&rect);
            const auto matrix = lampMatrix(s.lamps[id/6],id%6);
            geometry(frame,s,&matrix,id/6);
        }
        vkCmdEndRendering(command);
        readTarget(lampDepth,true);
        cachedLamps.assign(s.lamps.begin(),s.lamps.begin()+count);
    }

    void fullscreen(Pipeline pass, VkDescriptorSet set, VkImageView output, VkExtent2D size = {}) {
        beginPass(size.width ? size : extent, {output});
        vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines[pass]);
        vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout, 0, 1, &set, 0, nullptr);
        vkCmdDraw(command, 3, 1, 0, 0);
        if (pass == post && ImGui::GetDrawData()->CmdListsCount)
            ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), command);
        vkCmdEndRendering(command);
    }

    // All staging and destination resources are reused only after frameDone.
    void uploadLights() {
        stats.uploadBytes = 0;
        if (grid.records.empty()) return;
        if (!lightUpload.handle) makeBuffer(lightUpload,LightGrid::bytes,VK_BUFFER_USAGE_TRANSFER_SRC_BIT,hostMemory);
        auto copy = [&](const void* src, size_t size, uint32_t offset) {
            if (!size) return;
            std::memcpy(static_cast<std::byte*>(lightUpload.mapped)+offset,src,size);
            const VkBufferCopy region{offset,offset,size};
            vkCmdCopyBuffer(command,lightUpload.handle,lightBuffer.handle,1,&region);
            stats.uploadBytes += uint32_t(size);
        };
        copy(grid.records.data(),grid.records.size()*sizeof(LightGrid::Record),0);
        copy(grid.indices.data(),grid.indices.size()*sizeof(uint32_t),LightGrid::indexStart);
        const VkMemoryBarrier2 barrier{.sType=VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
            .srcStageMask=VK_PIPELINE_STAGE_2_COPY_BIT,.srcAccessMask=VK_ACCESS_2_TRANSFER_WRITE_BIT,
            .dstStageMask=fragmentStage,.dstAccessMask=VK_ACCESS_2_SHADER_STORAGE_READ_BIT};
        const VkDependencyInfo dep{.sType=VK_STRUCTURE_TYPE_DEPENDENCY_INFO,.memoryBarrierCount=1,.pMemoryBarriers=&barrier};
        vkCmdPipelineBarrier2(command,&dep);
    }

    void mark(uint32_t index) {
        if (timestamps) vkCmdWriteTimestamp2(command,VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT,timestamps,index);
    }

    void recordDraws(const SwapImage& target, const Frame& frame, const RenderSettings& s, bool changed) {
        stats.draws = stats.triangles = stats.splats = stats.splatDraws = 0;
        uploadLights();
        lampShadows(frame,s,changed);
        if (changed) {
            writeTarget(skyDepth, true);
            beginPass(skySize, {}, &skyDepth);
            for (int i = 0; i < 5; ++i) {
                const int x = (i%3)*skyTile, y = (i/3)*skyTile;
                const VkRect2D region{{x,y},{skyTile,skyTile}};
                const VkViewport viewport{float(x),float(y),skyTile,skyTile,0,1};
                vkCmdSetViewport(command, 0, 1, &viewport);
                vkCmdSetScissor(command, 0, 1, &region);
                geometry(frame, s, &frame.skyProjection[i]);
            }
            vkCmdEndRendering(command);
            readTarget(skyDepth, true);

        }
        if (changed || !shadowReady || (s.shadows && std::memcmp(&cachedSun, &frame.lightProjection, sizeof(Mat4)) != 0)) {
            writeTarget(shadow, true);
            beginPass(shadowSize, {}, &shadow);
            geometry(frame, s, &frame.lightProjection);
            vkCmdEndRendering(command);
            readTarget(shadow, true);
            shadowReady = true;
            cachedSun = frame.lightProjection;
        }
        mark(1);
        writeTarget(depth,true);
        if (hasSplats) {
            beginPass(extent,{},&depth);
            geometry(frame,s,nullptr,maxLamps,splatDepth);
            vkCmdEndRendering(command);
            readTarget(depth,true);
            for (auto& a:accum) writeTarget(a);
            beginPass(extent,{accum[0].view,accum[1].view,accum[2].view,accum[3].view});
            geometry(frame,s,nullptr,maxLamps,splatOpaque);
            vkCmdEndRendering(command);
            for (auto& a:accum) readTarget(a);
            imageBarrier(command,depth.handle,VK_IMAGE_ASPECT_DEPTH_BIT,sampled,attachment,fragmentStage,readSample,
                         depthStages,VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT|VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
        }
        for (auto* a:{&direct,&indirect,&normals,&diffuse}) writeTarget(*a);
        beginPass(extent,{direct.view,indirect.view,normals.view,diffuse.view},&depth,hasSplats);
        if (hasSplats) {
            vkCmdBindPipeline(command,VK_PIPELINE_BIND_POINT_GRAPHICS,pipelines[normalizeSplats]);
            vkCmdBindDescriptorSets(command,VK_PIPELINE_BIND_POINT_GRAPHICS,pipelineLayout,0,1,&normalizeSet,0,nullptr);
            vkCmdDraw(command,3,1,0,0);
        }
        mark(2);
        geometry(frame, s);
        vkCmdEndRendering(command);
        readTarget(depth,true);
        for (auto* a:{&direct,&indirect,&normals,&diffuse}) readTarget(*a);
        mark(3);
        const VkExtent2D half{(extent.width+1)/2,(extent.height+1)/2};
        if (!historyReady) {
            for (auto& h:history) {
                writeTarget(h);
                beginPass(half,{h.view});
                vkCmdEndRendering(command);
                readTarget(h);
            }
            historyReady=true;
        }
        if (s.ssgi) {
            auto& h=history[historyIndex];
            imageBarrier(command,h.handle,VK_IMAGE_ASPECT_COLOR_BIT,sampled,attachment,fragmentStage|colorStage,
                         readSample|VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,colorStage,VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
            fullscreen(screenGI,screenSets[historyIndex],h.view,half);
            readTarget(h);
        }
        writeTarget(resolved);
        fullscreen(resolve,historyIndex?resolveHistory:resolveSet,resolved.view);
        readTarget(resolved);
        historyIndex=1-historyIndex;
        mark(4);
        // Initialize every sampled descriptor's layout even on a first debug frame.
        if (!bloomReady || (s.debug == 0 && frame.postParams.z > 0)) {
            auto size = extent;
            for (size_t i=0; i<bloomLevels.size(); ++i) {
                const auto& level = bloomLevels[i];
                size = {(size.width+1)/2,(size.height+1)/2};
                writeTarget(level);
                fullscreen(downsample,i ? bloomSets[i-1] : postSet,level.view,size);
                readTarget(level);
            }
            bloomReady = true;
        }
        imageBarrier(command, target.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, attachment,
                     colorStage, 0, colorStage, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT);
        fullscreen(post, postSet, target.view);
    }

    void finishImage(VkImage image, bool capture) {
        if (!capture) {
            imageBarrier(command, image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                         colorStage, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_NONE, 0);
            return;
        }
        if (!canCapture) throw std::runtime_error("Surface does not support screenshots");
        makeBuffer(readback, VkDeviceSize(extent.width)*extent.height*4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, hostMemory);
        imageBarrier(command, image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                     colorStage, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
        const VkBufferImageCopy copy{.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                                     .imageExtent = {extent.width, extent.height, 1}};
        vkCmdCopyImageToBuffer(command, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.handle, 1, &copy);
        imageBarrier(command, image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                     VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_2_NONE, 0);
    }

    void saveCapture(const char* file) {
        check(vkWaitForFences(device, 1, &frameDone, VK_TRUE, UINT64_MAX), "Wait for screenshot");
        const bool bgra = pipelineFormat == VK_FORMAT_B8G8R8A8_SRGB || pipelineFormat == VK_FORMAT_B8G8R8A8_UNORM;
        std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)> pixels(
            SDL_CreateSurfaceFrom(extent.width, extent.height, bgra ? SDL_PIXELFORMAT_BGRA32 : SDL_PIXELFORMAT_RGBA32,
                                  readback.mapped, extent.width*4), SDL_DestroySurface);
        if (!pixels || !SDL_SaveBMP(pixels.get(), file)) failSDL("Save screenshot");
        const auto* bytes=static_cast<const uint8_t*>(readback.mapped);
        stats.coverage=0;
        for (size_t i=0;i<size_t(extent.width)*extent.height;++i) stats.coverage+=bytes[4*i+1]>0;
        pixels.reset();
        readback.destroy(device);
    }

    bool draw(const Camera& camera, const RenderSettings& s, const char* capture) {
        check(vkWaitForFences(device, 1, &frameDone, VK_TRUE, UINT64_MAX), "Wait for previous frame");
        uint32_t index{};
        // A hidden or suspended surface is not guaranteed to make progress.
        constexpr uint64_t acquireTimeoutNs = 50'000'000;
        const auto result = vkAcquireNextImageKHR(device, swapchain, acquireTimeoutNs, acquired, VK_NULL_HANDLE, &index);
        if (result == VK_TIMEOUT || result == VK_NOT_READY) return false;
        if (result == VK_ERROR_OUT_OF_DATE_KHR) { swapchainDirty = true; return false; }
        if (result == VK_SUBOPTIMAL_KHR) swapchainDirty = true;
        else check(result, "Acquire swapchain image");
        Frame frame(camera, float(extent.width)/extent.height, bounds, s, encodeSrgb);
        frame.screen.x = float(extent.width);
        frame.screen.y = float(extent.height);
        prepareSplats(s);
        std::vector<uint8_t> visibility, modes;
        for (const auto& group:s.models.groups) {
            visibility.push_back(group.shown);
            modes.push_back(group.gaussian);
        }
        const bool changed=visibility!=cachedVisibility;
        stats.giValid=stats.giAvailable && s.models.environmentVisible() && s.shadows && s.light.matches(presets[s.preset]);
        frame.gi={stats.giValid && s.probes?s.giStrength:0.f,stats.giValid && s.reflections?s.giStrength:0.f,
                  s.ssgi?s.giStrength:0.f,float(s.preset)};
        frame.screen.z=s.splatScale;
        const HistoryKey key{s.debug,s.lod,s.splatScale,s.shadows,s.normals,s.blend,s.foliage};
        frame.screen.w=historyValid && !changed && cachedModes==modes && s.light.matches(lastLight) && lastKey==key;
        frame.previous=previous;
        cachedVisibility=std::move(visibility);
        cachedModes=std::move(modes);
        previous=frame.viewProjection;
        historyValid=s.ssgi;
        lastLight=s.light;
        lastKey=key;
        grid.build(frame,s,lights,stats);
        std::memcpy(viewBuffer.mapped, &frame, sizeof(frame));
        const auto& image = swapImages[index];
        beginCommands();
        if (timestamps) {
            uint64_t ticks[timerCount]{};
            stats.gpuMs=0;
            stats.passes={};
            if (measured && vkGetQueryPoolResults(device,timestamps,0,timerCount,sizeof(ticks),ticks,sizeof(uint64_t),VK_QUERY_RESULT_64_BIT)==VK_SUCCESS) {
                stats.gpuMs=float(ticks[timerCount-1]-ticks[0])*timestampPeriod*1e-6f;
                for (int i=0;i<timerCount-1;++i) stats.passes[i]=float(ticks[i+1]-ticks[i])*timestampPeriod*1e-6f;
            }
            vkCmdResetQueryPool(command,timestamps,0,timerCount);
            vkCmdWriteTimestamp2(command, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, timestamps, 0);
            measured = true;
        }
        recordDraws(image,frame,s,changed);
        mark(5);
        memoryStats();
        finishImage(image.image, capture != nullptr);
        check(vkResetFences(device, 1, &frameDone), "Reset frame fence");
        const VkSemaphoreSubmitInfo wait{
            .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO, .semaphore = acquired, .stageMask = colorStage,
        };
        const VkSemaphoreSubmitInfo signal{
            .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO, .semaphore = image.rendered, .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
        };
        submit(&wait, &signal, frameDone);
        const VkPresentInfoKHR present{
            .sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR, .waitSemaphoreCount = 1, .pWaitSemaphores = &image.rendered,
            .swapchainCount = 1, .pSwapchains = &swapchain, .pImageIndices = &index,
        };
        const auto presented = vkQueuePresentKHR(presentQueue, &present);
        if (capture) saveCapture(capture);
        if (presented == VK_ERROR_OUT_OF_DATE_KHR) { swapchainDirty = true; return false; }
        if (presented == VK_SUBOPTIMAL_KHR) swapchainDirty = true;
        else check(presented, "Present swapchain image");
        return true;
    }
};

Renderer::Renderer(SDL_Window* window, Scene scene, const RenderSettings& settings) : impl_(std::make_unique<Impl>()) {
    impl_->window = window;
    impl_->createInstance();
    impl_->createDevice();
    impl_->createCommands();
    auto field=std::make_unique<ProbeField>();
    impl_->stats.giAvailable=probeCache(*field,scene,settings,false);
    if (impl_->stats.giAvailable) std::cout<<"Probe cache: three presets ready\n";
    else if (settings.probes || settings.reflections)
        std::cerr<<"Warning: missing/stale probe field; falling back to sky\n";
    impl_->makeBuffer(impl_->probeBuffer,sizeof(ProbeField),VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,hostMemory);
    std::memcpy(impl_->probeBuffer.mapped,field.get(),sizeof(ProbeField));
    scene.textures.push_back(skyLut());
    impl_->upload(scene);
    impl_->sourceVertices=std::move(scene.vertices);
    impl_->sourceIndices=std::move(scene.indices);
    impl_->clouds.resize(scene.primitives.size());
    impl_->lights = std::move(scene.lights);
    impl_->primitives = std::move(scene.primitives);
    impl_->draws = std::move(scene.draws);
    impl_->bounds = scene.bounds;
    impl_->createDescriptors();
    impl_->createShaders();
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGui::GetIO().IniFilename = nullptr;
    auto& style = ImGui::GetStyle();
    style.WindowRounding = 9;
    style.FrameRounding = 4;
    style.WindowPadding = {14,12};
    style.ItemSpacing = {9,7};
    style.FontSizeBase = 16;
    style.Colors[ImGuiCol_WindowBg] = {.018f,.025f,.042f,.96f};
    style.Colors[ImGuiCol_Header] = {.045f,.15f,.20f,1};
    style.Colors[ImGuiCol_SliderGrab] = {.14f,.63f,.72f,1};
    if (!ImGui_ImplSDL3_InitForVulkan(window)) failSDL("Initialize ImGui SDL3");
}

Renderer::~Renderer() = default;
void Renderer::resize() { impl_->swapchainDirty = true; }
bool Renderer::prepare() { return impl_->prepare(); }
float Renderer::aspect() const { return static_cast<float>(impl_->extent.width) / static_cast<float>(impl_->extent.height); }
const Stats& Renderer::stats() const { return impl_->stats; }
bool Renderer::draw(const Camera& camera, const RenderSettings& settings, const char* capture) {
    return impl_->draw(camera, settings, capture);
}
