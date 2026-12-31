// Offline ABI client for the profiler. The fake loader passes real Vulkan
// structures and downstream function pointers. No ICD or display is used.
// Run with tests/vulkan-samples.sh in a private working directory.
#include <vulkan/vk_layer.h>
#include <cassert>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#ifdef __APPLE__
// Adapt the Linux-only private registry, idle lookup and atomic imports for
// the single-threaded macOS ABI fixture. No driver thread or GPU involved.
#include <cstdint>
extern "C" {
alignas(64) uint64_t db_registry[16]{};
uint64_t db_idle_lookup(uint64_t, uint32_t, uint64_t);
uint64_t db_idle_target(uint64_t h, uint32_t o, uint64_t group) { return db_idle_lookup(h, o, group); }
uint64_t db_atomic_load(uint64_t* p, int) asm("___atomic_load_8");
uint64_t db_atomic_load(uint64_t* p, int) { return __atomic_load_n(p, __ATOMIC_ACQUIRE); }
void db_atomic_store(uint64_t* p, uint64_t x, int) asm("___atomic_store_8");
void db_atomic_store(uint64_t* p, uint64_t x, int) { __atomic_store_n(p, x, __ATOMIC_RELEASE); }
uint32_t db_atomic_add(uint32_t* p, uint32_t x, int) asm("___atomic_fetch_add_4");
uint32_t db_atomic_add(uint32_t* p, uint32_t x, int) { return __atomic_fetch_add(p, x, __ATOMIC_RELAXED); }
uint32_t db_atomic_exchange(uint32_t* p, uint32_t x, int) asm("___atomic_exchange_4");
uint32_t db_atomic_exchange(uint32_t* p, uint32_t x, int) { return __atomic_exchange_n(p, x, __ATOMIC_RELAXED); }
}
#endif

static_assert(offsetof(VkGraphicsPipelineCreateInfo, pMultisampleState) == 72);
static_assert(offsetof(VkGraphicsPipelineCreateInfo, pDynamicState) == 96);
static_assert(offsetof(VkPipelineDynamicStateCreateInfo, dynamicStateCount) == 20);
static_assert(offsetof(VkPipelineDynamicStateCreateInfo, pDynamicStates) == 24);
static_assert(offsetof(VkGraphicsPipelineLibraryCreateInfoEXT, flags) == 16);
static_assert(offsetof(VkPipelineLibraryCreateInfoKHR, pLibraries) == 24);
static_assert(VK_DYNAMIC_STATE_RASTERIZATION_SAMPLES_EXT == 1000455005);
static_assert(sizeof(VkGraphicsPipelineCreateInfo) == 144);
static_assert(sizeof(VkPipelineMultisampleStateCreateInfo) == 48);

static uint64_t instances[] = {101, 101}, devices[] = {202, 202, 202, 202};
static auto instance = reinterpret_cast<VkInstance>(instances);
static auto gpu = reinterpret_cast<VkPhysicalDevice>(instances + 1);
static auto device = reinterpret_cast<VkDevice>(devices);
static auto queue = reinterpret_cast<VkQueue>(devices + 1);
static auto cmd = reinterpret_cast<VkCommandBuffer>(devices + 2);
static auto secondary = reinterpret_cast<VkCommandBuffer>(devices + 3);
static uintptr_t next_serial = 30;
static unsigned executes, draws;
static bool eds = true;
static std::vector<unsigned> setters;
static std::vector<unsigned> timestamps;

static VkResult CreateInstance(const VkInstanceCreateInfo*, const VkAllocationCallbacks*, VkInstance* out) {
    *out = instance;
    return VK_SUCCESS;
}
static void DestroyInstance(VkInstance, const VkAllocationCallbacks*) {}
static VkResult CreateDevice(VkPhysicalDevice, const VkDeviceCreateInfo*, const VkAllocationCallbacks*, VkDevice* out) {
    *out = device;
    return VK_SUCCESS;
}
static void DestroyDevice(VkDevice, const VkAllocationCallbacks*) {}
static void GetPhysicalDeviceQueueFamilyProperties(VkPhysicalDevice, uint32_t* count, VkQueueFamilyProperties* props) {
    *count = 1;
    if (props) {
        props->queueFlags = VK_QUEUE_GRAPHICS_BIT;
        props->timestampValidBits = 64;
    }
}
static VkResult CreateGraphicsPipelines(VkDevice, VkPipelineCache, uint32_t n, const VkGraphicsPipelineCreateInfo*,
                                        const VkAllocationCallbacks*, VkPipeline* pipelines) {
    for (unsigned i = 0; i < n; ++i)
        pipelines[i] = reinterpret_cast<VkPipeline>(++next_serial);
    return VK_SUCCESS;
}
static VkResult CreateCommandPool(VkDevice, const VkCommandPoolCreateInfo*, const VkAllocationCallbacks*,
                                  VkCommandPool* out) {
    *out = reinterpret_cast<VkCommandPool>(42);
    return VK_SUCCESS;
}
static VkResult AllocateCommandBuffers(VkDevice, const VkCommandBufferAllocateInfo*, VkCommandBuffer* out) {
    *out = cmd;
    return VK_SUCCESS;
}
static VkResult BeginCommandBuffer(VkCommandBuffer, const VkCommandBufferBeginInfo*) { return VK_SUCCESS; }
static void CmdSetRasterizationSamplesEXT(VkCommandBuffer c, VkSampleCountFlagBits n) {
    assert(c == cmd);
    setters.push_back(n);
}
static void CmdExecuteCommands(VkCommandBuffer c, uint32_t count, const VkCommandBuffer* secondary_commands) {
    assert(c == cmd && count == 1 && *secondary_commands == secondary);
    ++executes;
}
static void CmdBindPipeline(VkCommandBuffer c, VkPipelineBindPoint point, VkPipeline pipe) {
    assert(c == cmd && point == VK_PIPELINE_BIND_POINT_GRAPHICS && pipe == reinterpret_cast<VkPipeline>(33));
}
static void CmdBeginRendering(VkCommandBuffer, const VkRenderingInfo*) {}
static void CmdEndRendering(VkCommandBuffer) {}
static void CmdDraw(VkCommandBuffer c, uint32_t n, uint32_t count, uint32_t, uint32_t) {
    assert(c == cmd && n == 3 && count == 1);
    ++draws;
}
static VkResult QueuePresentKHR(VkQueue, const VkPresentInfoKHR*) { return VK_SUCCESS; }
static VkResult CreateQueryPool(VkDevice, const VkQueryPoolCreateInfo*, const VkAllocationCallbacks*,
                                VkQueryPool* out) {
    *out = reinterpret_cast<VkQueryPool>(99);
    return VK_SUCCESS;
}
static void ResetQueryPool(VkDevice, VkQueryPool, uint32_t, uint32_t) {}
static void DestroyQueryPool(VkDevice, VkQueryPool, const VkAllocationCallbacks*) {}
static void CmdWriteTimestamp(VkCommandBuffer c, VkPipelineStageFlagBits, VkQueryPool, uint32_t index) {
    assert(c == cmd);
    timestamps.push_back(index);
}
static VkResult GetQueryPoolResults(VkDevice, VkQueryPool, uint32_t first, uint32_t count, size_t size, void* data,
                                    VkDeviceSize stride, VkQueryResultFlags) {
    assert(first == 0 && count == timestamps.size() && size == count * 16 && stride == 16);
    auto out = static_cast<uint64_t*>(data);
    uint64_t tick = 0;
    for (auto index : timestamps) {
        tick += 1000;
        out[2 * index] = tick;
        out[2 * index + 1] = 1;
    }
    return VK_SUCCESS;
}

#define PROC(fn) \
    if (!strcmp(name, "vk" #fn)) return reinterpret_cast<PFN_vkVoidFunction>(static_cast<PFN_vk##fn>(fn))
static PFN_vkVoidFunction gdpa(VkDevice, const char* name) {
    if (eds) {
        PROC(CmdSetRasterizationSamplesEXT);
    }
    PROC(CmdExecuteCommands);
    PROC(DestroyDevice);
    PROC(CreateGraphicsPipelines);
    PROC(CreateCommandPool);
    PROC(AllocateCommandBuffers);
    PROC(BeginCommandBuffer);
    PROC(CmdBeginRendering);
    PROC(CmdEndRendering);
    PROC(QueuePresentKHR);
    PROC(CmdBindPipeline);
    PROC(CmdDraw);
    PROC(CreateQueryPool);
    PROC(ResetQueryPool);
    PROC(DestroyQueryPool);
    PROC(GetQueryPoolResults);
    PROC(CmdWriteTimestamp);
    return nullptr;
}
static PFN_vkVoidFunction gipa(VkInstance, const char* name) {
    PROC(CreateInstance);
    PROC(CreateDevice);
    PROC(DestroyInstance);
    PROC(GetPhysicalDeviceQueueFamilyProperties);
    return gdpa(device, name);
}
#undef PROC

int main() {
    setenv("DEVBENCH_PROF_ANY_PROCESS", "1", 1);
    setenv("DEVBENCH_PROF_DIR", ".", 1);
    unsetenv("NIER_DEVBENCH_OVERDRAW");
    unsetenv("DEVBENCH_CAPTURE_ENABLE");
    VkNegotiateLayerInterface layer{LAYER_NEGOTIATE_INTERFACE_STRUCT, nullptr, 2};
    assert(vkNegotiateLoaderLayerInterfaceVersion(&layer) == VK_SUCCESS);
    auto inst = layer.pfnGetInstanceProcAddr;
    auto dev = layer.pfnGetDeviceProcAddr;
#define I(name) reinterpret_cast<PFN_vk##name>(inst(instance, "vk" #name))
#define D(name) reinterpret_cast<PFN_vk##name>(dev(device, "vk" #name))
    VkLayerInstanceLink il{nullptr, gipa, nullptr};
    VkLayerInstanceCreateInfo ii{VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO, nullptr, VK_LAYER_LINK_INFO};
    ii.u.pLayerInfo = &il;
    VkInstanceCreateInfo ic{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, &ii};
    VkInstance actual_instance;
    assert(I(CreateInstance)(&ic, nullptr, &actual_instance) == VK_SUCCESS && actual_instance == instance);
    VkPhysicalDeviceHostQueryResetFeatures reset{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_HOST_QUERY_RESET_FEATURES, nullptr,
                                                 VK_TRUE};
    VkLayerDeviceLink dl{nullptr, gipa, gdpa};
    VkLayerDeviceCreateInfo di{VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO, &reset, VK_LAYER_LINK_INFO};
    di.u.pLayerInfo = &dl;
    VkDeviceCreateInfo dc{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &di};
    VkDevice actual_device;
    assert(I(CreateDevice)(gpu, &dc, nullptr, &actual_device) == VK_SUCCESS && actual_device == device);
    auto set = D(CmdSetRasterizationSamplesEXT);
    assert(set && set != CmdSetRasterizationSamplesEXT && set == I(CmdSetRasterizationSamplesEXT));
    auto execute = D(CmdExecuteCommands);
    assert(execute && execute != CmdExecuteCommands && execute == I(CmdExecuteCommands));
    // The layer must never expose an entry point when the next resolver returns null.
    eds = false;
    assert(!D(CmdSetRasterizationSamplesEXT) && !I(CmdSetRasterizationSamplesEXT));
    eds = true;

    VkCommandPoolCreateInfo pc{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    VkCommandPool pool;
    assert(D(CreateCommandPool)(device, &pc, nullptr, &pool) == VK_SUCCESS);
    VkCommandBufferAllocateInfo ac{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, pool,
                                   VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
    VkCommandBuffer buf;
    assert(D(AllocateCommandBuffers)(device, &ac, &buf) == VK_SUCCESS && buf == cmd);
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr,
                                   VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    assert(D(BeginCommandBuffer)(cmd, &begin) == VK_SUCCESS);

    // As in DXVK, both libraries declare dynamic samples and provide a zero placeholder.
    VkDynamicState dyn[] = {VK_DYNAMIC_STATE_SAMPLE_MASK_EXT, VK_DYNAMIC_STATE_RASTERIZATION_SAMPLES_EXT};
    VkPipelineDynamicStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, nullptr, 0, 2, dyn};
    VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    VkGraphicsPipelineLibraryCreateInfoEXT subsets[] = {
        {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_LIBRARY_CREATE_INFO_EXT, nullptr,
         VK_GRAPHICS_PIPELINE_LIBRARY_FRAGMENT_SHADER_BIT_EXT},
        {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_LIBRARY_CREATE_INFO_EXT, nullptr,
         VK_GRAPHICS_PIPELINE_LIBRARY_FRAGMENT_OUTPUT_INTERFACE_BIT_EXT}};
    VkGraphicsPipelineCreateInfo infos[2]{};
    for (unsigned i = 0; i < 2; ++i) {
        infos[i].sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
        infos[i].flags = VK_PIPELINE_CREATE_LIBRARY_BIT_KHR;
        infos[i].pNext = &subsets[i];
        infos[i].pMultisampleState = &ms;
        infos[i].pDynamicState = &ds;
    }
    VkPipeline libs[2], pipe;
    assert(D(CreateGraphicsPipelines)(device, nullptr, 2, infos, nullptr, libs) == VK_SUCCESS);
    VkPipelineLibraryCreateInfoKHR link{VK_STRUCTURE_TYPE_PIPELINE_LIBRARY_CREATE_INFO_KHR, nullptr, 2, libs};
    VkPipelineRenderingCreateInfo render_info{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO, &link};
    VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, &render_info};
    assert(D(CreateGraphicsPipelines)(device, nullptr, 1, &info, nullptr, &pipe) == VK_SUCCESS);

    // First setter and bind precede the burst. Subsequent setters must flush
    // queued draws without allocating timestamps of their own.
    set(cmd, VK_SAMPLE_COUNT_4_BIT);
    D(CmdBindPipeline)(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
    std::ofstream("request") << "profile_draws samples 1\n";
    VkPresentInfoKHR present{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    assert(D(QueuePresentKHR)(queue, &present) == VK_SUCCESS);
    VkRenderingInfo render{VK_STRUCTURE_TYPE_RENDERING_INFO};
    D(CmdBeginRendering)(cmd, &render);
    D(CmdDraw)(cmd, 3, 1, 0, 0);
    set(cmd, VK_SAMPLE_COUNT_8_BIT);
    D(CmdDraw)(cmd, 3, 1, 0, 0);
    set(cmd, VK_SAMPLE_COUNT_4_BIT);
    D(CmdDraw)(cmd, 3, 1, 0, 0);
    // Intentionally omit the setter after secondary execution to check
    // that the profiler reports missing evidence on the next draw.
    execute(cmd, 1, &secondary);
    D(CmdBindPipeline)(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
    D(CmdDraw)(cmd, 3, 1, 0, 0);
    D(CmdEndRendering)(cmd);
    for (unsigned i = 0; i < 16; ++i)
        assert(D(QueuePresentKHR)(queue, &present) == VK_SUCCESS);
    D(DestroyDevice)(device, nullptr);
    I(DestroyInstance)(instance, nullptr);
    assert(draws == 4 && executes == 1 && setters == std::vector<unsigned>({4, 8, 4}));
    assert(timestamps == std::vector<unsigned>({0, 2, 3, 4, 5, 6, 7, 8, 9, 1}));
    // Parent rows cover unknown, 4x and 8x. Children retain recording order.
    std::ifstream csv("samples.shaders.csv");
    std::vector<std::vector<std::string>> rows;
    std::string line;
    while (std::getline(csv, line)) {
        rows.emplace_back();
        std::stringstream in(line);
        std::string col;
        while (std::getline(in, col, ','))
            rows.back().push_back(col);
    }
    assert(rows.size() == 8);
    for (const auto& row : rows) assert(row.size() == 25);
    assert(rows[1][15] == "0" && rows[2][15] == "4" && rows[3][15] == "8" && rows[2][19] == "2");
    assert(rows[1][2] != rows[2][2] && rows[2][2] != rows[3][2]);
    unsigned order[] = {2, 3, 2, 1};
    for (unsigned i = 0; i < 4; ++i) {
        assert(rows[i + 4][2] == rows[order[i]][2] && rows[i + 4][15] == rows[order[i]][15]);
    }
    assert(std::ifstream("samples.done").good());
    std::cout << "Vulkan EDS3, GPL, guarded batch boundaries, callback dispatch, timestamps and shader rows passed\n";
}
