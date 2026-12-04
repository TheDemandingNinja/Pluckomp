// NVIDIA DLSS super resolution (vk_dlss.c) through the driver's NGX core, loaded at run time. It takes the frame FSR 3.1
// takes (Fsr3Frame, vk_scene.c gathers it) and writes the same output image.
#pragma once

#include <stdint.h>
#include <vulkan/vulkan.h>

#include "vk_fsr3.h"

// vk_device.c create_instance and create_device: NGX's instance and device extensions join the lists (room for max
// names). Device extensions are asked for on an NVIDIA GPU whose driver has the NGX core only, so DLSS can be picked
// in the menu at any time without a restart.
void vk_dlss_instance_exts(const char **ext, uint32_t *n, uint32_t max);
void vk_dlss_device_exts(const VkPhysicalDeviceProperties *props, const VkExtensionProperties *have, uint32_t nhave,
                         const char **ext, uint32_t *n, uint32_t max);
// Records DLSS into cb (every image in GENERAL, left so; no render pass open). NGX comes up at the first call; the
// feature is made for the quality mode whose render sizes take the scene and made again when the scene leaves them or
// the output size changes. 0 when it failed (logged; DLSS stays off for the run).
int dlss_dispatch(VkCommandBuffer cb, const Fsr3Frame *f);
int dlss_failed(void);
// vk_device.c, before the device goes away; harmless when NGX never came up.
void dlss_release(void);
