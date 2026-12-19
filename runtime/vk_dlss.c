// NVIDIA DLSS super resolution (PLUCKOMP_UPSCALER=dlss) in place of the game's upscale of its 3D picture, on the inputs
// vk_scene.c gathers for FSR 3.1: the tonemapped picture, the scene depth, camera motion vectors and the jitter.
//
// NGX is loaded at run time from the driver's NGX core: on Windows _nvngx.dll in the folder the driver records under
// HKLM\SOFTWARE\NVIDIA Corporation\Global\NGXCore, on Linux libnvidia-ngx.so.1. The core loads the DLSS model library
// from the executable's folder: nvngx_dlss.dll on Windows, libnvidia-ngx-dlss.so.<version> on Linux, which NVIDIA
// distributes with its DLSS SDK. No NVIDIA SDK code or header is compiled in: the few NGX types used are declared here
// from the SDK's documented ABI.
//
// The NGX loader, the parameter object's vtable layout and its check, the resource description and the feature's
// parameters are ported from TotK Recomp (https://github.com/valentderah/totk-pc-recomp @
// afae80c908ab9fc9cdbafa9ed5295c946d80aa21, MIT, Copyright (c) 2026 Valiantsin Dzerakh), runtime/vk_dlaa.c: core_load,
// vtable_ok, vk_dlaa_init, res_image and evaluate. What differs: the input is the game's tonemapped picture (not HDR
// light) and UE4's depth is inverted; NGX comes up at the first dispatch rather than at start, and the feature is made
// for the picture's whole image with the scene as a subrectangle of it, so the game's dynamic resolution keeps its
// history.
//
// The parameter object is a C++ class whose virtual functions are called through its vtable: the Set overloads in
// slots 0-7 and the Get overloads in 8-15. MSVC (the Windows core) lays out each group of overloads in reverse
// declaration order, the Itanium C++ ABI (the Linux core, built with GCC) in declaration order. vtable_ok checks the
// layout with a set-then-get round trip before anything relies on it.
#include "vk_dlss.h"

#include <stdio.h>
#include <string.h>
#include <wchar.h>

#include "cfg.h"
#include "host.h"
#include "platform/platform.h"
#include "vk.h"

typedef int NgxResult;   // NVSDK_NGX_Result: 1 success, 0xBAD00000 | n failures
#define NGX_OK(r) (((unsigned)(r) & 0xFFF00000u) != 0xBAD00000u)
#define NGX_VERSION_API 0x15
#define NGX_FEATURE_SUPERSAMPLING 1
// NVSDK_NGX_PerfQuality_Value
enum { PERFQ_PERFORMANCE, PERFQ_BALANCED, PERFQ_QUALITY, PERFQ_ULTRA_PERFORMANCE, PERFQ_ULTRA_QUALITY, PERFQ_DLAA };
// NVSDK_NGX_DLSS_Feature_Flags
enum { DLSS_MV_LOW_RES = 1 << 1, DLSS_DEPTH_INVERTED = 1 << 3 };
typedef struct NgxParam NgxParam;
typedef struct NgxHandle NgxHandle;
typedef struct { void *slot[17]; } NgxParamVtbl;
struct NgxParam { const NgxParamVtbl *vt; };
typedef struct {   // NVSDK_NGX_ImageViewInfo_VK
    VkImageView view;
    VkImage image;
    VkImageSubresourceRange range;
    VkFormat format;
    unsigned width, height;
} NgxImageView;
typedef struct {   // NVSDK_NGX_Resource_VK
    union { NgxImageView img; struct { VkBuffer buffer; unsigned bytes; } buf; } r;
    int type;      // 0 image view, 1 buffer
    _Bool rw;
} NgxResourceVK;

typedef NgxResult (*PFN_Init)(unsigned long long app, const wchar_t *path, VkInstance, VkPhysicalDevice, VkDevice,
                              PFN_vkGetInstanceProcAddr, PFN_vkGetDeviceProcAddr, int version, const void *info);
typedef NgxResult (*PFN_ReqExt)(unsigned *ni, const char ***ie, unsigned *nd, const char ***de);
typedef NgxResult (*PFN_Params)(NgxParam **);
typedef NgxResult (*PFN_DestroyParams)(NgxParam *);
typedef NgxResult (*PFN_Create)(VkCommandBuffer, int feature, NgxParam *, NgxHandle **);
typedef NgxResult (*PFN_Evaluate)(VkCommandBuffer, const NgxHandle *, const NgxParam *, void *callback);
typedef NgxResult (*PFN_Release)(NgxHandle *);
typedef NgxResult (*PFN_Shutdown)(VkDevice);
typedef NgxResult (*PFN_Optimal)(NgxParam *);   // the capability parameters' DLSSOptimalSettingsCallback

typedef void (*SetI)(NgxParam *, const char *, int);
typedef void (*SetU)(NgxParam *, const char *, unsigned);
typedef void (*SetF)(NgxParam *, const char *, float);
typedef void (*SetP)(NgxParam *, const char *, void *);
typedef NgxResult (*GetI)(const NgxParam *, const char *, int *);
typedef NgxResult (*GetU)(const NgxParam *, const char *, unsigned *);
typedef NgxResult (*GetF)(const NgxParam *, const char *, float *);
typedef NgxResult (*GetP)(const NgxParam *, const char *, void **);
// The SDK declares Set(u64), Set(float), Set(double), Set(u32), Set(int), Set(ID3D11Resource *), Set(ID3D12Resource *),
// Set(void *), then the Get overloads in the same order, then Reset.
#ifdef _WIN32
enum { S_P = 0, S_D12, S_D11, S_I, S_U32, S_D, S_F, S_U64, G_P, G_D12, G_D11, G_I, G_U32, G_D, G_F, G_U64 };
#else
enum { S_U64 = 0, S_F, S_D, S_U32, S_I, S_D11, S_D12, S_P, G_U64, G_F, G_D, G_U32, G_I, G_D11, G_D12, G_P };
#endif
static void p_seti(NgxParam *p, const char *n, int v) { ((SetI)p->vt->slot[S_I])(p, n, v); }
static void p_setu(NgxParam *p, const char *n, unsigned v) { ((SetU)p->vt->slot[S_U32])(p, n, v); }
static void p_setf(NgxParam *p, const char *n, float v) { ((SetF)p->vt->slot[S_F])(p, n, v); }
static void p_setp(NgxParam *p, const char *n, void *v) { ((SetP)p->vt->slot[S_P])(p, n, v); }
static int p_geti(const NgxParam *p, const char *n, int *v) { return NGX_OK(((GetI)p->vt->slot[G_I])(p, n, v)); }
static int p_getu(const NgxParam *p, const char *n, unsigned *v) { return NGX_OK(((GetU)p->vt->slot[G_U32])(p, n, v)); }
static int p_getf(const NgxParam *p, const char *n, float *v) { return NGX_OK(((GetF)p->vt->slot[G_F])(p, n, v)); }
static int p_getp(const NgxParam *p, const char *n, void **v) { return NGX_OK(((GetP)p->vt->slot[G_P])(p, n, v)); }

#ifdef _WIN32
#define DLSS_MODEL "nvngx_dlss.dll"
#else
#define DLSS_MODEL "libnvidia-ngx-dlss.so.<version>"
#endif

static struct {
    // the core
    void *core;   // the NGX core library (an HMODULE on Windows)
    PFN_Init init;
    PFN_ReqExt req_ext;
    PFN_Params caps, alloc_params;
    PFN_DestroyParams destroy_params;
    PFN_Create create;
    PFN_Evaluate evaluate;
    PFN_Release release;
    PFN_Shutdown shutdown;
    int tried, loaded;
    int exts;     // the device was made with NGX's extensions (vk_dlss_device_exts)
    // NGX on the device
    int up, failed;
    VkDevice device;   // the device NGX came up on
    NgxParam *params;
    PFN_Optimal optimal;       // NULL: the core gives no render size ranges (perf_quality's guess then)
    // the feature
    NgxHandle *feat;
    uint32_t fw, fh, ow, oh;   // the largest render size it takes and its output size
    uint32_t min_w, min_h;     // the smallest render size it takes
    int quality;               // its NVSDK_NGX_PerfQuality_Value
    int presets;               // it was made with the preset hints (0: NGX's defaults, after a refusal)
} N = {.presets = 1};

static int core_load(void) {
    if (N.tried) return N.loaded;
    N.tried = 1;
    char path[PLAT_PATH_MAX];
    if (!plat_ngx_core_path(path, sizeof path)) return 0;   // (no NVIDIA driver with NGX: nothing to log)
    N.core = plat_lib_open(path);
    if (!N.core) {
        char why[256];
        plat_lib_error(why, sizeof why);
        rt_log("dlss: cannot load the NGX core %s (%s): DLSS unavailable", path, why);
        return 0;
    }
#define FN(f, name) N.f = plat_lib_sym(N.core, name)
    FN(init, "NVSDK_NGX_VULKAN_Init_Ext2");
    FN(req_ext, "NVSDK_NGX_VULKAN_RequiredExtensions");
    FN(caps, "NVSDK_NGX_VULKAN_GetCapabilityParameters");
    FN(alloc_params, "NVSDK_NGX_VULKAN_AllocateParameters");
    FN(destroy_params, "NVSDK_NGX_VULKAN_DestroyParameters");
    FN(create, "NVSDK_NGX_VULKAN_CreateFeature");
    FN(evaluate, "NVSDK_NGX_VULKAN_EvaluateFeature");
    FN(release, "NVSDK_NGX_VULKAN_ReleaseFeature");
    FN(shutdown, "NVSDK_NGX_VULKAN_Shutdown1");
#undef FN
    if (!N.init || !N.req_ext || !N.caps || !N.alloc_params || !N.create || !N.evaluate || !N.release) {
        rt_log("dlss: the NGX core %s lacks Vulkan entry points: DLSS unavailable", path);
        return 0;
    }
    N.loaded = 1;
    rt_log("dlss: NGX core %s", path);
    return 1;
}

static int listed(const char *const *list, uint32_t n, const char *s) {
    for (uint32_t i = 0; i < n; i++)
        if (!strcmp(list[i], s)) return 1;
    return 0;
}

void vk_dlss_instance_exts(const char **ext, uint32_t *n, uint32_t max) {
    unsigned ni = 0, nd = 0;
    const char **ie = NULL, **de = NULL;
    if (!core_load() || !NGX_OK(N.req_ext(&ni, &ie, &nd, &de))) return;
    for (unsigned i = 0; i < ni; i++)
        if (!listed(ext, *n, ie[i]) && *n < max) ext[(*n)++] = ie[i];
}

void vk_dlss_device_exts(const VkPhysicalDeviceProperties *props, const VkExtensionProperties *have, uint32_t nhave,
                         const char **ext, uint32_t *n, uint32_t max) {
    unsigned ni = 0, nd = 0;
    const char **ie = NULL, **de = NULL;
    if (props->vendorID != 0x10de || !core_load() || !NGX_OK(N.req_ext(&ni, &ie, &nd, &de))) return;
    int ok = 1;
    for (unsigned i = 0; i < nd; i++) {
        // VK_EXT_buffer_device_address may not be enabled beside the Vulkan 1.2 feature the device already turns on
        // (VUID-VkDeviceCreateInfo-pNext-04748); NGX works with the core one
        if (!strcmp(de[i], "VK_EXT_buffer_device_address")) continue;
        int has = 0;
        for (uint32_t k = 0; k < nhave && !has; k++) has = !strcmp(have[k].extensionName, de[i]);
        if (!has) rt_log("dlss: the device lacks %s, which NGX asks for", de[i]), ok = 0;
        else if (!listed(ext, *n, de[i]) && *n < max) ext[(*n)++] = de[i];
    }
    N.exts = ok;
}

static int vtable_ok(void) {
    NgxParam *p = NULL;
    if (!NGX_OK(N.alloc_params(&p)) || !p) return 0;
    int i = 0;
    unsigned u = 0;
    float f = 0;
    void *v = NULL;
    p_seti(p, "Pluckomp.Test.I", -12345);
    p_setu(p, "Pluckomp.Test.U", 4000000000u);
    p_setf(p, "Pluckomp.Test.F", 1.25f);
    p_setp(p, "Pluckomp.Test.P", (void *)p);
    int ok = p_geti(p, "Pluckomp.Test.I", &i) && i == -12345 && p_getu(p, "Pluckomp.Test.U", &u) && u == 4000000000u &&
             p_getf(p, "Pluckomp.Test.F", &f) && f == 1.25f && p_getp(p, "Pluckomp.Test.P", &v) && v == (void *)p;
    if (N.destroy_params) N.destroy_params(p);
    if (!ok) rt_log("dlss: NGX parameter layout check failed (i=%d u=%u f=%g p=%p)", i, u, f, v);
    return ok;
}

static int fail(const char *what, NgxResult r) {
    rt_log("dlss: %s (%08x): DLSS off for this run", what, (unsigned)r);
    __atomic_store_n(&N.failed, 1, __ATOMIC_RELAXED);
    return 0;
}

// NGX on the device, at the first dispatch: NGX looks for the DLSS model library in the executable's folder and writes
// its logs there.
static int bring_up(void) {
    if (!N.exts) return fail(N.loaded ? "the device was made without NGX's extensions" : "no NVIDIA driver with NGX", 0);
    wchar_t wdir[PLAT_PATH_MAX];
    if (!plat_exe_dir_wide(wdir, PLAT_PATH_MAX)) return fail("cannot name the executable's folder for NGX", 0);
    // 231313132: the application id NVIDIA's DLSS samples use for builds without an NVIDIA-issued id
    VkCtx *c = vk_ctx();
    NgxResult r = N.init(231313132ull, wdir, c->instance, c->phys, c->device, vkGetInstanceProcAddr,
                         vkGetDeviceProcAddr, NGX_VERSION_API, NULL);
    if (!NGX_OK(r)) return fail("NGX init failed", r);
    N.up = 1, N.device = c->device;
    if (!vtable_ok()) return fail("NGX's parameter object is not laid out as expected", 0);
    NgxParam *caps = NULL;
    int avail = 0, driver = 0;
    if (NGX_OK(N.caps(&caps)) && caps) {
        void *fn = NULL;
        p_geti(caps, "SuperSampling.Available", &avail);
        p_geti(caps, "SuperSampling.NeedsUpdatedDriver", &driver);
        if (p_getp(caps, "DLSSOptimalSettingsCallback", &fn)) N.optimal = (PFN_Optimal)fn;
    }
    if (!avail)
        return fail(driver ? "DLSS not available: the driver needs an update"
                           : "DLSS not available (an RTX GPU, and " DLSS_MODEL " next to the executable?)", 0);
    if (!NGX_OK(r = N.alloc_params(&N.params)) || !N.params) return fail("NGX parameter allocation failed", r);
    rt_log("dlss: NGX up, DLSS available");
    return 1;
}

// The quality mode for a render width, from its share of the output width, when NGX gives no ranges.
static int perf_quality(uint32_t w, uint32_t ow) {
    double k = (double)w / ow;
    return k >= 0.99 ? PERFQ_DLAA : k >= 0.74 ? PERFQ_ULTRA_QUALITY : k >= 0.66 ? PERFQ_QUALITY
           : k >= 0.57 ? PERFQ_BALANCED : k >= 0.49 ? PERFQ_PERFORMANCE : PERFQ_ULTRA_PERFORMANCE;
}

// The render sizes quality mode q takes for an ow x oh output (r: min w, min h, max w, max h), from NGX's optimal
// settings: a feature takes a render subrectangle within its mode's dynamic range only (DLAA: the output's size alone;
// the evaluation of a smaller scene fails with an invalid parameter). 0 when NGX gives none.
static int mode_range(int q, uint32_t ow, uint32_t oh, uint32_t r[4]) {
    NgxParam *p = N.params;
    if (!N.optimal) return 0;
    p_setu(p, "Width", ow);
    p_setu(p, "Height", oh);
    p_seti(p, "PerfQualityValue", q);
    p_seti(p, "RTXValue", 0);
    if (!NGX_OK(N.optimal(p)) || !p_getu(p, "DLSS.Get.Dynamic.Min.Render.Width", &r[0]) ||
        !p_getu(p, "DLSS.Get.Dynamic.Min.Render.Height", &r[1]) ||
        !p_getu(p, "DLSS.Get.Dynamic.Max.Render.Width", &r[2]) ||
        !p_getu(p, "DLSS.Get.Dynamic.Max.Render.Height", &r[3]) || !r[2] || !r[3])
        return 0;
    return 1;
}

// The mode for a w x h scene: the highest quality whose range takes it (NGX's ranges overlap), else perf_quality's
// guess with the scene's size as its only size. r as in mode_range.
static int pick_mode(uint32_t w, uint32_t h, uint32_t ow, uint32_t oh, uint32_t r[4]) {
    static const int order[] = {PERFQ_DLAA, PERFQ_ULTRA_QUALITY, PERFQ_QUALITY, PERFQ_BALANCED, PERFQ_PERFORMANCE,
                                PERFQ_ULTRA_PERFORMANCE};
    for (size_t i = 0; i < sizeof order / sizeof *order; i++)
        if (mode_range(order[i], ow, oh, r) && w >= r[0] && h >= r[1] && w <= r[2] && h <= r[3]) return order[i];
    r[0] = r[2] = w, r[1] = r[3] = h;
    return perf_quality(w, ow);
}

// The model per mode (NVSDK_NGX_DLSS_Hint_Render_Preset: 1 A ... 11 K, 12 L, 13 M), as NVIDIA recommends for DLSS
// 310.x and TotK Recomp's vk_dlaa.c evaluate sets: K (transformer) for DLAA to Balanced, M for Performance, L for Ultra
// Performance. PLUCKOMP_DLSS_PRESET=a..m takes that model in every mode; default leaves NVIDIA's choice.
static void presets(NgxParam *p, int on) {
    const char *v = cfg_value("PLUCKOMP_DLSS_PRESET");
    int c = v && v[0] && !v[1] ? v[0] | 0x20 : 0, pin = c >= 'a' && c <= 'm' ? c - 'a' + 1 : 0;
    int pk = !on ? 0 : pin ? pin : 11, pm = !on ? 0 : pin ? pin : 13, pl = !on ? 0 : pin ? pin : 12;
    p_setu(p, "DLSS.Hint.Render.Preset.DLAA", (unsigned)pk);
    p_setu(p, "DLSS.Hint.Render.Preset.UltraQuality", (unsigned)pk);
    p_setu(p, "DLSS.Hint.Render.Preset.Quality", (unsigned)pk);
    p_setu(p, "DLSS.Hint.Render.Preset.Balanced", (unsigned)pk);
    p_setu(p, "DLSS.Hint.Render.Preset.Performance", (unsigned)pm);
    p_setu(p, "DLSS.Hint.Render.Preset.UltraPerformance", (unsigned)pl);
}

// A feature for f's scene: its mode's largest render size (within the picture's image) is the size it is made with,
// and the scene may vary down to the mode's smallest without a new one.
static int create(VkCommandBuffer cb, const Fsr3Frame *f) {
    NgxParam *p = N.params;
    uint32_t rg[4];
    int q = pick_mode(f->w, f->h, f->ow, f->oh, rg);
    uint32_t mw = rg[2] < f->cw ? rg[2] : f->cw, mh = rg[3] < f->ch ? rg[3] : f->ch;
    p_setu(p, "CreationNodeMask", 1);
    p_setu(p, "VisibilityNodeMask", 1);
    p_setu(p, "Width", mw);
    p_setu(p, "Height", mh);
    p_setu(p, "OutWidth", f->ow);
    p_setu(p, "OutHeight", f->oh);
    p_seti(p, "PerfQualityValue", q);
    // Not IsHDR: the game's tonemapped picture. Motion vectors at the render size, UE4's inverted depth.
    p_seti(p, "DLSS.Feature.Create.Flags", DLSS_MV_LOW_RES | DLSS_DEPTH_INVERTED);
    p_seti(p, "DLSS.Enable.Output.Subrects", 0);
    presets(p, N.presets);
    NgxResult r = N.create(cb, NGX_FEATURE_SUPERSAMPLING, p, &N.feat);
    if ((!NGX_OK(r) || !N.feat) && N.presets) {
        // an older model library may refuse the newer presets: NGX's own choice then
        rt_log("dlss: feature creation with the preset hints failed (%08x); trying NVIDIA's defaults", (unsigned)r);
        N.presets = 0, N.feat = NULL;
        presets(p, 0);
        r = N.create(cb, NGX_FEATURE_SUPERSAMPLING, p, &N.feat);
    }
    if (!NGX_OK(r) || !N.feat) return N.feat = NULL, fail("DLSS feature creation failed", r);
    N.fw = mw, N.fh = mh, N.min_w = rg[0], N.min_h = rg[1], N.ow = f->ow, N.oh = f->oh, N.quality = q;
    rt_log("dlss: feature made for %ux%u..%ux%u -> %ux%u (scene %ux%u in a %ux%u image), quality value %d%s (colour "
           "format %d, depth format %d)", rg[0], rg[1], mw, mh, f->ow, f->oh, f->w, f->h, f->cw, f->ch, q,
           N.presets ? "" : ", NVIDIA's presets", (int)f->color_format, (int)f->depth_format);
    return 1;
}

static NgxResourceVK res_image(VkImageView v, VkImage img, VkFormat fmt, uint32_t w, uint32_t h,
                               VkImageAspectFlags a, int rw) {
    NgxResourceVK r;
    memset(&r, 0, sizeof r);
    r.r.img = (NgxImageView){v, img, {a, 0, 1, 0, 1}, fmt, w, h};
    r.type = 0;
    r.rw = rw;
    return r;
}

int dlss_dispatch(VkCommandBuffer cb, const Fsr3Frame *f) {
    if (__atomic_load_n(&N.failed, __ATOMIC_RELAXED)) return 0;
    if (!N.up && !bring_up()) return 0;
    if (!f->color_view || !f->depth_view || !f->mv_view || !f->out_view) return fail("an input without a view", 0);
    if (f->cw > f->ow || f->ch > f->oh) return fail("the picture is larger than the output", 0);
    int reset = f->reset;
    // Another output, or a scene outside the feature's range (the game's dynamic resolution moved it past the mode):
    // a new feature, and a new history
    if (N.feat && (N.ow != f->ow || N.oh != f->oh || f->w > N.fw || f->h > N.fh || f->w < N.min_w ||
                   f->h < N.min_h)) {
        vkDeviceWaitIdle(N.device);   // what the old feature recorded is submitted
        N.release(N.feat);
        N.feat = NULL;
    }
    if (!N.feat) {
        if (!create(cb, f)) return 0;
        reset = 1;
    }
    NgxResourceVK rc = res_image(f->color_view, f->color, f->color_format, f->cw, f->ch, VK_IMAGE_ASPECT_COLOR_BIT, 0);
    NgxResourceVK rz = res_image(f->depth_view, f->depth, f->depth_format, f->dw, f->dh, VK_IMAGE_ASPECT_DEPTH_BIT, 0);
    NgxResourceVK rm = res_image(f->mv_view, f->mv, VK_FORMAT_R16G16_SFLOAT, f->cw, f->ch, VK_IMAGE_ASPECT_COLOR_BIT, 0);
    NgxResourceVK ro = res_image(f->out_view, f->out, VK_FORMAT_R16G16B16A16_SFLOAT, f->ow, f->oh,
                                 VK_IMAGE_ASPECT_COLOR_BIT, 1);
    NgxParam *p = N.params;
    p_setp(p, "Color", &rc);
    p_setp(p, "Output", &ro);
    p_setp(p, "Depth", &rz);
    p_setp(p, "MotionVectors", &rm);
    p_setf(p, "Jitter.Offset.X", f->jx);
    p_setf(p, "Jitter.Offset.Y", f->jy);
    p_setf(p, "Sharpness", 0.0f);   // (DLSS's own sharpening is gone from current models)
    p_seti(p, "Reset", reset);
    p_setp(p, "DLSS.Input.Bias.Current.Color.Mask", NULL);
    p_setf(p, "MV.Scale.X", 1.0f);   // render pixels already
    p_setf(p, "MV.Scale.Y", 1.0f);
    // The scene is the top left w x h of every input; DLSS writes the whole output
    p_setu(p, "DLSS.Input.Color.Subrect.Base.X", 0);
    p_setu(p, "DLSS.Input.Color.Subrect.Base.Y", 0);
    p_setu(p, "DLSS.Input.Depth.Subrect.Base.X", 0);
    p_setu(p, "DLSS.Input.Depth.Subrect.Base.Y", 0);
    p_setu(p, "DLSS.Input.MV.Subrect.Base.X", 0);
    p_setu(p, "DLSS.Input.MV.Subrect.Base.Y", 0);
    p_setu(p, "DLSS.Render.Subrect.Dimensions.Width", f->w);
    p_setu(p, "DLSS.Render.Subrect.Dimensions.Height", f->h);
    p_setf(p, "DLSS.Pre.Exposure", 1.0f);
    p_setf(p, "DLSS.Exposure.Scale", 1.0f);
    p_setf(p, "FrameTimeDeltaInMsec", f->dt_ms > 0 && f->dt_ms < 100 ? f->dt_ms : 33.3f);
    NgxResult r = N.evaluate(cb, N.feat, p, NULL);
    if (!NGX_OK(r)) return fail("DLSS evaluation failed", r);
    return 1;
}

int dlss_failed(void) { return __atomic_load_n(&N.failed, __ATOMIC_RELAXED); }

void dlss_release(void) {
    if (!N.up) return;
    vkDeviceWaitIdle(N.device);
    if (N.feat) N.release(N.feat);
    if (N.params && N.destroy_params) N.destroy_params(N.params);
    if (N.shutdown) N.shutdown(N.device);
    N.feat = NULL, N.params = NULL, N.up = 0;
}
