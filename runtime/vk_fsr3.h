// AMD FSR 3.1 temporal upscaler (vk_fsr3.cpp): the FidelityFX SDK 1.1.4's upscaler (third_party/FidelityFX, MIT) on its
// Vulkan backend. vk_scene.c gathers its inputs from the game's frame. Plain C interface: the SDK is C++.
//
// After TotK Recomp runtime/vk_fsr3.h @ afae80c (MIT, Copyright (c) 2026 Valiantsin Dzerakh).
#pragma once

#include <stdint.h>
#include <vulkan/vulkan.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    VkImage color;              // the game's tonemapped 3D picture (level 0, layer 0), cw x ch, the scene in its w x h
    VkFormat color_format;
    uint32_t cw, ch;
    VkImage depth;              // the scene's 32-bit float depth (UE4's: 1 near, 0 at infinity), dw x dh
    VkFormat depth_format;      // D32_SFLOAT or D32_SFLOAT_S8_UINT
    uint32_t dw, dh;
    VkImage mv;                 // RG16F motion vectors, cw x ch: last frame's position minus this frame's, render
                                // pixels, without the jitter (vk_scene.c)
    VkImage out;                // RGBA16F with storage, ow x oh: the upscaled picture
    uint32_t w, h, ow, oh;      // the scene (from the images' top left corner) and the output
    float jx, jy;               // the jitter the scene was drawn with, render pixels (x right, y down)
    float near_z, far_z, fov_y; // the camera's near plane, far plane (UE4 units, cm) and vertical field of view (rad)
    float dt_ms;                // time since the last upscaled frame
    int reset;                  // no usable history (a cut, a new size, the first frame)
    float sharpness;            // FSR 3.1's own sharpening (RCAS) on its output, 0..1; 0 leaves the pass out
    uint64_t fence;             // the submission's timeline value (VkExec.fence)
    // Views of color, depth (depth aspect), mv and out: DLSS (vk_dlss.c) reads the same frame and takes views
    VkImageView color_view, depth_view, mv_view, out_view;
} Fsr3Frame;

// Records FSR 3.1 into cb (every image in VK_IMAGE_LAYOUT_GENERAL, left so; no render pass open). The context is made
// at the first call and made again when the output size changes; the scene may be any size up to the output. 0 when it
// failed (logged; FSR 3.1 stays off for the run).
int fsr3_dispatch(VkCommandBuffer cb, const Fsr3Frame *f);
// Whether a dispatch failed: FSR 3.1 is off for the run.
int fsr3_failed(void);
// vk_device.c, before the device goes away; harmless when nothing was made.
void fsr3_release(void);

#ifdef __cplusplus
}
#endif
