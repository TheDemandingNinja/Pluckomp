// Handwritten SPIR-V 1.3 for the display color matrix. One workgroup covers 64 pixels of a row,
// padded to a multiple of 64 in the staging buffer. No shader compiler required in the launcher.
// Equivalent to: vec4 c = unpackUnorm4x8(pixels[y * stride + x]);
// pixels[y * stride + x] = packUnorm4x8(vec4(dot(c,r), dot(c,g), dot(c,b), c.a));
// Instruction words follow the SPIR-V unified grammar and GLSL.std.450.
#pragma once
#include <stdint.h>
#define OP(words, code) (((words) << 16) | (code))
static const uint32_t color_shader[] = {
    0x07230203, 0x00010300, 0, 51, 0,
    OP(2,17), 1,                                         // Capability Shader
    OP(6,11), 1, 0x4c534c47, 0x6474732e, 0x3035342e, 0, // ExtInstImport GLSL.std.450
    OP(3,14), 0, 1,                                      // MemoryModel Logical GLSL450
    OP(6,15), 5, 24, 0x6e69616d, 0, 12,                 // EntryPoint GLCompute main
    OP(6,16), 24, 17, 64, 1, 1,                         // ExecutionMode LocalSize
    OP(4,71), 12, 11, 28,                                // BuiltIn GlobalInvocationId
    OP(4,71), 13, 6, 4,                                  // ArrayStride
    OP(3,71), 14, 2, OP(5,72), 14, 0, 35, 0,            // storage block
    OP(4,71), 16, 34, 0, OP(4,71), 16, 33, 0,           // set 0, binding 0
    OP(3,71), 18, 2,                                     // push constants
    OP(5,72), 18, 0, 35, 0, OP(5,72), 18, 1, 35, 16,
    OP(5,72), 18, 2, 35, 32, OP(5,72), 18, 3, 35, 48,
    OP(2,19), 2, OP(3,33), 3, 2,                        // void, void()
    OP(4,21), 4, 32, 0, OP(3,22), 5, 32,                // uint, float
    OP(4,23), 6, 4, 3, OP(4,23), 7, 5, 4,              // uvec3, vec4
    OP(4,43), 4, 8, 0, OP(4,43), 4, 9, 1, OP(4,43), 4, 10, 2, OP(4,43), 4, 23, 3,
    OP(4,32), 11, 1, 6, OP(4,59), 11, 12, 1,            // input
    OP(3,29), 13, 4, OP(3,30), 14, 13,                   // struct { uint pixels[]; }
    OP(4,32), 15, 12, 14, OP(4,59), 15, 16, 12, OP(4,32), 17, 12, 4,
    OP(6,30), 18, 7, 7, 7, 4,                            // struct { vec4 r,g,b; uint stride; }
    OP(4,32), 19, 9, 18, OP(4,59), 19, 20, 9, OP(4,32), 21, 9, 7, OP(4,32), 22, 9, 4,
    OP(5,54), 2, 24, 0, 3, OP(2,248), 25,               // main
    OP(4,61), 6, 26, 12, OP(5,81), 4, 27, 26, 0, OP(5,81), 4, 28, 26, 1,
    OP(5,65), 22, 29, 20, 23, OP(4,61), 4, 30, 29,
    OP(5,132), 4, 31, 28, 30, OP(5,128), 4, 32, 31, 27, // y * stride + x
    OP(6,65), 17, 33, 16, 8, 32, OP(4,61), 4, 34, 33,
    OP(6,12), 7, 35, 1, 64, 34,                          // UnpackUnorm4x8
    OP(5,65), 21, 36, 20, 8, OP(4,61), 7, 37, 36, OP(5,148), 5, 38, 35, 37,
    OP(5,65), 21, 39, 20, 9, OP(4,61), 7, 40, 39, OP(5,148), 5, 41, 35, 40,
    OP(5,65), 21, 42, 20, 10, OP(4,61), 7, 43, 42, OP(5,148), 5, 44, 35, 43,
    OP(5,81), 5, 45, 35, 3, OP(7,80), 7, 46, 38, 41, 44, 45,
    OP(6,12), 4, 47, 1, 55, 46,                          // PackUnorm4x8
    OP(3,62), 33, 47, OP(1,253), OP(1,56),
};
#undef OP
