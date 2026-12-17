#include "renderer.hpp"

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

    void destroy(VkDevice device) {
        if (view) vkDestroyImageView(device, view, nullptr);
        if (handle) vkDestroyImage(device, handle, nullptr);
        if (memory) vkFreeMemory(device, memory, nullptr);
        *this = {};
    }
};

struct GpuTexture {
    Image image;
    VkSampler sampler{};
    VkDescriptorSet descriptor{};
};

struct SwapImage {
    VkImage image{};
    VkImageView view{};
    VkSemaphore rendered{}; // Reuse only when this image is acquired again.
};

struct Push {
    Mat4 model;
    Vec4 baseColor;
    uint32_t flags;
    float alphaCutoff;
};
static_assert(sizeof(Mat4) == 64 && offsetof(Push, baseColor) == 64 && offsetof(Push, flags) == 80 &&
              offsetof(Push, alphaCutoff) == 84);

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
        .image = image, .subresourceRange = {aspect, 0, 1, 0, 1},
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
    uint32_t maxTextureSize{};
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
    VkShaderModule vertexShader{}, fragmentShader{};
    std::array<VkPipeline, 4> pipelines{};
    VkFormat pipelineFormat{VK_FORMAT_UNDEFINED};
    Buffer vertexBuffer, indexBuffer, viewBuffer, staging;
    std::vector<GpuTexture> textures;
    std::vector<Primitive> primitives;
    std::vector<Draw> draws;

    VkSwapchainKHR swapchain{};
    std::vector<SwapImage> swapImages;
    VkExtent2D extent{};
    VkFormat depthFormat{};
    Image depth;
    bool depthInitialized{};
    bool swapchainDirty{true};
    bool encodeSrgb{}, canCapture{};
    Buffer readback;

    ~Impl() {
        if (device) {
            (void)vkDeviceWaitIdle(device);
            destroySwapchain();
            destroyPipelines();
            if (vertexShader) vkDestroyShaderModule(device, vertexShader, nullptr);
            if (fragmentShader) vkDestroyShaderModule(device, fragmentShader, nullptr);
            if (pipelineLayout) vkDestroyPipelineLayout(device, pipelineLayout, nullptr);
            if (descriptorPool) vkDestroyDescriptorPool(device, descriptorPool, nullptr);
            if (descriptorLayout) vkDestroyDescriptorSetLayout(device, descriptorLayout, nullptr);
            for (auto& texture : textures) {
                if (texture.sampler) vkDestroySampler(device, texture.sampler, nullptr);
                texture.image.destroy(device);
            }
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
                if (props.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) { candidateDepth = format; break; }
            }
            if (candidateDepth == VK_FORMAT_UNDEFINED) continue;
            const int score = properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ? 2 :
                              properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU ? 0 : 1;
            if (score <= best) continue;
            best = score;
            gpu = physical;
            chosen = properties;
            families = *queues;
            depthFormat = candidateDepth;
        }
        if (!gpu) throw std::runtime_error("No Vulkan 1.4 device supports graphics and presentation on this SDL window");
        vkGetPhysicalDeviceMemoryProperties(gpu, &memoryProperties);
        maxTextureSize = chosen.limits.maxImageDimension2D;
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
        const char* extension = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
        const VkDeviceCreateInfo info{
            .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = &f13,
            .queueCreateInfoCount = families.graphics == families.present ? 1u : 2u, .pQueueCreateInfos = queueInfos.data(),
            .enabledExtensionCount = 1, .ppEnabledExtensionNames = &extension,
        };
        check(vkCreateDevice(gpu, &info, nullptr, &device), "Create Vulkan device");
        vkGetDeviceQueue(device, families.graphics, 0, &graphicsQueue);
        vkGetDeviceQueue(device, families.present, 0, &presentQueue);
        const auto version = chosen.apiVersion;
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
        allocate(req, memoryFlags, buffer.memory);
        check(vkBindBufferMemory(device, buffer.handle, buffer.memory, 0), "Bind buffer memory");
        if (memoryFlags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT)
            check(vkMapMemory(device, buffer.memory, 0, whole, 0, &buffer.mapped), "Map buffer memory");
    }

    void makeView(VkImage image, VkFormat format, VkImageAspectFlags aspect, VkImageView& view) const {
        const VkImageViewCreateInfo info{
            .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = image, .viewType = VK_IMAGE_VIEW_TYPE_2D,
            .format = format, .subresourceRange = {aspect, 0, 1, 0, 1},
        };
        check(vkCreateImageView(device, &info, nullptr, &view), "Create Vulkan image view");
    }

    void makeImage(Image& image, VkExtent2D size, VkFormat format, VkImageUsageFlags usage, VkImageAspectFlags aspect) const {
        const VkImageCreateInfo info{
            .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = format,
            .extent = {size.width, size.height, 1}, .mipLevels = 1, .arrayLayers = 1,
            .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = usage,
            .sharingMode = VK_SHARING_MODE_EXCLUSIVE, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        };
        check(vkCreateImage(device, &info, nullptr, &image.handle), "Create Vulkan image");
        VkMemoryRequirements req{};
        vkGetImageMemoryRequirements(device, image.handle, &req);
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

    void upload(const Scene& scene) {
        const VkDeviceSize vertexSize = scene.vertices.size() * sizeof(Vertex);
        const VkDeviceSize indexSize = scene.indices.size() * sizeof(uint32_t);
        VkDeviceSize total = vertexSize + indexSize;
        for (const auto& texture : scene.textures) {
            if (texture.width > maxTextureSize || texture.height > maxTextureSize)
                throw std::runtime_error("Texture exceeds the device's maximum 2D image size");
            total += texture.rgba.size();
        }
        // Bound the temporary upload memory independently of the scene size.
        constexpr VkDeviceSize stagingLimit = 64ull * 1024 * 1024;
        const auto capacity = std::min(total, stagingLimit);
        makeBuffer(staging, capacity, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, hostMemory);
        makeBuffer(vertexBuffer, vertexSize, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, gpuMemory);
        makeBuffer(indexBuffer, indexSize, VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, gpuMemory);
        makeBuffer(viewBuffer, sizeof(Mat4), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, hostMemory);
        auto* bytes = static_cast<std::byte*>(staging.mapped);
        VkDeviceSize used{};
        auto finishBatch = [&] {
            submit(nullptr, nullptr, VK_NULL_HANDLE);
            check(vkQueueWaitIdle(graphicsQueue), "Wait for scene upload batch");
            used = 0;
        };
        auto stage = [&](const void* src, VkDeviceSize size) {
            if (size > capacity - used) {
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
        uploadBuffer(vertexBuffer.handle, scene.vertices.data(), vertexSize);
        uploadBuffer(indexBuffer.handle, scene.indices.data(), indexSize);
        const VkMemoryBarrier2 geometry{
            .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, .srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
            .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT, .dstStageMask = VK_PIPELINE_STAGE_2_VERTEX_INPUT_BIT,
            .dstAccessMask = VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_2_INDEX_READ_BIT,
        };
        const VkDependencyInfo dep{.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &geometry};
        vkCmdPipelineBarrier2(command, &dep);

        textures.resize(scene.textures.size());
        for (size_t i = 0; i < textures.size(); ++i) {
            const auto& source = scene.textures[i];
            auto& texture = textures[i];
            makeImage(texture.image, {source.width, source.height}, VK_FORMAT_R8G8B8A8_SRGB,
                      VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
            imageBarrier(command, texture.image.handle, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_2_NONE, 0,
                         VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
            const VkDeviceSize rowBytes = VkDeviceSize(source.width) * 4;
            const auto rowsPerCopy = static_cast<uint32_t>(std::min<VkDeviceSize>(source.height, capacity / rowBytes));
            if (!rowsPerCopy) throw std::runtime_error("Texture row exceeds staging buffer capacity");
            for (uint32_t row = 0; row < source.height;) {
                const auto rows = std::min(rowsPerCopy, source.height - row);
                const VkBufferImageCopy copy{
                    .bufferOffset = stage(source.rgba.data() + row * rowBytes, rows * rowBytes),
                    .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                    .imageOffset = {0, static_cast<int32_t>(row), 0}, .imageExtent = {source.width, rows, 1},
                };
                vkCmdCopyBufferToImage(command, staging.handle, texture.image.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
                row += rows;
            }
            imageBarrier(command, texture.image.handle, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                         VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                         VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
            const VkSamplerCreateInfo sampler{
                .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
                .magFilter = source.linearMag ? VK_FILTER_LINEAR : VK_FILTER_NEAREST,
                .minFilter = source.linearMin ? VK_FILTER_LINEAR : VK_FILTER_NEAREST,
                .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST, .addressModeU = address(source.wrapU),
                .addressModeV = address(source.wrapV), .addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT,
                // There is only level zero. Clamp to a small positive value
                // so Vulkan can still distinguish minification/magnification.
                .maxLod = 0.25f,
            };
            check(vkCreateSampler(device, &sampler, nullptr, &texture.sampler), "Create texture sampler");
        }
        finishBatch();
        staging.destroy(device);
    }

    void createDescriptors() {
        const std::array bindings{
            VkDescriptorSetLayoutBinding{0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT, nullptr},
            VkDescriptorSetLayoutBinding{1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        };
        const VkDescriptorSetLayoutCreateInfo layout{
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
            .bindingCount = static_cast<uint32_t>(bindings.size()), .pBindings = bindings.data(),
        };
        check(vkCreateDescriptorSetLayout(device, &layout, nullptr, &descriptorLayout), "Create descriptor set layout");
        const auto count = static_cast<uint32_t>(textures.size());
        const std::array sizes{VkDescriptorPoolSize{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, count},
                               VkDescriptorPoolSize{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, count}};
        const VkDescriptorPoolCreateInfo pool{
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = count,
            .poolSizeCount = static_cast<uint32_t>(sizes.size()), .pPoolSizes = sizes.data(),
        };
        check(vkCreateDescriptorPool(device, &pool, nullptr, &descriptorPool), "Create descriptor pool");
        std::vector<VkDescriptorSetLayout> layouts(count, descriptorLayout);
        std::vector<VkDescriptorSet> descriptors(count);
        const VkDescriptorSetAllocateInfo alloc{
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = descriptorPool,
            .descriptorSetCount = count, .pSetLayouts = layouts.data(),
        };
        check(vkAllocateDescriptorSets(device, &alloc, descriptors.data()), "Allocate scene descriptor sets");
        const VkDescriptorBufferInfo view{viewBuffer.handle, 0, sizeof(Mat4)};
        for (size_t i = 0; i < textures.size(); ++i) {
            auto& texture = textures[i];
            texture.descriptor = descriptors[i];
            const VkDescriptorImageInfo image{texture.sampler, texture.image.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            const std::array writes{
                VkWriteDescriptorSet{.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = texture.descriptor,
                    .dstBinding = 0, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, .pBufferInfo = &view},
                VkWriteDescriptorSet{.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = texture.descriptor,
                    .dstBinding = 1, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &image},
            };
            vkUpdateDescriptorSets(device, static_cast<uint32_t>(writes.size()), writes.data(), 0, nullptr);
        }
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
        module("scene.vert.spv", vertexShader);
        module("scene.frag.spv", fragmentShader);
    }

    void destroyPipelines() {
        for (auto& pipeline : pipelines) {
            if (pipeline) vkDestroyPipeline(device, pipeline, nullptr);
            pipeline = VK_NULL_HANDLE;
        }
    }

    void createPipelines(VkFormat format) {
        const std::array stages{
            VkPipelineShaderStageCreateInfo{.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vertexShader, .pName = "main"},
            VkPipelineShaderStageCreateInfo{.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fragmentShader, .pName = "main"},
        };
        const VkVertexInputBindingDescription binding{0, sizeof(Vertex), VK_VERTEX_INPUT_RATE_VERTEX};
        const std::array attributes{
            VkVertexInputAttributeDescription{0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex, position)},
            VkVertexInputAttributeDescription{1, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex, normal)},
            VkVertexInputAttributeDescription{2, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(Vertex, uv)},
            VkVertexInputAttributeDescription{3, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(Vertex, color)},
        };
        const VkPipelineVertexInputStateCreateInfo vertexInput{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
            .vertexBindingDescriptionCount = 1, .pVertexBindingDescriptions = &binding,
            .vertexAttributeDescriptionCount = static_cast<uint32_t>(attributes.size()), .pVertexAttributeDescriptions = attributes.data(),
        };
        const VkPipelineInputAssemblyStateCreateInfo assembly{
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
        const VkPipelineDepthStencilStateCreateInfo depthState{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
            .depthTestEnable = VK_TRUE, .depthWriteEnable = VK_TRUE, .depthCompareOp = VK_COMPARE_OP_LESS,
        };
        const VkPipelineColorBlendAttachmentState color{
            .colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
        };
        const VkPipelineColorBlendStateCreateInfo blend{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 1, .pAttachments = &color,
        };
        const std::array dynamicStates{VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
        const VkPipelineDynamicStateCreateInfo dynamic{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
            .dynamicStateCount = static_cast<uint32_t>(dynamicStates.size()), .pDynamicStates = dynamicStates.data(),
        };
        const VkPipelineRenderingCreateInfo rendering{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO, .colorAttachmentCount = 1,
            .pColorAttachmentFormats = &format, .depthAttachmentFormat = depthFormat,
        };
        const VkGraphicsPipelineCreateInfo info{
            .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .pNext = &rendering,
            .stageCount = static_cast<uint32_t>(stages.size()), .pStages = stages.data(), .pVertexInputState = &vertexInput,
            .pInputAssemblyState = &assembly, .pViewportState = &viewport, .pRasterizationState = &raster,
            .pMultisampleState = &samples, .pDepthStencilState = &depthState, .pColorBlendState = &blend,
            .pDynamicState = &dynamic, .layout = pipelineLayout,
        };
        for (size_t i = 0; i < pipelines.size(); ++i) {
            raster.cullMode = i & 1 ? VK_CULL_MODE_NONE : VK_CULL_MODE_BACK_BIT;
            raster.frontFace = i & 2 ? VK_FRONT_FACE_CLOCKWISE : VK_FRONT_FACE_COUNTER_CLOCKWISE;
            check(vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &info, nullptr, &pipelines[i]), "Create scene pipeline");
        }
        pipelineFormat = format;
    }

    void destroySwapchain() {
        depth.destroy(device);
        for (const auto& image : swapImages) {
            if (image.view) vkDestroyImageView(device, image.view, nullptr);
            if (image.rendered) vkDestroySemaphore(device, image.rendered, nullptr);
        }
        swapImages.clear();
        if (swapchain) vkDestroySwapchainKHR(device, swapchain, nullptr);
        swapchain = VK_NULL_HANDLE;
        depthInitialized = false;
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
        makeImage(depth, size, depthFormat, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, VK_IMAGE_ASPECT_DEPTH_BIT);
        if (pipelineFormat != format->format) {
            destroyPipelines();
            createPipelines(format->format);
        }
        extent = size;
        std::cout << "Framebuffer: " << size.width << 'x' << size.height << std::endl;
        encodeSrgb = format->format == VK_FORMAT_B8G8R8A8_UNORM || format->format == VK_FORMAT_R8G8B8A8_UNORM;
        swapchainDirty = false;
        return true;
    }

    void recordDraws(const SwapImage& target) {
        imageBarrier(command, target.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL,
                     colorStage, 0, colorStage, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
        imageBarrier(command, depth.handle, VK_IMAGE_ASPECT_DEPTH_BIT,
                     depthInitialized ? VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL,
                     depthInitialized ? depthStages : VK_PIPELINE_STAGE_2_NONE,
                     depthInitialized ? VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT : 0,
                     depthStages, VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
        depthInitialized = true;
        const VkRect2D area{{0, 0}, extent};
        const VkClearValue clear = encodeSrgb ? VkClearValue{.color = {.float32 = {0.133f, 0.157f, 0.203f, 1}}} :
                                                VkClearValue{.color = {.float32 = {0.016f, 0.021f, 0.034f, 1}}};
        const VkRenderingAttachmentInfo color{
            .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = target.view,
            .imageLayout = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL, .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
            .storeOp = VK_ATTACHMENT_STORE_OP_STORE, .clearValue = clear,
        };
        const VkRenderingAttachmentInfo depthAttachment{
            .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = depth.view,
            .imageLayout = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL, .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
            .storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE, .clearValue = {.depthStencil = {1.0f, 0}},
        };
        const VkRenderingInfo rendering{
            .sType = VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea = area, .layerCount = 1,
            .colorAttachmentCount = 1, .pColorAttachments = &color, .pDepthAttachment = &depthAttachment,
        };
        vkCmdBeginRendering(command, &rendering);
        const VkViewport viewport{0, 0, static_cast<float>(extent.width), static_cast<float>(extent.height), 0, 1};
        vkCmdSetViewport(command, 0, 1, &viewport);
        vkCmdSetScissor(command, 0, 1, &area);
        const VkDeviceSize zero{};
        vkCmdBindVertexBuffers(command, 0, 1, &vertexBuffer.handle, &zero);
        vkCmdBindIndexBuffer(command, indexBuffer.handle, 0, VK_INDEX_TYPE_UINT32);
        VkPipeline boundPipeline{};
        VkDescriptorSet boundTexture{};
        for (const auto& draw : draws) {
            const auto& primitive = primitives[draw.primitive];
            const auto& material = primitive.material;
            const auto pipeline = pipelines[(material.doubleSided ? 1 : 0) | (draw.mirrored ? 2 : 0)];
            if (boundPipeline != pipeline) {
                vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
                boundPipeline = pipeline;
            }
            const auto descriptor = textures[material.texture].descriptor;
            if (boundTexture != descriptor) {
                vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout, 0, 1, &descriptor, 0, nullptr);
                boundTexture = descriptor;
            }
            const Push push{draw.world, material.baseColor,
                            (material.unlit ? 1u : 0u) | (encodeSrgb ? 2u : 0u) | (draw.mirrored ? 4u : 0u),
                            material.alphaCutoff};
            vkCmdPushConstants(command, pipelineLayout, vertAndFrag, 0, sizeof(Push), &push);
            vkCmdDrawIndexed(command, primitive.indexCount, 1, primitive.firstIndex, primitive.vertexOffset, 0);
        }
        vkCmdEndRendering(command);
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
        pixels.reset();
        readback.destroy(device);
    }

    bool draw(const Mat4& viewProjection, const char* capture) {
        check(vkWaitForFences(device, 1, &frameDone, VK_TRUE, UINT64_MAX), "Wait for previous frame");
        uint32_t index{};
        // A hidden or suspended surface is not guaranteed to make progress.
        constexpr uint64_t acquireTimeoutNs = 50'000'000;
        const auto result = vkAcquireNextImageKHR(device, swapchain, acquireTimeoutNs, acquired, VK_NULL_HANDLE, &index);
        if (result == VK_TIMEOUT || result == VK_NOT_READY) return false;
        if (result == VK_ERROR_OUT_OF_DATE_KHR) { swapchainDirty = true; return false; }
        if (result == VK_SUBOPTIMAL_KHR) swapchainDirty = true;
        else check(result, "Acquire swapchain image");
        std::memcpy(viewBuffer.mapped, &viewProjection, sizeof(viewProjection));
        const auto& image = swapImages[index];
        beginCommands();
        recordDraws(image);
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

Renderer::Renderer(SDL_Window* window, Scene scene) : impl_(std::make_unique<Impl>()) {
    impl_->window = window;
    impl_->createInstance();
    impl_->createDevice();
    impl_->createCommands();
    impl_->upload(scene);
    impl_->createDescriptors();
    impl_->createShaders();
    impl_->primitives = std::move(scene.primitives);
    impl_->draws = std::move(scene.draws);
}

Renderer::~Renderer() = default;
void Renderer::resize() { impl_->swapchainDirty = true; }
bool Renderer::prepare() { return impl_->prepare(); }
float Renderer::aspect() const { return static_cast<float>(impl_->extent.width) / static_cast<float>(impl_->extent.height); }
bool Renderer::draw(const Mat4& viewProjection, const char* capture) { return impl_->draw(viewProjection, capture); }
