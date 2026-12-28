#include "render/vulkan_backend.h"
#include <stdexcept>

#ifdef NEON_VULKAN
#ifdef _MSC_VER
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif
#include <vulkan/vulkan.h>
#include "neon_shader.h"
#include <cstring>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <chrono>
#include <algorithm>

namespace neon::render {
namespace {
void check(VkResult result, const char* operation) {
    if (result != VK_SUCCESS)
        throw std::runtime_error(std::string(operation) + " failed (" + std::to_string(result) + ")");
}

namespace files = std::filesystem;

files::path cache_path() {
#ifdef _WIN32
    const char* base = std::getenv("LOCALAPPDATA");
#else
    const char* base = std::getenv("XDG_CACHE_HOME");
    if (!base) {
        const char* home = std::getenv("HOME");
        if (home) return files::path(home) / ".cache/neon/vulkan.bin";
    }
#endif
    return base ? files::path(base) / "neon/vulkan.bin" : files::path{};
}

std::vector<char> load_cache(const files::path& path, const VkPhysicalDeviceProperties& gpu) {
    if (path.empty()) return {};
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    const auto size = input.tellg();
    if (size < static_cast<std::streamoff>(sizeof(VkPipelineCacheHeaderVersionOne)) ||
        size > 16 * 1024 * 1024) return {};
    std::vector<char> bytes(static_cast<usize>(size));
    input.seekg(0);
    if (!input.read(bytes.data(), size)) return {};
    VkPipelineCacheHeaderVersionOne header{};
    std::memcpy(&header, bytes.data(), sizeof(header));
    if (header.headerSize != sizeof(header) || header.headerVersion != VK_PIPELINE_CACHE_HEADER_VERSION_ONE ||
        header.vendorID != gpu.vendorID || header.deviceID != gpu.deviceID ||
        std::memcmp(header.pipelineCacheUUID, gpu.pipelineCacheUUID, VK_UUID_SIZE) != 0) return {};
    return bytes;
}

void save_cache(const files::path& path, VkDevice device, VkPipelineCache cache) {
    if (path.empty()) return;
    usize size = 0;
    if (vkGetPipelineCacheData(device, cache, &size, nullptr) != VK_SUCCESS || !size ||
        size > 16 * 1024 * 1024) return;
    std::vector<char> bytes(size);
    if (vkGetPipelineCacheData(device, cache, &size, bytes.data()) != VK_SUCCESS) return;
    std::error_code error;
    files::create_directories(path.parent_path(), error);
    if (error) return;
    auto temporary = path;
    temporary += std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".tmp";
    std::ofstream output(temporary, std::ios::binary);
    output.write(bytes.data(), static_cast<std::streamsize>(size));
    output.close();
    if (output) files::rename(temporary, path, error);
    if (!output || error) files::remove(temporary, error);
}

struct Instance {
    VkInstance instance{};
    ~Instance() { if (instance) vkDestroyInstance(instance, nullptr); }
};

struct Context {
    VkDevice device{};
    VkBuffer buffers[2]{};
    VkDeviceMemory memory[2]{};
    bool coherent[2]{};
    VkDescriptorSetLayout bindings{};
    VkDescriptorPool pool{};
    VkShaderModule shader{};
    VkPipelineLayout layout{};
    VkPipeline pipeline{};
    VkPipelineCache cache{};
    VkCommandPool commands{};

    ~Context() {
        if (device) {
            vkDestroyCommandPool(device, commands, nullptr);
            vkDestroyPipeline(device, pipeline, nullptr);
            vkDestroyPipelineCache(device, cache, nullptr);
            vkDestroyPipelineLayout(device, layout, nullptr);
            vkDestroyShaderModule(device, shader, nullptr);
            vkDestroyDescriptorPool(device, pool, nullptr);
            vkDestroyDescriptorSetLayout(device, bindings, nullptr);
            for (int i = 0; i < 2; ++i) {
                vkDestroyBuffer(device, buffers[i], nullptr);
                vkFreeMemory(device, memory[i], nullptr);
            }
            vkDestroyDevice(device, nullptr);
        }
    }

    void allocate(int index, VkDeviceSize size, const VkPhysicalDeviceMemoryProperties& properties) {
        VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        info.size = size;
        info.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
        check(vkCreateBuffer(device, &info, nullptr, &buffers[index]), "buffer creation");
        VkMemoryRequirements requirements{};
        vkGetBufferMemoryRequirements(device, buffers[index], &requirements);
        for (bool preferCoherent : {true, false}) {
            for (u32 i = 0; i < properties.memoryTypeCount; ++i) {
                const auto flags = properties.memoryTypes[i].propertyFlags;
                const bool isCoherent = (flags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) != 0;
                if (!(requirements.memoryTypeBits & (1u << i)) ||
                    !(flags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) || isCoherent != preferCoherent) continue;
                VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
                allocation.allocationSize = requirements.size;
                allocation.memoryTypeIndex = i;
                VkDeviceMemory block{};
                const auto result = vkAllocateMemory(device, &allocation, nullptr, &block);
                if (result == VK_ERROR_OUT_OF_DEVICE_MEMORY) continue;
                check(result, "memory allocation");
                memory[index] = block;
                coherent[index] = isCoherent;
                check(vkBindBufferMemory(device, buffers[index], block, 0), "buffer binding");
                return;
            }
        }
        throw std::runtime_error("No suitable host-visible Vulkan memory available");
    }

    void sync(int index, bool upload) {
        if (coherent[index]) return;
        VkMappedMemoryRange range{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE};
        range.memory = memory[index];
        range.size = VK_WHOLE_SIZE;
        if (upload) check(vkFlushMappedMemoryRanges(device, 1, &range), "scene flush");
        else check(vkInvalidateMappedMemoryRanges(device, 1, &range), "image invalidate");
    }
};

struct Adapter {
    VkPhysicalDevice gpu;
    VkPhysicalDeviceProperties properties;
    u32 family;
};

std::vector<Adapter> adapters(Instance& ctx, const VkDeviceSize* sizes, const Framebuffer& frame) {
#ifdef _MSC_VER
    // The delay import is first touched by vkCreateInstance. Check the system
    // loader before then so a missing or 1.0-only loader can use CPU fallback.
    static const HMODULE loader = LoadLibraryExW(L"vulkan-1.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!loader || !GetProcAddress(loader, "vkCmdDispatchBase"))
        throw std::runtime_error("Vulkan 1.1 system loader unavailable");
#endif
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pApplicationName = "NEON";
    app.apiVersion = VK_API_VERSION_1_1;
    VkInstanceCreateInfo instance{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    instance.pApplicationInfo = &app;
    check(vkCreateInstance(&instance, nullptr, &ctx.instance), "Vulkan instance");
    u32 count = 0;
    check(vkEnumeratePhysicalDevices(ctx.instance, &count, nullptr), "GPU enumeration");
    std::vector<VkPhysicalDevice> devices(count);
    check(vkEnumeratePhysicalDevices(ctx.instance, &count, devices.data()), "GPU enumeration");
    std::vector<Adapter> available;
    for (auto gpu : devices) {
        VkPhysicalDeviceProperties candidate{};
        vkGetPhysicalDeviceProperties(gpu, &candidate);
        if (candidate.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU || candidate.apiVersion < VK_API_VERSION_1_1) continue;
        const auto& limits = candidate.limits;
        if (sizes[0] > limits.maxStorageBufferRange || sizes[1] > limits.maxStorageBufferRange ||
            (frame.width+7)/8 > limits.maxComputeWorkGroupCount[0] ||
            (frame.height+7)/8 > limits.maxComputeWorkGroupCount[1]) continue;
        u32 queues = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(gpu, &queues, nullptr);
        std::vector<VkQueueFamilyProperties> families(queues);
        vkGetPhysicalDeviceQueueFamilyProperties(gpu, &queues, families.data());
        for (u32 i = 0; i < queues; ++i) {
            if (!families[i].queueCount || !(families[i].queueFlags & VK_QUEUE_COMPUTE_BIT)) continue;
            available.push_back({gpu,candidate,i});
            break;
        }
    }
    std::stable_partition(available.begin(), available.end(), [](const Adapter& a) {
        return a.properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU;
    });
    return available;
}

void render_on(const Adapter& adapter, const VkDeviceSize* sizes, const std::vector<math::Vec4>& scene,
               const VulkanCamera& camera, Framebuffer& frame) {
    Context ctx;
    const auto& [selected, properties, family] = adapter;
    const float priority = 1;
    VkDeviceQueueCreateInfo queueInfo{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    queueInfo.queueFamilyIndex = family;
    queueInfo.queueCount = 1;
    queueInfo.pQueuePriorities = &priority;
    VkDeviceCreateInfo device{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    device.queueCreateInfoCount = 1;
    device.pQueueCreateInfos = &queueInfo;
    check(vkCreateDevice(selected, &device, nullptr, &ctx.device), "Vulkan device");
    VkQueue queue{};
    vkGetDeviceQueue(ctx.device, family, 0, &queue);
    VkPhysicalDeviceMemoryProperties memory{};
    vkGetPhysicalDeviceMemoryProperties(selected, &memory);
    VkDescriptorSetLayoutBinding bindings[2]{};
    for (u32 i = 0; i < 2; ++i) {
        if (sizes[i] > properties.limits.maxStorageBufferRange) throw std::runtime_error("Vulkan buffer too large");
        ctx.allocate(i, sizes[i], memory);
        bindings[i] = {i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    }
    void* mapped{};
    check(vkMapMemory(ctx.device, ctx.memory[0], 0, VK_WHOLE_SIZE, 0, &mapped), "scene mapping");
    std::memcpy(mapped, scene.data(), sizes[0]);
    ctx.sync(0,true);
    vkUnmapMemory(ctx.device, ctx.memory[0]);
    VkDescriptorSetLayoutCreateInfo bindingInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    bindingInfo.bindingCount = 2;
    bindingInfo.pBindings = bindings;
    check(vkCreateDescriptorSetLayout(ctx.device, &bindingInfo, nullptr, &ctx.bindings), "descriptor layout");
    VkDescriptorPoolSize poolSize{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2};
    VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pool.maxSets = 1;
    pool.poolSizeCount = 1;
    pool.pPoolSizes = &poolSize;
    check(vkCreateDescriptorPool(ctx.device, &pool, nullptr, &ctx.pool), "descriptor pool");
    VkDescriptorSetAllocateInfo setInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    setInfo.descriptorPool = ctx.pool;
    setInfo.descriptorSetCount = 1;
    setInfo.pSetLayouts = &ctx.bindings;
    VkDescriptorSet set{};
    check(vkAllocateDescriptorSets(ctx.device, &setInfo, &set), "descriptor set");
    VkDescriptorBufferInfo buffers[2]{};
    VkWriteDescriptorSet writes[2]{};
    for (u32 i = 0; i < 2; ++i) {
        buffers[i] = {ctx.buffers[i], 0, sizes[i]};
        writes[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        writes[i].dstSet = set;
        writes[i].dstBinding = i;
        writes[i].descriptorCount = 1;
        writes[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        writes[i].pBufferInfo = &buffers[i];
    }
    vkUpdateDescriptorSets(ctx.device, 2, writes, 0, nullptr);
    VkShaderModuleCreateInfo shader{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    shader.codeSize = sizeof(neon_shader);
    shader.pCode = neon_shader;
    check(vkCreateShaderModule(ctx.device, &shader, nullptr, &ctx.shader), "shader module");
    VkPushConstantRange constants{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(camera)};
    VkPipelineLayoutCreateInfo layout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layout.setLayoutCount = 1;
    layout.pSetLayouts = &ctx.bindings;
    layout.pushConstantRangeCount = 1;
    layout.pPushConstantRanges = &constants;
    check(vkCreatePipelineLayout(ctx.device, &layout, nullptr, &ctx.layout), "pipeline layout");
    VkComputePipelineCreateInfo pipeline{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    pipeline.layout = ctx.layout;
    pipeline.flags = VK_PIPELINE_CREATE_DISPATCH_BASE_BIT;
    pipeline.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
    pipeline.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    pipeline.stage.module = ctx.shader;
    pipeline.stage.pName = "main";
    const auto path = cache_path();
    const auto initial = load_cache(path, properties);
    VkPipelineCacheCreateInfo cacheInfo{VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
    cacheInfo.initialDataSize = initial.size();
    cacheInfo.pInitialData = initial.empty() ? nullptr : initial.data();
    if (vkCreatePipelineCache(ctx.device, &cacheInfo, nullptr, &ctx.cache) != VK_SUCCESS) {
        cacheInfo.initialDataSize = 0;
        cacheInfo.pInitialData = nullptr;
        check(vkCreatePipelineCache(ctx.device, &cacheInfo, nullptr, &ctx.cache), "pipeline cache");
    }
    check(vkCreateComputePipelines(ctx.device, ctx.cache, 1, &pipeline, nullptr, &ctx.pipeline), "compute pipeline");
    save_cache(path, ctx.device, ctx.cache);
    VkCommandPoolCreateInfo commands{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    commands.queueFamilyIndex = family;
    commands.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    check(vkCreateCommandPool(ctx.device, &commands, nullptr, &ctx.commands), "command pool");
    VkCommandBufferAllocateInfo allocation{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    allocation.commandPool = ctx.commands;
    allocation.commandBufferCount = 1;
    VkCommandBuffer cmd{};
    check(vkAllocateCommandBuffers(ctx.device, &allocation, &cmd), "command buffer");
    // Bound each submission on slower adapters. DispatchBase keeps coordinates global.
    const u32 rows = (frame.height+7)/8;
    const u32 columns = (frame.width+7)/8;
    const u32 groupBudget = std::max(1u, 1024u/static_cast<u32>(camera.horizon.w));
    const u32 tileWidth = std::min(columns,groupBudget);
    const u32 tileHeight = groupBudget/tileWidth;
    auto submit = [&](const VulkanCamera& pass, u32 x, u32 y, u32 width, u32 height, bool resolve) {
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        check(vkBeginCommandBuffer(cmd, &begin), "command recording");
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, ctx.pipeline);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, ctx.layout, 0, 1, &set, 0, nullptr);
        vkCmdPushConstants(cmd, ctx.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pass), &pass);
        VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        if (resolve) {
            barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                 0, 1, &barrier, 0, nullptr, 0, nullptr);
        }
        vkCmdDispatchBase(cmd, x, y, 0, width, height, 1);
        barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                             0, 1, &barrier, 0, nullptr, 0, nullptr);
        check(vkEndCommandBuffer(cmd), "command completion");
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &cmd;
        check(vkQueueSubmit(queue, 1, &submit, nullptr), "GPU submission");
        check(vkQueueWaitIdle(queue), "GPU completion");
    };
    for (u32 y=0; y<rows; y+=tileHeight)
        for (u32 x=0; x<columns; x+=tileWidth)
            submit(camera,x,y,std::min(tileWidth,columns-x),std::min(tileHeight,rows-y),false);
    if (sizes[1] > frame.pixels.size()) {
        VulkanCamera filter = camera;
        filter.horizon.w = 0; // Zero sample count selects the diffuse resolve pass.
        submit(filter,0,0,columns,rows,true);
    }
    check(vkMapMemory(ctx.device, ctx.memory[1], 0, VK_WHOLE_SIZE, 0, &mapped), "image mapping");
    ctx.sync(1,false);
    std::memcpy(frame.pixels.data(), mapped, frame.pixels.size());
    vkUnmapMemory(ctx.device, ctx.memory[1]);
}
}

void dispatch_vulkan(const std::vector<math::Vec4>& scene, const VulkanCamera& camera,
                     Framebuffer& frame, std::string& device_name) {
    Instance instance;
    const bool filter = scene.at(camera.dimensions[2]-2*camera.dimensions[3]-2).w > 0;
    // One RGBA8 output and six packed lighting/geometry words for the resolve pass.
    const VkDeviceSize sizes[] = {scene.size()*sizeof(math::Vec4), frame.pixels.size()*(filter ? 7u : 1u)};
    std::string failures;
    for (const auto& adapter : adapters(instance,sizes,frame)) {
        try {
            render_on(adapter,sizes,scene,camera,frame);
            device_name = adapter.properties.deviceName;
            return;
        } catch (const std::runtime_error& error) {
            failures += std::string(adapter.properties.deviceName) + ": " + error.what() + " ";
        }
    }
    throw std::runtime_error(failures.empty() ? "No compatible Vulkan 1.1 compute GPU" : failures);
}
}
#else
namespace neon::render {
void dispatch_vulkan(const std::vector<math::Vec4>&, const VulkanCamera&, Framebuffer&, std::string&) {
    throw std::runtime_error("Vulkan unavailable in this build. Configure with Vulkan headers, loader and glslang.");
}
}
#endif
