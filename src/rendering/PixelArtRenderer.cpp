#include "rendering/PixelArtRenderer.hpp"
#include "rendering/PixelArtBasePalette.hpp"
#include "core/Config.hpp"

#include <raylib.h>
#include <raymath.h>
#include <rlgl.h>
#if defined(_WIN32)
    #if !defined(APIENTRY)
        #define APIENTRY __stdcall
    #endif
    #if !defined(WINGDIAPI)
        #define WINGDIAPI __declspec(dllimport)
    #endif
#endif
#include <GL/gl.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace {
// Orden de caras GL: +X, -X, +Y, -Y, +Z, -Z
const Vector3 kFaceDir[6] = {
    {  1.0f,  0.0f,  0.0f },
    { -1.0f,  0.0f,  0.0f },
    {  0.0f,  1.0f,  0.0f },
    {  0.0f, -1.0f,  0.0f },
    {  0.0f,  0.0f,  1.0f },
    {  0.0f,  0.0f, -1.0f }
};

const Vector3 kFaceUp[6] = {
    { 0.0f, -1.0f,  0.0f },
    { 0.0f, -1.0f,  0.0f },
    { 0.0f,  0.0f,  1.0f },
    { 0.0f,  0.0f, -1.0f },
    { 0.0f, -1.0f,  0.0f },
    { 0.0f, -1.0f,  0.0f }
};

constexpr float kProbeNear = 0.05f;
constexpr float kProbeFov = 90.0f;
constexpr float kEditSettleDelay = 0.14f;
constexpr float kChunkSettleDelay = 0.45f;

constexpr float kGridStep = 1.0f;
constexpr float kTeleportSnapDist = 4.0f;
constexpr double kEyeIdleRefresh = 0.50;

const char* kFullscreenTriVs = R"GLSL(
#version 330
out vec2 vNdc;
void main() {
    vec2 p;
    if (gl_VertexID == 0)      p = vec2(-1.0, -1.0);
    else if (gl_VertexID == 1) p = vec2( 3.0, -1.0);
    else                       p = vec2(-1.0,  3.0);
    vNdc = p;
    gl_Position = vec4(p, 0.0, 1.0);
}
)GLSL";

const char* kDepthSeedFs = R"GLSL(
#version 330
in vec2 vNdc;
uniform mat4 invViewProj;
uniform vec3 camFwd;
uniform float probeNear;
uniform float probeFar;
uniform int probeRes;
uniform sampler2D depthTex0;
uniform sampler2D depthTex1;
uniform sampler2D depthTex2;
uniform sampler2D depthTex3;
uniform sampler2D depthTex4;
uniform sampler2D depthTex5;
out vec4 finalColor;

vec3 dir_to_face_uv(vec3 dir) {
    vec3 a = abs(dir);
    float face;
    float u;
    float v;
    if (a.x >= a.y && a.x >= a.z) {
        if (dir.x > 0.0) { face = 0.0; u = -dir.z / a.x; v = -dir.y / a.x; }
        else             { face = 1.0; u =  dir.z / a.x; v = -dir.y / a.x; }
    } else if (a.y >= a.x && a.y >= a.z) {
        if (dir.y > 0.0) { face = 2.0; u =  dir.x / a.y; v =  dir.z / a.y; }
        else             { face = 3.0; u =  dir.x / a.y; v = -dir.z / a.y; }
    } else {
        if (dir.z > 0.0) { face = 4.0; u =  dir.x / a.z; v = -dir.y / a.z; }
        else             { face = 5.0; u = -dir.x / a.z; v = -dir.y / a.z; }
    }
    return vec3(face, u * 0.5 + 0.5, v * 0.5 + 0.5);
}

float read_face_depth(int face, ivec2 p) {
    if (face == 0) return texelFetch(depthTex0, p, 0).r;
    if (face == 1) return texelFetch(depthTex1, p, 0).r;
    if (face == 2) return texelFetch(depthTex2, p, 0).r;
    if (face == 3) return texelFetch(depthTex3, p, 0).r;
    if (face == 4) return texelFetch(depthTex4, p, 0).r;
    return texelFetch(depthTex5, p, 0).r;
}

void main() {
    vec4 farPoint = invViewProj * vec4(vNdc, 1.0, 1.0);
    vec3 ray = normalize(farPoint.xyz / farPoint.w);
    vec3 fuv = dir_to_face_uv(ray);
    int face = int(fuv.x + 0.5);
    int n = max(probeRes, 1);
    int px = clamp(int(fuv.y * float(n)), 0, n - 1);
    int py = clamp(int(fuv.z * float(n)), 0, n - 1);

    float df = read_face_depth(face, ivec2(px, py));
    if (df >= 0.99999) {
        gl_FragDepth = 0.99999;
        finalColor = vec4(0.0);
        return;
    }

    float ndc_f = df * 2.0 - 1.0;
    float z_face = (2.0 * probeNear * probeFar) /
                   max(probeFar + probeNear - ndc_f * (probeFar - probeNear), 1e-4);
    vec3 a = abs(ray);
    float maxComp = max(a.x, max(a.y, a.z));
    vec3 p_rel = (ray / max(maxComp, 1e-5)) * z_face;
    float z_cam = dot(p_rel, camFwd);
    if (z_cam <= probeNear) {
        gl_FragDepth = 0.0;
    } else if (z_cam >= probeFar) {
        gl_FragDepth = 0.99999;
    } else {
        float z_ndc = (probeFar + probeNear - (2.0 * probeNear * probeFar) / z_cam) /
                      max(probeFar - probeNear, 1e-4);
        gl_FragDepth = clamp(z_ndc * 0.5 + 0.5, 0.0, 0.99999);
    }
    finalColor = vec4(0.0);
}
)GLSL";

const char* kDynCompositeFs = R"GLSL(
#version 330
in vec2 vNdc;
uniform sampler2D dynColorTex;
uniform sampler2D dynDepthTex;
uniform sampler2D worldDepthTex0;
uniform sampler2D worldDepthTex1;
uniform sampler2D worldDepthTex2;
uniform sampler2D worldDepthTex3;
uniform sampler2D worldDepthTex4;
uniform sampler2D worldDepthTex5;
uniform sampler2D paletteLut;
uniform mat4 invViewProj;
uniform vec3 camFwd;
uniform float probeNear;
uniform float probeFar;
uniform int probeRes;
uniform vec2 dynRes;
uniform vec2 screenRes;
uniform int pixelSize;
uniform int passKind;       // 0 = opaco (escribe depth + bordes + paleta OKLab), 1 = translucido / aditivo
uniform int hasWorldDepth;  // 1 = comparar contra cubemap del mundo, 0 = comparar contra 0.99999
out vec4 finalColor;

vec3 dir_to_face_uv(vec3 dir) {
    vec3 a = abs(dir);
    float face;
    float u;
    float v;
    if (a.x >= a.y && a.x >= a.z) {
        if (dir.x > 0.0) { face = 0.0; u = -dir.z / a.x; v = -dir.y / a.x; }
        else             { face = 1.0; u =  dir.z / a.x; v = -dir.y / a.x; }
    } else if (a.y >= a.x && a.y >= a.z) {
        if (dir.y > 0.0) { face = 2.0; u =  dir.x / a.y; v =  dir.z / a.y; }
        else             { face = 3.0; u =  dir.x / a.y; v = -dir.z / a.y; }
    } else {
        if (dir.z > 0.0) { face = 4.0; u =  dir.x / a.z; v = -dir.y / a.z; }
        else             { face = 5.0; u = -dir.x / a.z; v = -dir.y / a.z; }
    }
    return vec3(face, u * 0.5 + 0.5, v * 0.5 + 0.5);
}

float read_world_depth(int face, ivec2 p) {
    if (face == 0) return texelFetch(worldDepthTex0, p, 0).r;
    if (face == 1) return texelFetch(worldDepthTex1, p, 0).r;
    if (face == 2) return texelFetch(worldDepthTex2, p, 0).r;
    if (face == 3) return texelFetch(worldDepthTex3, p, 0).r;
    if (face == 4) return texelFetch(worldDepthTex4, p, 0).r;
    return texelFetch(worldDepthTex5, p, 0).r;
}

float linear_depth_cam(float d) {
    if (d >= 0.99999) return probeFar;
    float ndc = d * 2.0 - 1.0;
    return (2.0 * probeNear * probeFar) /
           max(probeFar + probeNear - ndc * (probeFar - probeNear), 1e-4);
}

float sample_world_win_depth(ivec2 dynP) {
    if (hasWorldDepth == 0) return 0.99999;
    vec2 ndc = ((vec2(dynP) + 0.5) / max(dynRes, vec2(1.0))) * 2.0 - 1.0;
    vec4 farPoint = invViewProj * vec4(ndc, 1.0, 1.0);
    vec3 ray = normalize(farPoint.xyz / farPoint.w);
    vec3 fuv = dir_to_face_uv(ray);
    int face = int(fuv.x + 0.5);
    int n = max(probeRes, 1);
    int px = clamp(int(fuv.y * float(n)), 0, n - 1);
    int py = clamp(int(fuv.z * float(n)), 0, n - 1);

    float df = read_world_depth(face, ivec2(px, py));
    if (df >= 0.99999) return 0.99999;
    float ndc_f = df * 2.0 - 1.0;
    float z_face = (2.0 * probeNear * probeFar) /
                   max(probeFar + probeNear - ndc_f * (probeFar - probeNear), 1e-4);
    vec3 a = abs(ray);
    float maxComp = max(a.x, max(a.y, a.z));
    vec3 p_rel = (ray / max(maxComp, 1e-5)) * z_face;
    float z_cam = dot(p_rel, camFwd);
    if (z_cam <= probeNear) return 0.0;
    if (z_cam >= probeFar) return 0.99999;
    float z_ndc = (probeFar + probeNear - (2.0 * probeNear * probeFar) / z_cam) /
                  max(probeFar - probeNear, 1e-4);
    return clamp(z_ndc * 0.5 + 0.5, 0.0, 0.99999);
}

vec3 sample_palette(vec3 rgb) {
    vec3 c = clamp(rgb, 0.0, 1.0) * 63.0;
    int r = clamp(int(c.r + 0.5), 0, 63);
    int g = clamp(int(c.g + 0.5), 0, 63);
    int b = clamp(int(c.b + 0.5), 0, 63);
    int tileX = b & 7;
    int tileY = b >> 3;
    return texelFetch(paletteLut, ivec2(tileX * 64 + r, tileY * 64 + g), 0).rgb;
}

vec3 srgb_to_linear(vec3 c) {
    c = clamp(c, 0.0, 1.0);
    vec3 lo = c / 12.92;
    vec3 hi = pow((c + 0.055) / 1.055, vec3(2.4));
    return mix(hi, lo, vec3(lessThanEqual(c, vec3(0.04045))));
}

vec3 linear_to_srgb(vec3 c) {
    c = max(c, vec3(0.0));
    vec3 lo = c * 12.92;
    vec3 hi = 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055;
    return clamp(mix(hi, lo, vec3(lessThanEqual(c, vec3(0.0031308)))), 0.0, 1.0);
}

vec3 linear_to_oklab(vec3 c) {
    float l = 0.4122214708 * c.r + 0.5363325363 * c.g + 0.0514459929 * c.b;
    float m = 0.2119034982 * c.r + 0.6806995451 * c.g + 0.1073969566 * c.b;
    float s = 0.0883024619 * c.r + 0.2817188376 * c.g + 0.6299787005 * c.b;
    vec3 lms = vec3(l, m, s);
    vec3 cbrt = sign(lms) * pow(max(abs(lms), vec3(1e-7)), vec3(1.0 / 3.0));
    return vec3(
        0.2104542553 * cbrt.x + 0.7936177850 * cbrt.y - 0.0040720468 * cbrt.z,
        1.9779984951 * cbrt.x - 2.4285922050 * cbrt.y + 0.4505937099 * cbrt.z,
        0.0259040371 * cbrt.x + 0.7827717662 * cbrt.y - 0.8086757660 * cbrt.z
    );
}

vec3 oklab_to_linear(vec3 lab) {
    float l_ = lab.x + 0.3963377774 * lab.y + 0.2158037573 * lab.z;
    float m_ = lab.x - 0.1055613458 * lab.y - 0.0638541728 * lab.z;
    float s_ = lab.x - 0.0894841775 * lab.y - 1.2914855480 * lab.z;
    float l = l_ * l_ * l_;
    float m = m_ * m_ * m_;
    float s = s_ * s_ * s_;
    return vec3(
        +4.0767416621 * l - 3.3077115913 * m + 0.2309699292 * s,
        -1.2684380046 * l + 2.6097574011 * m - 0.3413193965 * s,
        -0.0041960863 * l - 0.7034186147 * m + 1.7076147010 * s
    );
}

void main() {
    // Usar vNdc * screenRes en vez de gl_FragCoord.xy evita fallos del flip Y de fb=0 en drivers AMD
    vec2 fc = (vNdc * 0.5 + 0.5) * screenRes;
    int maxX = max(int(dynRes.x) - 1, 0);
    int maxY = max(int(dynRes.y) - 1, 0);
    int ps = max(pixelSize, 1);
    int x = clamp(int(fc.x) / ps, 0, maxX);
    int y = clamp(int(fc.y) / ps, 0, maxY);
    ivec2 p = ivec2(x, y);

    vec4 col = texelFetch(dynColorTex, p, 0);
    float d = texelFetch(dynDepthTex, p, 0).r;
    float wd = sample_world_win_depth(p);

    const float DEPTH_EPS = 1.0e-5;
    bool wroteDepth = (d + DEPTH_EPS < wd);
    bool isOpaque = wroteDepth && (col.a >= 0.98);

    if (passKind == 0) {
        if (!isOpaque) discard;

        float zc = linear_depth_cam(d);
        float invZc = 1.0 / max(zc, 0.05);
        float edgeShift = 0.0;

        ivec2 offs[4] = ivec2[4](ivec2(-1, 0), ivec2(1, 0), ivec2(0, -1), ivec2(0, 1));
        for (int i = 0; i < 4; ++i) {
            ivec2 q = p + offs[i];
            if (q.x < 0 || q.y < 0 || q.x > maxX || q.y > maxY) {
                edgeShift = min(edgeShift, -0.14);
                continue;
            }
            vec4 cq = texelFetch(dynColorTex, q, 0);
            float dq = texelFetch(dynDepthTex, q, 0).r;
            float wdq = sample_world_win_depth(q);
            bool qOpaque = (dq + DEPTH_EPS < wdq) && (cq.a >= 0.98);
            if (!qOpaque) {
                // Solo silueta contra cielo/terreno detras del mob (no si un bloque tapa por delante).
                if (dq > d + 0.0002 || wdq >= 0.9999) {
                    edgeShift = min(edgeShift, -0.14);
                }
            } else {
                float zq = linear_depth_cam(dq);
                float invZq = 1.0 / max(zq, 0.05);
                if (invZc - invZq > 0.09) {
                    edgeShift = min(edgeShift, -0.10);
                }
            }
        }

        vec3 lab = linear_to_oklab(srgb_to_linear(col.rgb));
        // Contorno proporcional sutil con sombra fria
        if (edgeShift < 0.0) {
            float k = clamp(-edgeShift / 0.14, 0.0, 1.0);
            lab.x = max(0.12, lab.x * mix(1.0, 0.64, k));
            lab.z -= 0.008 * k;
        }

        vec3 shadedRgb = linear_to_srgb(oklab_to_linear(lab));
        vec3 palRgb = sample_palette(shadedRgb);
        float qLuma = dot(shadedRgb, vec3(0.2126, 0.7152, 0.0722));
        float snapW = 0.40 * smoothstep(0.10, 0.42, qLuma);
        gl_FragDepth = d;
        finalColor = vec4(mix(shadedRgb, palRgb, snapW), 1.0);
    } else {
        if (isOpaque) discard;
        float maxRgb = max(col.r, max(col.g, col.b));
        if (col.a <= 0.001 && maxRgb <= 0.001) discard;
        finalColor = col;
    }
}
)GLSL";

const char* kVmCompositeFs = R"GLSL(
#version 330
in vec2 vNdc;
uniform sampler2D vmColorTex;
uniform sampler2D vmDepthTex;
uniform sampler2D paletteLut;
uniform vec2 vmRes;
uniform vec2 screenRes;
uniform int pixelSize;
out vec4 finalColor;

float linear_vm(float d) {
    if (d >= 0.99999) return 1000.0;
    float ndc = d * 2.0 - 1.0;
    return (2.0 * 0.01 * 1000.0) / max(1000.01 - ndc * 999.99, 1e-4);
}

vec3 sample_palette(vec3 rgb) {
    vec3 c = clamp(rgb, 0.0, 1.0) * 63.0;
    int r = clamp(int(c.r + 0.5), 0, 63);
    int g = clamp(int(c.g + 0.5), 0, 63);
    int b = clamp(int(c.b + 0.5), 0, 63);
    int tileX = b & 7;
    int tileY = b >> 3;
    return texelFetch(paletteLut, ivec2(tileX * 64 + r, tileY * 64 + g), 0).rgb;
}

vec3 srgb_to_linear(vec3 c) {
    c = clamp(c, 0.0, 1.0);
    vec3 lo = c / 12.92;
    vec3 hi = pow((c + 0.055) / 1.055, vec3(2.4));
    return mix(hi, lo, vec3(lessThanEqual(c, vec3(0.04045))));
}

vec3 linear_to_srgb(vec3 c) {
    c = max(c, vec3(0.0));
    vec3 lo = c * 12.92;
    vec3 hi = 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055;
    return clamp(mix(hi, lo, vec3(lessThanEqual(c, vec3(0.0031308)))), 0.0, 1.0);
}

vec3 linear_to_oklab(vec3 c) {
    float l = 0.4122214708 * c.r + 0.5363325363 * c.g + 0.0514459929 * c.b;
    float m = 0.2119034982 * c.r + 0.6806995451 * c.g + 0.1073969566 * c.b;
    float s = 0.0883024619 * c.r + 0.2817188376 * c.g + 0.6299787005 * c.b;
    vec3 lms = vec3(l, m, s);
    vec3 cbrt = sign(lms) * pow(max(abs(lms), vec3(1e-7)), vec3(1.0 / 3.0));
    return vec3(
        0.2104542553 * cbrt.x + 0.7936177850 * cbrt.y - 0.0040720468 * cbrt.z,
        1.9779984951 * cbrt.x - 2.4285922050 * cbrt.y + 0.4505937099 * cbrt.z,
        0.0259040371 * cbrt.x + 0.7827717662 * cbrt.y - 0.8086757660 * cbrt.z
    );
}

vec3 oklab_to_linear(vec3 lab) {
    float l_ = lab.x + 0.3963377774 * lab.y + 0.2158037573 * lab.z;
    float m_ = lab.x - 0.1055613458 * lab.y - 0.0638541728 * lab.z;
    float s_ = lab.x - 0.0894841775 * lab.y - 1.2914855480 * lab.z;
    float l = l_ * l_ * l_;
    float m = m_ * m_ * m_;
    float s = s_ * s_ * s_;
    return vec3(
        +4.0767416621 * l - 3.3077115913 * m + 0.2309699292 * s,
        -1.2684380046 * l + 2.6097574011 * m - 0.3413193965 * s,
        -0.0041960863 * l - 0.7034186147 * m + 1.7076147010 * s
    );
}

void main() {
    vec2 fc = (vNdc * 0.5 + 0.5) * screenRes;
    int maxX = max(int(vmRes.x) - 1, 0);
    int maxY = max(int(vmRes.y) - 1, 0);
    int ps = max(pixelSize, 1);
    int x = clamp(int(fc.x) / ps, 0, maxX);
    int y = clamp(int(fc.y) / ps, 0, maxY);
    ivec2 p = ivec2(x, y);

    vec4 col = texelFetch(vmColorTex, p, 0);
    if (col.a <= 0.001 && max(col.r, max(col.g, col.b)) <= 0.001) discard;

    float d = texelFetch(vmDepthTex, p, 0).r;
    float zc = linear_vm(d);
    float invZc = 1.0 / max(zc, 0.02);
    float edgeShift = 0.0;

    if (col.a >= 0.5) {
        ivec2 offs[4] = ivec2[4](ivec2(-1, 0), ivec2(1, 0), ivec2(0, -1), ivec2(0, 1));
        for (int i = 0; i < 4; ++i) {
            ivec2 q = p + offs[i];
            if (q.x < 0 || q.y < 0 || q.x > maxX || q.y > maxY) {
                edgeShift = min(edgeShift, -0.14);
                continue;
            }
            vec4 cq = texelFetch(vmColorTex, q, 0);
            if (cq.a < 0.5) {
                edgeShift = min(edgeShift, -0.14);
            } else {
                float zq = linear_vm(texelFetch(vmDepthTex, q, 0).r);
                float invZq = 1.0 / max(zq, 0.02);
                if (invZc - invZq > 0.12) {
                    edgeShift = min(edgeShift, -0.10);
                }
            }
        }
    }

    vec3 base = col.rgb / max(col.a, 1e-4);
    vec3 lab = linear_to_oklab(srgb_to_linear(base));
    if (edgeShift < 0.0) {
        float k = clamp(-edgeShift / 0.14, 0.0, 1.0);
        lab.x = max(0.12, lab.x * mix(1.0, 0.64, k));
        lab.z -= 0.008 * k;
    }

    vec3 shadedRgb = linear_to_srgb(oklab_to_linear(lab));
    vec3 palRgb = sample_palette(shadedRgb);
    float qLuma = dot(shadedRgb, vec3(0.2126, 0.7152, 0.0722));
    float snapW = 0.40 * smoothstep(0.10, 0.42, qLuma);
    vec3 outRgb = mix(shadedRgb, palRgb, snapW);
    finalColor = vec4(outRgb * col.a, col.a);
}
)GLSL";

struct LabColor {
    float L, a, b;
};

float srgb_ch_to_linear(float c) {
    c = std::clamp(c, 0.0f, 1.0f);
    return (c <= 0.04045f) ? (c / 12.92f) : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

LabColor rgb_to_oklab_cpu(float r, float g, float b) {
    const float lr = srgb_ch_to_linear(r);
    const float lg = srgb_ch_to_linear(g);
    const float lb = srgb_ch_to_linear(b);
    const float l = 0.4122214708f * lr + 0.5363325363f * lg + 0.0514459929f * lb;
    const float m = 0.2119034982f * lr + 0.6806995451f * lg + 0.1073969566f * lb;
    const float s = 0.0883024619f * lr + 0.2817188376f * lg + 0.6299787005f * lb;
    const float cl = std::cbrt(std::max(l, 1e-7f));
    const float cm = std::cbrt(std::max(m, 1e-7f));
    const float cs = std::cbrt(std::max(s, 1e-7f));
    return {
        0.2104542553f * cl + 0.7936177850f * cm - 0.0040720468f * cs,
        1.9779984951f * cl - 2.4285922050f * cm + 0.4505937099f * cs,
        0.0259040371f * cl + 0.7827717662f * cm - 0.8086757660f * cs
    };
}
} // namespace

bool PixelArtRenderer::init(int probe_res) {
    if (initialized) return true;
    res = std::max(32, probe_res);
    eye_enabled = true;

    for (int s = 0; s < 2; ++s) {
        for (int i = 0; i < kNumFaces; ++i) {
            if (!create_target(sets[s][i], res, res)) {
                shutdown();
                return false;
            }
        }
    }

    for (int i = 0; i < kNumFaces; ++i) {
        if (!create_target(eye_faces[i], res, res)) {
            TraceLog(LOG_WARNING, "PIXELART: cubemap de ojo %dx%d no disponible; se usara la sonda del mundo", res, res);
            eye_enabled = false;
            for (int j = 0; j <= i; ++j) destroy_target(eye_faces[j]);
            break;
        }
    }

    shader = LoadShader("assets/shaders/pixelart_splat.vs", "assets/shaders/pixelart_splat.fs");
    if (shader.id == 0) {
        TraceLog(LOG_WARNING, "PIXELART: no se pudo cargar el shader de splatting");
        shutdown();
        return false;
    }

    bg_shader = LoadShader("assets/shaders/pixelart_bg.vs", "assets/shaders/pixelart_bg.fs");
    if (bg_shader.id == 0) {
        TraceLog(LOG_WARNING, "PIXELART: no se pudo cargar el shader de fondo");
        shutdown();
        return false;
    }

    depth_seed_shader = LoadShaderFromMemory(kFullscreenTriVs, kDepthSeedFs);
    dyn_shader = LoadShaderFromMemory(kFullscreenTriVs, kDynCompositeFs);
    vm_shader = LoadShaderFromMemory(kFullscreenTriVs, kVmCompositeFs);

    loc_mvp = GetShaderLocation(shader, "mvp");
    loc_origin = GetShaderLocation(shader, "faceOrigin");
    loc_face = GetShaderLocation(shader, "drawFace");
    loc_near = GetShaderLocation(shader, "probeNear");
    loc_far = GetShaderLocation(shader, "probeFar");
    loc_res = GetShaderLocation(shader, "probeRes");
    loc_fade = GetShaderLocation(shader, "fadeT");
    loc_probe_kind = GetShaderLocation(shader, "probeKind");
    loc_bayer_scale = GetShaderLocation(shader, "bayerScale");
    loc_sun_dir = GetShaderLocation(shader, "sunDirWorld");
    loc_color = GetShaderLocation(shader, "colorTex");
    loc_depth = GetShaderLocation(shader, "depthTex");
    loc_splat_palette = GetShaderLocation(shader, "paletteLut");

    loc_bg_inv_vp = GetShaderLocation(bg_shader, "invViewProj");
    loc_bg_cam = GetShaderLocation(bg_shader, "cameraPos");
    loc_bg_res = GetShaderLocation(bg_shader, "probeRes");
    for (int i = 0; i < kNumFaces; ++i) {
        char name[32];
        std::snprintf(name, sizeof(name), "colorTex%d", i);
        loc_bg_color[i] = GetShaderLocation(bg_shader, name);
    }
    loc_bg_palette = GetShaderLocation(bg_shader, "paletteLut");

    if (depth_seed_shader.id != 0) {
        loc_seed_inv_vp = GetShaderLocation(depth_seed_shader, "invViewProj");
        loc_seed_fwd = GetShaderLocation(depth_seed_shader, "camFwd");
        loc_seed_near = GetShaderLocation(depth_seed_shader, "probeNear");
        loc_seed_far = GetShaderLocation(depth_seed_shader, "probeFar");
        loc_seed_res = GetShaderLocation(depth_seed_shader, "probeRes");
        for (int i = 0; i < kNumFaces; ++i) {
            char name[32];
            std::snprintf(name, sizeof(name), "depthTex%d", i);
            loc_seed_depth[i] = GetShaderLocation(depth_seed_shader, name);
        }
    }
    if (dyn_shader.id != 0) {
        loc_dyn_color = GetShaderLocation(dyn_shader, "dynColorTex");
        loc_dyn_depth = GetShaderLocation(dyn_shader, "dynDepthTex");
        for (int i = 0; i < kNumFaces; ++i) {
            char name[32];
            std::snprintf(name, sizeof(name), "worldDepthTex%d", i);
            loc_dyn_world_depth[i] = GetShaderLocation(dyn_shader, name);
        }
        loc_dyn_inv_vp = GetShaderLocation(dyn_shader, "invViewProj");
        loc_dyn_fwd = GetShaderLocation(dyn_shader, "camFwd");
        loc_dyn_near = GetShaderLocation(dyn_shader, "probeNear");
        loc_dyn_far = GetShaderLocation(dyn_shader, "probeFar");
        loc_dyn_probe_res = GetShaderLocation(dyn_shader, "probeRes");
        loc_dyn_res = GetShaderLocation(dyn_shader, "dynRes");
        loc_dyn_screen = GetShaderLocation(dyn_shader, "screenRes");
        loc_dyn_pass = GetShaderLocation(dyn_shader, "passKind");
        loc_dyn_has_world_depth = GetShaderLocation(dyn_shader, "hasWorldDepth");
        loc_dyn_palette = GetShaderLocation(dyn_shader, "paletteLut");
        loc_dyn_px_size = GetShaderLocation(dyn_shader, "pixelSize");
    }
    if (vm_shader.id != 0) {
        loc_vm_color = GetShaderLocation(vm_shader, "vmColorTex");
        loc_vm_depth = GetShaderLocation(vm_shader, "vmDepthTex");
        loc_vm_res = GetShaderLocation(vm_shader, "vmRes");
        loc_vm_screen = GetShaderLocation(vm_shader, "screenRes");
        loc_vm_palette = GetShaderLocation(vm_shader, "paletteLut");
        loc_vm_px_size = GetShaderLocation(vm_shader, "pixelSize");
    }

    if (!create_palette_lut()) {
        TraceLog(LOG_WARNING, "PIXELART: no se pudo crear la LUT de paleta OKLab");
        shutdown();
        return false;
    }

    const char* eye_env = std::getenv("SVE_PIXELART_EYE");
    if (eye_env && eye_env[0] == '0') eye_enabled = false;
    const char* eye_hz = std::getenv("SVE_PIXELART_EYE_HZ");
    if (eye_hz && eye_hz[0] != '\0') {
        double hz = std::atof(eye_hz);
        if (hz > 1.0) eye_min_interval = 1.0 / hz;
    }
    const char* blend_env = std::getenv("SVE_PIXELART_BLEND");
    if (blend_env && blend_env[0] != '\0') {
        float seconds = static_cast<float>(std::atof(blend_env));
        if (seconds > 0.01f) blend_duration = seconds;
    }
    const char* blend_speed_env = std::getenv("SVE_PIXELART_BLEND_SPEED");
    if (blend_speed_env && blend_speed_env[0] == '0') blend_use_speed = false;

    vao = rlLoadVertexArray();
    if (vao == 0) {
        TraceLog(LOG_WARNING, "PIXELART: no se pudo crear el VAO vacio");
        shutdown();
        return false;
    }
    rlEnableVertexArray(vao);
    rlDisableVertexArray();

    initialized = true;
    reset();
    TraceLog(LOG_INFO, "PIXELART: sondas %dx%d por cara listas (ojo %s)", res, res,
             eye_enabled ? "on" : "off");
    return true;
}

bool PixelArtRenderer::create_target(FaceTarget& target, int w, int h) {
    unsigned int fbo = rlLoadFramebuffer();
    if (fbo == 0) return false;

    rlEnableFramebuffer(fbo);
    unsigned int color_id = rlLoadTexture(nullptr, w, h, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8, 1);
    unsigned int depth_id = rlLoadTextureDepth(w, h, false);
    rlFramebufferAttach(fbo, color_id, RL_ATTACHMENT_COLOR_CHANNEL0, RL_ATTACHMENT_TEXTURE2D, 0);
    rlFramebufferAttach(fbo, depth_id, RL_ATTACHMENT_DEPTH, RL_ATTACHMENT_TEXTURE2D, 0);
    bool ok = rlFramebufferComplete(fbo);
    rlDisableFramebuffer();

    if (!ok || color_id == 0 || depth_id == 0) {
        rlUnloadFramebuffer(fbo);
        if (color_id != 0) rlUnloadTexture(color_id);
        if (depth_id != 0) rlUnloadTexture(depth_id);
        return false;
    }

    target.fbo = fbo;
    target.color.id = color_id;
    target.color.width = w;
    target.color.height = h;
    target.color.mipmaps = 1;
    target.color.format = PIXELFORMAT_UNCOMPRESSED_R8G8B8A8;
    target.depth.id = depth_id;
    target.depth.width = w;
    target.depth.height = h;
    target.depth.mipmaps = 1;
    target.depth.format = 19;

    SetTextureFilter(target.color, TEXTURE_FILTER_POINT);
    SetTextureWrap(target.color, TEXTURE_WRAP_CLAMP);
    SetTextureFilter(target.depth, TEXTURE_FILTER_POINT);
    SetTextureWrap(target.depth, TEXTURE_WRAP_CLAMP);
    return true;
}

bool PixelArtRenderer::create_palette_lut() {
    constexpr int kDim = 64;
    constexpr int kTiles = 8;
    constexpr int kTexSize = kDim * kTiles; // 512x512

    struct PalEntry {
        float L, a, b;
        unsigned char r, g, bl;
    };

    std::vector<PalEntry> pal;
    pal.reserve(kPixelArtBasePaletteHex.size());
    for (uint32_t hex : kPixelArtBasePaletteHex) {
        const unsigned char r = static_cast<unsigned char>((hex >> 16) & 0xFFu);
        const unsigned char g = static_cast<unsigned char>((hex >> 8) & 0xFFu);
        const unsigned char b = static_cast<unsigned char>(hex & 0xFFu);
        const LabColor lab = rgb_to_oklab_cpu(r / 255.0f, g / 255.0f, b / 255.0f);
        pal.push_back({ lab.L, lab.a, lab.b, r, g, b });
    }
    // Ordenar por luminancia OKLab para poda bidireccional O(log N) en la construccion de la LUT
    std::sort(pal.begin(), pal.end(), [](const PalEntry& x, const PalEntry& y) {
        return x.L < y.L;
    });
    const int pal_n = static_cast<int>(pal.size());

    std::array<float, kDim> lin_lut = {};
    for (int i = 0; i < kDim; ++i) {
        lin_lut[i] = srgb_ch_to_linear(static_cast<float>(i) / 63.0f);
    }

    std::vector<unsigned char> pixels(static_cast<size_t>(kTexSize) * kTexSize * 4, 255);
    constexpr float kWeightL = 1.25f;
    constexpr float kWeightL2 = kWeightL * kWeightL;

    for (int bi = 0; bi < kDim; ++bi) {
        const float lb = lin_lut[bi];
        const int tile_x = (bi & 7) * kDim;
        const int tile_y = (bi >> 3) * kDim;
        for (int gi = 0; gi < kDim; ++gi) {
            const float lg = lin_lut[gi];
            const int py = tile_y + gi;
            for (int ri = 0; ri < kDim; ++ri) {
                const float lr = lin_lut[ri];
                const float l = 0.4122214708f * lr + 0.5363325363f * lg + 0.0514459929f * lb;
                const float m = 0.2119034982f * lr + 0.6806995451f * lg + 0.1073969566f * lb;
                const float s = 0.0883024619f * lr + 0.2817188376f * lg + 0.6299787005f * lb;
                const float cl = std::cbrt(std::max(l, 1e-7f));
                const float cm = std::cbrt(std::max(m, 1e-7f));
                const float cs = std::cbrt(std::max(s, 1e-7f));
                const float L = 0.2104542553f * cl + 0.7936177850f * cm - 0.0040720468f * cs;
                const float A = 1.9779984951f * cl - 2.4285922050f * cm + 0.4505937099f * cs;
                const float B = 0.0259040371f * cl + 0.7827717662f * cm - 0.8086757660f * cs;

                // Busqueda binaria por L + expansion hacia ambos lados con poda temprana
                int lo = 0, hi = pal_n - 1;
                while (lo < hi) {
                    const int mid = (lo + hi) >> 1;
                    if (pal[mid].L < L) lo = mid + 1;
                    else hi = mid;
                }
                int best_idx = lo;
                float best_d2 = 1e30f;
                auto check = [&](int idx) {
                    const float dL = L - pal[idx].L;
                    const float dA = A - pal[idx].a;
                    const float dB = B - pal[idx].b;
                    const float d2 = dL * dL * kWeightL2 + dA * dA + dB * dB;
                    if (d2 < best_d2) {
                        best_d2 = d2;
                        best_idx = idx;
                    }
                };
                check(lo);
                for (int k = lo - 1; k >= 0; --k) {
                    const float dL = L - pal[k].L;
                    if (dL * dL * kWeightL2 >= best_d2) break;
                    check(k);
                }
                for (int k = lo + 1; k < pal_n; ++k) {
                    const float dL = pal[k].L - L;
                    if (dL * dL * kWeightL2 >= best_d2) break;
                    check(k);
                }

                const int px = tile_x + ri;
                const size_t off = (static_cast<size_t>(py) * kTexSize + px) * 4;
                pixels[off + 0] = pal[best_idx].r;
                pixels[off + 1] = pal[best_idx].g;
                pixels[off + 2] = pal[best_idx].bl;
                pixels[off + 3] = 255;
            }
        }
    }

    unsigned int tex_id = rlLoadTexture(pixels.data(), kTexSize, kTexSize, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8, 1);
    if (tex_id == 0) return false;

    palette_lut.id = tex_id;
    palette_lut.width = kTexSize;
    palette_lut.height = kTexSize;
    palette_lut.mipmaps = 1;
    palette_lut.format = PIXELFORMAT_UNCOMPRESSED_R8G8B8A8;
    SetTextureFilter(palette_lut, TEXTURE_FILTER_POINT);
    SetTextureWrap(palette_lut, TEXTURE_WRAP_CLAMP);
    return true;
}

int PixelArtRenderer::compute_pixel_size(int screen_h, float fov_deg) const {
    const float raw_eff_h = std::max(1.0f, static_cast<float>(res) * std::tan(fov_deg * 0.5f * DEG2RAD));
    // Tamano entero de pixel alineado directamente a la densidad del cubemap (res=320):
    // 720p -> 2x2 exacto (640x360), 1080p -> 3x3 exacto (640x360), sin mixels con el entorno.
    const float ideal_px = static_cast<float>(std::max(1, screen_h)) / raw_eff_h;
    return std::clamp(static_cast<int>(std::lround(ideal_px)), 1, 16);
}

void PixelArtRenderer::destroy_target(FaceTarget& target) {
    if (target.fbo != 0) rlUnloadFramebuffer(target.fbo);
    if (target.color.id != 0) rlUnloadTexture(target.color.id);
    if (target.depth.id != 0) rlUnloadTexture(target.depth.id);
    target = {};
}

void PixelArtRenderer::shutdown() {
    if (vao != 0) {
        rlUnloadVertexArray(vao);
        vao = 0;
    }
    if (shader.id != 0) {
        UnloadShader(shader);
        shader = { 0 };
    }
    if (bg_shader.id != 0) {
        UnloadShader(bg_shader);
        bg_shader = { 0 };
    }
    if (depth_seed_shader.id != 0) {
        UnloadShader(depth_seed_shader);
        depth_seed_shader = { 0 };
    }
    if (dyn_shader.id != 0) {
        UnloadShader(dyn_shader);
        dyn_shader = { 0 };
    }
    if (vm_shader.id != 0) {
        UnloadShader(vm_shader);
        vm_shader = { 0 };
    }
    if (palette_lut.id != 0) {
        rlUnloadTexture(palette_lut.id);
        palette_lut = { 0 };
    }
    for (int s = 0; s < 2; ++s) {
        for (int i = 0; i < kNumFaces; ++i) destroy_target(sets[s][i]);
    }
    for (int i = 0; i < kNumFaces; ++i) destroy_target(eye_faces[i]);
    destroy_target(dyn);
    destroy_target(vm);
    eye_ready_mask = 0;
    dyn_w = dyn_h = dyn_active_w = dyn_active_h = 0;
    vm_w = vm_h = 0;
    last_vm_screen_w = last_vm_screen_h = 0;
    initialized = false;
    reset();
}

void PixelArtRenderer::reset() {
    cur_set = 0;
    prev_set = 1;
    set_ready[0] = set_ready[1] = 0;
    phase = PhaseIdle;
    fade_t = 1.0f;
    capture_pending = 0;
    refresh_pending = 0;
    cell_valid = false;
    captured_once = false;
    world_state_valid = false;
    last_cam_valid = false;
    last_update_time = -1.0;
    smoothed_speed = 0.0f;
    recapture_at = 0.0;
    last_tick_seen = 0;
    last_light_sig = -1.0f;
    idle_face_cursor = 0;
    idle_tick_counter = 0;
    light_burst = 0;
    eye_valid = false;
    eye_stale = true;
    eye_ready_mask = 0;
    last_eye_time = -1.0;
    last_eye_ms_value = 0;
    dyn_valid = false;
    dyn_has_world_depth = false;
    dyn_active_w = dyn_active_h = 0;
    vm_valid = false;
}

void PixelArtRenderer::invalidate() {
    refresh_pending = 0x3F;
    eye_stale = true;
}

Vector3 PixelArtRenderer::snap_origin(const Vector3& p) const {
    return {
        std::floor(p.x / kGridStep + 0.5f) * kGridStep,
        std::floor(p.y / kGridStep + 0.5f) * kGridStep,
        std::floor(p.z / kGridStep + 0.5f) * kGridStep
    };
}

void PixelArtRenderer::update_desired_origin(const Camera3D& camera,
                                             const SanitizeOriginFn& sanitize_origin) {
    const Vector3 p = camera.position;
    const int cx = static_cast<int>(std::floor(p.x / kGridStep + 0.5f));
    const int cy = static_cast<int>(std::floor(p.y / kGridStep + 0.5f));
    const int cz = static_cast<int>(std::floor(p.z / kGridStep + 0.5f));

    if (!cell_valid) {
        cell_x = cx;
        cell_y = cy;
        cell_z = cz;
        Vector3 raw = {
            static_cast<float>(cx) * kGridStep,
            static_cast<float>(cy) * kGridStep,
            static_cast<float>(cz) * kGridStep
        };
        desired_origin = sanitize_origin ? sanitize_origin(raw, p) : raw;
        cell_valid = true;
        return;
    }

    constexpr float kMargin = 0.08f;
    bool changed = false;
    if (p.x < (static_cast<float>(cell_x) - 0.5f) * kGridStep - kMargin ||
        p.x > (static_cast<float>(cell_x) + 0.5f) * kGridStep + kMargin) {
        cell_x = cx;
        changed = true;
    }
    if (p.y < (static_cast<float>(cell_y) - 0.5f) * kGridStep - kMargin ||
        p.y > (static_cast<float>(cell_y) + 0.5f) * kGridStep + kMargin) {
        cell_y = cy;
        changed = true;
    }
    if (p.z < (static_cast<float>(cell_z) - 0.5f) * kGridStep - kMargin ||
        p.z > (static_cast<float>(cell_z) + 0.5f) * kGridStep + kMargin) {
        cell_z = cz;
        changed = true;
    }

    if (changed) {
        Vector3 raw = {
            static_cast<float>(cell_x) * kGridStep,
            static_cast<float>(cell_y) * kGridStep,
            static_cast<float>(cell_z) * kGridStep
        };
        desired_origin = sanitize_origin ? sanitize_origin(raw, p) : raw;
    }
}

uint32_t PixelArtRenderer::visible_face_mask(Vector3 origin, const Camera3D& camera, float aspect) const {
    const Vector3 fwd = Vector3Normalize(Vector3Subtract(camera.target, camera.position));
    const float tan_half_y = std::tan(camera.fovy * 0.5f * DEG2RAD);
    const float tan_half_x = tan_half_y * std::max(aspect, 0.25f);
    const float cam_half_angle = std::atan(std::sqrt(tan_half_x * tan_half_x + tan_half_y * tan_half_y));
    constexpr float kFaceHalfAngle = 56.0f * DEG2RAD;
    const float min_cos = std::cos(std::min(PI, cam_half_angle + kFaceHalfAngle));

    const Vector3 origin_from_cam = Vector3Subtract(origin, camera.position);
    const float origin_in_front = Vector3DotProduct(origin_from_cam, fwd);

    uint32_t mask = 0;
    for (int i = 0; i < kNumFaces; ++i) {
        const bool in_frustum = (Vector3DotProduct(kFaceDir[i], fwd) >= min_cos);
        const bool between_cam_and_origin =
            (origin_in_front > 0.05f) && (Vector3DotProduct(kFaceDir[i], origin_from_cam) < 0.05f);
        if (in_frustum || between_cam_and_origin) {
            mask |= (1u << i);
        }
    }
    return mask == 0 ? 0x3Fu : mask;
}

uint32_t PixelArtRenderer::eye_frustum_face_mask(const Camera3D& camera, float aspect) const {
    const Vector3 fwd = Vector3Normalize(Vector3Subtract(camera.target, camera.position));
    const float tan_half_y = std::tan(camera.fovy * 0.5f * DEG2RAD);
    const float tan_half_x = tan_half_y * std::max(aspect, 0.25f);
    const float cam_half_angle = std::atan(std::sqrt(tan_half_x * tan_half_x + tan_half_y * tan_half_y));
    constexpr float kFaceHalfAngle = 58.0f * DEG2RAD;
    const float min_cos = std::cos(std::min(PI, cam_half_angle + kFaceHalfAngle));

    uint32_t mask = 0;
    for (int i = 0; i < kNumFaces; ++i) {
        if (Vector3DotProduct(kFaceDir[i], fwd) >= min_cos) {
            mask |= (1u << i);
        }
    }
    return mask == 0 ? 0x3Fu : mask;
}

void PixelArtRenderer::capture_order(const Camera3D& camera, int out_order[6]) const {
    const Vector3 fwd = Vector3Normalize(Vector3Subtract(camera.target, camera.position));
    for (int i = 0; i < kNumFaces; ++i) out_order[i] = i;
    float score[6];
    for (int i = 0; i < kNumFaces; ++i) score[i] = Vector3DotProduct(kFaceDir[i], fwd);
    for (int i = 1; i < kNumFaces; ++i) {
        int key = out_order[i];
        float key_score = score[key];
        int j = i - 1;
        while (j >= 0 && score[out_order[j]] < key_score) {
            out_order[j + 1] = out_order[j];
            --j;
        }
        out_order[j + 1] = key;
    }
}

int PixelArtRenderer::update(const Camera3D& camera, uint64_t edit_serial, size_t chunk_count,
                             uint64_t world_tick, float light_signature,
                             const DrawProbeFn& draw_probe, Color sky_color,
                             const SanitizeOriginFn& sanitize_origin) {
    last_captured = 0;
    last_capture_ms_value = 0;
    last_eye_ms_value = 0;
    if (!ready() || !draw_probe) return 0;

    const double now = GetTime();
    double dt = 0.0;
    if (last_update_time >= 0.0) dt = std::min(now - last_update_time, 0.1);
    last_update_time = now;

    const bool new_tick = (world_tick != last_tick_seen);
    last_tick_seen = world_tick;

    // Durante el zoom (Z) o cualquier FOV muy alejado del base no se refresca
    // ociosamente: evita que el fondo lejano vibre mientras se mantiene el zoom.
    const bool zooming_now = (camera.fovy < Config::FOV * 0.78f);

    // Umbral significativo para no recapturar en cada tick durante amanecer/atardecer
    const bool light_changed = (last_light_sig < 0.0f) ||
                               (std::fabs(light_signature - last_light_sig) > 0.03f);
    if (light_changed) {
        last_light_sig = light_signature;
        eye_stale = true;
        light_burst = kNumFaces;
    }

    const int sw = std::max(1, GetScreenWidth());
    const int sh = std::max(1, GetScreenHeight());
    const float aspect = static_cast<float>(sw) / static_cast<float>(sh);

    const Vector3 cam_pos = camera.position;
    if (last_cam_valid && dt > 1e-5) {
        const float speed = Vector3Distance(cam_pos, last_cam_pos) / static_cast<float>(dt);
        const float alpha = 1.0f - std::exp(-static_cast<float>(dt) / 0.05f);
        smoothed_speed = alpha * speed + (1.0f - alpha) * smoothed_speed;
    }
    last_cam_pos = cam_pos;
    last_cam_valid = true;

    if (!world_state_valid) {
        known_edit_serial = edit_serial;
        known_chunk_count = chunk_count;
        world_state_valid = true;
    } else {
        if (edit_serial != known_edit_serial) {
            known_edit_serial = edit_serial;
            recapture_at = now + kEditSettleDelay;
            eye_stale = true;
        }
        if (chunk_count != known_chunk_count) {
            known_chunk_count = chunk_count;
            if (recapture_at <= 0.0) recapture_at = now + kChunkSettleDelay;
        }
        if (recapture_at > 0.0 && now >= recapture_at) {
            recapture_at = 0.0;
            refresh_pending = 0x3F;
            eye_stale = true;
        }
    }

    update_desired_origin(camera, sanitize_origin);

    const bool snap_now = !captured_once ||
                          (Vector3Distance(desired_origin, cur_origin) > kTeleportSnapDist);

    if (snap_now) {
        cur_set = 0;
        prev_set = 1;
        cur_origin = desired_origin;
        set_ready[cur_set] = 0;

        int order[6];
        capture_order(camera, order);
        const double start = GetTime();
        for (int k = 0; k < kNumFaces; ++k) {
            const int face = order[k];
            capture_face(sets[cur_set][face], face, cur_origin, draw_probe, sky_color);
            set_face_origin[cur_set][face] = cur_origin;
            ++last_captured;
        }
        last_capture_ms_value = static_cast<size_t>((GetTime() - start) * 1000.0);
        set_ready[cur_set] = 0x3F;
        captured_once = true;
        phase = PhaseIdle;
        fade_t = 1.0f;
        capture_pending = 0;
        refresh_pending = 0;
        light_burst = 0;
        eye_ready_mask = 0;
        eye_stale = true;
    } else {
        const double start = GetTime();
        int budget = kMaxCapturesPerFrame;

        if (phase == PhaseIdle && Vector3Distance(desired_origin, cur_origin) > 0.01f) {
            phase = PhaseCapturing;
            next_set = 1 - cur_set;
            next_origin = desired_origin;
            capture_pending = 0x3F;
            set_ready[next_set] = 0;
            if (recapture_at <= 0.0) refresh_pending = 0;
        }

        if (phase == PhaseCapturing) {
            if (Vector3Distance(desired_origin, next_origin) > 1.6f) {
                next_origin = desired_origin;
                capture_pending = 0x3F;
                set_ready[next_set] = 0;
            }
            int order[6];
            capture_order(camera, order);
            for (int k = 0; k < kNumFaces && budget > 0; ++k) {
                const int face = order[k];
                if ((capture_pending & (1u << face)) == 0) continue;
                capture_face(sets[next_set][face], face, next_origin, draw_probe, sky_color);
                set_face_origin[next_set][face] = next_origin;
                set_ready[next_set] |= static_cast<uint8_t>(1u << face);
                capture_pending &= static_cast<uint8_t>(~(1u << face));
                --budget;
                ++last_captured;
            }
            // La sonda de ojo puede tapar las caras que aun no se capturaron.
            // Sin ojo hay que esperar las 6 para no mostrar fondo vacio.
            const uint8_t vis_next = static_cast<uint8_t>(visible_face_mask(next_origin, camera, aspect));
            const uint8_t needed_next = (eye_enabled && eye_valid && eye_ready_mask != 0) ? vis_next : 0x3F;
            if ((set_ready[next_set] & needed_next) == needed_next) {
                prev_set = cur_set;
                prev_origin = cur_origin;
                cur_set = next_set;
                cur_origin = next_origin;
                capture_pending = 0;
                phase = PhaseBlending;
                fade_t = 0.0f;
            }
        } else if (budget > 0 && refresh_pending != 0) {
            int order[6];
            capture_order(camera, order);
            for (int k = 0; k < kNumFaces && budget > 0; ++k) {
                const int face = order[k];
                if ((refresh_pending & (1u << face)) == 0) continue;
                capture_face(sets[cur_set][face], face, cur_origin, draw_probe, sky_color);
                set_face_origin[cur_set][face] = cur_origin;
                set_ready[cur_set] |= static_cast<uint8_t>(1u << face);
                refresh_pending &= static_cast<uint8_t>(~(1u << face));
                --budget;
                ++last_captured;
            }
        } else if (new_tick && phase == PhaseIdle && budget > 0) {
            // Tras un cambio real de iluminacion se refresca 1 cara visible por tick
            // hasta cubrir las 6. En reposo, 1 cara cada 8 ticks; durante el zoom no
            // se refresca nada para que los bloques lejanos queden completamente quietos.
            bool do_idle_cap = false;
            if (light_burst > 0) {
                do_idle_cap = true;
                --light_burst;
            } else if (!zooming_now) {
                ++idle_tick_counter;
                if (idle_tick_counter >= 8) {
                    idle_tick_counter = 0;
                    do_idle_cap = true;
                }
            }

            if (do_idle_cap) {
                const uint32_t vis = visible_face_mask(cur_origin, camera, aspect);
                for (int tries = 0; tries < kNumFaces; ++tries) {
                    idle_face_cursor = (idle_face_cursor + 1) % kNumFaces;
                    if (vis & (1u << idle_face_cursor)) {
                        capture_face(sets[cur_set][idle_face_cursor], idle_face_cursor,
                                     cur_origin, draw_probe, sky_color);
                        set_face_origin[cur_set][idle_face_cursor] = cur_origin;
                        set_ready[cur_set] |= static_cast<uint8_t>(1u << idle_face_cursor);
                        ++last_captured;
                        break;
                    }
                }
            }
        }

        if (phase == PhaseBlending) {
            const float rate = blend_use_speed
                ? std::max(1.0f / blend_duration, smoothed_speed / kGridStep)
                : 1.0f / blend_duration;
            fade_t += rate * static_cast<float>(dt);
            if (fade_t >= 1.0f) {
                fade_t = 1.0f;
                phase = PhaseIdle;
            }
        }

        if (last_captured > 0) {
            last_capture_ms_value = static_cast<size_t>((GetTime() - start) * 1000.0);
        }
    }

    // Sin sonda de ojo no hay quien tape las caras que falten: recuperarlas.
    if (!eye_enabled) {
        refresh_pending |= static_cast<uint8_t>((~set_ready[cur_set]) & 0x3F);
    }

    if (eye_enabled) {
        update_eye(camera, aspect, draw_probe, now, sky_color);
    }
    return last_captured;
}

void PixelArtRenderer::capture_face(FaceTarget& target, int index, Vector3 origin,
                                    const DrawProbeFn& draw_probe, Color sky_color) {
    RenderTexture2D rt = { 0 };
    rt.id = target.fbo;
    rt.texture = target.color;
    rt.depth = target.depth;

    Camera3D cam = { 0 };
    cam.position = origin;
    cam.target = Vector3Add(origin, kFaceDir[index]);
    cam.up = kFaceUp[index];
    cam.fovy = kProbeFov;
    cam.projection = CAMERA_PERSPECTIVE;

    rlSetClipPlanes(kProbeNear, Config::get_far_clip());

    BeginTextureMode(rt);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    rlEnableDepthMask();
    ClearBackground(sky_color);
    BeginMode3D(cam);
    draw_probe(cam, 1.0f);
    EndMode3D();
    EndTextureMode();
}

bool PixelArtRenderer::update_eye(const Camera3D& camera, float aspect, const DrawProbeFn& draw_probe,
                                  double now, Color sky_color) {
    if (!eye_enabled) return false;

    const bool zooming_now = (camera.fovy < Config::FOV * 0.78f);
    const bool moved = !eye_valid || Vector3Distance(camera.position, eye_pos) > 0.002f;
    const bool teleported = !eye_valid || Vector3Distance(camera.position, eye_pos) > 2.0f;
    const bool idle_refresh = !zooming_now &&
                              ((last_eye_time < 0.0) || (now - last_eye_time >= kEyeIdleRefresh));
    const uint32_t want_mask = eye_frustum_face_mask(camera, aspect);

    const bool allow_refresh = eye_stale || teleported || !eye_valid ||
                               last_eye_time < 0.0 ||
                               ((now - last_eye_time) >= eye_min_interval);
    if ((moved || eye_stale || idle_refresh) && allow_refresh) {
        eye_pos = camera.position;
        eye_ready_mask = 0;
    }

    const uint32_t missing = want_mask & static_cast<uint32_t>(~eye_ready_mask);
    if (missing == 0) return false;
    if (!eye_valid) eye_pos = camera.position;

    const double start = GetTime();
    int order[6];
    capture_order(camera, order);
    for (int k = 0; k < kNumFaces; ++k) {
        const int face = order[k];
        if ((missing & (1u << face)) == 0) continue;
        capture_face(eye_faces[face], face, eye_pos, draw_probe, sky_color);
        eye_ready_mask |= static_cast<uint8_t>(1u << face);
    }

    eye_valid = (eye_ready_mask != 0);
    eye_stale = false;
    last_eye_time = GetTime();
    last_eye_ms_value = static_cast<size_t>((last_eye_time - start) * 1000.0);
    return true;
}

void PixelArtRenderer::seed_dyn_depth_from_eye(const Camera3D& camera, int target_w, int target_h) {
    (void)target_w;
    (void)target_h;
    if (depth_seed_shader.id == 0 || !eye_valid || eye_ready_mask == 0) return;

    const float dyn_aspect = static_cast<float>(dyn_w) / static_cast<float>(std::max(1, dyn_h));
    const float far_clip = Config::get_far_clip();
    const Vector3 cam_fwd = Vector3Normalize(Vector3Subtract(camera.target, camera.position));
    const Matrix view_rel = MatrixLookAt({ 0.0f, 0.0f, 0.0f }, cam_fwd, camera.up);
    const Matrix proj = MatrixPerspective(camera.fovy * DEG2RAD, dyn_aspect, kProbeNear, far_clip);
    const Matrix inv_vp = MatrixInvert(MatrixMultiply(view_rel, proj));

    rlDrawRenderBatchActive();
    glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
    rlDisableColorBlend();
    rlEnableDepthTest();
    rlEnableDepthMask();
    rlDisableBackfaceCulling();
    glDepthFunc(GL_ALWAYS);

    rlEnableShader(depth_seed_shader.id);
    if (loc_seed_inv_vp >= 0) rlSetUniformMatrix(loc_seed_inv_vp, inv_vp);
    if (loc_seed_fwd >= 0) rlSetUniform(loc_seed_fwd, &cam_fwd, SHADER_UNIFORM_VEC3, 1);
    if (loc_seed_near >= 0) rlSetUniform(loc_seed_near, &kProbeNear, SHADER_UNIFORM_FLOAT, 1);
    if (loc_seed_far >= 0) rlSetUniform(loc_seed_far, &far_clip, SHADER_UNIFORM_FLOAT, 1);
    if (loc_seed_res >= 0) rlSetUniform(loc_seed_res, &res, SHADER_UNIFORM_INT, 1);

    for (int i = 0; i < kNumFaces; ++i) {
        const int unit = i;
        rlActiveTextureSlot(unit);
        rlEnableTexture(eye_faces[i].depth.id);
        if (loc_seed_depth[i] >= 0) rlSetUniform(loc_seed_depth[i], &unit, SHADER_UNIFORM_INT, 1);
    }

    rlEnableVertexArray(vao);
    rlDrawVertexArray(0, 3);
    rlDisableVertexArray();
    rlDisableShader();

    for (int i = kNumFaces - 1; i >= 0; --i) {
        rlActiveTextureSlot(i);
        rlDisableTexture();
    }

    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glDepthFunc(GL_LEQUAL);
    rlEnableColorBlend();
    rlEnableBackfaceCulling();
}

void PixelArtRenderer::render_dynamic(const Camera3D& camera, int screen_w, int screen_h,
                                      const DrawFn& draw_dynamic) {
    dyn_valid = false;
    dyn_has_world_depth = false;
    if (!ready() || !draw_dynamic || dyn_shader.id == 0 || screen_w <= 0 || screen_h <= 0) return;

    const int base_px = compute_pixel_size(screen_h, Config::FOV);
    int target_h = std::clamp((screen_h + base_px - 1) / base_px, 64, 512);
    int target_w = std::clamp((screen_w + base_px - 1) / base_px, 64, 1024);

    if (target_w != dyn_w || target_h != dyn_h || dyn.fbo == 0) {
        destroy_target(dyn);
        if (!create_target(dyn, target_w, target_h)) {
            TraceLog(LOG_WARNING, "PIXELART: no se pudo crear FBO dinamico %dx%d", target_w, target_h);
            return;
        }
        dyn_w = target_w;
        dyn_h = target_h;
    }

    const int active_px = std::max(base_px, compute_pixel_size(screen_h, camera.fovy));
    int target_active_h = std::clamp((screen_h + active_px - 1) / active_px, 32, dyn_h);
    int target_active_w = std::clamp((screen_w + active_px - 1) / active_px, 32, dyn_w);
    dyn_px_size = active_px;

    const bool use_eye_depth = (eye_enabled && eye_valid && eye_ready_mask != 0 &&
                                depth_seed_shader.id != 0);

    RenderTexture2D rt = { 0 };
    rt.id = dyn.fbo;
    rt.texture = dyn.color;
    rt.depth = dyn.depth;

    rlSetClipPlanes(kProbeNear, Config::get_far_clip());
    BeginTextureMode(rt);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    rlEnableDepthMask();
    ClearBackground(BLANK);
    rlDrawRenderBatchActive();
    rlViewport(0, 0, target_active_w, target_active_h);

    if (use_eye_depth) {
        seed_dyn_depth_from_eye(camera, target_active_w, target_active_h);
        dyn_has_world_depth = true;
    }

    BeginMode3D(camera);
    rlEnableDepthTest();
    rlEnableDepthMask();
    glDepthFunc(GL_LESS);
    rlEnableColorBlend();
    rlSetBlendFactorsSeparate(RL_SRC_ALPHA, RL_ONE_MINUS_SRC_ALPHA,
                              RL_ONE, RL_ONE_MINUS_SRC_ALPHA,
                              RL_FUNC_ADD, RL_FUNC_ADD);
    rlSetBlendMode(RL_BLEND_CUSTOM_SEPARATE);

    draw_dynamic();

    rlDrawRenderBatchActive();
    rlSetBlendMode(RL_BLEND_ALPHA);
    glDepthFunc(GL_LEQUAL);
    rlEnableDepthMask();
    rlEnableBackfaceCulling();
    EndMode3D();
    rlDrawRenderBatchActive();
    EndTextureMode();

    dyn_active_w = target_active_w;
    dyn_active_h = target_active_h;
    dyn_valid = true;
}

void PixelArtRenderer::render_viewmodel(int screen_w, int screen_h, const DrawFn& draw_vm) {
    vm_valid = false;
    if (!ready() || !draw_vm || screen_w <= 0 || screen_h <= 0) return;

    // Resolucion fija con tamano entero de pixel en pantalla (cero mixels, estable ante zoom Z).
    const int px = compute_pixel_size(screen_h, Config::FOV);
    int target_h = std::clamp((screen_h + px - 1) / px, 64, 512);
    int target_w = std::clamp((screen_w + px - 1) / px, 64, 1024);
    vm_px_size = px;

    if (target_w != vm_w || target_h != vm_h || screen_w != last_vm_screen_w ||
        screen_h != last_vm_screen_h || vm.fbo == 0) {
        destroy_target(vm);
        if (!create_target(vm, target_w, target_h)) {
            TraceLog(LOG_WARNING, "PIXELART: no se pudo crear FBO de viewmodel %dx%d", target_w, target_h);
            return;
        }
        vm_w = target_w;
        vm_h = target_h;
        last_vm_screen_w = screen_w;
        last_vm_screen_h = screen_h;
    }

    RenderTexture2D rt = { 0 };
    rt.id = vm.fbo;
    rt.texture = vm.color;
    rt.depth = vm.depth;

    rlSetClipPlanes(0.01, 1000.0);
    BeginTextureMode(rt);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    rlEnableDepthMask();
    ClearBackground(BLANK);
    rlEnableColorBlend();
    rlSetBlendFactorsSeparate(RL_SRC_ALPHA, RL_ONE_MINUS_SRC_ALPHA,
                              RL_ONE, RL_ONE_MINUS_SRC_ALPHA,
                              RL_FUNC_ADD, RL_FUNC_ADD);
    rlSetBlendMode(RL_BLEND_CUSTOM_SEPARATE);

    draw_vm();

    rlDrawRenderBatchActive();
    rlSetBlendMode(RL_BLEND_ALPHA);
    EndTextureMode();

    vm_valid = true;
}

void PixelArtRenderer::draw_viewmodel_overlay(int screen_w, int screen_h) {
    if (!ready() || !vm_valid || vm.color.id == 0 || screen_w <= 0 || screen_h <= 0) return;

    rlDrawRenderBatchActive();
    rlSetBlendFactors(RL_ONE, RL_ONE_MINUS_SRC_ALPHA, RL_FUNC_ADD);
    rlSetBlendMode(RL_BLEND_CUSTOM);

    if (vm_shader.id != 0 && vm.depth.id != 0) {
        rlEnableColorBlend();
        rlDisableDepthTest();
        rlDisableDepthMask();
        rlDisableBackfaceCulling();

        rlEnableShader(vm_shader.id);
        if (loc_vm_res >= 0) {
            float r[2] = { static_cast<float>(vm_w), static_cast<float>(vm_h) };
            rlSetUniform(loc_vm_res, r, SHADER_UNIFORM_VEC2, 1);
        }
        if (loc_vm_screen >= 0) {
            float s[2] = { static_cast<float>(screen_w), static_cast<float>(screen_h) };
            rlSetUniform(loc_vm_screen, s, SHADER_UNIFORM_VEC2, 1);
        }
        if (loc_vm_px_size >= 0) rlSetUniform(loc_vm_px_size, &vm_px_size, SHADER_UNIFORM_INT, 1);

        const int col_unit = 0;
        const int dep_unit = 1;
        const int pal_unit = 2;
        rlActiveTextureSlot(col_unit);
        rlEnableTexture(vm.color.id);
        if (loc_vm_color >= 0) rlSetUniform(loc_vm_color, &col_unit, SHADER_UNIFORM_INT, 1);

        rlActiveTextureSlot(dep_unit);
        rlEnableTexture(vm.depth.id);
        if (loc_vm_depth >= 0) rlSetUniform(loc_vm_depth, &dep_unit, SHADER_UNIFORM_INT, 1);

        rlActiveTextureSlot(pal_unit);
        rlEnableTexture(palette_lut.id);
        if (loc_vm_palette >= 0) rlSetUniform(loc_vm_palette, &pal_unit, SHADER_UNIFORM_INT, 1);

        rlEnableVertexArray(vao);
        rlDrawVertexArray(0, 3);
        rlDisableVertexArray();
        rlDisableShader();

        rlActiveTextureSlot(2);
        rlDisableTexture();
        rlActiveTextureSlot(1);
        rlDisableTexture();
        rlActiveTextureSlot(0);
        rlDisableTexture();

        glDepthFunc(GL_LEQUAL);
        rlDisableDepthTest();
        rlEnableDepthMask();
        rlEnableBackfaceCulling();
    } else {
        DrawTexturePro(
            vm.color,
            Rectangle{ 0.0f, 0.0f, static_cast<float>(vm.color.width), -static_cast<float>(vm.color.height) },
            Rectangle{ 0.0f, 0.0f, static_cast<float>(screen_w), static_cast<float>(screen_h) },
            Vector2{ 0.0f, 0.0f },
            0.0f,
            WHITE
        );
        rlDrawRenderBatchActive();
    }

    rlSetBlendMode(RL_BLEND_ALPHA);
}

void PixelArtRenderer::draw_probe_background(const Camera3D& camera, const Matrix& mvp) {
    (void)camera;
    const Matrix inv_mvp = MatrixInvert(mvp);
    // El MVP es relativo a la camara, asi que el origen del rayo tambien es (0,0,0).
    const Vector3 zero_cam = { 0.0f, 0.0f, 0.0f };
    rlDisableColorBlend();
    rlDisableDepthTest();
    rlDisableDepthMask();
    rlDisableBackfaceCulling();

    rlEnableShader(bg_shader.id);
    if (loc_bg_inv_vp >= 0) rlSetUniformMatrix(loc_bg_inv_vp, inv_mvp);
    if (loc_bg_cam >= 0) rlSetUniform(loc_bg_cam, &zero_cam, SHADER_UNIFORM_VEC3, 1);
    if (loc_bg_res >= 0) rlSetUniform(loc_bg_res, &res, SHADER_UNIFORM_INT, 1);

    for (int i = 0; i < kNumFaces; ++i) {
        const int color_unit = i;
        const bool use_eye_face = (eye_enabled && eye_valid && (eye_ready_mask & (1u << i)) != 0);
        rlActiveTextureSlot(color_unit);
        rlEnableTexture(use_eye_face ? eye_faces[i].color.id : sets[cur_set][i].color.id);
        if (loc_bg_color[i] >= 0) rlSetUniform(loc_bg_color[i], &color_unit, SHADER_UNIFORM_INT, 1);
    }
    const int bg_pal_unit = kNumFaces;
    rlActiveTextureSlot(bg_pal_unit);
    rlEnableTexture(palette_lut.id);
    if (loc_bg_palette >= 0) rlSetUniform(loc_bg_palette, &bg_pal_unit, SHADER_UNIFORM_INT, 1);

    rlEnableVertexArray(vao);
    rlDrawVertexArray(0, 3);
    rlDisableVertexArray();
    rlDisableShader();

    for (int i = kNumFaces; i >= 0; --i) {
        rlActiveTextureSlot(i);
        rlDisableTexture();
    }
}

void PixelArtRenderer::draw_eye_splats(const Camera3D& camera, float aspect) {
    if (!eye_enabled || !eye_valid || eye_ready_mask == 0) return;

    const float one = 1.0f;
    const int kind = 2;
    if (loc_fade >= 0) rlSetUniform(loc_fade, &one, SHADER_UNIFORM_FLOAT, 1);
    if (loc_probe_kind >= 0) rlSetUniform(loc_probe_kind, &kind, SHADER_UNIFORM_INT, 1);

    const uint32_t mask = eye_frustum_face_mask(camera, aspect);
    const int color_unit = 0;
    const int depth_unit = 1;
    if (loc_color >= 0) rlSetUniform(loc_color, &color_unit, SHADER_UNIFORM_INT, 1);
    if (loc_depth >= 0) rlSetUniform(loc_depth, &depth_unit, SHADER_UNIFORM_INT, 1);

    const Vector3 rel_origin = Vector3Subtract(eye_pos, camera.position);
    if (loc_origin >= 0) rlSetUniform(loc_origin, &rel_origin, SHADER_UNIFORM_VEC3, 1);

    rlEnableVertexArray(vao);
    int order[6];
    capture_order(camera, order);
    for (int k = 0; k < kNumFaces; ++k) {
        const int face = order[k];
        if ((mask & (1u << face)) == 0) continue;
        if ((eye_ready_mask & (1u << face)) == 0) continue;

        if (loc_face >= 0) rlSetUniform(loc_face, &face, SHADER_UNIFORM_INT, 1);
        rlActiveTextureSlot(color_unit);
        rlEnableTexture(eye_faces[face].color.id);
        rlActiveTextureSlot(depth_unit);
        rlEnableTexture(eye_faces[face].depth.id);

        rlDrawVertexArrayInstanced(0, 6, res * res);
    }
    rlDisableVertexArray();
}

void PixelArtRenderer::draw_dynamic_overlay(const Camera3D& camera, int screen_w, int screen_h) {
    if (!dyn_valid || dyn_shader.id == 0 || dyn.color.id == 0 || dyn.depth.id == 0) return;

    const int has_wd = (dyn_has_world_depth && eye_valid && eye_ready_mask != 0) ? 1 : 0;
    const float dyn_aspect = static_cast<float>(dyn_w) / static_cast<float>(std::max(1, dyn_h));
    const float far_clip = Config::get_far_clip();
    const Vector3 cam_fwd = Vector3Normalize(Vector3Subtract(camera.target, camera.position));
    const Matrix view_rel = MatrixLookAt({ 0.0f, 0.0f, 0.0f }, cam_fwd, camera.up);
    const Matrix proj = MatrixPerspective(camera.fovy * DEG2RAD, dyn_aspect, kProbeNear, far_clip);
    const Matrix inv_vp = MatrixInvert(MatrixMultiply(view_rel, proj));

    const int col_unit = 0;
    const int dep_unit = 1;

    // Configurar el blend premultiplicado ANTES de enlazar shader y VAO
    rlSetBlendFactors(RL_ONE, RL_ONE_MINUS_SRC_ALPHA, RL_FUNC_ADD);
    rlSetBlendMode(RL_BLEND_CUSTOM);

    rlEnableShader(dyn_shader.id);
    if (loc_dyn_inv_vp >= 0) rlSetUniformMatrix(loc_dyn_inv_vp, inv_vp);
    if (loc_dyn_fwd >= 0) rlSetUniform(loc_dyn_fwd, &cam_fwd, SHADER_UNIFORM_VEC3, 1);
    if (loc_dyn_near >= 0) rlSetUniform(loc_dyn_near, &kProbeNear, SHADER_UNIFORM_FLOAT, 1);
    if (loc_dyn_far >= 0) rlSetUniform(loc_dyn_far, &far_clip, SHADER_UNIFORM_FLOAT, 1);
    if (loc_dyn_probe_res >= 0) rlSetUniform(loc_dyn_probe_res, &res, SHADER_UNIFORM_INT, 1);
    if (loc_dyn_res >= 0) {
        int aw = (dyn_active_w > 0) ? dyn_active_w : dyn_w;
        int ah = (dyn_active_h > 0) ? dyn_active_h : dyn_h;
        float r[2] = { static_cast<float>(aw), static_cast<float>(ah) };
        rlSetUniform(loc_dyn_res, r, SHADER_UNIFORM_VEC2, 1);
    }
    if (loc_dyn_screen >= 0) {
        float s[2] = { static_cast<float>(screen_w), static_cast<float>(screen_h) };
        rlSetUniform(loc_dyn_screen, s, SHADER_UNIFORM_VEC2, 1);
    }
    if (loc_dyn_px_size >= 0) rlSetUniform(loc_dyn_px_size, &dyn_px_size, SHADER_UNIFORM_INT, 1);
    if (loc_dyn_has_world_depth >= 0) rlSetUniform(loc_dyn_has_world_depth, &has_wd, SHADER_UNIFORM_INT, 1);

    rlActiveTextureSlot(col_unit);
    rlEnableTexture(dyn.color.id);
    if (loc_dyn_color >= 0) rlSetUniform(loc_dyn_color, &col_unit, SHADER_UNIFORM_INT, 1);

    rlActiveTextureSlot(dep_unit);
    rlEnableTexture(dyn.depth.id);
    if (loc_dyn_depth >= 0) rlSetUniform(loc_dyn_depth, &dep_unit, SHADER_UNIFORM_INT, 1);

    for (int i = 0; i < kNumFaces; ++i) {
        const int unit = 2 + i;
        rlActiveTextureSlot(unit);
        const bool ok_face = (has_wd != 0) && ((eye_ready_mask & (1u << i)) != 0) && (eye_faces[i].depth.id != 0);
        rlEnableTexture(ok_face ? eye_faces[i].depth.id : dyn.depth.id);
        if (loc_dyn_world_depth[i] >= 0) rlSetUniform(loc_dyn_world_depth[i], &unit, SHADER_UNIFORM_INT, 1);
    }
    const int dyn_pal_unit = 8;
    rlActiveTextureSlot(dyn_pal_unit);
    rlEnableTexture(palette_lut.id);
    if (loc_dyn_palette >= 0) rlSetUniform(loc_dyn_palette, &dyn_pal_unit, SHADER_UNIFORM_INT, 1);

    rlDisableBackfaceCulling();
    rlEnableVertexArray(vao);

    // Pase A: geometria dinamica opaca (escribe depth en scene_rt + bordes + paleta OKLab)
    int pass0 = 0;
    if (loc_dyn_pass >= 0) rlSetUniform(loc_dyn_pass, &pass0, SHADER_UNIFORM_INT, 1);
    rlDisableColorBlend();
    rlEnableDepthTest();
    rlEnableDepthMask();
    glDepthFunc(has_wd ? GL_ALWAYS : GL_LEQUAL);
    rlDrawVertexArray(0, 3);

    // Pase B: particulas, fuego, capa externa del Slime y highlights semitransparentes
    int pass1 = 1;
    if (loc_dyn_pass >= 0) rlSetUniform(loc_dyn_pass, &pass1, SHADER_UNIFORM_INT, 1);
    rlDisableDepthTest();
    rlDisableDepthMask();
    rlEnableColorBlend();
    rlDrawVertexArray(0, 3);

    rlDisableVertexArray();
    rlDisableShader();

    for (int i = 8; i >= 0; --i) {
        rlActiveTextureSlot(i);
        rlDisableTexture();
    }

    rlSetBlendMode(RL_BLEND_ALPHA);
    glDepthFunc(GL_LEQUAL);
    rlEnableDepthTest();
    rlEnableDepthMask();
    rlEnableBackfaceCulling();
}

void PixelArtRenderer::draw_splat_set(int set, int probe_kind, const Camera3D& camera, float aspect) {
    if (loc_fade >= 0) rlSetUniform(loc_fade, &fade_t, SHADER_UNIFORM_FLOAT, 1);
    if (loc_probe_kind >= 0) rlSetUniform(loc_probe_kind, &probe_kind, SHADER_UNIFORM_INT, 1);

    const Vector3 set_origin = (set == cur_set) ? cur_origin : prev_origin;
    const uint32_t mask = visible_face_mask(set_origin, camera, aspect);
    const int color_unit = 0;
    const int depth_unit = 1;
    if (loc_color >= 0) rlSetUniform(loc_color, &color_unit, SHADER_UNIFORM_INT, 1);
    if (loc_depth >= 0) rlSetUniform(loc_depth, &depth_unit, SHADER_UNIFORM_INT, 1);

    rlEnableVertexArray(vao);
    int order[6];
    capture_order(camera, order);
    for (int k = 0; k < kNumFaces; ++k) {
        const int face = order[k];
        if ((mask & (1u << face)) == 0) continue;
        if ((set_ready[set] & (1u << face)) == 0) continue;

        if (loc_face >= 0) rlSetUniform(loc_face, &face, SHADER_UNIFORM_INT, 1);
        if (loc_origin >= 0) {
            const Vector3 rel_origin = Vector3Subtract(set_face_origin[set][face], camera.position);
            rlSetUniform(loc_origin, &rel_origin, SHADER_UNIFORM_VEC3, 1);
        }

        rlActiveTextureSlot(color_unit);
        rlEnableTexture(sets[set][face].color.id);
        rlActiveTextureSlot(depth_unit);
        rlEnableTexture(sets[set][face].depth.id);

        rlDrawVertexArrayInstanced(0, 6, res * res);
    }
    rlDisableVertexArray();
}

void PixelArtRenderer::render(const Camera3D& camera, int screen_w, int screen_h) {
    if (!ready() || screen_w <= 0 || screen_h <= 0) return;

    rlDrawRenderBatchActive();

    const float aspect = static_cast<float>(screen_w) / static_cast<float>(screen_h);
    const float far_clip = Config::get_far_clip();
    // MVP relativo a la camara: evita el jitter de precision float32 al hacer
    // zoom lejos de (0,0,0). Los splats reciben faceOrigin tambien relativo.
    const Vector3 cam_fwd = Vector3Subtract(camera.target, camera.position);
    const Matrix view_rel = MatrixLookAt({ 0.0f, 0.0f, 0.0f }, cam_fwd, camera.up);
    const Matrix proj = MatrixPerspective(camera.fovy * DEG2RAD, aspect, kProbeNear, far_clip);
    const Matrix mvp_rel = MatrixMultiply(view_rel, proj);

    draw_probe_background(camera, mvp_rel);

    // ---- 1. Pase de splats anclados al mundo ----
    rlDisableColorBlend();
    rlEnableDepthTest();
    rlEnableDepthMask();
    rlDisableBackfaceCulling();
    glDepthFunc(GL_LEQUAL);

    const float eff_texels_y = std::max(1.0f, static_cast<float>(res) * std::tan(camera.fovy * 0.5f * DEG2RAD));
    const int bayer_scale = std::clamp(static_cast<int>(std::lround(static_cast<float>(screen_h) / eff_texels_y)), 1, 12);

    rlEnableShader(shader.id);
    if (loc_mvp >= 0) rlSetUniformMatrix(loc_mvp, mvp_rel);
    if (loc_near >= 0) rlSetUniform(loc_near, &kProbeNear, SHADER_UNIFORM_FLOAT, 1);
    if (loc_far >= 0) rlSetUniform(loc_far, &far_clip, SHADER_UNIFORM_FLOAT, 1);
    if (loc_res >= 0) rlSetUniform(loc_res, &res, SHADER_UNIFORM_INT, 1);
    if (loc_bayer_scale >= 0) rlSetUniform(loc_bayer_scale, &bayer_scale, SHADER_UNIFORM_INT, 1);
    if (loc_sun_dir >= 0) rlSetUniform(loc_sun_dir, &sun_dir_world, SHADER_UNIFORM_VEC3, 1);

    const int splat_pal_unit = 2;
    rlActiveTextureSlot(splat_pal_unit);
    rlEnableTexture(palette_lut.id);
    if (loc_splat_palette >= 0) rlSetUniform(loc_splat_palette, &splat_pal_unit, SHADER_UNIFORM_INT, 1);

    const bool blending = (phase == PhaseBlending) && (fade_t < 1.0f);
    if (blending) {
        draw_splat_set(prev_set, 0, camera, aspect);
    }
    draw_splat_set(cur_set, 1, camera, aspect);

    // ---- 2. Splats de desoclusion de la cubemap del ojo ----
    if (eye_enabled && eye_valid && eye_ready_mask != 0) {
        draw_eye_splats(camera, aspect);
    }

    rlDisableShader();

    rlActiveTextureSlot(2);
    rlDisableTexture();
    rlActiveTextureSlot(1);
    rlDisableTexture();
    rlActiveTextureSlot(0);
    rlDisableTexture();

    // ---- 3. Capa dinamica pixelada (mobs, items, 3ra persona, particulas, highlight) ----
    if (dyn_valid) {
        draw_dynamic_overlay(camera, screen_w, screen_h);
    }

    glDepthFunc(GL_LEQUAL);
    rlEnableDepthTest();
    rlEnableDepthMask();
    rlEnableColorBlend();
    rlEnableBackfaceCulling();
}

void PixelArtRenderer::debug_dump_faces(const char* prefix) {
    char path[512];
    for (int i = 0; i < kNumFaces; ++i) {
        Image img = LoadImageFromTexture(sets[cur_set][i].color);
        ImageFlipVertical(&img);
        std::snprintf(path, sizeof(path), "%s_face%d.png", prefix, i);
        ExportImage(img, path);
        UnloadImage(img);
    }
    if (eye_valid) {
        for (int i = 0; i < kNumFaces; ++i) {
            if ((eye_ready_mask & (1u << i)) == 0 || eye_faces[i].color.id == 0) continue;
            Image img = LoadImageFromTexture(eye_faces[i].color);
            ImageFlipVertical(&img);
            std::snprintf(path, sizeof(path), "%s_eye%d.png", prefix, i);
            ExportImage(img, path);
            UnloadImage(img);
        }
    }
}
