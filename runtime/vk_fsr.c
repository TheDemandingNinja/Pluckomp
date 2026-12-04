// AMD FidelityFX Super Resolution 1 in place of the game's own upscale of its 3D picture (vk_exec_draw.c
// upscale_draw). Pikmin 4 renders the field at 1600x900 docked (times the render scales, gfx_res.c) and draws it into
// the 1920x1080 window image with one bilinear sample per pixel, before the HUD. PLUCKOMP_UPSCALER=fsr runs EASU from
// that picture to the draw's viewport and RCAS on the result instead; PLUCKOMP_FSR_SHARPNESS (0..100, 0 = no RCAS)
// sets RCAS. Both are read at each frame's upscale.
//
// EASU reads the picture through the replay's own view of it and writes an RGBA16F image of the output size; RCAS
// reads that and writes a second one; a 1:1 blit puts the result into the window image (format conversion included),
// which stays in GENERAL like every image of the replay. The shaders (runtime/shaders/fsr_*.comp) compute AMD's
// constants from the push constants. Cost: two compute passes over the output size and one copy per frame.
//
// After TotK Recomp runtime/vk_fsr.c @ afae80c (MIT, Copyright (c) 2026 Valiantsin Dzerakh), which runs the same
// passes on its present. Here they run inside the replay's command buffer: the intermediate images are shared by every
// frame, a barrier at the start of each use orders it after the previous frame's (one queue, so it covers earlier
// submissions), and images of an old size are freed once the submission being recorded is done.
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "fsr_easu_spv.h"
#include "fsr_rcas_spv.h"
#include "host.h"
#include "platform/platform.h"
#include "vk.h"
#include "vk_rec.h"

typedef struct {
    VkImage img[2];   // EASU output, RCAS output
    VmaAllocation alloc[2];
    VkImageView view[2];
    uint32_t w, h;
} Images;

static PlatMutex lock = PLAT_MUTEX_INIT;   // replay threads; one upscale a frame, so it is never contended
static struct {
    int tried, ok;
    PFN_vkCmdPushDescriptorSetKHR push;
    VkDescriptorSetLayout dsl;
    VkPipelineLayout layout;
    VkPipeline easu, rcas;
    VkSampler sampler;
    Images im;
    uint32_t log_w, log_h, log_ow, log_oh;
    int log_sharp;
} F;

static VkPipeline make_pipeline(VkCtx *c, const uint32_t *code, size_t size) {
    VkShaderModuleCreateInfo mi = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = size, .pCode = code};
    VkShaderModule m = VK_NULL_HANDLE;
    if (vkCreateShaderModule(c->device, &mi, NULL, &m) != VK_SUCCESS) return VK_NULL_HANDLE;
    VkComputePipelineCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
                                      .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                                                .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = m, .pName = "main"},
                                      .layout = F.layout};
    VkPipeline p = VK_NULL_HANDLE;
    if (vkCreateComputePipelines(c->device, VK_NULL_HANDLE, 1, &ci, NULL, &p) != VK_SUCCESS) p = VK_NULL_HANDLE;
    vkDestroyShaderModule(c->device, m, NULL);
    return p;
}

static int init(VkCtx *c) {
    F.tried = 1;
    F.push = (PFN_vkCmdPushDescriptorSetKHR)vkGetDeviceProcAddr(c->device, "vkCmdPushDescriptorSetKHR");
    VkDescriptorSetLayoutBinding b[2] = {
        {.binding = 0, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1,
         .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .descriptorCount = 1,
         .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT}};
    VkDescriptorSetLayoutCreateInfo dci = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                           .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                           .bindingCount = 2, .pBindings = b};
    VkPushConstantRange pr = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 32};
    VkPipelineLayoutCreateInfo li = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
                                     .pSetLayouts = &F.dsl, .pushConstantRangeCount = 1, .pPushConstantRanges = &pr};
    VkSamplerCreateInfo si = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = VK_FILTER_LINEAR,
                              .minFilter = VK_FILTER_LINEAR, .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
                              .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .maxLod = 0};
    if (!F.push || vkCreateDescriptorSetLayout(c->device, &dci, NULL, &F.dsl) != VK_SUCCESS ||
        vkCreatePipelineLayout(c->device, &li, NULL, &F.layout) != VK_SUCCESS ||
        vkCreateSampler(c->device, &si, NULL, &F.sampler) != VK_SUCCESS ||
        !(F.easu = make_pipeline(c, fsr_easu_spv, sizeof fsr_easu_spv)) ||
        !(F.rcas = make_pipeline(c, fsr_rcas_spv, sizeof fsr_rcas_spv))) {
        rt_log("vk: FSR off: its pipelines could not be created; the game's own upscale stays");
        return 0;
    }
    rt_log("vk: FSR 1 (EASU + RCAS) ready for the game's upscale");
    return F.ok = 1;
}

static void images_free(VkCtx *c, Images *m) {
    for (int i = 0; i < 2; i++) {
        if (m->view[i]) vkDestroyImageView(c->device, m->view[i], NULL);
        if (m->img[i]) vmaDestroyImage(c->vma, m->img[i], m->alloc[i]);
    }
    memset(m, 0, sizeof *m);
}

static void images_free_later(void *arg) {   // completion thread, once the submission that last used them is done
    images_free(vk_ctx(), arg);
    free(arg);
}

static int ensure_images(VkCtx *c, uint32_t w, uint32_t h, uint64_t fence) {
    if (F.im.img[0] && F.im.w == w && F.im.h == h) return 1;
    if (F.im.img[0]) {   // a new size: earlier submissions and this one's earlier commands may still use the old ones
        Images *old = malloc(sizeof *old);
        if (!old) return 0;
        *old = F.im;
        memset(&F.im, 0, sizeof F.im);
        vk_completion_add(fence, images_free_later, old);
    }
    for (int i = 0; i < 2; i++) {
        VkImageCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
                                .format = VK_FORMAT_R16G16B16A16_SFLOAT, .extent = {w, h, 1}, .mipLevels = 1,
                                .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
                                .usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                                         VK_IMAGE_USAGE_TRANSFER_SRC_BIT};
        VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
        if (vmaCreateImage(c->vma, &ci, &ai, &F.im.img[i], &F.im.alloc[i], NULL) != VK_SUCCESS) {
            F.im.img[i] = VK_NULL_HANDLE;
            images_free(c, &F.im);
            return 0;
        }
        VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = F.im.img[i],
                                    .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = VK_FORMAT_R16G16B16A16_SFLOAT,
                                    .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
        if (vkCreateImageView(c->device, &vi, NULL, &F.im.view[i]) != VK_SUCCESS) {
            F.im.view[i] = VK_NULL_HANDLE;
            images_free(c, &F.im);
            return 0;
        }
    }
    F.im.w = w, F.im.h = h;
    return 1;
}

static void barrier(VkCommandBuffer cb, VkImage img, VkImageLayout from, VkPipelineStageFlags2 ss, VkAccessFlags2 sa,
                    VkPipelineStageFlags2 ds, VkAccessFlags2 da) {
    VkImageMemoryBarrier2 b = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2, .srcStageMask = ss, .srcAccessMask = sa,
                               .dstStageMask = ds, .dstAccessMask = da, .oldLayout = from,
                               .newLayout = VK_IMAGE_LAYOUT_GENERAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                               .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = img,
                               .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, VK_REMAINING_MIP_LEVELS, 0,
                                                    VK_REMAINING_ARRAY_LAYERS}};
    VkDependencyInfo d = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1,
                          .pImageMemoryBarriers = &b};
    vkCmdPipelineBarrier2(cb, &d);
}

static void bind_pass(VkCommandBuffer cb, VkPipeline p, VkImageView in, VkImageView out, const float pc[8]) {
    VkDescriptorImageInfo ii = {F.sampler, in, VK_IMAGE_LAYOUT_GENERAL}, oi = {VK_NULL_HANDLE, out, VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet w[2] = {
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 0, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 1, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &oi}};
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, p);
    rec_push(F.push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, F.layout, 0, 2, w);
    vkCmdPushConstants(cb, F.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, 32, pc);
}

// FSR 1 is picked, or stands in for a temporal upscaler that failed (DLSS on a GPU without it, for one)
int vk_fsr_on(void) { return !strcmp(cfg_value("PLUCKOMP_UPSCALER"), "fsr") || vk_scene_failed(); }

int vk_fsr_upscale(VkCommandBuffer cb, uint64_t fence, VkImage src, VkImageView src_view, uint32_t sw, uint32_t sh,
                   const float rect[4], VkImage dst, const int out[4]) {
    uint32_t ow = (uint32_t)out[2], oh = (uint32_t)out[3];
    if (!ow || !oh || rect[2] <= 0 || rect[3] <= 0) return 0;
    VkCtx *c = vk_ctx();
    plat_mutex_lock(&lock);
    if (!F.tried) init(c);
    if (!F.ok || !ensure_images(c, ow, oh, fence)) return plat_mutex_unlock(&lock), 0;
    int sharp = cfg_int("PLUCKOMP_FSR_SHARPNESS");
    sharp = sharp < 0 ? 0 : sharp > 100 ? 100 : sharp;
    if (F.log_w != (uint32_t)rect[2] || F.log_h != (uint32_t)rect[3] || F.log_ow != ow || F.log_oh != oh ||
        F.log_sharp != sharp) {
        F.log_w = (uint32_t)rect[2], F.log_h = (uint32_t)rect[3], F.log_ow = ow, F.log_oh = oh, F.log_sharp = sharp;
        rt_log("vk: FSR upscales the 3D picture %gx%g to %ux%u (sharpness %d)", rect[2], rect[3], ow, oh, sharp);
    }
    const VkPipelineStageFlags2 CS = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, XF = VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                                ALL = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    // The game's writes of the picture become visible to the compute read; the previous frame's use of the
    // intermediates finishes before this frame writes them (their content is not kept).
    barrier(cb, src, VK_IMAGE_LAYOUT_GENERAL, ALL, VK_ACCESS_2_MEMORY_WRITE_BIT, CS, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    for (int i = 0; i < 2; i++)
        barrier(cb, F.im.img[i], VK_IMAGE_LAYOUT_UNDEFINED, CS | XF, 0, CS,
                VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    uint32_t gx = (ow + 15) / 16, gy = (oh + 15) / 16;
    float easu[8] = {rect[2], rect[3], (float)sw, (float)sh, (float)ow, (float)oh, rect[0], rect[1]};
    bind_pass(cb, F.easu, src_view, F.im.view[0], easu);
    vkCmdDispatch(cb, gx, gy, 1);
    int last = 0;
    if (sharp > 0) {
        barrier(cb, F.im.img[0], VK_IMAGE_LAYOUT_GENERAL, CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, CS,
                VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        // RCAS takes its sharpness in stops, 0 the most: 100 is 0 stops, 50 one, 0 would be two (no pass instead)
        float rcas[8] = {(float)ow, (float)oh, (float)(100 - sharp) / 50.0f, 0, 0, 0, 0, 0};
        bind_pass(cb, F.rcas, F.im.view[0], F.im.view[1], rcas);
        vkCmdDispatch(cb, gx, gy, 1);
        last = 1;
    }
    barrier(cb, F.im.img[last], VK_IMAGE_LAYOUT_GENERAL, CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, XF,
            VK_ACCESS_2_TRANSFER_READ_BIT);
    // The window image: earlier work on it (the game's draws before the upscale) is done before the blit writes it
    barrier(cb, dst, VK_IMAGE_LAYOUT_GENERAL, ALL, VK_ACCESS_2_MEMORY_WRITE_BIT, XF,
            VK_ACCESS_2_TRANSFER_WRITE_BIT);
    VkImageBlit region = {.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                          .srcOffsets = {{0, 0, 0}, {(int)ow, (int)oh, 1}},
                          .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                          .dstOffsets = {{out[0], out[1], 0}, {out[0] + (int)ow, out[1] + (int)oh, 1}}};
    vkCmdBlitImage(cb, F.im.img[last], VK_IMAGE_LAYOUT_GENERAL, dst, VK_IMAGE_LAYOUT_GENERAL, 1, &region,
                   VK_FILTER_NEAREST);
    // Everything after it (the HUD's draws, later reads of the picture and the window image) waits for the blit and
    // the compute reads.
    VkMemoryBarrier2 mb = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, .srcStageMask = CS | XF,
                           .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT, .dstStageMask = ALL,
                           .dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT};
    VkDependencyInfo d = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &mb};
    vkCmdPipelineBarrier2(cb, &d);
    plat_mutex_unlock(&lock);
    return 1;
}

void vk_fsr_release(void) {
    VkCtx *c = vk_ctx();
    if (!c || !F.tried) return;
    images_free(c, &F.im);
    if (F.easu) vkDestroyPipeline(c->device, F.easu, NULL);
    if (F.rcas) vkDestroyPipeline(c->device, F.rcas, NULL);
    if (F.sampler) vkDestroySampler(c->device, F.sampler, NULL);
    if (F.layout) vkDestroyPipelineLayout(c->device, F.layout, NULL);
    if (F.dsl) vkDestroyDescriptorSetLayout(c->device, F.dsl, NULL);
    memset(&F, 0, sizeof F);
}
