// Draws the overlay UI into the app's swapchain images right before present.
#include "game.h"
#include "gpu_track.h"
#include "hdr.h"
#include "layer.h"
#include "price_check.h"
#include "rml_renderer.h"
#include "screen_scan.h"
#include "ui.h"
#include "wl_input.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>

struct OverlayImage {
    VkImage image = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkFramebuffer framebuffer = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    VkSemaphore done = VK_NULL_HANDLE;
    // composite.frag's inputs (this image, the swapchain's UI image), made
    // on first use: the renderer comes after the swapchain's set-up.
    VkDescriptorSet composite_set = VK_NULL_HANDLE;
};

struct OverlaySwapchain {
    VkSwapchainKHR handle = VK_NULL_HANDLE;
    VkFormat format = VK_FORMAT_UNDEFINED;
    // What its pixels are in (effective_color_space, hdr.h), and what the
    // app asked for.
    VkColorSpaceKHR color_space = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    VkColorSpaceKHR created_color_space = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    VkExtent2D extent = {};
    uint32_t min_images = 2;
    // Set up lazily on first present, once we know which queue presents it.
    bool ready = false;
    bool unsupported = false;
    bool can_copy = false;  // created with TRANSFER_SRC (layer.cpp)
    // Created with SAMPLED, in a format that filters: GPU label tracking.
    bool can_sample = false;
    // HDR10 with INPUT_ATTACHMENT (layer.cpp): the UI is drawn into ui_image
    // and blended over the frame in linear light (create_render_pass).
    bool composite = false;
    VkImage ui_image = VK_NULL_HANDLE;
    VkDeviceMemory ui_memory = VK_NULL_HANDLE;
    VkImageView ui_view = VK_NULL_HANDLE;
    VkRenderPass render_pass = VK_NULL_HANDLE;
    VkCommandPool pool = VK_NULL_HANDLE;
    std::vector<OverlayImage> images;
};

// The frame around the cursor at a price check (PriceCheck::capture_wanted),
// copied into a host-visible buffer along with the overlay's own drawing and
// read once that frame's fence signals.
struct CaptureReadback {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    void* mapped = nullptr;
    // Pending while set: the swapchain image whose submission copies it.
    OverlaySwapchain* swapchain = nullptr;
    VkFence fence = VK_NULL_HANDLE;
    uint64_t id = 0;
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkColorSpaceKHR color_space = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    int x = 0, y = 0, width = 0, height = 0;
    float cursor_x = 0, cursor_y = 0, cell = 0;
    // PoE2's Runeshape panel's place, after the above in the buffer (0 wide: not asked for).
    int panel_x = 0, panel_y = 0, panel_width = 0, panel_height = 0, frame_height = 0;
};

// Copies for the display scan (screen_scan.h): now and then the whole frame,
// and each frame small regions around the tooltips it tracks. Like the
// capture above, but the buffer stays (grown as needed) while scanning.
struct ScanReadback {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    void* mapped = nullptr;
    VkDeviceSize capacity = 0;
    // Pending while set, like CaptureReadback's.
    OverlaySwapchain* swapchain = nullptr;
    VkFence fence = VK_NULL_HANDLE;
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkColorSpaceKHR color_space = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    bool whole = false;  // the whole frame (width x height); else `regions`
    int width = 0, height = 0;
    std::vector<ScreenScan::Region> regions;
    std::chrono::steady_clock::time_point at;  // when its frame was presented
    uint64_t seq = 0;
};

// Tracking copies on their way at once: one a frame, each back a frame or
// two later (the swapchain's images).
constexpr int kRegionCopies = 3;

struct OverlayDevice {
    std::mutex lock;
    CaptureReadback capture;
    ScreenScan scan;
    ScanReadback scan_frame;
    std::array<ScanReadback, kRegionCopies> scan_regions;
    uint64_t region_seq = 0;
    std::vector<std::unique_ptr<OverlaySwapchain>> swapchains;

    // The UI is created on first present, once a queue and format are known.
    // ui is destroyed before renderer: shutting RmlUi down releases textures.
    std::unique_ptr<RmlRenderer> renderer;
    std::unique_ptr<OverlayUi> ui;
    // Display labels tracked on the GPU (gpu_track.h); null if the queue
    // can't compute or it couldn't be set up. Goes before the renderer.
    std::unique_ptr<GpuTracker> gpu;
    bool gpu_tried = false;
    VkRenderPass ui_render_pass = VK_NULL_HANDLE;
    VkFormat ui_format = VK_FORMAT_UNDEFINED;
    VkColorSpaceKHR ui_color_space = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    bool ui_composite = false;
    bool ui_failed = false;
    float logged_paper_white = 0;  // the HDR overlay's white, last logged

    // Created with the device so the uinput keyboard has time to show up in
    // the compositor before the first hotkey.
    PriceCheck price_check;

    // POE_WAYTRADE_SNAPSHOT=<file.ppm>: save one rendered frame (the app's own
    // image, game plus overlay) a few seconds in, for checking the UI.
    // POE_WAYTRADE_SNAPSHOT_FRAMES: after how many frames (300), for a slow
    // daemon reply such as a trade search.
    const char* snapshot_path = getenv("POE_WAYTRADE_SNAPSHOT");
    int snapshot_frames = getenv("POE_WAYTRADE_SNAPSHOT_FRAMES") ? atoi(getenv("POE_WAYTRADE_SNAPSHOT_FRAMES")) : 300;
    int frames = 0;

    // POE_WAYTRADE_TRACK_LOG: how long our part of each present takes (the
    // CPU time the game waits for us), logged every couple of seconds.
    bool time_log = getenv("POE_WAYTRADE_TRACK_LOG") != nullptr;
    std::chrono::steady_clock::time_point time_since{};
    double time_sum = 0, time_max = 0;
    int time_frames = 0;
};

namespace {

// RmlUi is a process-wide singleton, so the overlay is bound to one device.
std::atomic<DeviceData*> g_overlay_device{nullptr};

#define VK_CHECK(expr)                                                  \
    do {                                                                \
        VkResult r_ = (expr);                                           \
        if (r_ != VK_SUCCESS) {                                         \
            poe_log("%s failed: %d (%s:%d)", #expr, r_, __FILE__, __LINE__); \
            return false;                                               \
        }                                                               \
    } while (0)

// What the UI image is (OverlaySwapchain::composite): blending into an _SRGB
// format happens in linear light, and reading it back decodes.
constexpr VkFormat kUiFormat = VK_FORMAT_R8G8B8A8_SRGB;

// Drawing the overlay over the game's frame in the swapchain image. Without
// `composite`, one subpass draws the UI straight into it. With it (HDR10),
// subpass 0 draws the UI into its own image (attachment 1), where the GPU
// blends it in linear light, and subpass 1 reads both and blends the UI over
// the game's PQ pixels in linear light too (composite.frag), writing them
// back in place. Straight into an HDR10 image, the GPU would blend PQ values,
// which thins text to a blur (its anti-aliased edges all but vanish).
VkRenderPass create_render_pass(DeviceData* dev, VkFormat format, bool composite) {
    VkAttachmentDescription atts[2] = {};
    atts[0].format = format;
    atts[0].samples = VK_SAMPLE_COUNT_1_BIT;
    atts[0].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;  // keep the game's frame
    atts[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    atts[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    atts[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    atts[0].initialLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    atts[0].finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    atts[1].format = kUiFormat;
    atts[1].samples = VK_SAMPLE_COUNT_1_BIT;
    atts[1].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    atts[1].storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    atts[1].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    atts[1].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    atts[1].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    atts[1].finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

    VkAttachmentReference direct = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkAttachmentReference ui = {1, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    // Subpass 1 reads the frame where it writes it: GENERAL, as Vulkan wants
    // for an attachment that's both. Each pixel is read and written by one
    // invocation of one draw, so the read sees the game's pixel.
    VkAttachmentReference inputs[2] = {{0, VK_IMAGE_LAYOUT_GENERAL}, {1, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}};
    VkAttachmentReference frame = {0, VK_IMAGE_LAYOUT_GENERAL};
    uint32_t preserve = 0;
    VkSubpassDescription subs[2] = {};
    subs[0].pipelineBindPoint = subs[1].pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subs[0].colorAttachmentCount = 1;
    subs[0].pColorAttachments = composite ? &ui : &direct;
    if (composite) {
        subs[0].preserveAttachmentCount = 1;
        subs[0].pPreserveAttachments = &preserve;
        subs[1].inputAttachmentCount = 2;
        subs[1].pInputAttachments = inputs;
        subs[1].colorAttachmentCount = 1;
        subs[1].pColorAttachments = &frame;
    }

    VkSubpassDependency deps[3] = {};
    // The game's drawing (the present's semaphores are waited for at this
    // stage), and composited, the last frame's use of the UI image, which
    // the swapchain's images share.
    deps[0].srcSubpass = VK_SUBPASS_EXTERNAL;
    deps[0].dstSubpass = 0;
    deps[0].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    deps[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    deps[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    if (composite) {
        deps[0].srcStageMask |= VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        deps[0].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        // The game's frame, read in subpass 1's fragment shader.
        deps[1].srcSubpass = VK_SUBPASS_EXTERNAL;
        deps[1].dstSubpass = 1;
        deps[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        deps[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        deps[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        deps[1].dstAccessMask = VK_ACCESS_INPUT_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        // The UI, drawn in subpass 0.
        deps[2].srcSubpass = 0;
        deps[2].dstSubpass = 1;
        deps[2].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        deps[2].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        deps[2].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        deps[2].dstAccessMask = VK_ACCESS_INPUT_ATTACHMENT_READ_BIT;
        deps[2].dependencyFlags = VK_DEPENDENCY_BY_REGION_BIT;
    }

    VkRenderPassCreateInfo ci = {VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    ci.attachmentCount = composite ? 2 : 1;
    ci.pAttachments = atts;
    ci.subpassCount = composite ? 2 : 1;
    ci.pSubpasses = subs;
    ci.dependencyCount = composite ? 3 : 1;
    ci.pDependencies = deps;

    VkRenderPass rp = VK_NULL_HANDLE;
    if (dev->CreateRenderPass(dev->device, &ci, nullptr, &rp) != VK_SUCCESS) return VK_NULL_HANDLE;
    return rp;
}

void destroy_ui_image(DeviceData* dev, OverlaySwapchain& sc) {
    if (sc.ui_view) dev->DestroyImageView(dev->device, sc.ui_view, nullptr);
    if (sc.ui_image) dev->DestroyImage(dev->device, sc.ui_image, nullptr);
    if (sc.ui_memory) dev->FreeMemory(dev->device, sc.ui_memory, nullptr);
    sc.ui_view = VK_NULL_HANDLE;
    sc.ui_image = VK_NULL_HANDLE;
    sc.ui_memory = VK_NULL_HANDLE;
}

// The composited UI's image, the swapchain's size. One for all its images:
// the render pass's first dependency orders each frame's use after the last.
bool create_ui_image(DeviceData* dev, OverlaySwapchain& sc) {
    VkImageCreateInfo ici = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = kUiFormat;
    ici.extent = {sc.extent.width, sc.extent.height, 1};
    ici.mipLevels = 1;
    ici.arrayLayers = 1;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT;
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VK_CHECK(dev->CreateImage(dev->device, &ici, nullptr, &sc.ui_image));
    VkMemoryRequirements req;
    dev->GetImageMemoryRequirements(dev->device, sc.ui_image, &req);
    VkPhysicalDeviceMemoryProperties props;
    dev->instance->GetPhysicalDeviceMemoryProperties(dev->physical_device, &props);
    VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = UINT32_MAX;
    for (uint32_t i = 0; i < props.memoryTypeCount && ai.memoryTypeIndex == UINT32_MAX; i++)
        if ((req.memoryTypeBits & (1u << i)) &&
            (props.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT))
            ai.memoryTypeIndex = i;
    if (ai.memoryTypeIndex == UINT32_MAX) return false;
    VK_CHECK(dev->AllocateMemory(dev->device, &ai, nullptr, &sc.ui_memory));
    VK_CHECK(dev->BindImageMemory(dev->device, sc.ui_image, sc.ui_memory, 0));
    VkImageViewCreateInfo vci = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vci.image = sc.ui_image;
    vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vci.format = kUiFormat;
    vci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VK_CHECK(dev->CreateImageView(dev->device, &vci, nullptr, &sc.ui_view));
    return true;
}

void destroy_swapchain_resources(DeviceData* dev, OverlaySwapchain& sc) {
    if (!sc.ready) return;
    std::vector<VkFence> fences;
    for (auto& img : sc.images) fences.push_back(img.fence);
    dev->WaitForFences(dev->device, (uint32_t)fences.size(), fences.data(), VK_TRUE, UINT64_MAX);
    RmlRenderer* renderer = dev->overlay ? dev->overlay->renderer.get() : nullptr;
    for (auto& img : sc.images) {
        if (renderer) renderer->free_composite_set(img.composite_set);
        img.composite_set = VK_NULL_HANDLE;
        dev->DestroyFramebuffer(dev->device, img.framebuffer, nullptr);
        dev->DestroyImageView(dev->device, img.view, nullptr);
        dev->DestroyFence(dev->device, img.fence, nullptr);
        dev->DestroySemaphore(dev->device, img.done, nullptr);
    }
    dev->DestroyCommandPool(dev->device, sc.pool, nullptr);
    dev->DestroyRenderPass(dev->device, sc.render_pass, nullptr);
    destroy_ui_image(dev, sc);
    if (dev->overlay && dev->overlay->gpu) dev->overlay->gpu->remove_swapchain(&sc);
    sc.images.clear();
    sc.ready = false;
}

bool setup_swapchain(DeviceData* dev, OverlaySwapchain& sc, uint32_t family) {
    if (sc.composite && !create_ui_image(dev, sc)) {
        poe_log("hdr: no image to blend the overlay in; drawing it straight into the frame");
        destroy_ui_image(dev, sc);
        sc.composite = false;
    }
    sc.render_pass = create_render_pass(dev, sc.format, sc.composite);
    if (!sc.render_pass) return false;

    VkCommandPoolCreateInfo pci = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pci.queueFamilyIndex = family;
    VK_CHECK(dev->CreateCommandPool(dev->device, &pci, nullptr, &sc.pool));

    uint32_t count = 0;
    VK_CHECK(dev->GetSwapchainImagesKHR(dev->device, sc.handle, &count, nullptr));
    std::vector<VkImage> images(count);
    VK_CHECK(dev->GetSwapchainImagesKHR(dev->device, sc.handle, &count, images.data()));
    sc.images.resize(count);
    sc.ready = true;  // from here on, destroy_swapchain_resources cleans up

    for (uint32_t i = 0; i < count; i++) {
        OverlayImage& img = sc.images[i];

        VkImageViewCreateInfo vci = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        img.image = images[i];
        vci.image = images[i];
        vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vci.format = sc.format;
        vci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        VK_CHECK(dev->CreateImageView(dev->device, &vci, nullptr, &img.view));

        VkFramebufferCreateInfo fci = {VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        fci.renderPass = sc.render_pass;
        VkImageView views[2] = {img.view, sc.ui_view};
        fci.attachmentCount = sc.composite ? 2 : 1;
        fci.pAttachments = views;
        fci.width = sc.extent.width;
        fci.height = sc.extent.height;
        fci.layers = 1;
        VK_CHECK(dev->CreateFramebuffer(dev->device, &fci, nullptr, &img.framebuffer));

        VkCommandBufferAllocateInfo aci = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        aci.commandPool = sc.pool;
        aci.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        aci.commandBufferCount = 1;
        VK_CHECK(overlay_allocate_command_buffers(dev, &aci, &img.cmd));

        VkFenceCreateInfo fnci = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        fnci.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        VK_CHECK(dev->CreateFence(dev->device, &fnci, nullptr, &img.fence));

        VkSemaphoreCreateInfo sci = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        VK_CHECK(dev->CreateSemaphore(dev->device, &sci, nullptr, &img.done));
    }
    const char* space = sc.color_space == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR       ? "sRGB"
                        : sc.color_space == VK_COLOR_SPACE_HDR10_ST2084_EXT         ? "HDR10 (PQ)"
                        : sc.color_space == VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT ? "scRGB (linear)"
                                                                                    : "other, drawn as sRGB";
    poe_log("swapchain ready: %ux%u, format %d, colour space %d, drawn as %s%s, %u images", sc.extent.width,
            sc.extent.height, sc.format, sc.created_color_space, space,
            sc.composite ? ", blended in linear light" : "", count);
    return true;
}

void shutdown_ui(DeviceData* dev, OverlayDevice& ov) {
    ov.gpu.reset();
    ov.ui.reset();
    ov.renderer.reset();  // waits for the device to go idle
    if (ov.ui_render_pass) dev->DestroyRenderPass(dev->device, ov.ui_render_pass, nullptr);
    ov.ui_render_pass = VK_NULL_HANDLE;
    ov.ui_format = VK_FORMAT_UNDEFINED;
}

bool init_ui(DeviceData* dev, OverlayDevice& ov, OverlaySwapchain& sc, VkQueue queue, uint32_t family) {
    if (ov.ui_failed) return false;
    if (!ov.renderer) {
        ov.renderer = std::make_unique<RmlRenderer>(dev, queue, family);
        if (!ov.renderer->ok()) {
            poe_log("ui: renderer setup failed");
            ov.renderer.reset();
            ov.ui_failed = true;
            return false;
        }
    }
    // The pipeline is tied to a render pass format, and draws for a colour
    // space; rebuild if either changed.
    if (ov.ui_format != sc.format || ov.ui_color_space != sc.color_space || ov.ui_composite != sc.composite) {
        VkRenderPass rp = create_render_pass(dev, sc.format, sc.composite);
        if (!rp || !ov.renderer->set_target(rp, sc.format, sc.color_space, sc.composite)) {
            if (rp) dev->DestroyRenderPass(dev->device, rp, nullptr);
            ov.ui_failed = true;
            return false;
        }
        if (ov.ui_render_pass) dev->DestroyRenderPass(dev->device, ov.ui_render_pass, nullptr);
        ov.ui_render_pass = rp;
        ov.ui_format = sc.format;
        ov.ui_color_space = sc.color_space;
        ov.ui_composite = sc.composite;
    }
    if (!ov.ui) {
        ov.ui = std::make_unique<OverlayUi>(ov.renderer.get());
        if (!ov.ui->ok()) {
            poe_log("ui: RmlUi setup failed");
            ov.ui_failed = true;
            return false;
        }
        poe_log("ui: ready");
    }
    // GPU label tracking, if the presenting queue can run compute shaders.
    if (!ov.gpu_tried) {
        ov.gpu_tried = true;
        if (dev->families[family].queueFlags & VK_QUEUE_COMPUTE_BIT) {
            ov.gpu = std::make_unique<GpuTracker>(dev, ov.renderer.get());
            if (!ov.gpu->ok()) ov.gpu.reset();
        }
        poe_log("gpu tracking: %s", ov.gpu ? "ready" : "unavailable (labels use CPU tracking)");
    }
    return true;
}

// The HDR paper white (hdr.h) now, for to_rgb8 (also on the scan's threads).
std::atomic<float> g_paper_white{kDefaultPaperWhite};

void build_ui(DeviceData* dev, OverlayDevice& ov, const OverlaySwapchain& sc) {
    WaylandInput* input = dev->instance->input.get();
    auto now = std::chrono::steady_clock::now();
    if (input) {
        input->poll();
        ov.price_check.update(*input, now, (int)sc.extent.height);
    }
    ov.scan.set_extent((int)sc.extent.width, (int)sc.extent.height);
    ov.scan.update(now, ov.price_check.take_displays_toggles());
    if (ov.scan.active()) {
        ov.price_check.want_icon(small_unit_id());
        ov.price_check.want_icon("divine");
    }
    // The HDR overlay's white: follows the compositor's, which can change
    // with the display the game is on or the desktop's settings.
    float compositor = input ? (float)input->reference_white() : 0.0f;
    float white = hdr_paper_white(compositor);
    bool hdr =
        sc.color_space == VK_COLOR_SPACE_HDR10_ST2084_EXT || sc.color_space == VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT;
    if (hdr && white != ov.logged_paper_white) {
        const char* from = hdr_nits_override() ? "POE_WAYTRADE_HDR_NITS" : white == compositor ? "compositor" : "default";
        poe_log("hdr: overlay white at %.0f nits (%s)", white, from);
        ov.logged_paper_white = white;
    }
    g_paper_white.store(white, std::memory_order_relaxed);
    ov.renderer->set_paper_white(white);
    ov.renderer->begin_frame();
    ov.ui->update(ov.price_check, ov.scan, input, sc.extent);
    if (input) input->set_input_rects(ov.ui->input_rects(), (int)sc.extent.width, (int)sc.extent.height);
}

// Tables for reading HDR10 pixels as sRGB (to_rgb8).
struct Hdr10Tables {
    // A 10-bit PQ value to linear light, in nits.
    float pq[1024];
    // Linear [0, 1] in 4096 steps to 8-bit sRGB.
    unsigned char srgb[4096];

    Hdr10Tables() {
        const double m1 = 0.1593017578125, m2 = 78.84375, c1 = 0.8359375, c2 = 18.8515625, c3 = 18.6875;
        for (int i = 0; i < 1024; i++) {
            double e = pow(i / 1023.0, 1.0 / m2);
            double y = pow(std::max(e - c1, 0.0) / (c2 - c3 * e), 1.0 / m1);
            pq[i] = (float)(y * 10000.0);
        }
        for (int i = 0; i < 4096; i++) {
            double l = i / 4095.0;
            double s = l <= 0.0031308 ? l * 12.92 : 1.055 * pow(l, 1.0 / 2.4) - 0.055;
            srgb[i] = (unsigned char)std::lround(std::clamp(s, 0.0, 1.0) * 255.0);
        }
    }
};

// An HDR10 pixel's 10-bit R, G, B (BT.2020, PQ) as 8-bit sRGB, what the
// art matching expects: brighter than paper white clips.
void hdr10_to_srgb8(uint32_t r, uint32_t g, uint32_t b, unsigned char* out) {
    static const Hdr10Tables t;
    float white = 1.0f / g_paper_white.load(std::memory_order_relaxed);
    float lr = t.pq[r] * white, lg = t.pq[g] * white, lb = t.pq[b] * white;
    // BT.2020 primaries to BT.709's.
    float c[3] = {1.660491f * lr - 0.587641f * lg - 0.072850f * lb, -0.124550f * lr + 1.132900f * lg - 0.008349f * lb,
                  -0.018151f * lr - 0.100579f * lg + 1.118730f * lb};
    for (int i = 0; i < 3; i++) out[i] = t.srgb[(int)(std::clamp(c[i], 0.0f, 1.0f) * 4095.0f + 0.5f)];
}

// 8-bit sRGB from a swapchain's pixels, or false for formats we don't read
// (float formats, such as scRGB's).
bool to_rgb8(VkFormat format, VkColorSpaceKHR color_space, const unsigned char* px, size_t count,
             unsigned char* out) {
    bool bgr = format == VK_FORMAT_B8G8R8A8_SRGB || format == VK_FORMAT_B8G8R8A8_UNORM;
    bool rgb = format == VK_FORMAT_R8G8B8A8_SRGB || format == VK_FORMAT_R8G8B8A8_UNORM;
    bool rgb10 = format == VK_FORMAT_A2R10G10B10_UNORM_PACK32;  // 10 bits a channel
    bool bgr10 = format == VK_FORMAT_A2B10G10R10_UNORM_PACK32;
    if (!bgr && !rgb && !rgb10 && !bgr10) return false;
    bool hdr10 = color_space == VK_COLOR_SPACE_HDR10_ST2084_EXT;
    if (hdr10 && !rgb10 && !bgr10) return false;
    for (size_t i = 0; i < count; i++, px += 4, out += 3) {
        if (hdr10) {
            uint32_t v;
            memcpy(&v, px, 4);
            uint32_t hi = (v >> 20) & 0x3FF, mid = (v >> 10) & 0x3FF, lo = v & 0x3FF;
            hdr10_to_srgb8(rgb10 ? hi : lo, mid, rgb10 ? lo : hi, out);
        } else if (rgb10 || bgr10) {
            uint32_t v;
            memcpy(&v, px, 4);
            unsigned char hi = (unsigned char)((v >> 22) & 0xFF), mid = (unsigned char)((v >> 12) & 0xFF),
                          lo = (unsigned char)((v >> 2) & 0xFF);
            out[0] = rgb10 ? hi : lo;
            out[1] = mid;
            out[2] = rgb10 ? lo : hi;
        } else {
            out[0] = px[bgr ? 2 : 0];
            out[1] = px[1];
            out[2] = px[bgr ? 0 : 2];
        }
    }
    return true;
}

// A host-visible buffer (cached, if there is such memory: we read it back).
bool create_readback_buffer(DeviceData* dev, VkDeviceSize size, VkBuffer* buffer, VkDeviceMemory* memory) {
    VkBufferCreateInfo bci = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bci.size = size;
    bci.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    if (dev->CreateBuffer(dev->device, &bci, nullptr, buffer) != VK_SUCCESS) return false;
    VkMemoryRequirements req;
    dev->GetBufferMemoryRequirements(dev->device, *buffer, &req);
    VkPhysicalDeviceMemoryProperties props;
    dev->instance->GetPhysicalDeviceMemoryProperties(dev->physical_device, &props);
    VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = UINT32_MAX;
    VkMemoryPropertyFlags visible = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    for (VkMemoryPropertyFlags want : {visible | VK_MEMORY_PROPERTY_HOST_CACHED_BIT, visible}) {
        for (uint32_t i = 0; i < props.memoryTypeCount && ai.memoryTypeIndex == UINT32_MAX; i++) {
            if ((req.memoryTypeBits & (1u << i)) && (props.memoryTypes[i].propertyFlags & want) == want)
                ai.memoryTypeIndex = i;
        }
    }
    if (ai.memoryTypeIndex == UINT32_MAX || dev->AllocateMemory(dev->device, &ai, nullptr, memory) != VK_SUCCESS) {
        dev->DestroyBuffer(dev->device, *buffer, nullptr);
        *buffer = VK_NULL_HANDLE;
        return false;
    }
    dev->BindBufferMemory(dev->device, *buffer, *memory, 0);
    return true;
}

void free_capture(DeviceData* dev, CaptureReadback& c) {
    if (c.buffer) dev->DestroyBuffer(dev->device, c.buffer, nullptr);
    if (c.memory) dev->FreeMemory(dev->device, c.memory, nullptr);  // unmaps it
    c = CaptureReadback{};
}

// Records copies out of `img` (in PRESENT_SRC, as the game left it) into
// buffers, before the overlay draws over it.
void record_copies(DeviceData* dev, OverlayImage& img,
                   const std::vector<std::pair<VkBuffer, std::vector<VkBufferImageCopy>>>& copies) {
    VkImageMemoryBarrier barrier = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = img.image;
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    barrier.oldLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    barrier.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    // From COLOR_ATTACHMENT_OUTPUT: the stage the game's semaphores are waited at.
    dev->CmdPipelineBarrier(img.cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                            0, nullptr, 0, nullptr, 1, &barrier);
    std::vector<VkBufferMemoryBarrier> hosts;
    for (const auto& [buffer, regions] : copies) {
        dev->CmdCopyImageToBuffer(img.cmd, img.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer,
                                  (uint32_t)regions.size(), regions.data());
        VkBufferMemoryBarrier host = {VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
        host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        host.srcQueueFamilyIndex = host.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        host.buffer = buffer;
        host.size = VK_WHOLE_SIZE;
        hosts.push_back(host);
    }
    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    barrier.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    dev->CmdPipelineBarrier(img.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                            VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_HOST_BIT, 0, 0, nullptr,
                            (uint32_t)hosts.size(), hosts.data(), 1, &barrier);
}

// Records copying the cursor's surroundings out of `img` before the overlay
// draws over it. Big enough for any item under the cursor: 2x4 cells.
void record_capture(DeviceData* dev, OverlayDevice& ov, OverlaySwapchain& sc, OverlayImage& img) {
    uint64_t id;
    float cx, cy;
    if (!ov.price_check.capture_wanted(&id, &cx, &cy)) return;
    ov.price_check.capture_started();
    CaptureReadback& c = ov.capture;
    if (c.swapchain || !sc.can_copy) return;  // one at a time
    free_capture(dev, c);
    unsigned char probe[4] = {}, rgb[3];
    if (!to_rgb8(sc.format, sc.color_space, probe, 1, rgb)) return;
    float cell = sc.extent.height * kCellPerHeight;
    int x0 = std::max(0, (int)(cx - 2.5f * cell)), x1 = std::min((int)sc.extent.width, (int)(cx + 2.5f * cell) + 1);
    int y0 = std::max(0, (int)(cy - 4.5f * cell)), y1 = std::min((int)sc.extent.height, (int)(cy + 4.5f * cell) + 1);
    if (x1 <= x0 || y1 <= y0) return;
    // And the Runeshape panel's place, if it's to be looked for (its
    // title's strip) or read (its rewards' column).
    float h = (float)sc.extent.height;
    int px = 0, pw = 0, ph = 0, py = (int)(kRunePanelTop * h);
    if (PriceCheck::PanelCapture panel = ov.price_check.capture_panel(); panel != PriceCheck::PanelCapture::None) {
        bool title = panel == PriceCheck::PanelCapture::Title;
        px = title ? 0 : (int)(kRuneTextLeft * h);
        pw = std::min((int)sc.extent.width, (int)((title ? kRuneTitleRight : kRuneTextRight) * h)) - px;
        ph = std::min((int)sc.extent.height, (int)((title ? kRuneTitleBottom : kRunePanelBottom) * h)) - py;
        if (pw <= 0 || ph <= 0) pw = ph = 0;
    }
    VkDeviceSize cursor_size = (VkDeviceSize)(x1 - x0) * (y1 - y0) * 4;
    VkDeviceSize size = cursor_size + (VkDeviceSize)pw * ph * 4;
    if (!create_readback_buffer(dev, size, &c.buffer, &c.memory) ||
        dev->MapMemory(dev->device, c.memory, 0, VK_WHOLE_SIZE, 0, &c.mapped) != VK_SUCCESS) {
        free_capture(dev, c);
        return;
    }

    VkBufferImageCopy copy = {};
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.imageOffset = {x0, y0, 0};
    copy.imageExtent = {(uint32_t)(x1 - x0), (uint32_t)(y1 - y0), 1};
    std::vector<VkBufferImageCopy> regions = {copy};
    if (pw > 0) {
        VkBufferImageCopy panel = copy;
        panel.bufferOffset = cursor_size;
        panel.imageOffset = {px, py, 0};
        panel.imageExtent = {(uint32_t)pw, (uint32_t)ph, 1};
        regions.push_back(panel);
    }
    record_copies(dev, img, {{c.buffer, regions}});

    c.swapchain = &sc;
    c.fence = img.fence;
    c.id = id;
    c.format = sc.format;
    c.color_space = sc.color_space;
    c.x = x0;
    c.y = y0;
    c.width = x1 - x0;
    c.height = y1 - y0;
    c.cursor_x = cx - x0;
    c.cursor_y = cy - y0;
    c.cell = cell;
    c.panel_x = px;
    c.panel_y = py;
    c.panel_width = pw;
    c.panel_height = ph;
    c.frame_height = (int)sc.extent.height;
}

// Hands a finished copy to the price check. `done`: its fence is known to
// have signaled (else it's asked).
void finish_capture(DeviceData* dev, OverlayDevice& ov, bool done = false) {
    CaptureReadback& c = ov.capture;
    if (!c.swapchain) return;
    if (!done && dev->GetFenceStatus(dev->device, c.fence) != VK_SUCCESS) return;
    FrameCapture f;
    f.width = c.width;
    f.height = c.height;
    f.rgb.resize((size_t)c.width * c.height * 3);
    f.cursor_x = c.cursor_x;
    f.cursor_y = c.cursor_y;
    f.cell = c.cell;
    bool ok = to_rgb8(c.format, c.color_space, (const unsigned char*)c.mapped, (size_t)c.width * c.height, f.rgb.data());
    if (ok && c.panel_width > 0) {
        // Copied out as it is, and read off the render thread.
        const unsigned char* panel = (const unsigned char*)c.mapped + (size_t)c.width * c.height * 4;
        f.panel_raw.assign(panel, panel + (size_t)c.panel_width * c.panel_height * 4);
        VkFormat format = c.format;
        VkColorSpaceKHR color_space = c.color_space;
        f.panel_to_rgb = [format, color_space](const uint8_t* p, size_t n, uint8_t* out) {
            return to_rgb8(format, color_space, p, n, out);
        };
        f.panel_x = c.panel_x;
        f.panel_y = c.panel_y;
        f.panel_width = c.panel_width;
        f.panel_height = c.panel_height;
        f.frame_height = c.frame_height;
    }
    if (ok) ov.price_check.capture_taken(c.id, std::move(f));
    free_capture(dev, c);
}

// Before a swapchain's fences go: its copy (if any) is done once they're waited for.
void finish_capture_on(DeviceData* dev, OverlayDevice& ov, OverlaySwapchain& sc) {
    if (ov.capture.swapchain != &sc) return;
    if (sc.ready) dev->WaitForFences(dev->device, 1, &ov.capture.fence, VK_TRUE, UINT64_MAX);
    finish_capture(dev, ov, true);
}

void free_scan(DeviceData* dev, ScanReadback& r) {
    if (r.buffer) dev->DestroyBuffer(dev->device, r.buffer, nullptr);
    if (r.memory) dev->FreeMemory(dev->device, r.memory, nullptr);
    r = ScanReadback{};
}

// A mapped buffer of at least `size` bytes.
bool scan_buffer(DeviceData* dev, ScanReadback& r, VkDeviceSize size) {
    if (r.capacity >= size) return true;
    free_scan(dev, r);
    if (!create_readback_buffer(dev, size, &r.buffer, &r.memory) ||
        dev->MapMemory(dev->device, r.memory, 0, VK_WHOLE_SIZE, 0, &r.mapped) != VK_SUCCESS) {
        free_scan(dev, r);
        return false;
    }
    r.capacity = size;
    return true;
}

// The display scan's copies for this frame: the whole frame when it wants
// one, and its tracking regions (each only while the last isn't pending).
void record_scan(DeviceData* dev, OverlayDevice& ov, OverlaySwapchain& sc, OverlayImage& img) {
    if (!ov.scan.active()) {
        // Off: give the memory back (the whole frame's is big).
        if (!ov.scan_frame.swapchain && ov.scan_frame.buffer && !ov.scan.frame_busy()) free_scan(dev, ov.scan_frame);
        for (ScanReadback& r : ov.scan_regions)
            if (!r.swapchain && r.buffer) free_scan(dev, r);
        return;
    }
    unsigned char probe[4] = {}, rgb[3];
    bool readable = sc.can_copy && to_rgb8(sc.format, sc.color_space, probe, 1, rgb);
    std::vector<std::pair<VkBuffer, std::vector<VkBufferImageCopy>>> copies;
    auto now = std::chrono::steady_clock::now();

    ScanReadback& f = ov.scan_frame;
    if (!f.swapchain && ov.scan.frame_wanted(now)) {
        ov.scan.frame_started();
        VkDeviceSize size = (VkDeviceSize)sc.extent.width * sc.extent.height * 4;
        if (!readable || !scan_buffer(dev, f, size)) {
            ov.scan.frame_taken(0, 0, nullptr, nullptr, now);
        } else {
            VkBufferImageCopy copy = {};
            copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            copy.imageExtent = {sc.extent.width, sc.extent.height, 1};
            copies.push_back({f.buffer, {copy}});
            f.swapchain = &sc;
            f.fence = img.fence;
            f.format = sc.format;
            f.color_space = sc.color_space;
            f.whole = true;
            f.at = now;
            f.width = (int)sc.extent.width;
            f.height = (int)sc.extent.height;
        }
    }

    ScanReadback* free_slot = nullptr;
    for (ScanReadback& slot : ov.scan_regions)
        if (!slot.swapchain && !free_slot) free_slot = &slot;
    if (free_slot && readable) {
        ScanReadback& r = *free_slot;
        std::vector<ScreenScan::Region> regions = ov.scan.regions_wanted();
        VkDeviceSize size = 0;
        std::vector<VkBufferImageCopy> region_copies;
        for (const auto& reg : regions) {
            VkBufferImageCopy copy = {};
            copy.bufferOffset = size;
            copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            copy.imageOffset = {reg.x, reg.y, 0};
            copy.imageExtent = {(uint32_t)reg.w, (uint32_t)reg.h, 1};
            region_copies.push_back(copy);
            size += (VkDeviceSize)reg.w * reg.h * 4;
        }
        if (!regions.empty() && scan_buffer(dev, r, size)) {
            copies.push_back({r.buffer, region_copies});
            r.swapchain = &sc;
            r.fence = img.fence;
            r.format = sc.format;
            r.color_space = sc.color_space;
            r.whole = false;
            r.regions = std::move(regions);
            r.at = now;
            r.seq = ++ov.region_seq;
        }
    }
    if (!copies.empty()) record_copies(dev, img, copies);
}

// Hands a finished scan copy over. `done`: its fence is known to have
// signaled (else it's asked).
void finish_scan(DeviceData* dev, OverlayDevice& ov, ScanReadback& r, bool done = false) {
    if (!r.swapchain) return;
    if (!done && dev->GetFenceStatus(dev->device, r.fence) != VK_SUCCESS) return;
    r.swapchain = nullptr;
    const unsigned char* px = (const unsigned char*)r.mapped;
    VkFormat format = r.format;
    VkColorSpaceKHR color_space = r.color_space;
    auto to_rgb = [format, color_space](const uint8_t* p, size_t n, uint8_t* out) {
        return to_rgb8(format, color_space, p, n, out);
    };
    if (r.whole) {
        // Read in place by the scan's worker thread: the buffer isn't reused
        // or freed while ov.scan.frame_busy().
        ov.scan.frame_taken(r.width, r.height, px, to_rgb, r.at);
        return;
    }
    // Small: copied out, and matched on the tracking thread.
    std::vector<std::vector<uint8_t>> raws;
    size_t offset = 0;
    for (const auto& reg : r.regions) {
        size_t n = (size_t)reg.w * reg.h * 4;
        raws.emplace_back(px + offset, px + offset + n);
        offset += n;
    }
    ov.scan.regions_taken(std::move(r.regions), std::move(raws), to_rgb, r.at, r.seq);
    r.regions.clear();
}

void finish_scans(DeviceData* dev, OverlayDevice& ov) {
    finish_scan(dev, ov, ov.scan_frame);
    // Oldest first, so motion is measured in order.
    std::array<ScanReadback*, kRegionCopies> slots;
    for (int i = 0; i < kRegionCopies; i++) slots[i] = &ov.scan_regions[i];
    std::sort(slots.begin(), slots.end(), [](auto* a, auto* b) { return a->seq < b->seq; });
    for (ScanReadback* r : slots) finish_scan(dev, ov, *r);
}

// Before a swapchain's fences go: like finish_capture_on.
void finish_scans_on(DeviceData* dev, OverlayDevice& ov, OverlaySwapchain& sc) {
    std::vector<ScanReadback*> all = {&ov.scan_frame};
    for (ScanReadback& r : ov.scan_regions) all.push_back(&r);
    for (ScanReadback* r : all) {
        if (r->swapchain != &sc) continue;
        if (sc.ready) dev->WaitForFences(dev->device, 1, &r->fence, VK_TRUE, UINT64_MAX);
        finish_scan(dev, ov, *r, true);
    }
}

// Copies a presentable image (in PRESENT_SRC layout) to a PPM file.
void save_snapshot(DeviceData* dev, OverlaySwapchain& sc, OverlayImage& img, VkQueue queue, const char* path) {
    VkDeviceSize size = (VkDeviceSize)sc.extent.width * sc.extent.height * 4;
    VkBufferCreateInfo bci = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bci.size = size;
    bci.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    if (dev->CreateBuffer(dev->device, &bci, nullptr, &buffer) != VK_SUCCESS) return;
    VkMemoryRequirements req;
    dev->GetBufferMemoryRequirements(dev->device, buffer, &req);
    VkPhysicalDeviceMemoryProperties props;
    dev->instance->GetPhysicalDeviceMemoryProperties(dev->physical_device, &props);
    VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = UINT32_MAX;
    for (uint32_t i = 0; i < props.memoryTypeCount; i++) {
        VkMemoryPropertyFlags want = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        if ((req.memoryTypeBits & (1u << i)) && (props.memoryTypes[i].propertyFlags & want) == want) {
            ai.memoryTypeIndex = i;
            break;
        }
    }
    if (ai.memoryTypeIndex == UINT32_MAX || dev->AllocateMemory(dev->device, &ai, nullptr, &memory) != VK_SUCCESS) {
        dev->DestroyBuffer(dev->device, buffer, nullptr);
        return;
    }
    dev->BindBufferMemory(dev->device, buffer, memory, 0);

    VkCommandBuffer cmd = img.cmd;  // its frame finished: we waited on the fence
    VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    dev->ResetCommandBuffer(cmd, 0);
    dev->BeginCommandBuffer(cmd, &bi);
    VkImageMemoryBarrier barrier = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = img.image;
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    barrier.oldLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    barrier.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    dev->CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                            nullptr, 1, &barrier);
    VkBufferImageCopy copy = {};
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.imageExtent = {sc.extent.width, sc.extent.height, 1};
    dev->CmdCopyImageToBuffer(cmd, img.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer, 1, &copy);
    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    barrier.dstAccessMask = 0;
    dev->CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0,
                            nullptr, 1, &barrier);
    dev->EndCommandBuffer(cmd);
    VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd;
    dev->QueueSubmit(queue, 1, &si, VK_NULL_HANDLE);
    dev->QueueWaitIdle(queue);

    void* mapped = nullptr;
    dev->MapMemory(dev->device, memory, 0, VK_WHOLE_SIZE, 0, &mapped);
    std::vector<unsigned char> rgb((size_t)sc.extent.width * sc.extent.height * 3);
    if (!to_rgb8(sc.format, sc.color_space, (const unsigned char*)mapped, rgb.size() / 3, rgb.data())) {
        poe_log("snapshot: can't read format %d", sc.format);
    } else if (FILE* f = fopen(path, "wb")) {
        fprintf(f, "P6\n%u %u\n255\n", sc.extent.width, sc.extent.height);
        fwrite(rgb.data(), 1, rgb.size(), f);
        fclose(f);
        poe_log("snapshot saved to %s", path);
    }
    dev->FreeMemory(dev->device, memory, nullptr);
    dev->DestroyBuffer(dev->device, buffer, nullptr);
}

bool record_and_submit(DeviceData* dev, OverlayDevice& ov, OverlaySwapchain& sc, uint32_t index, VkQueue queue,
                       const VkSemaphore* waits, uint32_t wait_count) {
    OverlayImage& img = sc.images[index];
    VK_CHECK(dev->WaitForFences(dev->device, 1, &img.fence, VK_TRUE, UINT64_MAX));
    if (ov.capture.fence == img.fence) finish_capture(dev, ov, true);  // before the fence is reused
    if (ov.scan_frame.fence == img.fence) finish_scan(dev, ov, ov.scan_frame, true);
    for (ScanReadback& r : ov.scan_regions)
        if (r.fence == img.fence) finish_scan(dev, ov, r, true);
    VK_CHECK(dev->ResetFences(dev->device, 1, &img.fence));
    VK_CHECK(dev->ResetCommandBuffer(img.cmd, 0));

    VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    VK_CHECK(dev->BeginCommandBuffer(img.cmd, &bi));
    // Only the first swapchain presented gets it: capture_started() clears the request.
    record_capture(dev, ov, sc, img);
    record_scan(dev, ov, sc, img);

    // The display labels, moved on the GPU to where their tooltips are in
    // this very frame (gpu_track.h); else where the CPU tracking puts them.
    VkDescriptorSet labels = VK_NULL_HANDLE;
    if (ov.gpu && sc.can_sample && ov.scan.tracking() && ov.price_check.settings().values().gpu_tracking) {
        if (!ov.gpu->has_swapchain(&sc)) {
            std::vector<VkImageView> views;
            for (auto& i : sc.images) views.push_back(i.view);
            if (!ov.gpu->add_swapchain(&sc, views, sc.format, sc.extent)) sc.can_sample = false;
        }
        std::vector<ScreenScan::Label> ls = ov.scan.labels();
        std::vector<std::array<float, 4>> rects = ov.ui->scan_label_rects();
        if (sc.can_sample && ls.size() == rects.size()) {
            std::vector<GpuLabel> gpu_labels;
            for (size_t i = 0; i < ls.size(); i++)
                if (ls[i].plate)
                    gpu_labels.push_back(
                        {ls[i].id, ls[i].plate_x, ls[i].plate_y, ls[i].seen_x, ls[i].seen_y, ls[i].vx, ls[i].vy,
                         rects[i], ls[i].plate});
            labels = ov.gpu->record(&sc, index, img.cmd, img.image, gpu_labels);
        }
    }
    if (sc.composite && !img.composite_set) {
        img.composite_set = ov.renderer->create_composite_set(img.view, sc.ui_view);
        if (!img.composite_set) return false;
    }

    // After the tracking: its compute work can't be inside a render pass.
    VkClearValue clear[2] = {};  // the UI image starts transparent
    VkRenderPassBeginInfo rbi = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    rbi.renderPass = sc.render_pass;
    rbi.framebuffer = img.framebuffer;
    rbi.renderArea.extent = sc.extent;
    rbi.clearValueCount = sc.composite ? 2 : 0;
    rbi.pClearValues = clear;
    dev->CmdBeginRenderPass(img.cmd, &rbi, VK_SUBPASS_CONTENTS_INLINE);
    ov.renderer->begin_render(img.cmd, sc.extent, labels);
    ov.ui->render(labels != VK_NULL_HANDLE);
    if (sc.composite) {
        dev->CmdNextSubpass(img.cmd, VK_SUBPASS_CONTENTS_INLINE);
        ov.renderer->composite(img.cmd, sc.extent, img.composite_set);
    }
    dev->CmdEndRenderPass(img.cmd);
    VK_CHECK(dev->EndCommandBuffer(img.cmd));

    std::vector<VkPipelineStageFlags> stages(wait_count, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
    VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.waitSemaphoreCount = wait_count;
    si.pWaitSemaphores = waits;
    si.pWaitDstStageMask = stages.data();
    si.commandBufferCount = 1;
    si.pCommandBuffers = &img.cmd;
    si.signalSemaphoreCount = 1;
    si.pSignalSemaphores = &img.done;
    VK_CHECK(dev->QueueSubmit(queue, 1, &si, img.fence));

    if (ov.snapshot_path && ++ov.frames == ov.snapshot_frames) {
        VK_CHECK(dev->WaitForFences(dev->device, 1, &img.fence, VK_TRUE, UINT64_MAX));
        save_snapshot(dev, sc, img, queue, ov.snapshot_path);
    }
    return true;
}

OverlaySwapchain* find_swapchain(OverlayDevice& ov, VkSwapchainKHR handle) {
    for (auto& sc : ov.swapchains)
        if (sc->handle == handle) return sc.get();
    return nullptr;
}

}  // namespace

DeviceData::DeviceData() = default;
DeviceData::~DeviceData() = default;

VkResult overlay_allocate_command_buffers(DeviceData* dev, const VkCommandBufferAllocateInfo* info,
                                          VkCommandBuffer* out) {
    VkResult res = dev->AllocateCommandBuffers(dev->device, info, out);
    if (res == VK_SUCCESS && dev->set_loader_data) {
        for (uint32_t i = 0; i < info->commandBufferCount; i++) dev->set_loader_data(dev->device, out[i]);
    }
    return res;
}

void overlay_attach(DeviceData* dev) {
    DeviceData* expected = nullptr;
    if (!g_overlay_device.compare_exchange_strong(expected, dev)) {
        poe_log("another device already has the overlay; skipping");
        return;
    }
    dev->overlay = std::make_unique<OverlayDevice>();
    poe_log("overlay attached to device %p", (void*)dev->device);
}

void overlay_swapchain_created(DeviceData* dev, VkSwapchainKHR handle, const VkSwapchainCreateInfoKHR* info) {
    if (!dev->overlay) return;
    std::lock_guard lk(dev->overlay->lock);
    auto sc = std::make_unique<OverlaySwapchain>();
    sc->handle = handle;
    sc->format = info->imageFormat;
    sc->created_color_space = info->imageColorSpace;
    sc->color_space = effective_color_space(info->imageFormat, info->imageColorSpace);
    sc->extent = info->imageExtent;
    sc->min_images = info->minImageCount;
    sc->can_copy = info->imageUsage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    VkFormatProperties fp = {};
    dev->instance->GetPhysicalDeviceFormatProperties(dev->physical_device, info->imageFormat, &fp);
    VkFormatFeatureFlags want = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
    sc->can_sample = (info->imageUsage & VK_IMAGE_USAGE_SAMPLED_BIT) && (fp.optimalTilingFeatures & want) == want;
    sc->composite = sc->color_space == VK_COLOR_SPACE_HDR10_ST2084_EXT &&
                    (info->imageUsage & VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT);
    dev->overlay->swapchains.push_back(std::move(sc));
}

void overlay_swapchain_destroyed(DeviceData* dev, VkSwapchainKHR handle) {
    if (!dev->overlay) return;
    OverlayDevice& ov = *dev->overlay;
    std::lock_guard lk(ov.lock);
    for (auto it = ov.swapchains.begin(); it != ov.swapchains.end(); ++it) {
        if ((*it)->handle != handle) continue;
        finish_capture_on(dev, ov, **it);
        finish_scans_on(dev, ov, **it);
        destroy_swapchain_resources(dev, **it);
        ov.swapchains.erase(it);
        return;
    }
}

VkResult overlay_present(DeviceData* dev, VkQueue queue, const VkPresentInfoKHR* info) {
    if (!dev->overlay) return dev->QueuePresentKHR(queue, info);
    OverlayDevice& ov = *dev->overlay;
    std::lock_guard lk(ov.lock);
    auto started = std::chrono::steady_clock::now();

    uint32_t family;
    {
        std::lock_guard qlk(dev->queue_lock);
        auto it = dev->queue_family.find(queue);
        if (it == dev->queue_family.end()) return dev->QueuePresentKHR(queue, info);
        family = it->second;
    }
    if (!(dev->families[family].queueFlags & VK_QUEUE_GRAPHICS_BIT))
        return dev->QueuePresentKHR(queue, info);

    // Pass 1: make sure every swapchain in this present is ready to draw into.
    std::vector<std::pair<OverlaySwapchain*, uint32_t>> targets;
    for (uint32_t i = 0; i < info->swapchainCount; i++) {
        OverlaySwapchain* sc = find_swapchain(ov, info->pSwapchains[i]);
        if (!sc || sc->unsupported) continue;
        if (!sc->ready && !setup_swapchain(dev, *sc, family)) {
            finish_capture_on(dev, ov, *sc);
            finish_scans_on(dev, ov, *sc);
            destroy_swapchain_resources(dev, *sc);
            destroy_ui_image(dev, *sc);  // made before the set-up failed
            sc->unsupported = true;
            continue;
        }
        targets.emplace_back(sc, info->pImageIndices[i]);
    }
    if (targets.empty() || !init_ui(dev, ov, *targets[0].first, queue, family))
        return dev->QueuePresentKHR(queue, info);

    // Pass 2: build one UI frame, draw it into each image, chain semaphores.
    finish_capture(dev, ov);
    finish_scans(dev, ov);
    build_ui(dev, ov, *targets[0].first);

    std::vector<VkSemaphore> signals;
    bool consumed_app_waits = false;
    for (auto& [sc, index] : targets) {
        const VkSemaphore* waits = consumed_app_waits ? nullptr : info->pWaitSemaphores;
        uint32_t wait_count = consumed_app_waits ? 0 : info->waitSemaphoreCount;
        if (!record_and_submit(dev, ov, *sc, index, queue, waits, wait_count)) continue;
        consumed_app_waits = true;
        signals.push_back(sc->images[index].done);
    }
    if (signals.empty()) return dev->QueuePresentKHR(queue, info);

    VkPresentInfoKHR patched = *info;
    patched.waitSemaphoreCount = (uint32_t)signals.size();
    patched.pWaitSemaphores = signals.data();
    if (ov.time_log) {
        auto end = std::chrono::steady_clock::now();
        double ms = std::chrono::duration<double, std::milli>(end - started).count();
        ov.time_sum += ms;
        ov.time_max = std::max(ov.time_max, ms);
        ov.time_frames++;
        if (end - ov.time_since > std::chrono::seconds(2)) {
            if (ov.time_frames)
                poe_log("present: %d frames, ours %.2f ms average, %.2f ms worst", ov.time_frames,
                        ov.time_sum / ov.time_frames, ov.time_max);
            ov.time_since = end;
            ov.time_sum = ov.time_max = 0;
            ov.time_frames = 0;
        }
    }
    return dev->QueuePresentKHR(queue, &patched);
}

void overlay_device_destroyed(DeviceData* dev) {
    if (!dev->overlay) return;
    OverlayDevice& ov = *dev->overlay;
    {
        std::lock_guard lk(ov.lock);
        for (auto& sc : ov.swapchains) {
            finish_capture_on(dev, ov, *sc);
            finish_scans_on(dev, ov, *sc);
            destroy_swapchain_resources(dev, *sc);
        }
        free_capture(dev, ov.capture);
        ov.scan.wait_frame();
        free_scan(dev, ov.scan_frame);
        for (ScanReadback& r : ov.scan_regions) free_scan(dev, r);
        ov.swapchains.clear();
        shutdown_ui(dev, ov);
    }
    dev->overlay.reset();
    g_overlay_device.store(nullptr);
}
