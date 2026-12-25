// Explicit Linux layer. Timestamp non-simultaneous primary recordings. A command
// buffer retains its query pool until reset, so a late submit is always legal.
#include <vulkan/vk_layer.h>
#include <vulkan/vulkan.h>
#include <openssl/sha.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fstream>
#include <iomanip>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>
#include <unistd.h>

#if __has_include("src/distortion.hpp") && __has_include(<spirv/unified1/spirv.hpp>)
#include "src/distortion.hpp"
#include "bridge/shading/src/packing.hpp"
#define NVR_MATCHERS 1
#endif

namespace {
using u32 = uint32_t;
using u64 = uint64_t;
using std::string;
template <class K, class V> using Map = std::unordered_map<K, V>;
using Lock = std::lock_guard<std::mutex>;
u64 now() {
    using namespace std::chrono;
    return duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count();
}
bool enabled(const char* key) {
    auto s = getenv(key);
    return s && !strcmp(s, "1");
}
string directory() {
    auto dir = getenv("DEVBENCH_PROF_DIR");
    if (!dir || !*dir)
        return {};
    if (!enabled("DEVBENCH_PROF_ANY_PROCESS")) {
        std::ifstream cmd("/proc/self/cmdline", std::ios::binary);
        string name;
        std::getline(cmd, name, '\0');
        if (strcasecmp(name.substr(name.find_last_of("/\\") + 1).c_str(), "NieRAutomata.exe"))
            return {};
    }
    return string(dir) + "/";
}
template <class T> const T* find(const void* p, VkStructureType type) {
    auto h = static_cast<const VkBaseInStructure*>(p);
    while (h && h->sType != type)
        h = h->pNext;
    return reinterpret_cast<const T*>(h);
}
template <class T> T init(VkStructureType type) {
    T result{};
    result.sType = type;
    return result;
}
bool publish(const string& path, const string& contents) {
    auto tmp = path + ".tmp." + std::to_string(getpid());
    std::ofstream out(tmp, std::ios::binary);
    out << contents;
    out.close();
    if (out && !rename(tmp.c_str(), path.c_str()))
        return true;
    unlink(tmp.c_str());
    return false;
}
string consume(const string& path) {
    if (access(path.c_str(), F_OK))
        return {};
    string tmp = path + "." + std::to_string(getpid());
    if (rename(path.c_str(), tmp.c_str()))
        return {};
    std::ifstream in(tmp);
    string line;
    std::getline(in, line);
    unlink(tmp.c_str());
    if (!line.empty() && line.back() == '\r')
        line.pop_back();
    return line;
}

#define DUAL(X, n) X(n) X(n##KHR)
// clang-format off
#define HOOKS(X) \
    X(GetDeviceQueue) X(GetDeviceQueue2) X(CreateSwapchainKHR) X(DestroySwapchainKHR) X(QueuePresentKHR) \
    X(CreateImage) X(CreateImageView) X(DestroyImage) X(DestroyImageView) X(CreateShaderModule) \
    X(DestroyShaderModule) X(CreateGraphicsPipelines) X(CreateComputePipelines) X(DestroyPipeline) \
    X(CmdBindPipeline) X(CreateCommandPool) X(DestroyCommandPool) X(ResetCommandPool) \
    X(AllocateCommandBuffers) X(FreeCommandBuffers) X(BeginCommandBuffer) X(ResetCommandBuffer) \
    DUAL(X, CmdBeginRendering) DUAL(X, CmdEndRendering) X(CmdDraw) X(CmdDrawIndexed) X(CmdDrawIndirect) \
    X(CmdDrawIndexedIndirect) DUAL(X, CmdDrawIndirectCount) DUAL(X, CmdDrawIndexedIndirectCount) \
    X(CmdDispatch) X(CmdDispatchIndirect) X(CmdPipelineBarrier) DUAL(X, CmdPipelineBarrier2) \
    X(CmdCopyImage) X(CmdCopyBuffer) X(CmdCopyBufferToImage) X(CmdCopyImageToBuffer) X(CmdBlitImage) \
    X(CmdResolveImage) X(CmdClearColorImage) X(CmdClearDepthStencilImage) X(CmdClearAttachments) \
    X(CmdUpdateBuffer) X(CmdFillBuffer) DUAL(X, CmdCopyImage2) DUAL(X, CmdCopyBuffer2) \
    DUAL(X, CmdCopyBufferToImage2) DUAL(X, CmdCopyImageToBuffer2) DUAL(X, CmdBlitImage2) \
    DUAL(X, CmdResolveImage2) X(CmdBeginRenderPass) X(CmdEndRenderPass) DUAL(X, CmdBeginRenderPass2) \
    DUAL(X, CmdEndRenderPass2)
#define INTERNAL(X) \
    X(DestroyDevice) X(CreateQueryPool) X(DestroyQueryPool) X(GetQueryPoolResults) X(CmdResetQueryPool) \
    X(CmdWriteTimestamp) X(ResetQueryPool) X(ResetQueryPoolEXT) X(GetSwapchainImagesKHR) X(CreateBuffer) \
    X(DestroyBuffer) X(GetBufferMemoryRequirements) X(AllocateMemory) X(FreeMemory) X(BindBufferMemory) \
    X(MapMemory) X(UnmapMemory) X(InvalidateMappedMemoryRanges) X(CreateFence) X(DestroyFence) \
    X(WaitForFences) X(QueueSubmit) X(EndCommandBuffer) X(QueueWaitIdle)
// clang-format on

struct Shader {
    string sha, fnv, matcher;
    size_t bytes{};
    bool sample{};
};
Shader identify(const VkShaderModuleCreateInfo* info) {
    Shader s;
    if (!info || !info->pCode || !info->codeSize || info->codeSize % 4)
        return s;
    auto w = info->pCode;
    s.bytes = info->codeSize;
    size_t n = s.bytes / 4;
    unsigned char sum[32];
    SHA256(reinterpret_cast<const unsigned char*>(w), s.bytes, sum);
    std::ostringstream hex;
    hex << std::hex << std::setfill('0');
    for (auto byte : sum)
        hex << std::setw(2) << unsigned(byte);
    s.sha = hex.str();
    u64 fnv = 14695981039346656037ull;
    for (size_t i = 0; i < n; ++i)
        fnv = (fnv ^ w[i]) * 1099511628211ull;
    hex.str("");
    hex << std::setw(16) << fnv;
    s.fnv = hex.str();
    if (n < 5 || w[0] != 0x07230203)
        return s;
    for (size_t i = 5; i < n;) {
        auto a = w + i;
        u32 len = *a >> 16, op = *a & 65535;
        if (!len || len > n - i)
            return s;
        // Vulkan spec sample-shading triggers in SPIR-V: Op[Member]Decorate Sample,
        // BuiltIn SampleId/SamplePosition, or GLSL.std.450 InterpolateAtSample (77).
        // OpCapability SampleRateShading alone does not trigger sample-rate shading.
        if (op == 71 || op == 72) {
            unsigned j = op == 71 ? 2 : 3;
            if (len > j && (a[j] == 17 || (a[j] == 11 && len > j + 1 && (a[j + 1] == 18 || a[j + 1] == 19))))
                s.sample = true;
        }
        if (op == 12 && len >= 5 && a[4] == 77)
            s.sample = true;
        i += len;
    }
#ifdef NVR_MATCHERS
    // Run NVR's structural tests on private copies, never on a live pipeline.
    try {
        if (probes::namesProbe(w, n)) {
            std::vector<u32> copy;
            if (probes::readers(w, n, copy, true) == probes::Match::compact)
                s.matcher = "probe_reader";
        } else if (n <= 4096) {
            if (nvr::distortion::matches({w, n}, spv::ExecutionModelVertex))
                s.matcher = "distortion_vs";
            if (nvr::distortion::matches({w, n}, spv::ExecutionModelFragment))
                s.matcher = "distortion_fs";
        }
    } catch (...) {
        s.matcher.clear();
    }
#endif
    return s;
}
struct Image {
    u32 fmt{}, w{}, h{}, samples{}, usage{}, aspect{};
    VkImage image{};
};
struct Pipeline {
    Shader vs, fs, cs;
    u32 samples{};
    bool shading{};
    float minimum{};
    u64 id{};
};
struct Use {
    Pipeline pipeline;
    u32 draws{}, indexed{}, dispatches{}, firstDraw{};
    u64 vertices{}, indices{};
};
struct Event {
    const char* op{};
    u32 frame{}, slot{}, bits{}, parent{}, w{}, h{}, colors{}, resolve{}, load{}, store{}, x{}, y{}, z{};
    Image color, depth;
    std::map<u64, Use> uses;
    u32 draws{}, indexed{}, barriers{}, clears{};
    u64 vertices{}, indices{};
};
struct Pool {
    VkDevice device{};
    PFN_vkDestroyQueryPool destroy{};
    VkQueryPool handle{};
    ~Pool() {
        if (handle)
            destroy(device, handle, nullptr);
    }
};
struct Burst {
    std::shared_ptr<Pool> pool;
    string tag;
    u32 first{}, count{}, capacity{}, skipped{}, drain{};
    bool detailed{}, preReset{};
    std::deque<Event> events;
};
struct Command {
    VkCommandPool owner{};
    u32 bits{};
    bool primary{}, eligible{}, oneShot{}, inside{}, multi{};
    VkPipeline graphics{}, compute{};
    std::shared_ptr<Pool> pool;
    Event* scope{};
    void reset() {
        eligible = inside = multi = false;
        graphics = compute = nullptr;
        scope = nullptr;
        pool.reset();
    }
};
struct Swap {
    VkExtent2D extent{};
    VkFormat format{};
    bool readable{};
    std::vector<VkImage> images;
};
struct Instance {
    VkInstance handle;
    PFN_vkGetInstanceProcAddr next;
    string dir;
};
struct Device {
    VkDevice handle{};
    VkPhysicalDevice gpu{};
    PFN_vkGetDeviceProcAddr next{};
    PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR caps{};
    PFN_vkSetDeviceLoaderData setLoader{};
#define DECLARE(n) PFN_vk##n n{};
    HOOKS(DECLARE)
    INTERNAL(DECLARE)
#undef DECLARE
        string dir;
    double period{};
    bool capture{}, hostReset{};
    std::vector<VkQueueFamilyProperties> families;
    VkPhysicalDeviceMemoryProperties memory{};
    std::mutex guard, present;
    Map<VkQueue, u32> queues;
    Map<VkSwapchainKHR, Swap> swaps;
    Map<VkImage, Image> images;
    Map<VkImageView, Image> views;
    Map<VkShaderModule, Shader> modules;
    Map<VkPipeline, Pipeline> programs;
    Map<VkCommandPool, u32> owners;
    Map<VkCommandBuffer, Command> commands;
    std::atomic<u32> indexed{}, draws{}, dispatches{}, passes{}, pipelines{};
    std::atomic<bool> recording{};
    u64 previous{}, serial{};
    u32 frame{};
    std::ofstream frames, swaplog;
    Burst burst;
    Shader stage(const VkPipelineShaderStageCreateInfo& s) {
        if (!s.module)
            return identify(find<VkShaderModuleCreateInfo>(s.pNext, VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO));
        auto it = modules.find(s.module);
        return it == modules.end() ? Shader{} : it->second;
    }
    Event* start(VkCommandBuffer c, Command& b, const char* op, Event* parent = nullptr) {
        if (!recording)
            return nullptr;
        auto& t = burst;
        if (!b.eligible || !b.bits || (b.inside && (!parent || b.multi || !t.preReset)) ||
            (b.pool && b.pool != t.pool) || t.events.size() * 2 >= t.capacity) {
            ++t.skipped;
            return nullptr;
        }
        b.pool = t.pool;
        u32 slot = t.events.size() * 2;
        if (!t.preReset || !b.oneShot)
            CmdResetQueryPool(c, b.pool->handle, slot, 2);
        auto& e = t.events.emplace_back();
        e.op = op;
        e.slot = slot;
        e.bits = b.bits;
        e.frame = frame;
        e.parent = parent ? parent->slot + 1 : 0;
        CmdWriteTimestamp(c, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, b.pool->handle, slot);
        return &e;
    }
    void end(VkCommandBuffer c, Event* e) {
        if (e)
            CmdWriteTimestamp(c, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, burst.pool->handle, e->slot + 1);
    }
    Use& use(Event& e, VkPipeline p) {
        auto it = programs.find(p);
        if (it == programs.end())
            return e.uses[0];
        auto [entry, fresh] = e.uses.try_emplace(it->second.id);
        if (fresh)
            entry->second.pipeline = it->second;
        return entry->second;
    }
};
std::mutex registry;
Map<void*, Instance> instances;
Map<void*, std::unique_ptr<Device>> devices;
std::atomic<u64> generation{};
template <class T> void* key(T h) {
    void* k;
    memcpy(&k, h, sizeof k);
    return k;
}
template <class T> Device& lookup(T h) {
    thread_local void* last{};
    thread_local u64 version{};
    thread_local Device* cached{};
    auto k = key(h);
    if (k != last || version != generation.load()) {
        Lock lock(registry);
        last = k;
        version = generation;
        cached = devices.at(k).get();
    }
    return *cached;
}
template <class T> Instance instance(T h) {
    Lock lock(registry);
    return instances.at(key(h));
}

VkResult CreateImage(VkDevice d, const VkImageCreateInfo* p, const VkAllocationCallbacks* a, VkImage* out) {
    auto& v = lookup(d);
    auto r = v.CreateImage(d, p, a, out);
    if (!r) {
        Lock lock(v.guard);
        v.images[*out] = {u32(p->format), p->extent.width, p->extent.height, p->samples, p->usage, 0, *out};
    }
    return r;
}
VkResult CreateImageView(VkDevice d, const VkImageViewCreateInfo* p, const VkAllocationCallbacks* a,
                         VkImageView* out) {
    auto& v = lookup(d);
    auto r = v.CreateImageView(d, p, a, out);
    if (!r) {
        Lock lock(v.guard);
        auto b = v.images[p->image];
        b.image = p->image;
        b.fmt = p->format;
        b.aspect = p->subresourceRange.aspectMask;
        auto mip = std::min(31u, p->subresourceRange.baseMipLevel);
        b.w = std::max(1u, b.w >> mip);
        b.h = std::max(1u, b.h >> mip);
        v.views[*out] = b;
    }
    return r;
}
VkResult CreateShaderModule(VkDevice d, const VkShaderModuleCreateInfo* p, const VkAllocationCallbacks* a,
                            VkShaderModule* out) {
    auto& v = lookup(d);
    auto r = v.CreateShaderModule(d, p, a, out);
    if (!r) {
        auto s = identify(p);
        Lock lock(v.guard);
        v.modules[*out] = std::move(s);
    }
    return r;
}
#define DESTROY(n, m)                                                                                             \
    void Destroy##n(VkDevice d, Vk##n h, const VkAllocationCallbacks* a) {                                        \
        auto& v = lookup(d);                                                                                      \
        {                                                                                                         \
            Lock lock(v.guard);                                                                                   \
            v.m.erase(h);                                                                                         \
        }                                                                                                         \
        v.Destroy##n(d, h, a);                                                                                    \
    }
DESTROY(Image, images)
DESTROY(ImageView, views)
DESTROY(ShaderModule, modules)
DESTROY(Pipeline, programs)
VkResult CreateGraphicsPipelines(VkDevice d, VkPipelineCache cache, u32 count,
                                 const VkGraphicsPipelineCreateInfo* p, const VkAllocationCallbacks* a,
                                 VkPipeline* out) {
    auto& v = lookup(d);
    auto r = v.CreateGraphicsPipelines(d, cache, count, p, a, out);
    Lock lock(v.guard);
    for (u32 i = 0; i < count; ++i)
        if (out[i]) {
            auto& info = p[i];
            Pipeline result;
            if (auto libs = find<VkPipelineLibraryCreateInfoKHR>(
                    info.pNext, VK_STRUCTURE_TYPE_PIPELINE_LIBRARY_CREATE_INFO_KHR)) {
                for (u32 j = 0; j < libs->libraryCount; ++j) {
                    auto it = v.programs.find(libs->pLibraries[j]);
                    if (it == v.programs.end())
                        continue;
                    auto& b = it->second;
                    if (b.vs.bytes)
                        result.vs = b.vs;
                    if (b.fs.bytes)
                        result.fs = b.fs;
                    if (b.samples)
                        result.samples = b.samples;
                    result.shading |= b.shading;
                    result.minimum = std::max(result.minimum, b.minimum);
                }
            }
            for (u32 j = 0; j < info.stageCount; ++j) {
                auto& stage = info.pStages[j];
                if (stage.stage == VK_SHADER_STAGE_VERTEX_BIT)
                    result.vs = v.stage(stage);
                if (stage.stage == VK_SHADER_STAGE_FRAGMENT_BIT)
                    result.fs = v.stage(stage);
            }
            if (auto m = info.pMultisampleState) {
                result.samples = m->rasterizationSamples;
                result.shading = m->sampleShadingEnable;
                result.minimum = m->minSampleShading;
            }
            result.id = ++v.serial;
            v.programs[out[i]] = std::move(result);
            ++v.pipelines;
        }
    return r;
}
VkResult CreateComputePipelines(VkDevice d, VkPipelineCache cache, u32 count, const VkComputePipelineCreateInfo* p,
                                const VkAllocationCallbacks* a, VkPipeline* out) {
    auto& v = lookup(d);
    auto r = v.CreateComputePipelines(d, cache, count, p, a, out);
    Lock lock(v.guard);
    for (u32 i = 0; i < count; ++i)
        if (out[i]) {
            Pipeline b;
            b.id = ++v.serial;
            b.cs = v.stage(p[i].stage);
            v.programs[out[i]] = std::move(b);
            ++v.pipelines;
        }
    return r;
}
VkResult CreateCommandPool(VkDevice d, const VkCommandPoolCreateInfo* p, const VkAllocationCallbacks* a,
                           VkCommandPool* out) {
    auto& v = lookup(d);
    auto r = v.CreateCommandPool(d, p, a, out);
    if (!r) {
        Lock lock(v.guard);
        v.owners[*out] = p->queueFamilyIndex;
    }
    return r;
}
void DestroyCommandPool(VkDevice d, VkCommandPool pool, const VkAllocationCallbacks* a) {
    auto& v = lookup(d);
    {
        Lock lock(v.guard);
        v.owners.erase(pool);
        std::erase_if(v.commands, [&](auto& b) { return b.second.owner == pool; });
    }
    v.DestroyCommandPool(d, pool, a);
}
VkResult ResetCommandPool(VkDevice d, VkCommandPool pool, VkCommandPoolResetFlags flags) {
    auto& v = lookup(d);
    auto r = v.ResetCommandPool(d, pool, flags);
    if (!r) {
        Lock lock(v.guard);
        for (auto& [_, b] : v.commands)
            if (b.owner == pool)
                b.reset();
    }
    return r;
}
VkResult AllocateCommandBuffers(VkDevice d, const VkCommandBufferAllocateInfo* p, VkCommandBuffer* out) {
    auto& v = lookup(d);
    auto r = v.AllocateCommandBuffers(d, p, out);
    if (!r) {
        Lock lock(v.guard);
        auto family = v.owners[p->commandPool];
        for (u32 i = 0; i < p->commandBufferCount; ++i) {
            auto& b = v.commands[out[i]];
            b.owner = p->commandPool;
            b.primary = p->level == VK_COMMAND_BUFFER_LEVEL_PRIMARY;
            if (family < v.families.size())
                b.bits = v.families[family].timestampValidBits;
        }
    }
    return r;
}
void FreeCommandBuffers(VkDevice d, VkCommandPool pool, u32 n, const VkCommandBuffer* buffers) {
    auto& v = lookup(d);
    {
        Lock lock(v.guard);
        for (u32 i = 0; i < n; ++i)
            v.commands.erase(buffers[i]);
    }
    v.FreeCommandBuffers(d, pool, n, buffers);
}
VkResult ResetCommandBuffer(VkCommandBuffer c, VkCommandBufferResetFlags flags) {
    auto& v = lookup(c);
    auto r = v.ResetCommandBuffer(c, flags);
    if (!r) {
        Lock lock(v.guard);
        v.commands[c].reset();
    }
    return r;
}
VkResult BeginCommandBuffer(VkCommandBuffer c, const VkCommandBufferBeginInfo* p) {
    auto& v = lookup(c);
    auto r = v.BeginCommandBuffer(c, p);
    if (!r) {
        Lock lock(v.guard);
        auto& b = v.commands[c];
        b.reset();
        b.oneShot = p->flags & VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        b.eligible = b.primary && !(p->flags & VK_COMMAND_BUFFER_USAGE_SIMULTANEOUS_USE_BIT);
    }
    return r;
}
void CmdBindPipeline(VkCommandBuffer c, VkPipelineBindPoint bp, VkPipeline p) {
    auto& v = lookup(c);
    // Keep pre-burst bindings too. A burst can start mid-recording.
    {
        Lock lock(v.guard);
        auto& b = v.commands[c];
        if (bp == VK_PIPELINE_BIND_POINT_GRAPHICS) {
            b.graphics = p;
            if (b.scope)
                v.use(*b.scope, p);
        } else if (bp == VK_PIPELINE_BIND_POINT_COMPUTE)
            b.compute = p;
    }
    v.CmdBindPipeline(c, bp, p);
}
void beginRender(Device& v, VkCommandBuffer c, const VkRenderingInfo* p) {
    ++v.passes;
    Lock lock(v.guard);
    auto& b = v.commands[c];
    // Suspended/resumed rendering may not be separated by action commands.
    b.multi = !p || p->viewMask;
    if (p && (p->flags & (VK_RENDERING_SUSPENDING_BIT | VK_RENDERING_RESUMING_BIT))) {
        if (v.recording)
            ++v.burst.skipped;
        b.inside = true;
        return;
    }
    auto e = b.scope = v.start(c, b, "render");
    b.inside = true;
    if (!e || !p)
        return;
    e->w = p->renderArea.extent.width;
    e->h = p->renderArea.extent.height;
    e->colors = p->colorAttachmentCount;
    auto read = [&](auto a, Image& image) {
        if (!a || !a->imageView)
            return;
        auto it = v.views.find(a->imageView);
        if (it != v.views.end())
            image = it->second;
    };
    auto color = e->colors ? p->pColorAttachments : nullptr;
    read(color, e->color);
    read(p->pDepthAttachment, e->depth);
    if (auto a = color && color->imageView ? color : p->pDepthAttachment) {
        e->resolve = a->resolveMode;
        e->load = a->loadOp;
        e->store = a->storeOp;
    }
}
void endRender(Device& v, VkCommandBuffer c) {
    Lock lock(v.guard);
    auto& b = v.commands[c];
    b.inside = false;
    v.end(c, b.scope);
    b.scope = nullptr;
}
#define RENDER(S)                                                                                                 \
    void CmdBeginRendering##S(VkCommandBuffer c, const VkRenderingInfo* p) {                                      \
        auto& v = lookup(c);                                                                                      \
        beginRender(v, c, p);                                                                                     \
        v.CmdBeginRendering##S(c, p);                                                                             \
    }                                                                                                             \
    void CmdEndRendering##S(VkCommandBuffer c) {                                                                  \
        auto& v = lookup(c);                                                                                      \
        v.CmdEndRendering##S(c);                                                                                  \
        endRender(v, c);                                                                                          \
    }                                                                                                             \
    void CmdBeginRenderPass2##S(VkCommandBuffer c, const VkRenderPassBeginInfo* p, const VkSubpassBeginInfo* s) { \
        auto& v = lookup(c);                                                                                      \
        beginRender(v, c, nullptr);                                                                               \
        v.CmdBeginRenderPass2##S(c, p, s);                                                                        \
    }                                                                                                             \
    void CmdEndRenderPass2##S(VkCommandBuffer c, const VkSubpassEndInfo* p) {                                     \
        auto& v = lookup(c);                                                                                      \
        v.CmdEndRenderPass2##S(c, p);                                                                             \
        endRender(v, c);                                                                                          \
    }
RENDER()
RENDER(KHR)
void CmdBeginRenderPass(VkCommandBuffer c, const VkRenderPassBeginInfo* p, VkSubpassContents s) {
    auto& v = lookup(c);
    beginRender(v, c, nullptr);
    v.CmdBeginRenderPass(c, p, s);
}
void CmdEndRenderPass(VkCommandBuffer c) {
    auto& v = lookup(c);
    v.CmdEndRenderPass(c);
    endRender(v, c);
}

template <class F> void draw(Device& v, VkCommandBuffer c, bool indexed, u64 count, F call) {
    ++(indexed ? v.indexed : v.draws);
    if (!v.recording) {
        call();
        return;
    }
    Lock lock(v.guard);
    auto& b = v.commands[c];
    if (!b.scope) {
        call();
        return;
    }
    auto add = [&](Event& e) {
        auto& u = v.use(e, b.graphics);
        if (!u.draws)
            u.firstDraw = e.draws;
        ++u.draws;
        ++e.draws;
        if (indexed) {
            ++u.indexed;
            ++e.indexed;
            u.indices += count;
            e.indices += count;
        } else {
            u.vertices += count;
            e.vertices += count;
        }
    };
    add(*b.scope);
    Event* child = nullptr;
    if (v.burst.detailed && b.oneShot && !b.multi && v.burst.preReset) {
        child = v.start(c, b, "draw", b.scope);
        if (child)
            add(*child);
    }
    call();
    v.end(c, child);
}
void CmdDraw(VkCommandBuffer c, u32 n, u32 instances, u32 start, u32 first) {
    auto& v = lookup(c);
    draw(v, c, false, u64(n) * instances, [&] { v.CmdDraw(c, n, instances, start, first); });
}
void CmdDrawIndexed(VkCommandBuffer c, u32 n, u32 instances, u32 start, int32_t offset, u32 first) {
    auto& v = lookup(c);
    draw(v, c, true, u64(n) * instances, [&] { v.CmdDrawIndexed(c, n, instances, start, offset, first); });
}
#define INDIRECT(N, I)                                                                                            \
    void N(VkCommandBuffer c, VkBuffer b, VkDeviceSize o, u32 n, u32 s) {                                         \
        auto& v = lookup(c);                                                                                      \
        draw(v, c, I, 0, [&] { v.N(c, b, o, n, s); });                                                            \
    }                                                                                                             \
    void N##Count(VkCommandBuffer c, VkBuffer b, VkDeviceSize o, VkBuffer a, VkDeviceSize i, u32 n, u32 s) {      \
        auto& v = lookup(c);                                                                                      \
        draw(v, c, I, 0, [&] { v.N##Count(c, b, o, a, i, n, s); });                                               \
    }                                                                                                             \
    void N##CountKHR(VkCommandBuffer c, VkBuffer b, VkDeviceSize o, VkBuffer a, VkDeviceSize i, u32 n, u32 s) {   \
        auto& v = lookup(c);                                                                                      \
        draw(v, c, I, 0, [&] { v.N##CountKHR(c, b, o, a, i, n, s); });                                            \
    }
INDIRECT(CmdDrawIndirect, false)
INDIRECT(CmdDrawIndexedIndirect, true)

template <class F>
void timed(Device& v, VkCommandBuffer c, const char* op, F call, u32 x = 0, u32 y = 0, u32 z = 0,
           VkImage src = {}) {
    bool dispatch = !strncmp(op, "dispatch", 8);
    if (dispatch)
        ++v.dispatches;
    if (!v.recording) {
        call();
        return;
    }
    Lock lock(v.guard);
    auto& b = v.commands[c];
    bool barrier = !strcmp(op, "barrier");
    if (b.inside) {
        if (b.scope && barrier)
            ++b.scope->barriers;
        if (b.scope && !strcmp(op, "clear"))
            ++b.scope->clears;
        call();
        return;
    }
    auto e = v.start(c, b, op);
    if (e) {
        e->x = x;
        e->y = y;
        e->z = z;
        e->barriers = barrier;
        if (dispatch)
            ++v.use(*e, b.compute).dispatches;
        if (src && v.images.contains(src)) {
            e->color = v.images.at(src);
            e->w = e->color.w;
            e->h = e->color.h;
        }
    }
    call();
    v.end(c, e);
}
#define TIME(op, call, ...)                                                                                       \
    auto& v = lookup(c);                                                                                          \
    timed(v, c, op, [&] { v.call; } __VA_OPT__(, ) __VA_ARGS__)
void CmdDispatch(VkCommandBuffer c, u32 x, u32 y, u32 z) {
    TIME("dispatch", CmdDispatch(c, x, y, z), x, y, z);
}
void CmdDispatchIndirect(VkCommandBuffer c, VkBuffer b, VkDeviceSize o) {
    TIME("dispatch_indirect", CmdDispatchIndirect(c, b, o));
}
void CmdPipelineBarrier(VkCommandBuffer c, VkPipelineStageFlags s, VkPipelineStageFlags d, VkDependencyFlags f,
                        u32 n, const VkMemoryBarrier* a, u32 m, const VkBufferMemoryBarrier* b, u32 k,
                        const VkImageMemoryBarrier* i) {
    TIME("barrier", CmdPipelineBarrier(c, s, d, f, n, a, m, b, k, i));
}
void CmdCopyBuffer(VkCommandBuffer c, VkBuffer a, VkBuffer b, u32 n, const VkBufferCopy* p) {
    TIME("copy", CmdCopyBuffer(c, a, b, n, p), n);
}
void CmdCopyImage(VkCommandBuffer c, VkImage a, VkImageLayout l, VkImage b, VkImageLayout k, u32 n,
                  const VkImageCopy* p) {
    TIME("copy", CmdCopyImage(c, a, l, b, k, n, p), n, 0, 0, a);
}
void CmdCopyBufferToImage(VkCommandBuffer c, VkBuffer a, VkImage b, VkImageLayout l, u32 n,
                          const VkBufferImageCopy* p) {
    TIME("upload", CmdCopyBufferToImage(c, a, b, l, n, p), n);
}
void CmdCopyImageToBuffer(VkCommandBuffer c, VkImage a, VkImageLayout l, VkBuffer b, u32 n,
                          const VkBufferImageCopy* p) {
    TIME("readback", CmdCopyImageToBuffer(c, a, l, b, n, p), n, 0, 0, a);
}
void CmdResolveImage(VkCommandBuffer c, VkImage a, VkImageLayout l, VkImage b, VkImageLayout k, u32 n,
                     const VkImageResolve* p) {
    TIME("resolve", CmdResolveImage(c, a, l, b, k, n, p), n, 0, 0, a);
}
void CmdBlitImage(VkCommandBuffer c, VkImage a, VkImageLayout l, VkImage b, VkImageLayout k, u32 n,
                  const VkImageBlit* p, VkFilter f) {
    TIME("blit", CmdBlitImage(c, a, l, b, k, n, p, f), n, 0, 0, a);
}
void CmdClearColorImage(VkCommandBuffer c, VkImage a, VkImageLayout l, const VkClearColorValue* b, u32 n,
                        const VkImageSubresourceRange* p) {
    TIME("clear", CmdClearColorImage(c, a, l, b, n, p), n, 0, 0, a);
}
void CmdClearDepthStencilImage(VkCommandBuffer c, VkImage a, VkImageLayout l, const VkClearDepthStencilValue* b,
                               u32 n, const VkImageSubresourceRange* p) {
    TIME("clear", CmdClearDepthStencilImage(c, a, l, b, n, p), n, 0, 0, a);
}
void CmdClearAttachments(VkCommandBuffer c, u32 n, const VkClearAttachment* a, u32 m, const VkClearRect* p) {
    TIME("clear", CmdClearAttachments(c, n, a, m, p), n);
}
void CmdFillBuffer(VkCommandBuffer c, VkBuffer b, VkDeviceSize o, VkDeviceSize s, u32 data) {
    TIME("fill", CmdFillBuffer(c, b, o, s, data));
}
void CmdUpdateBuffer(VkCommandBuffer c, VkBuffer b, VkDeviceSize o, VkDeviceSize s, const void* data) {
    TIME("update", CmdUpdateBuffer(c, b, o, s, data));
}
#define COPY2(N, T, S, op, src)                                                                                   \
    void Cmd##N##2##S(VkCommandBuffer c, const Vk##T##Info2* p) {                                                 \
        TIME(op, Cmd##N##2##S(c, p), p->regionCount, 0, 0, src);                                                  \
    }
#define TRANSFERS(S)                                                                                              \
    void CmdPipelineBarrier2##S(VkCommandBuffer c, const VkDependencyInfo* p) {                                   \
        TIME("barrier", CmdPipelineBarrier2##S(c, p));                                                            \
    }                                                                                                             \
    COPY2(CopyImage, CopyImage, S, "copy", p->srcImage)                                                           \
    COPY2(CopyBuffer, CopyBuffer, S, "copy", nullptr)                                                             \
    COPY2(CopyBufferToImage, CopyBufferToImage, S, "upload", nullptr)                                             \
    COPY2(CopyImageToBuffer, CopyImageToBuffer, S, "readback", p->srcImage)                                       \
    COPY2(ResolveImage, ResolveImage, S, "resolve", p->srcImage)                                                  \
    COPY2(BlitImage, BlitImage, S, "blit", p->srcImage)
TRANSFERS()
TRANSFERS(KHR)

void GetDeviceQueue(VkDevice d, u32 family, u32 index, VkQueue* out) {
    auto& v = lookup(d);
    v.GetDeviceQueue(d, family, index, out);
    if (*out) {
        Lock lock(v.guard);
        v.queues[*out] = family;
    }
}
void GetDeviceQueue2(VkDevice d, const VkDeviceQueueInfo2* p, VkQueue* out) {
    auto& v = lookup(d);
    v.GetDeviceQueue2(d, p, out);
    if (*out && !p->flags) {
        Lock lock(v.guard);
        v.queues[*out] = p->queueFamilyIndex;
    }
}
VkResult CreateSwapchainKHR(VkDevice d, const VkSwapchainCreateInfoKHR* p, const VkAllocationCallbacks* a,
                            VkSwapchainKHR* out) {
    auto& v = lookup(d);
    auto info = *p;
    VkSurfaceCapabilitiesKHR caps{};
    bool allowed = v.capture && !(info.flags & VK_SWAPCHAIN_CREATE_PROTECTED_BIT_KHR) && v.caps &&
                   !v.caps(v.gpu, p->surface, &caps) &&
                   (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    if (allowed)
        info.imageUsage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    auto r = v.CreateSwapchainKHR(d, &info, a, out);
    if (r)
        return r;
    Swap s;
    s.readable = allowed;
    s.extent = p->imageExtent;
    s.format = p->imageFormat;
    u32 count = 0;
    if (!v.GetSwapchainImagesKHR(d, *out, &count, nullptr) && count) {
        s.images.resize(count);
        if (v.GetSwapchainImagesKHR(d, *out, &count, s.images.data()))
            s.images.clear();
        else
            s.images.resize(count);
    }
    Lock lock(v.guard);
    for (auto h : s.images)
        v.images[h] = {u32(s.format), s.extent.width, s.extent.height, 1, info.imageUsage, 0, h};
    v.swaplog << now() << ',' << s.extent.width << ',' << s.extent.height << ',' << s.format << ','
              << p->presentMode << ',' << s.images.size() << ',' << info.imageUsage << std::endl;
    v.swaps[*out] = std::move(s);
    return r;
}
void DestroySwapchainKHR(VkDevice d, VkSwapchainKHR swap, const VkAllocationCallbacks* a) {
    auto& v = lookup(d);
    {
        Lock lock(v.guard);
        auto it = v.swaps.find(swap);
        if (it != v.swaps.end()) {
            for (auto h : it->second.images)
                v.images.erase(h);
            v.swaps.erase(it);
        }
    }
    v.DestroySwapchainKHR(d, swap, a);
}

// Private command buffers must be initialized for downstream loader dispatch.
struct OneShot {
    Device& v;
    VkDevice d;
    VkCommandPool pool{};
    VkCommandBuffer cmd{};
    VkBuffer buffer{};
    VkDeviceMemory memory{};
    VkFence fence{};
    void* data{};
    OneShot(Device& dev) : v(dev), d(dev.handle) {}
    ~OneShot() {
        if (data)
            v.UnmapMemory(d, memory);
        if (fence)
            v.DestroyFence(d, fence, nullptr);
        if (pool)
            v.DestroyCommandPool(d, pool, nullptr);
        if (buffer)
            v.DestroyBuffer(d, buffer, nullptr);
        if (memory)
            v.FreeMemory(d, memory, nullptr);
    }
    bool begin(u32 family) {
        if (!v.setLoader || family >= v.families.size() ||
            !(v.families[family].queueFlags &
              (VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT | VK_QUEUE_TRANSFER_BIT)))
            return false;
        VkCommandPoolCreateInfo pc{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, nullptr,
                                   VK_COMMAND_POOL_CREATE_TRANSIENT_BIT, family};
        if (v.CreateCommandPool(d, &pc, nullptr, &pool)) {
            pool = {};
            return false;
        }
        VkCommandBufferAllocateInfo ac{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, pool,
                                       VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
        if (v.AllocateCommandBuffers(d, &ac, &cmd) || v.setLoader(d, cmd))
            return false;
        VkCommandBufferBeginInfo bc{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr,
                                    VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, nullptr};
        return !v.BeginCommandBuffer(cmd, &bc);
    }
    bool submit(VkQueue q, VkPresentInfoKHR* present = nullptr) {
        if (v.EndCommandBuffer(cmd))
            return false;
        auto create = init<VkFenceCreateInfo>(VK_STRUCTURE_TYPE_FENCE_CREATE_INFO);
        if (v.CreateFence(d, &create, nullptr, &fence)) {
            fence = {};
            return false;
        }
        auto info = init<VkSubmitInfo>(VK_STRUCTURE_TYPE_SUBMIT_INFO);
        info.commandBufferCount = 1;
        info.pCommandBuffers = &cmd;
        std::vector<VkPipelineStageFlags> stages;
        if (present) {
            info.waitSemaphoreCount = present->waitSemaphoreCount;
            info.pWaitSemaphores = present->pWaitSemaphores;
            stages.assign(info.waitSemaphoreCount, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
            info.pWaitDstStageMask = stages.data();
        }
        if (v.QueueSubmit(q, 1, &info, fence))
            return false;
        // Submit took ownership of every binary wait. Never wait twice, even on an I/O failure.
        if (present) {
            present->waitSemaphoreCount = 0;
            present->pWaitSemaphores = nullptr;
        }
        if (!v.WaitForFences(d, 1, &fence, VK_TRUE, UINT64_MAX))
            return true;
        v.QueueWaitIdle(q);
        return false;
    }
    bool staging(u64 bytes) {
        auto create = init<VkBufferCreateInfo>(VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO);
        create.size = bytes;
        create.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        if (v.CreateBuffer(d, &create, nullptr, &buffer)) {
            buffer = {};
            return false;
        }
        VkMemoryRequirements req{};
        v.GetBufferMemoryRequirements(d, buffer, &req);
        for (u32 i = 0; i < v.memory.memoryTypeCount; ++i) {
            if (!(req.memoryTypeBits & (1u << i)) ||
                !(v.memory.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT))
                continue;
            VkMemoryAllocateInfo ac{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, req.size, i};
            if (v.AllocateMemory(d, &ac, nullptr, &memory)) {
                memory = {};
                continue;
            }
            if (v.BindBufferMemory(d, buffer, memory, 0))
                return false;
            if (v.MapMemory(d, memory, 0, VK_WHOLE_SIZE, 0, &data)) {
                data = nullptr;
                return false;
            }
            return true;
        }
        return false;
    }
};

bool capture(Device& v, VkQueue q, u32 family, const Swap& s, VkPresentInfoKHR& info, const string& path) {
    if (!s.readable || !info.swapchainCount || info.pImageIndices[0] >= s.images.size())
        return false;
    bool bgra = s.format == VK_FORMAT_B8G8R8A8_UNORM || s.format == VK_FORMAT_B8G8R8A8_SRGB;
    bool ten = s.format == VK_FORMAT_A2B10G10R10_UNORM_PACK32;
    if (!bgra && !ten && s.format != VK_FORMAT_R8G8B8A8_UNORM && s.format != VK_FORMAT_R8G8B8A8_SRGB)
        return false;
    u32 w = s.extent.width, h = s.extent.height;
    u64 pixels = u64(w) * h;
    OneShot task(v);
    if (!task.begin(family) || !task.staging(pixels * 4))
        return false;
    auto barrier = init<VkImageMemoryBarrier>(VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER);
    barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = s.images[info.pImageIndices[0]];
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    barrier.oldLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    barrier.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    v.CmdPipelineBarrier(task.cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0,
                         nullptr, 0, nullptr, 1, &barrier);
    VkBufferImageCopy copy{};
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.imageExtent = {w, h, 1};
    v.CmdCopyImageToBuffer(task.cmd, barrier.image, barrier.newLayout, task.buffer, 1, &copy);
    std::swap(barrier.oldLayout, barrier.newLayout);
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    barrier.dstAccessMask = 0;
    VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_TRANSFER_WRITE_BIT,
                         VK_ACCESS_HOST_READ_BIT};
    v.CmdPipelineBarrier(task.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_HOST_BIT | VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 1, &host, 0,
                         nullptr, 1, &barrier);
    if (!task.submit(q, &info))
        return false;
    VkMappedMemoryRange range{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE, nullptr, task.memory, 0, VK_WHOLE_SIZE};
    if (v.InvalidateMappedMemoryRanges(v.handle, 1, &range))
        return false;
    string ppm = "P6\n" + std::to_string(w) + " " + std::to_string(h) + (ten ? "\n1023\n" : "\n255\n");
    ppm.reserve(ppm.size() + pixels * (ten ? 6 : 3));
    for (u64 i = 0; i < pixels; ++i) {
        auto p = static_cast<const u32*>(task.data)[i];
        if (ten) {
            // P6 above 255 stores big-endian samples. Preserve every RGB bit.
            for (unsigned shift : {0, 10, 20}) {
                u32 channel = (p >> shift) & 1023;
                ppm += char(channel >> 8);
                ppm += char(channel);
            }
        } else {
            ppm += char(p >> (bgra ? 16 : 0));
            ppm += char(p >> 8);
            ppm += char(p >> (bgra ? 0 : 16));
        }
    }
    return publish(path, ppm) && publish(path + ".done", "ok\n");
}

struct Tick {
    u64 value, available;
};
bool flush(Device& v, bool force = false) {
    auto& t = v.burst;
    std::vector<Tick> ticks(t.events.size() * 2);
    VkResult result = VK_SUCCESS;
    if (!ticks.empty())
        result = v.GetQueryPoolResults(v.handle, t.pool->handle, 0, ticks.size(), ticks.size() * sizeof(Tick),
                                       ticks.data(), sizeof(Tick),
                                       VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
    u32 missing = std::count_if(ticks.begin(), ticks.end(), [](auto& x) { return !x.available; });
    if (!force && missing && t.drain < 64)
        return false;

    auto path = v.dir + t.tag + ".";
    std::ofstream events(path + "events.csv"), shaders(path + "shaders.csv");
    events << "event,frame,op,parent,start_tick,end_tick,bits,available,gpu_us,w,h,format,samples,resolve,colors,"
              "depth_format,depth_samples,load,store,draws,indexed,vertices,indices,x,y,z,barriers,color_w,color_"
              "h,clears\n";
    shaders << "event,frame,pipeline,vs_sha,fs_sha,cs_sha,vs_bytes,fs_bytes,cs_bytes,vs_fnv,fs_fnv,cs_fnv,vs_"
               "match,fs_match,cs_match,raster_samples,sample_shading,min_sample_shading,has_sample_rate_spirv,"
               "draws,indexed,vertices,indices,dispatches,first_draw\n";
    u64 total = 0, bad = 0, unknown = 0;
    std::set<string> offenders;
    for (auto& e : t.events) {
        auto a = ticks[e.slot], b = ticks[e.slot + 1];
        bool ok = a.available && b.available;
        u64 delta = (b.value - a.value) & (UINT64_MAX >> (64 - e.bits));
        events << e.slot + 1 << ',' << e.frame << ',' << e.op << ',' << e.parent << ',' << a.value << ','
               << b.value << ',' << e.bits << ',' << ok << ',' << std::setprecision(12)
               << (ok ? delta * v.period / 1000 : 0) << ',' << e.w << ',' << e.h << ',' << e.color.fmt << ','
               << e.color.samples << ',' << e.resolve << ',' << e.colors << ',' << e.depth.fmt << ','
               << e.depth.samples << ',' << e.load << ',' << e.store << ',' << e.draws << ',' << e.indexed << ','
               << e.vertices << ',' << e.indices << ',' << e.x << ',' << e.y << ',' << e.z << ',' << e.barriers
               << ',' << e.color.w << ',' << e.color.h << ',' << e.clears << '\n';
        for (auto& [id, use] : e.uses) {
            auto& p = use.pipeline;
            shaders << e.slot + 1 << ',' << e.frame << ',' << id << ',' << p.vs.sha << ',' << p.fs.sha << ','
                    << p.cs.sha << ',' << p.vs.bytes << ',' << p.fs.bytes << ',' << p.cs.bytes << ',' << p.vs.fnv
                    << ',' << p.fs.fnv << ',' << p.cs.fnv << ',' << p.vs.matcher << ',' << p.fs.matcher << ','
                    << p.cs.matcher << ',' << p.samples << ',' << p.shading << ',' << p.minimum << ','
                    << p.fs.sample << ',' << use.draws << ',' << use.indexed << ',' << use.vertices << ','
                    << use.indices << ',' << use.dispatches << ',' << use.firstDraw << '\n';
            if (!e.parent && use.draws && (e.color.samples == 8 || e.depth.samples == 8 || p.samples == 8)) {
                total += use.draws;
                if (!id)
                    unknown += use.draws;
                if (p.shading || p.fs.sample) {
                    bad += use.draws;
                    if (!p.fs.sha.empty())
                        offenders.insert(p.fs.sha);
                    else if (!p.vs.sha.empty())
                        offenders.insert(p.vs.sha);
                }
            }
        }
    }
    shaders.close();
    events.close();
    std::ostringstream audit, meta;
    audit << "{\"draws_8x\":" << total << ",\"sample_shading_draws\":" << bad << ",\"unknown_draws\":" << unknown
          << ",\"offenders\":[";
    bool first = true;
    for (auto& s : offenders) {
        if (!first)
            audit << ',';
        audit << '"' << s << '"';
        first = false;
    }
    audit << "]}\n";
    meta << std::setprecision(12) << "{\"tag\":\"" << t.tag << "\",\"pid\":" << getpid()
         << ",\"first_frame\":" << t.first << ",\"frames\":" << std::min(t.count, v.frame - t.first)
         << ",\"requested_frames\":" << t.count << ",\"period_ns\":" << v.period << ",\"queries\":" << ticks.size()
         << ",\"missing\":" << missing << ",\"skipped\":" << t.skipped << ",\"result\":" << result
         << ",\"profile_draws\":" << (t.detailed && t.preReset ? "true" : "false") << "}\n";
    v.frames.flush();
    if (!(events && shaders && publish(path + "audit.json", audit.str()) &&
          publish(path + "meta.json", meta.str()) && publish(path + "done", "ok\n")))
        fprintf(stderr, "DevBench could not publish %s\n", path.c_str());
    for (auto& [_, b] : v.commands)
        if (b.pool == t.pool)
            b.scope = nullptr;
    t = Burst{};
    return true;
}

void control(Device& v, VkQueue q, u32 family, std::unique_lock<std::mutex>& lock) {
    auto& t = v.burst;
    if (t.pool) {
        if (v.recording && v.frame - t.first >= t.count)
            v.recording = false;
        if (v.recording || ++t.drain < 16 || !flush(v))
            return;
    }
    std::istringstream input(consume(v.dir + "request"));
    string mode, tag, extra;
    int count;
    if (!(input >> mode >> tag >> count) || input >> extra || (mode != "profile" && mode != "profile_draws") ||
        count < 1 || tag.size() > 180 || tag[0] == '.' ||
        tag.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-") != string::npos)
        return;
    unlink((v.dir + tag + ".done").c_str());
    auto pool = std::make_shared<Pool>();
    pool->device = v.handle;
    pool->destroy = v.DestroyQueryPool;
    t.detailed = mode == "profile_draws";
    t.capacity = std::clamp<u64>(u64(count) * (t.detailed ? 12000 : 1024), 65536, 1048576);
    VkQueryPoolCreateInfo ci{
        VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, nullptr, 0, VK_QUERY_TYPE_TIMESTAMP, t.capacity, 0};
    VkQueryPool handle{};
    if (v.CreateQueryPool(v.handle, &ci, nullptr, &handle)) {
        fprintf(stderr, "DevBench query pool allocation failed\n");
        return;
    }
    pool->handle = handle;
    t.pool = pool;
    t.tag = tag;
    t.first = v.frame;
    t.count = count;
    if (v.hostReset) {
        v.ResetQueryPool(v.handle, handle, 0, t.capacity);
        t.preReset = true;
    } else if (t.detailed) {
        // No active recording yet. Other queues must be able to record work
        // while this reset waits behind any pending present dependencies.
        lock.unlock();
        OneShot task(v);
        if (task.begin(family)) {
            v.CmdResetQueryPool(task.cmd, handle, 0, t.capacity);
            t.preReset = task.submit(q);
        }
        lock.lock();
    }
    v.recording = true;
}
VkResult QueuePresentKHR(VkQueue q, const VkPresentInfoKHR* p) {
    auto& v = lookup(q);
    Lock present(v.present);
    auto info = *p;
    Swap s;
    u32 family = ~0u;
    {
        Lock lock(v.guard);
        if (v.queues.contains(q))
            family = v.queues.at(q);
        if (p->swapchainCount && v.swaps.contains(p->pSwapchains[0])) {
            auto& current = v.swaps.at(p->pSwapchains[0]);
            s.extent = current.extent;
            if (v.capture)
                s = current;
        }
    }
    if (v.capture) {
        auto path = consume(v.dir + "capture");
        if (!path.empty()) {
            unlink((path + ".done").c_str());
            if (!capture(v, q, family, s, info, path))
                fprintf(stderr, "DevBench readback failed for %s\n", path.c_str());
        }
    }
    auto time = now();
    auto r = v.QueuePresentKHR(q, &info);
    auto end = now();
    std::unique_lock lock(v.guard);
    v.frames << v.frame << ',' << time << ',' << (v.previous ? (time - v.previous) / 1e6 : 0.) << ','
             << (end - time) / 1e6 << ',' << r << ',' << v.indexed.exchange(0) << ',' << v.draws.exchange(0) << ','
             << v.dispatches.exchange(0) << ',' << v.passes.exchange(0) << ',' << v.pipelines.exchange(0) << ','
             << s.extent.width << ',' << s.extent.height << '\n';
    if (!(v.frame % 8))
        v.frames.flush();
    v.previous = time;
    ++v.frame;
    control(v, q, family, lock);
    return r;
}

template <class T> T* chain(const void* ptr, VkStructureType type, VkLayerFunction f = VK_LAYER_LINK_INFO) {
    auto node = (T*)ptr;
    while (node && (node->sType != type || node->function != f))
        node = (T*)node->pNext;
    return node;
}
VkResult CreateInstance(const VkInstanceCreateInfo* p, const VkAllocationCallbacks* a, VkInstance* out) {
    auto node = chain<VkLayerInstanceCreateInfo>(p->pNext, VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO);
    if (!node || !node->u.pLayerInfo)
        return VK_ERROR_INITIALIZATION_FAILED;
    auto get = node->u.pLayerInfo->pfnNextGetInstanceProcAddr;
    node->u.pLayerInfo = node->u.pLayerInfo->pNext;
    auto create = (PFN_vkCreateInstance)get(nullptr, "vkCreateInstance");
    auto r = create(p, a, out);
    if (!r) {
        Lock lock(registry);
        instances.emplace(key(*out), Instance{*out, get, directory()});
    }
    return r;
}
void DestroyInstance(VkInstance i, const VkAllocationCallbacks* a) {
    auto get = instance(i).next;
    {
        Lock lock(registry);
        instances.erase(key(i));
    }
    ((PFN_vkDestroyInstance)get(i, "vkDestroyInstance"))(i, a);
}
VkResult CreateDevice(VkPhysicalDevice gpu, const VkDeviceCreateInfo* p, const VkAllocationCallbacks* a,
                      VkDevice* out) {
    auto node = chain<VkLayerDeviceCreateInfo>(p->pNext, VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO);
    if (!node || !node->u.pLayerInfo)
        return VK_ERROR_INITIALIZATION_FAILED;
    auto parent = instance(gpu);
    auto gi = node->u.pLayerInfo->pfnNextGetInstanceProcAddr;
    auto gd = node->u.pLayerInfo->pfnNextGetDeviceProcAddr;
    node->u.pLayerInfo = node->u.pLayerInfo->pNext;
    auto loader = chain<VkLayerDeviceCreateInfo>(p->pNext, VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO,
                                                 VK_LOADER_DATA_CALLBACK);
    auto create = (PFN_vkCreateDevice)gi(parent.handle, "vkCreateDevice");
    auto r = create(gpu, p, a, out);
    if (r)
        return r;
    auto dev = std::make_unique<Device>();
    auto& v = *dev;
    v.handle = *out;
    v.gpu = gpu;
    v.next = gd;
    v.dir = parent.dir;
    v.DestroyDevice = (PFN_vkDestroyDevice)gd(*out, "vkDestroyDevice");
    if (!v.dir.empty()) {
        if (loader)
            v.setLoader = loader->u.pfnSetDeviceLoaderData;
#define GET(n) v.n = (PFN_vk##n)gd(*out, "vk" #n);
        HOOKS(GET)
        INTERNAL(GET)
#undef GET
#define INSTANCE(n) ((PFN_vk##n)gi(parent.handle, "vk" #n))
            v.caps = INSTANCE(GetPhysicalDeviceSurfaceCapabilitiesKHR);
        auto info = INSTANCE(GetPhysicalDeviceQueueFamilyProperties);
        u32 n = 0;
        info(gpu, &n, nullptr);
        v.families.resize(n);
        info(gpu, &n, v.families.data());
        VkPhysicalDeviceProperties props{};
        INSTANCE(GetPhysicalDeviceProperties)(gpu, &props);
        INSTANCE(GetPhysicalDeviceMemoryProperties)(gpu, &v.memory);
#undef INSTANCE
        v.period = props.limits.timestampPeriod;
        v.capture = enabled("DEVBENCH_CAPTURE_ENABLE");
        auto core = find<VkPhysicalDeviceVulkan12Features>(p->pNext,
                                                           VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES);
        auto ext = find<VkPhysicalDeviceHostQueryResetFeatures>(
            p->pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_HOST_QUERY_RESET_FEATURES);
        if (!v.ResetQueryPool)
            v.ResetQueryPool = v.ResetQueryPoolEXT;
        v.hostReset = v.ResetQueryPool && ((core && core->hostQueryReset) || (ext && ext->hostQueryReset));
        auto log = [&](auto& file, const char* name, const char* header) {
            file.open(v.dir + name + "-" + std::to_string(getpid()) + ".csv", std::ios::app);
            if (file.tellp() == 0)
                file << header << std::endl;
            file << std::fixed << std::setprecision(6);
        };
        log(v.frames, "frames",
            "frame,mono_ns,dt_ms,present_ms,result,indexed,draws,dispatches,passes,pipelines,swap_w,swap_h");
        log(v.swaplog, "swapchain", "mono_ns,width,height,format,present_mode,images,usage");
    }
    Lock lock(registry);
    devices.emplace(key(*out), std::move(dev));
    ++generation;
    return r;
}
void DestroyDevice(VkDevice d, const VkAllocationCallbacks* a) {
    std::unique_ptr<Device> v;
    {
        Lock lock(registry);
        auto node = devices.extract(key(d));
        v = std::move(node.mapped());
        ++generation;
    }
    if (v->burst.pool)
        flush(*v, true);
    v->commands.clear();
    v->DestroyDevice(d, a);
}
#define MATCH(n)                                                                                                  \
    if (!strcmp(name, "vk" #n))                                                                                   \
        return (PFN_vkVoidFunction)n;
PFN_vkVoidFunction GetDeviceProcAddr(VkDevice d, const char* name) {
    MATCH(GetDeviceProcAddr)
    if (!d)
        return nullptr;
    auto& v = lookup(d);
    auto fn = v.next(d, name);
    if (!fn)
        return nullptr;
    MATCH(DestroyDevice)
    if (!v.dir.empty()) {
        HOOKS(MATCH)
    }
    return fn;
}
PFN_vkVoidFunction GetInstanceProcAddr(VkInstance i, const char* name) {
    MATCH(GetInstanceProcAddr)
    MATCH(GetDeviceProcAddr)
    MATCH(CreateInstance)
    if (!i) return nullptr;
    auto v = instance(i);
    auto fn = v.next(i, name);
    if (!fn)
        return nullptr;
    MATCH(CreateDevice)
    MATCH(DestroyInstance)
    MATCH(DestroyDevice)
    if (!v.dir.empty()) {
        HOOKS(MATCH)
    }
    return fn;
}
} // namespace
extern "C" __attribute__((visibility("default"))) VKAPI_ATTR VkResult VKAPI_CALL
vkNegotiateLoaderLayerInterfaceVersion(VkNegotiateLayerInterface* p) {
    if (!p || p->loaderLayerInterfaceVersion < 2)
        return VK_ERROR_INITIALIZATION_FAILED;
    p->loaderLayerInterfaceVersion = 2;
    p->pfnGetInstanceProcAddr = GetInstanceProcAddr;
    p->pfnGetDeviceProcAddr = GetDeviceProcAddr;
    p->pfnGetPhysicalDeviceProcAddr = nullptr;
    return VK_SUCCESS;
}
