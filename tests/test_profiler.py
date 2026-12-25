"""Offline burst fixtures plus an opt-in real Vulkan/SyncVal stress test."""
import json
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

from devbench.profiler import (AO, BLOOM, BUCKETS, EFFECTS, MOTION, SKIN,
                               analyze_profile, classify_pass, load_profile, read_frames)


class ProfileTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.meta = dict(first_frame=11, frames=2, period_ns=1000, missing=0, pid=123, queries=10)
        self.audit = dict(draws_8x=13, sample_shading_draws=1, offenders=["a"*64])
        for kind, obj in (("meta", self.meta), ("audit", self.audit)):
            (self.root/f"park.{kind}.json").write_text(json.dumps(obj))
        (self.root/"frames-123.csv").write_text(
            "frame,mono_ns,dt_ms,present_ms,swap_w,swap_h\n"
            "10,0,0,1.0,2560,1440\n11,10,5.25,1.0,2560,1440\n12,20,5.75,1.0,2560,1440\n13,")
        (self.root/"park.events.csv").write_text(
            "event,frame,op,parent,start_tick,end_tick,bits,available,gpu_us,w,h,format,samples,draws,x,y,z,barriers\n"
            "1,11,render,0,250,24,8,1,30,2560,1440,122,8,3,0,0,0,0\n"
            "3,11,draw,1,251,15,8,1,20,0,0,0,0,1,0,0,0,0\n"
            "5,11,barrier,0,26,28,8,1,2,0,0,0,0,0,0,0,0,1\n"
            "7,11,dispatch,0,30,36,8,1,6,0,0,0,0,0,40,40,1,0\n"
            "9,12,render,0,100,140,8,1,40,2560,1440,122,8,20,0,0,0,0\n")
        motion = "7713bf84f7d4e1ad" + "0"*48
        (self.root/"park.shaders.csv").write_text(
            "event,frame,pipeline,vs_sha,fs_sha,cs_sha,fs_fnv,draws,dispatches\n"
            f"1,11,1,,{motion},,0000000000000001,1,0\n"
            f"1,11,2,,{'a'*64},,,2,0\n3,11,1,,{motion},,,1,0\n"
            f"7,11,3,,,{'b'*64},,0,1\n9,12,4,,{'c'*64},,,20,0\n")

    def test_read(self):
        data = load_profile(self.root/"park.done")
        self.assertEqual(data["meta"], self.meta)
        self.assertEqual(data["audit"], self.audit)
        self.assertEqual(data["shaders"][0]["fs_fnv"], "0000000000000001")
        self.assertEqual([x["dt_ms"] for x in data["frames"]], [5.25, 5.75])
        self.assertEqual(len(read_frames(self.root/"frames-123.csv")), 3)

    def test_passes_gaps_wrap_draws_and_percentiles(self):
        result = analyze_profile(self.root, "park")
        self.assertTrue(result["valid"])
        self.assertFalse(result["sample_shading_ok"])
        self.assertEqual(result["barriers_per_frame"], .5)
        self.assertEqual(result["gpu_ms"], .041)
        self.assertAlmostEqual(result["non_r32_gpu_ms"], .026)
        self.assertEqual(set(result["passes"]), set(BUCKETS))
        self.assertEqual(result["passes"][MOTION]["mean_us"], 10)
        self.assertEqual(result["passes"][EFFECTS]["mean_us"], 5)
        self.assertEqual(result["passes"]["Gaps"]["mean_us"], 2)
        self.assertEqual(result["passes"]["C2"]["median_us"], 3)
        self.assertEqual(result["passes"]["R26"]["p95_us"], 38)
        self.assertEqual(result["passes"]["R26"]["p99_us"], 39.6)
        self.assertEqual(sum(r["gpu_us"] for r in result["shaders"]), 76)
        json.dumps(result, allow_nan=False)

    def test_nested_draw_not_required(self):
        data = load_profile(self.root, "park")
        data["events"].pop(1)
        data["meta"]["queries"] -= 2
        result = analyze_profile(data)
        self.assertEqual(result["passes"][MOTION]["mean_us"], 5)
        self.assertEqual(result["passes"][EFFECTS]["mean_us"], 10)
        self.assertEqual(result["shaders"][0]["attribution"], "estimated")

    def test_bad_or_incomplete_timing_is_not_a_pass(self):
        for key in ("missing", "skipped", "result", "queries", "requested_frames"):
            data = load_profile(self.root, "park")
            data["meta"][key] = 1
            self.assertFalse(analyze_profile(data)["valid"], key)
        data = load_profile(self.root, "park")
        data["events"][0]["available"] = 0
        self.assertFalse(analyze_profile(data)["valid"])

    def test_pass_shapes_and_signatures(self):
        def render(fmt, **kwargs):
            return dict(op="render", format=fmt, w=2560, h=1440, draws=1, **kwargs)
        for event, previous, expected in (
            (render(0, depth_format=129), None, "R07"),
            (render(100, resolve=2), "R07", "R08/DR"),
            (dict(op="render", format=0, w=2048, h=2048, depth_format=126, draws=500), None, "R09"),
            (render(37, samples=1), "R09", "R10"), (render(37, samples=8), "R10", "R11"),
            (dict(op="resolve", x=16), None, "X1"), (render(9), "C2", AO),
            (render(122, colors=2), AO, SKIN), (render(122), "R26", "R27"),
            (render(122), "R27", "R29"), (render(122), "R29", EFFECTS),
            (dict(op="render", format=122, w=160, h=90, draws=1), EFFECTS, BLOOM),
            (render(122), BLOOM, "R50"), (render(44, samples=1), "R50", "R53"),
            (dict(op="dispatch", x=80, y=48, z=1), None, "C1"),
            (dict(op="dispatch", x=80, y=80, z=1), None, "C2"),
            (dict(op="dispatch", x=40, y=40, z=1), None, "C2"),
            (dict(op="fill"), None, "Other"),
        ):
            self.assertEqual(classify_pass(event, previous=previous), expected, event)
        self.assertEqual(classify_pass(render(122), [dict(fs_match="probe_reader", draws=1)]), "R26")
        self.assertEqual(classify_pass(dict(op="dispatch_indirect"),
            [dict(cs_sha="dd5056e91c4218f5"+"f"*48, dispatches=1)]), "C1")


# Small native workload with no game, Steam, or NVR dependency. Opt in on a
# Vulkan 1.4 X11 system with validation installed and a built profiler.
WORKLOAD = r"""
#define VK_USE_PLATFORM_XLIB_KHR
#include <vulkan/vulkan.h>
#include <cassert>
#include <fstream>
#include <vector>
#include <string>
#include <unistd.h>
#define OK(expr) do { auto status=(expr);assert(status==VK_SUCCESS || status==VK_SUBOPTIMAL_KHR); } while(false)
int main(){
    auto display=XOpenDisplay(nullptr);
    assert(display);
    XSetWindowAttributes attr{};attr.override_redirect=True;
    auto window=XCreateWindow(display,DefaultRootWindow(display),0,0,64,64,0,CopyFromParent,
        InputOutput,CopyFromParent,CWOverrideRedirect,&attr);
    XMapWindow(display,window);XSync(display,False);
    const char* names[]={VK_KHR_SURFACE_EXTENSION_NAME,VK_KHR_XLIB_SURFACE_EXTENSION_NAME};
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};app.apiVersion=VK_API_VERSION_1_4;
    VkInstanceCreateInfo ic{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ic.pApplicationInfo=&app;ic.enabledExtensionCount=2;ic.ppEnabledExtensionNames=names;
    VkInstance i;OK(vkCreateInstance(&ic,nullptr,&i));
    VkXlibSurfaceCreateInfoKHR surfaceInfo{VK_STRUCTURE_TYPE_XLIB_SURFACE_CREATE_INFO_KHR,nullptr,0,display,window};
    VkSurfaceKHR surface;OK(vkCreateXlibSurfaceKHR(i,&surfaceInfo,nullptr,&surface));
    uint32_t n=0;OK(vkEnumeratePhysicalDevices(i,&n,nullptr));
    std::vector<VkPhysicalDevice> devices(n);OK(vkEnumeratePhysicalDevices(i,&n,devices.data()));
    auto gpu=devices.at(0);
    VkBool32 supported;OK(vkGetPhysicalDeviceSurfaceSupportKHR(gpu,0,surface,&supported));assert(supported);
    float priority=1;
    VkDeviceQueueCreateInfo qi{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,nullptr,0,0,1,&priority};
    const char* ext=VK_KHR_SWAPCHAIN_EXTENSION_NAME;
    VkPhysicalDeviceVulkan14Features f14{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_4_FEATURES};
    f14.maintenance5=true;
    VkPhysicalDeviceVulkan13Features f13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,&f14};
    f13.dynamicRendering=true;f13.synchronization2=true;
    VkPhysicalDeviceFeatures features{};features.sampleRateShading=VK_TRUE;
    VkDeviceCreateInfo dc{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,&f13,0,1,&qi,0,nullptr,1,&ext,&features};
    VkDevice d;OK(vkCreateDevice(gpu,&dc,nullptr,&d));
    VkQueue q;vkGetDeviceQueue(d,0,0,&q);
    VkSurfaceCapabilitiesKHR caps;OK(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(gpu,surface,&caps));
    VkSwapchainCreateInfoKHR sc{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    sc.surface=surface;sc.minImageCount=caps.minImageCount;sc.imageFormat=VK_FORMAT_B8G8R8A8_UNORM;
    sc.imageExtent=caps.currentExtent;sc.imageArrayLayers=1;sc.imageUsage=VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    sc.preTransform=caps.currentTransform;sc.compositeAlpha=VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;sc.presentMode=VK_PRESENT_MODE_FIFO_KHR;
    VkSwapchainKHR swap;OK(vkCreateSwapchainKHR(d,&sc,nullptr,&swap));
    OK(vkGetSwapchainImagesKHR(d,swap,&n,nullptr));std::vector<VkImage> images(n);
    OK(vkGetSwapchainImagesKHR(d,swap,&n,images.data()));
    std::vector<VkImageView> views(n);
    for(unsigned j=0;j<n;++j){
        VkImageViewCreateInfo vc{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vc.image=images[j];vc.format=sc.imageFormat;vc.viewType=VK_IMAGE_VIEW_TYPE_2D;
        vc.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
        OK(vkCreateImageView(d,&vc,nullptr,&views[j]));
    }
    VkCommandPoolCreateInfo pc{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,nullptr,VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,0};
    VkCommandPool pool;OK(vkCreateCommandPool(d,&pc,nullptr,&pool));
    VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,nullptr,pool,VK_COMMAND_BUFFER_LEVEL_PRIMARY,1};
    VkCommandBuffer c;OK(vkAllocateCommandBuffers(d,&ai,&c));
    VkSemaphoreCreateInfo sem{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    VkSemaphore acquired,ready;OK(vkCreateSemaphore(d,&sem,nullptr,&acquired));OK(vkCreateSemaphore(d,&sem,nullptr,&ready));
    VkPipelineLayoutCreateInfo lc{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    VkPipelineLayout layout;OK(vkCreatePipelineLayout(d,&lc,nullptr,&layout));
    std::ifstream file("compute.spv",std::ios::binary|std::ios::ate);
    std::vector<uint32_t> words(file.tellg()/4);file.seekg(0);file.read((char*)words.data(),words.size()*4);
    VkShaderModuleCreateInfo mc{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,nullptr,0,words.size()*4,words.data()};
    VkShaderModule shader;OK(vkCreateShaderModule(d,&mc,nullptr,&shader));
    VkPipeline pipelines[2];
    for(int j=0;j<2;++j){
        VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        ci.layout=layout;ci.stage={VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,j?&mc:nullptr,0,VK_SHADER_STAGE_COMPUTE_BIT,j?nullptr:shader,"main"};
        OK(vkCreateComputePipelines(d,nullptr,1,&ci,nullptr,&pipelines[j]));
    }
    vkDestroyShaderModule(d,shader,nullptr);
    VkImageCreateInfo target{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    target.imageType=VK_IMAGE_TYPE_2D;target.format=sc.imageFormat;target.extent={64,64,1};
    target.mipLevels=target.arrayLayers=1;target.samples=VK_SAMPLE_COUNT_8_BIT;
    target.usage=VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    VkImage image;OK(vkCreateImage(d,&target,nullptr,&image));
    VkMemoryRequirements req;vkGetImageMemoryRequirements(d,image,&req);
    VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,nullptr,req.size,unsigned(__builtin_ctz(req.memoryTypeBits))};
    VkDeviceMemory memory;OK(vkAllocateMemory(d,&alloc,nullptr,&memory));
    OK(vkBindImageMemory(d,image,memory,0));
    VkImageViewCreateInfo vc{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vc.image=image;vc.format=sc.imageFormat;vc.viewType=VK_IMAGE_VIEW_TYPE_2D;
    vc.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
    VkImageView view;OK(vkCreateImageView(d,&vc,nullptr,&view));
    std::vector<uint32_t> code[2];
    VkShaderModuleCreateInfo modules[2];
    VkPipelineShaderStageCreateInfo stages[2];
    for(unsigned j=0;j<2;j++){
        std::ifstream in(j?"fs.spv":"vs.spv",std::ios::binary|std::ios::ate);
        code[j].resize(in.tellg()/4);in.seekg(0);in.read((char*)code[j].data(),code[j].size()*4);
        modules[j]={VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,nullptr,0,code[j].size()*4,code[j].data()};
        stages[j]={VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,&modules[j],0,
            j?VK_SHADER_STAGE_FRAGMENT_BIT:VK_SHADER_STAGE_VERTEX_BIT,nullptr,"main"};
    }
    VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    ia.topology=VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkViewport viewport{0,0,64,64,0,1};VkRect2D rect{{0,0},{64,64}};
    VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,nullptr,0,1,&viewport,1,&rect};
    VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    raster.lineWidth=1;
    VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    ms.rasterizationSamples=target.samples;
    VkPipelineColorBlendAttachmentState blend{};blend.colorWriteMask=15;
    VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    cb.attachmentCount=1;cb.pAttachments=&blend;
    VkPipelineRenderingCreateInfo ri{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,nullptr,0,1,&sc.imageFormat};
    VkGraphicsPipelineCreateInfo ci{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,&ri};
    ci.layout=layout;ci.stageCount=2;ci.pStages=stages;ci.pVertexInputState=&vi;ci.pInputAssemblyState=&ia;
    ci.pViewportState=&vp;ci.pRasterizationState=&raster;ci.pMultisampleState=&ms;ci.pColorBlendState=&cb;
    VkPipeline graphics;OK(vkCreateGraphicsPipelines(d,nullptr,1,&ci,nullptr,&graphics));
    std::ofstream("capture")<<"image.ppm\n";
    for(unsigned burst=0;burst<21;++burst){
        auto tag="zone"+std::to_string(burst);
        std::ofstream("request")<<(burst%2?"profile_draws ":"profile ")<<tag<<" 2\n";
        for(unsigned j=0;j<22 && access((tag+".done").c_str(),F_OK);++j){
            uint32_t index;OK(vkAcquireNextImageKHR(d,swap,UINT64_MAX,acquired,nullptr,&index));
            VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,nullptr,VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
            OK(vkBeginCommandBuffer(c,&begin));
            vkCmdBindPipeline(c,VK_PIPELINE_BIND_POINT_COMPUTE,pipelines[j%2]);vkCmdDispatch(c,1,1,1);
            VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            barrier.image=images[index];barrier.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
            barrier.srcQueueFamilyIndex=barrier.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
            barrier.newLayout=VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            barrier.dstAccessMask=VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
            VkImageMemoryBarrier barriers[]={barrier,barrier};barriers[1].image=image;
            vkCmdPipelineBarrier(c,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,0,0,nullptr,0,nullptr,2,barriers);
            VkRenderingAttachmentInfo color{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
            color.imageView=view;color.imageLayout=barrier.newLayout;color.loadOp=VK_ATTACHMENT_LOAD_OP_CLEAR;
            color.resolveImageView=views[index];color.resolveMode=VK_RESOLVE_MODE_AVERAGE_BIT;
            color.resolveImageLayout=barrier.newLayout;
            color.storeOp=VK_ATTACHMENT_STORE_OP_STORE;color.clearValue.color.float32[0]=1;
            VkRenderingInfo render{VK_STRUCTURE_TYPE_RENDERING_INFO};
            render.renderArea.extent=sc.imageExtent;render.layerCount=1;render.colorAttachmentCount=1;render.pColorAttachments=&color;
            vkCmdBeginRendering(c,&render);
            vkCmdBindPipeline(c,VK_PIPELINE_BIND_POINT_GRAPHICS,graphics);
            vkCmdDraw(c,3,1,0,0);
            vkCmdEndRendering(c);
            barrier.oldLayout=barrier.newLayout;barrier.newLayout=VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
            barrier.srcAccessMask=VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;barrier.dstAccessMask=0;
            vkCmdPipelineBarrier(c,VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,0,0,nullptr,0,nullptr,1,&barrier);
            OK(vkEndCommandBuffer(c));
            VkPipelineStageFlags stage=VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
            VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO,nullptr,1,&acquired,&stage,1,&c,1,&ready};
            OK(vkQueueSubmit(q,1,&submit,nullptr));
            VkPresentInfoKHR present{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,nullptr,1,&ready,1,&swap,&index};
            OK(vkQueuePresentKHR(q,&present));OK(vkQueueWaitIdle(q));
        }
    }
    vkDestroyCommandPool(d,pool,nullptr);
    vkDestroyPipeline(d,graphics,nullptr);vkDestroyImageView(d,view,nullptr);
    vkDestroyImage(d,image,nullptr);vkFreeMemory(d,memory,nullptr);
    for(auto pipeline:pipelines)vkDestroyPipeline(d,pipeline,nullptr);
    vkDestroyPipelineLayout(d,layout,nullptr);
    vkDestroySemaphore(d,acquired,nullptr);vkDestroySemaphore(d,ready,nullptr);
    for(auto view:views)vkDestroyImageView(d,view,nullptr);
    vkDestroySwapchainKHR(d,swap,nullptr);vkDestroyDevice(d,nullptr);
    vkDestroySurfaceKHR(i,surface,nullptr);vkDestroyInstance(i,nullptr);
    XDestroyWindow(display,window);XCloseDisplay(display);
}
"""


@unittest.skipUnless(os.getenv("DEVBENCH_TEST_VULKAN") == "1", "opt-in Vulkan hardware test")
class NativeTest(unittest.TestCase):
    def test_persistent_session(self):
        import hashlib
        base = Path("/home/flippy/.cache/na-render.r0A5gU24")
        layers = Path(__file__).resolve().parents[1]/"layers"
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            subprocess.run(["g++", "-std=c++20", "-x", "c++", "-", "-o", "workload",
                            f"-I{base}/dev/usr/include", "-lvulkan", "-lX11"],
                           input=WORKLOAD, cwd=root, text=True, check=True)
            for name, stage, source in (
                ("compute", "comp", "layout(local_size_x=1) in; void main(){}"),
                ("vs", "vert", "void main(){gl_Position=vec4((gl_VertexIndex==1?3:-1),(gl_VertexIndex==2?3:-1),0,1);}"),
                ("fs", "frag", "layout(location=0) out vec4 c; void main(){c=vec4(gl_SampleID>=0?1:0,0,0,1);}"),
            ):
                subprocess.run(["glslangValidator", "--stdin", "-S", stage, "-V", "-o", name+".spv"],
                               input="#version 450\n"+source+"\n", cwd=root, text=True, check=True)
            env = dict(os.environ, VK_ADD_LAYER_PATH=f"{layers}:{base}/validate/vvl",
                       VK_INSTANCE_LAYERS="VK_LAYER_LOCAL_nier_devbench:VK_LAYER_KHRONOS_validation",
                       VK_LAYER_VALIDATE_SYNC="1", DEVBENCH_PROF_ANY_PROCESS="1",
                       DEVBENCH_PROF_DIR=tmp, DEVBENCH_CAPTURE_ENABLE="1", XDG_CACHE_HOME=tmp,
                       __GL_SHADER_DISK_CACHE="0")
            run = subprocess.run(["./workload"], env=env, cwd=root, capture_output=True, timeout=60, text=True)
            logs = run.stdout + run.stderr
            self.assertEqual(run.returncode, 0, logs)
            self.assertNotRegex(logs, r"VUID-|SYNC-HAZARD|Validation Error|ERROR", logs)
            self.assertTrue((root/"image.ppm.done").exists())
            self.assertEqual((root/"image.ppm").read_bytes(), b"P6\n64 64\n255\n"+b"\xff\0\0"*4096)
            digest = hashlib.sha256((root/"compute.spv").read_bytes()).hexdigest()
            for i in range(21):
                done = root/f"zone{i}.done"
                self.assertTrue(done.exists())
                result = analyze_profile(done)
                self.assertTrue(result["valid"], result["meta"])
                self.assertEqual(result["meta"]["queries"], 16 + (i % 2)*4)
                self.assertEqual(result["barriers_per_frame"], 2)
                self.assertEqual([s["cs_sha"] for s in result["shaders"] if s["cs_sha"]], [digest, digest])
                fs = hashlib.sha256((root/"fs.spv").read_bytes()).hexdigest()
                self.assertEqual(result["audit"]["offenders"], [fs])
                self.assertEqual(result["audit"]["draws_8x"], 2)
                self.assertEqual(result["audit"]["sample_shading_draws"], 2)
