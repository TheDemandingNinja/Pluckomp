// A temporal upscaler in place of the game's upscale of its 3D picture: AMD FSR 3.1 (PLUCKOMP_UPSCALER=fsr3) or NVIDIA
// DLSS (dlss). What they need from Pikmin 4's frame, which has no temporal anti-aliasing of its own; both take the same
// inputs.
//
// The frame, as measured in the field (PLUCKOMP_PASS_PROBE, 1600x900 docked): a depth pre-pass into the scene depth
// (D32F, the size of the 3D picture), shadow maps (D16, 2:1), a screen-space shadow mask, the forward-lit scene and the
// translucents with the scene depth, a half-size depth of field pass with a half-size depth, then the bloom, the
// tonemap, an FXAA-like pass and one more full-screen pass into the 3D picture, which one bilinear draw scales into the
// window image before the HUD (vk_exec_draw.c upscale_draw). So:
//
// - Jitter: draws with more than four vertices into a pass whose 32-bit depth target has the picture's shape at its
//   size or half of it get their viewport moved by a sub-pixel Halton(2,3) offset (scaled to the target), which shifts
//   what they rasterise as a jittered projection would. Full-screen passes (three or four vertices, which read the
//   depth by position) and the shadow maps stay put. A frame is jittered only when the frame before it was upscaled
//   here, so the jitter never reaches the screen unresolved for more than the one frame the scene stops in.
// - Camera: UE4's View uniform buffer (FViewUniformShaderParameters, 4704 bytes in this build) is bound to the scene's
//   draws; its WorldToClip (offset 64) and ViewToClip (offset 448) are taken at the first draw into the scene depth.
//   Last frame's WorldToClip times the inverse of this frame's takes each pixel back into last frame's window.
// - Motion vectors: a compute pass (shaders/scene_mv.comp) reprojects the scene depth with that matrix. Moving objects
//   carry the camera's motion only.
// - FSR 3.1 (vk_fsr3.cpp) or DLSS (vk_dlss.c) reads the picture, the depth and the motion vectors and writes an RGBA16F
//   image of the draw's viewport size, which a blit puts into the window image in place of the game's draw.
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "platform/platform.h"
#include "scene_mv_spv.h"
#include "vk.h"
#include "vk_dlss.h"
#include "vk_fsr3.h"
#include "vk_rec.h"

#define VIEW_UB_SIZE 4704u   // sizeof FViewUniformShaderParameters in Pikmin 4 2.0.0
#define VIEW_WORLD_TO_CLIP 16   // float offsets in it
#define VIEW_VIEW_TO_CLIP 112

typedef struct {
    VkImage img;
    VmaAllocation alloc;
    VkImageView view;
    uint32_t w, h;
} Img;

typedef struct {   // what an old size's images free once the submission that last used them is done
    Img a, b;
    VkImageView depth_view;
} Old;

static PlatMutex lock = PLAT_MUTEX_INIT;
static struct {
    // The frame being replayed. The replay calls vk_scene_frame_end at each present, in order.
    uint64_t frame;
    int jitter;             // this frame is jittered: the last one was upscaled here
    float jx, jy;           // its jitter, scene pixels (x right, y down)
    uint32_t sw, sh;        // the scene's images (the picture's and the depth's extent, host texels): last upscale's
    int upscaled;           // this frame was upscaled here
    int seen;               // the camera and depth of this frame were taken
    VkImage depth;
    VkFormat depth_format;
    uint32_t dw, dh;
    double w2c[16], prev_w2c[16];   // UE4 row-vector matrices (row-major)
    float v2c[16];
    int prev_ok;            // prev_w2c is last frame's (it was upscaled here)
    uint64_t last_ns;
    uint32_t last_w, last_h, last_ow, last_oh;
    int last_engine;        // the engine of the last upscale: another one starts a new history
    uint32_t phase;         // jitter sequence index
    uint64_t done, missed;  // frames upscaled; upscales that found no camera

    // Vulkan objects
    int tried, ok;
    PFN_vkCmdPushDescriptorSetKHR push;
    VkDescriptorSetLayout dsl;
    VkPipelineLayout layout;
    VkPipeline mv;
    VkSampler sampler;
    Img mvimg, out;
    VkImage depth_view_img;
    VkImageView depth_view;
    int logged;
} S;

enum { ENGINE_NONE, ENGINE_FSR3, ENGINE_DLSS };

// The temporal upscaler the setting picks (read at each upscale: the menu switches it live)
static int engine(void) {
    const char *v = cfg_value("PLUCKOMP_UPSCALER");
    return !strcmp(v, "fsr3") ? ENGINE_FSR3 : !strcmp(v, "dlss") ? ENGINE_DLSS : ENGINE_NONE;
}

static const char *engine_name(int e) { return e == ENGINE_DLSS ? "DLSS" : "FSR 3.1"; }

static int engine_failed(int e) { return e == ENGINE_DLSS ? dlss_failed() : fsr3_failed(); }

int vk_scene_on(void) {
    int e = engine();
    return e != ENGINE_NONE && !engine_failed(e);
}

int vk_scene_failed(void) {
    int e = engine();
    return e != ENGINE_NONE && engine_failed(e);
}

static float halton(uint32_t i, uint32_t b) {
    float f = 1, r = 0;
    for (; i; i /= b) f /= (float)b, r += f * (float)(i % b);
    return r;
}

int vk_scene_jitter(uint32_t *sw, uint32_t *sh, float *jx, float *jy) {
    if (!__atomic_load_n(&S.jitter, __ATOMIC_ACQUIRE)) return 0;
    *sw = S.sw, *sh = S.sh, *jx = S.jx, *jy = S.jy;
    return 1;
}

int vk_scene_wants_view(void) { return __atomic_load_n(&S.jitter, __ATOMIC_ACQUIRE) && !__atomic_load_n(&S.seen, __ATOMIC_ACQUIRE); }

int vk_scene_view(const float *ub, VkImage depth, VkFormat format, uint32_t w, uint32_t h) {
    // The scene's camera only: a perspective ViewToClip (column 3 of row 2 set, row 3's last 0). UE4 also draws
    // screen-space quads into the scene depth with an orthographic view of the screen.
    const float *v = ub + VIEW_VIEW_TO_CLIP;
    if (!(v[11] > 0.5f && fabsf(v[15]) < 1e-6f && v[0] > 0 && v[5] > 0)) return 0;
    plat_mutex_lock(&lock);
    if (!S.seen) {
        for (int i = 0; i < 16; i++) S.w2c[i] = ub[VIEW_WORLD_TO_CLIP + i], S.v2c[i] = ub[VIEW_VIEW_TO_CLIP + i];
        S.depth = depth, S.depth_format = format, S.dw = w, S.dh = h;
        __atomic_store_n(&S.seen, 1, __ATOMIC_RELEASE);
    }
    plat_mutex_unlock(&lock);
    return 1;
}

void vk_scene_frame_end(void) {
    plat_mutex_lock(&lock);
    int up = S.upscaled && vk_scene_on();
    if (up) memcpy(S.prev_w2c, S.w2c, sizeof S.w2c);
    S.prev_ok = up;
    S.upscaled = 0, S.seen = 0, S.frame++;
    if (up) {
        // FSR 3.1's phase count: 8 times the square of the scale (ffxFsr3UpscalerGetJitterPhaseCount); DLSS asks
        // for at least as many
        float k = S.last_w ? (float)S.last_ow / (float)S.last_w : 1.0f;
        uint32_t n = (uint32_t)ceilf(8.0f * k * k);
        if (n < 8) n = 8;
        S.phase = S.phase % n + 1;
        S.jx = halton(S.phase, 2) - 0.5f, S.jy = halton(S.phase, 3) - 0.5f;
    }
    __atomic_store_n(&S.jitter, up, __ATOMIC_RELEASE);
    plat_mutex_unlock(&lock);
}

// ---------------------------------------------------------------- Vulkan objects

static int init(VkCtx *c) {
    S.tried = 1;
    S.push = (PFN_vkCmdPushDescriptorSetKHR)vkGetDeviceProcAddr(c->device, "vkCmdPushDescriptorSetKHR");
    VkDescriptorSetLayoutBinding b[2] = {
        {.binding = 0, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1,
         .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .descriptorCount = 1,
         .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT}};
    VkDescriptorSetLayoutCreateInfo dci = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                           .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                           .bindingCount = 2, .pBindings = b};
    VkPushConstantRange pr = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 96};
    VkPipelineLayoutCreateInfo li = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
                                     .pSetLayouts = &S.dsl, .pushConstantRangeCount = 1, .pPushConstantRanges = &pr};
    VkSamplerCreateInfo si = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = VK_FILTER_NEAREST,
                              .minFilter = VK_FILTER_NEAREST, .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
                              .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .maxLod = 0};
    VkShaderModuleCreateInfo mi = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof scene_mv_spv,
                                   .pCode = scene_mv_spv};
    VkShaderModule m = VK_NULL_HANDLE;
    if (!S.push || vkCreateDescriptorSetLayout(c->device, &dci, NULL, &S.dsl) != VK_SUCCESS ||
        vkCreatePipelineLayout(c->device, &li, NULL, &S.layout) != VK_SUCCESS ||
        vkCreateSampler(c->device, &si, NULL, &S.sampler) != VK_SUCCESS ||
        vkCreateShaderModule(c->device, &mi, NULL, &m) != VK_SUCCESS) {
        rt_log("vk: the temporal upscaler is off: its motion vector pass could not be created");
        return 0;
    }
    VkComputePipelineCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
                                      .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                                                .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = m, .pName = "main"},
                                      .layout = S.layout};
    VkResult r = vkCreateComputePipelines(c->device, VK_NULL_HANDLE, 1, &ci, NULL, &S.mv);
    vkDestroyShaderModule(c->device, m, NULL);
    if (r != VK_SUCCESS) {
        S.mv = VK_NULL_HANDLE;
        rt_log("vk: the temporal upscaler is off: its motion vector pass could not be created");
        return 0;
    }
    return S.ok = 1;
}

static void img_free(VkCtx *c, Img *m) {
    if (m->view) vkDestroyImageView(c->device, m->view, NULL);
    if (m->img) vmaDestroyImage(c->vma, m->img, m->alloc);
    memset(m, 0, sizeof *m);
}

static void old_free(void *arg) {   // completion thread
    Old *o = arg;
    VkCtx *c = vk_ctx();
    img_free(c, &o->a), img_free(c, &o->b);
    if (o->depth_view) vkDestroyImageView(c->device, o->depth_view, NULL);
    free(o);
}

static void retire(Img *a, Img *b, VkImageView dv, uint64_t fence) {
    Old *o = calloc(1, sizeof *o);
    if (!o) return;   // (a leak rather than a use after free)
    if (a) o->a = *a, memset(a, 0, sizeof *a);
    if (b) o->b = *b, memset(b, 0, sizeof *b);
    o->depth_view = dv;
    vk_completion_add(fence, old_free, o);
}

static int img_make(VkCtx *c, Img *m, VkFormat f, uint32_t w, uint32_t h, VkImageUsageFlags usage) {
    VkImageCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = f,
                            .extent = {w, h, 1}, .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT,
                            .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = usage};
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    if (vmaCreateImage(c->vma, &ci, &ai, &m->img, &m->alloc, NULL) != VK_SUCCESS) return m->img = VK_NULL_HANDLE, 0;
    VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = m->img,
                                .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = f,
                                .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    if (vkCreateImageView(c->device, &vi, NULL, &m->view) != VK_SUCCESS) {
        m->view = VK_NULL_HANDLE;
        img_free(c, m);
        return 0;
    }
    m->w = w, m->h = h;
    return 1;
}

static int ensure(VkCtx *c, uint32_t cw, uint32_t ch, uint32_t ow, uint32_t oh, uint64_t fence) {
    if (S.mvimg.img && (S.mvimg.w != cw || S.mvimg.h != ch)) retire(&S.mvimg, NULL, VK_NULL_HANDLE, fence);
    if (S.out.img && (S.out.w != ow || S.out.h != oh)) retire(&S.out, NULL, VK_NULL_HANDLE, fence);
    if (!S.mvimg.img && !img_make(c, &S.mvimg, VK_FORMAT_R16G16_SFLOAT, cw, ch,
                                  VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT))
        return 0;
    if (!S.out.img && !img_make(c, &S.out, VK_FORMAT_R16G16B16A16_SFLOAT, ow, oh,
                                VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT))
        return 0;
    if (S.depth_view_img != S.depth || !S.depth_view) {
        if (S.depth_view) retire(NULL, NULL, S.depth_view, fence);
        S.depth_view = VK_NULL_HANDLE, S.depth_view_img = VK_NULL_HANDLE;
        VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = S.depth,
                                    .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = S.depth_format,
                                    .subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1}};
        if (vkCreateImageView(c->device, &vi, NULL, &S.depth_view) != VK_SUCCESS) return S.depth_view = VK_NULL_HANDLE, 0;
        S.depth_view_img = S.depth;
    }
    return 1;
}

static void barrier_all(VkCommandBuffer cb) {
    VkMemoryBarrier2 mb = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
                           .srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                           .srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT,
                           .dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                           .dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT};
    VkDependencyInfo d = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &mb};
    vkCmdPipelineBarrier2(cb, &d);
}

static void to_general(VkCommandBuffer cb, VkImage img, VkImageAspectFlags aspect) {   // a new image: UNDEFINED
    VkImageMemoryBarrier2 b = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
                               .srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                               .dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                               .dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                               .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_GENERAL,
                               .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                               .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = img,
                               .subresourceRange = {aspect, 0, 1, 0, 1}};
    VkDependencyInfo d = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1,
                          .pImageMemoryBarriers = &b};
    vkCmdPipelineBarrier2(cb, &d);
}

// ---------------------------------------------------------------- the reprojection

static int invert(const double m[16], double o[16]) {   // row-major 4x4, cofactors
    double inv[16];
    inv[0] = m[5] * m[10] * m[15] - m[5] * m[11] * m[14] - m[9] * m[6] * m[15] + m[9] * m[7] * m[14] + m[13] * m[6] * m[11] - m[13] * m[7] * m[10];
    inv[4] = -m[4] * m[10] * m[15] + m[4] * m[11] * m[14] + m[8] * m[6] * m[15] - m[8] * m[7] * m[14] - m[12] * m[6] * m[11] + m[12] * m[7] * m[10];
    inv[8] = m[4] * m[9] * m[15] - m[4] * m[11] * m[13] - m[8] * m[5] * m[15] + m[8] * m[7] * m[13] + m[12] * m[5] * m[11] - m[12] * m[7] * m[9];
    inv[12] = -m[4] * m[9] * m[14] + m[4] * m[10] * m[13] + m[8] * m[5] * m[14] - m[8] * m[6] * m[13] - m[12] * m[5] * m[10] + m[12] * m[6] * m[9];
    inv[1] = -m[1] * m[10] * m[15] + m[1] * m[11] * m[14] + m[9] * m[2] * m[15] - m[9] * m[3] * m[14] - m[13] * m[2] * m[11] + m[13] * m[3] * m[10];
    inv[5] = m[0] * m[10] * m[15] - m[0] * m[11] * m[14] - m[8] * m[2] * m[15] + m[8] * m[3] * m[14] + m[12] * m[2] * m[11] - m[12] * m[3] * m[10];
    inv[9] = -m[0] * m[9] * m[15] + m[0] * m[11] * m[13] + m[8] * m[1] * m[15] - m[8] * m[3] * m[13] - m[12] * m[1] * m[11] + m[12] * m[3] * m[9];
    inv[13] = m[0] * m[9] * m[14] - m[0] * m[10] * m[13] - m[8] * m[1] * m[14] + m[8] * m[2] * m[13] + m[12] * m[1] * m[10] - m[12] * m[2] * m[9];
    inv[2] = m[1] * m[6] * m[15] - m[1] * m[7] * m[14] - m[5] * m[2] * m[15] + m[5] * m[3] * m[14] + m[13] * m[2] * m[7] - m[13] * m[3] * m[6];
    inv[6] = -m[0] * m[6] * m[15] + m[0] * m[7] * m[14] + m[4] * m[2] * m[15] - m[4] * m[3] * m[14] - m[12] * m[2] * m[7] + m[12] * m[3] * m[6];
    inv[10] = m[0] * m[5] * m[15] - m[0] * m[7] * m[13] - m[4] * m[1] * m[15] + m[4] * m[3] * m[13] + m[12] * m[1] * m[7] - m[12] * m[3] * m[5];
    inv[14] = -m[0] * m[5] * m[14] + m[0] * m[6] * m[13] + m[4] * m[1] * m[14] - m[4] * m[2] * m[13] - m[12] * m[1] * m[6] + m[12] * m[2] * m[5];
    inv[3] = -m[1] * m[6] * m[11] + m[1] * m[7] * m[10] + m[5] * m[2] * m[11] - m[5] * m[3] * m[10] - m[9] * m[2] * m[7] + m[9] * m[3] * m[6];
    inv[7] = m[0] * m[6] * m[11] - m[0] * m[7] * m[10] - m[4] * m[2] * m[11] + m[4] * m[3] * m[10] + m[8] * m[2] * m[7] - m[8] * m[3] * m[6];
    inv[11] = -m[0] * m[5] * m[11] + m[0] * m[7] * m[9] + m[4] * m[1] * m[11] - m[4] * m[3] * m[9] - m[8] * m[1] * m[7] + m[8] * m[3] * m[5];
    inv[15] = m[0] * m[5] * m[10] - m[0] * m[6] * m[9] - m[4] * m[1] * m[10] + m[4] * m[2] * m[9] + m[8] * m[1] * m[6] - m[8] * m[2] * m[5];
    double det = m[0] * inv[0] + m[1] * inv[4] + m[2] * inv[8] + m[3] * inv[12];
    if (!(fabs(det) > 1e-30)) return 0;
    for (int i = 0; i < 16; i++) o[i] = inv[i] / det;
    return 1;
}

// UE4 multiplies row vectors: clip = world * W2C. Last frame's clip of this frame's clip c is c * inv(W2C) * prevW2C;
// as a column-vector matrix (GLSL's reproj * v) that is its transpose, which column-major storage of the row-major
// product gives as is.
static void reprojection(float out[16]) {
    double inv[16], r[16];
    if (!S.prev_ok || !invert(S.w2c, inv)) {
        for (int i = 0; i < 16; i++) out[i] = i % 5 ? 0.0f : 1.0f;
        return;
    }
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++) {
            double s = 0;
            for (int k = 0; k < 4; k++) s += inv[i * 4 + k] * S.prev_w2c[k * 4 + j];
            r[i * 4 + j] = s;
        }
    for (int i = 0; i < 16; i++) out[i] = (float)r[i];
}

int vk_scene_upscale(VkCommandBuffer cb, uint64_t fence, VkImage src, VkImageView src_view, VkFormat src_format,
                     uint32_t sw, uint32_t sh, const float rect[4], VkImage dst, const int out[4]) {
    uint32_t ow = (uint32_t)out[2], oh = (uint32_t)out[3], w = (uint32_t)lroundf(rect[2]), h = (uint32_t)lroundf(rect[3]);
    if (!vk_scene_on() || rect[0] != 0 || rect[1] != 0 || !w || !h || w > ow || h > oh) return 0;
    VkCtx *c = vk_ctx();
    int eng = engine();
    const char *name = engine_name(eng);
    plat_mutex_lock(&lock);
    if (!S.tried) init(c);
    // The first frame (or one after the scene changed size) is not jittered and has no camera: it is upscaled without
    // history, and the next one is jittered
    int have = S.seen && S.depth && S.dw == sw && S.dh == sh;
    int size_changed = S.sw != sw || S.sh != sh;
    S.sw = sw, S.sh = sh;
    if (!have) S.missed++;
    if (!S.ok || !have) {
        // Jitter from the next frame on, when the scene is found then; a jittered frame without it stops the jitter
        S.upscaled = S.ok && !size_changed && !S.jitter;
        if (S.ok && !have && !size_changed && S.logged < 4)
            S.logged++, rt_log("vk: %s: no scene depth and camera this frame (%ux%u picture); the game's upscale "
                               "draws it", name, sw, sh);
        plat_mutex_unlock(&lock);
        return 0;
    }
    if (!ensure(c, sw, sh, ow, oh, fence)) {
        plat_mutex_unlock(&lock);
        return 0;
    }
    // The scene's depth and picture written before; last frame's reads of our images done. Both images are rewritten
    // whole each frame, so they come from UNDEFINED.
    barrier_all(cb);
    to_general(cb, S.mvimg.img, VK_IMAGE_ASPECT_COLOR_BIT);
    to_general(cb, S.out.img, VK_IMAGE_ASPECT_COLOR_BIT);
    // Motion vectors
    struct {
        float reproj[16];
        float size[4];
        float z[4];
    } pc;
    reprojection(pc.reproj);
    pc.size[0] = (float)w, pc.size[1] = (float)h, pc.size[2] = S.jx, pc.size[3] = S.jy;
    pc.z[0] = 1.0f, pc.z[1] = 0.0f, pc.z[2] = pc.z[3] = 0.0f;
    VkDescriptorImageInfo di = {S.sampler, S.depth_view, VK_IMAGE_LAYOUT_GENERAL},
                          mi = {VK_NULL_HANDLE, S.mvimg.view, VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet wr[2] = {
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 0, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &di},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 1, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &mi}};
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, S.mv);
    rec_push(S.push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, S.layout, 0, 2, wr);
    vkCmdPushConstants(cb, S.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, &pc);
    vkCmdDispatch(cb, (w + 7) / 8, (h + 7) / 8, 1);
    barrier_all(cb);
    // FSR 3.1 or DLSS
    uint64_t now = kern_now_ns();
    // (the scene's size follows the game's dynamic resolution, which FSR 3.1 takes frame by frame)
    int reset = !S.prev_ok || S.last_ow != ow || S.last_oh != oh || S.last_engine != eng;
    // The camera: ViewToClip of UE4's reversed infinite perspective holds 1/tan(fov/2) on its diagonal and the near
    // plane in row 3, column 2
    float near_z = S.v2c[14] > 0 ? S.v2c[14] : 10.0f, fov = S.v2c[5] > 0 ? 2.0f * atanf(1.0f / S.v2c[5]) : 1.0f;
    int sharp = cfg_int("PLUCKOMP_FSR_SHARPNESS");
    sharp = sharp < 0 ? 0 : sharp > 100 ? 100 : sharp;
    Fsr3Frame f = {.color = src, .color_format = src_format, .cw = sw, .ch = sh, .depth = S.depth,
                   .depth_format = S.depth_format, .dw = S.dw, .dh = S.dh, .mv = S.mvimg.img, .out = S.out.img,
                   .w = w, .h = h, .ow = ow, .oh = oh, .jx = S.jx, .jy = S.jy, .near_z = near_z, .far_z = 1e8f,
                   .fov_y = fov, .dt_ms = S.last_ns && now > S.last_ns ? (float)((now - S.last_ns) / 1e6) : 33.3f,
                   .reset = reset, .sharpness = (float)sharp / 100.0f, .fence = fence, .color_view = src_view,
                   .depth_view = S.depth_view, .mv_view = S.mvimg.view, .out_view = S.out.view};
    if (reset || S.logged < 8) {
        if (S.logged < 8) S.logged++;
        rt_log("vk: %s upscales the 3D picture %ux%u to %ux%u%s (frame %llu, near %g, fov %.1f deg, jitter %.3f "
               "%.3f)", name, w, h, ow, oh, reset ? ", history reset" : "", (unsigned long long)S.frame, near_z,
               fov * 57.29578f, S.jx, S.jy);
    }
    if (!(eng == ENGINE_DLSS ? dlss_dispatch(cb, &f) : fsr3_dispatch(cb, &f))) {
        plat_mutex_unlock(&lock);
        return 0;
    }
    barrier_all(cb);
    VkImageBlit region = {.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                          .srcOffsets = {{0, 0, 0}, {(int)ow, (int)oh, 1}},
                          .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                          .dstOffsets = {{out[0], out[1], 0}, {out[0] + (int)ow, out[1] + (int)oh, 1}}};
    vkCmdBlitImage(cb, S.out.img, VK_IMAGE_LAYOUT_GENERAL, dst, VK_IMAGE_LAYOUT_GENERAL, 1, &region, VK_FILTER_NEAREST);
    barrier_all(cb);
    S.last_ns = now, S.last_engine = eng, S.last_w = w, S.last_h = h, S.last_ow = ow, S.last_oh = oh;
    S.upscaled = 1;
    // Every 600 upscaled frames (20 s at 30 fps): how it went
    if (++S.done % 600 == 0)
        rt_log("vk: %s: %llu frames upscaled, %llu without the scene's camera; now %ux%u -> %ux%u, near %g, fov "
               "%.1f deg", name, (unsigned long long)S.done, (unsigned long long)S.missed, w, h, ow, oh, near_z, fov * 57.29578f);
    plat_mutex_unlock(&lock);
    return 1;
}

void vk_scene_release(void) {
    VkCtx *c = vk_ctx();
    if (!c || !S.tried) return;
    fsr3_release();
    dlss_release();
    img_free(c, &S.mvimg), img_free(c, &S.out);
    if (S.depth_view) vkDestroyImageView(c->device, S.depth_view, NULL);
    if (S.mv) vkDestroyPipeline(c->device, S.mv, NULL);
    if (S.sampler) vkDestroySampler(c->device, S.sampler, NULL);
    if (S.layout) vkDestroyPipelineLayout(c->device, S.layout, NULL);
    if (S.dsl) vkDestroyDescriptorSetLayout(c->device, S.dsl, NULL);
    memset(&S, 0, sizeof S);
}
