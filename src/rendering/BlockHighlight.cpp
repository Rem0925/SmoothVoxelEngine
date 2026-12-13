#include "rendering/BlockHighlight.hpp"
#include "world/World.hpp"
#include "core/Config.hpp"
#include "world/MarchingCubes.hpp"
#include "ui/UI.hpp"
#if defined(_WIN32)
    #if !defined(APIENTRY)
        #define APIENTRY __stdcall
    #endif
    #if !defined(WINGDIAPI)
        #define WINGDIAPI __declspec(dllimport)
    #endif
#endif
#include <GL/gl.h>
#include <raymath.h>
#include <rlgl.h>
#include <cmath>
#include <climits>
#include <vector>
#include <algorithm>
#include <map>
#include <tuple>

using namespace Config;

static Vector3 bias_pt(Vector3 pt, Vector3 cam_pos, float amount) {
    Vector3 d = { cam_pos.x - pt.x, cam_pos.y - pt.y, cam_pos.z - pt.z };
    float len2 = d.x * d.x + d.y * d.y + d.z * d.z;
    if (len2 > 1e-6f) {
        float inv = amount / std::sqrt(len2);
        return { pt.x + d.x * inv, pt.y + d.y * inv, pt.z + d.z * inv };
    }
    return pt;
}

static Vector3 compute_tri_normal(Vector3 v0, Vector3 v1, Vector3 v2) {
    Vector3 u = { v1.x - v0.x, v1.y - v0.y, v1.z - v0.z };
    Vector3 v = { v2.x - v0.x, v2.y - v0.y, v2.z - v0.z };
    Vector3 n = {
        u.y * v.z - u.z * v.y,
        u.z * v.x - u.x * v.z,
        u.x * v.y - u.y * v.x
    };
    float nlen = std::sqrt(n.x * n.x + n.y * n.y + n.z * n.z);
    if (nlen > 1e-6f) { n.x /= nlen; n.y /= nlen; n.z /= nlen; }
    return n;
}

static Color shade_color(Color c, float factor, unsigned char alpha) {
    return Color{
        (unsigned char)std::clamp((int)(c.r * factor), 0, 255),
        (unsigned char)std::clamp((int)(c.g * factor), 0, 255),
        (unsigned char)std::clamp((int)(c.b * factor), 0, 255),
        alpha
    };
}

static void draw_flat_box(Vector3 center, Vector3 size, Color base_col, Vector3 cam_pos, float bias) {
    float hx = size.x * 0.5f;
    float hy = size.y * 0.5f;
    float hz = size.z * 0.5f;

    auto emit_quad = [&](Vector3 a, Vector3 b, Vector3 c, Vector3 d, float factor) {
        Color fc = shade_color(base_col, factor, base_col.a);
        rlColor4ub(fc.r, fc.g, fc.b, fc.a);
        a = bias_pt(a, cam_pos, bias);
        b = bias_pt(b, cam_pos, bias);
        c = bias_pt(c, cam_pos, bias);
        d = bias_pt(d, cam_pos, bias);
        rlVertex3f(a.x, a.y, a.z);
        rlVertex3f(b.x, b.y, b.z);
        rlVertex3f(c.x, c.y, c.z);
        rlVertex3f(d.x, d.y, d.z);
    };

    float x0 = center.x - hx, x1 = center.x + hx;
    float y0 = center.y - hy, y1 = center.y + hy;
    float z0 = center.z - hz, z1 = center.z + hz;

    rlSetTexture(0);
    rlBegin(RL_QUADS);
        emit_quad({x0, y1, z0}, {x0, y1, z1}, {x1, y1, z1}, {x1, y1, z0}, 1.08f);
        emit_quad({x0, y0, z1}, {x0, y0, z0}, {x1, y0, z0}, {x1, y0, z1}, 0.76f);
        emit_quad({x0, y0, z1}, {x1, y0, z1}, {x1, y1, z1}, {x0, y1, z1}, 0.96f);
        emit_quad({x1, y0, z0}, {x0, y0, z0}, {x0, y1, z0}, {x1, y1, z0}, 0.96f);
        emit_quad({x1, y0, z1}, {x1, y0, z0}, {x1, y1, z0}, {x1, y1, z1}, 0.88f);
        emit_quad({x0, y0, z0}, {x0, y0, z1}, {x0, y1, z1}, {x0, y1, z0}, 0.88f);
    rlEnd();
}

static void draw_box_edges_front(Vector3 pos, Vector3 size, Color color, Vector3 cam_pos, float bias) {
    float x = pos.x, y = pos.y, z = pos.z;
    float w2 = size.x * 0.5f, h2 = size.y * 0.5f, l2 = size.z * 0.5f;

    bool fx_p = (cam_pos.x > x + w2);
    bool fx_n = (cam_pos.x < x - w2);
    bool fy_p = (cam_pos.y > y + h2);
    bool fy_n = (cam_pos.y < y - h2);
    bool fz_p = (cam_pos.z > z + l2);
    bool fz_n = (cam_pos.z < z - l2);

    auto line = [&](Vector3 p0, Vector3 p1) {
        p0 = bias_pt(p0, cam_pos, bias);
        p1 = bias_pt(p1, cam_pos, bias);
        rlVertex3f(p0.x, p0.y, p0.z);
        rlVertex3f(p1.x, p1.y, p1.z);
    };

    rlBegin(RL_LINES);
    rlColor4ub(color.r, color.g, color.b, color.a);
    if (fy_p || fz_p) line({x - w2, y + h2, z + l2}, {x + w2, y + h2, z + l2});
    if (fy_p || fz_n) line({x - w2, y + h2, z - l2}, {x + w2, y + h2, z - l2});
    if (fy_n || fz_p) line({x - w2, y - h2, z + l2}, {x + w2, y - h2, z + l2});
    if (fy_n || fz_n) line({x - w2, y - h2, z - l2}, {x + w2, y - h2, z - l2});

    if (fx_p || fz_p) line({x + w2, y - h2, z + l2}, {x + w2, y + h2, z + l2});
    if (fx_p || fz_n) line({x + w2, y - h2, z - l2}, {x + w2, y + h2, z - l2});
    if (fx_n || fz_p) line({x - w2, y - h2, z + l2}, {x - w2, y + h2, z + l2});
    if (fx_n || fz_n) line({x - w2, y - h2, z - l2}, {x - w2, y + h2, z - l2});

    if (fy_p || fx_p) line({x + w2, y + h2, z - l2}, {x + w2, y + h2, z + l2});
    if (fy_p || fx_n) line({x - w2, y + h2, z - l2}, {x - w2, y + h2, z + l2});
    if (fy_n || fx_p) line({x + w2, y - h2, z - l2}, {x + w2, y - h2, z + l2});
    if (fy_n || fx_n) line({x - w2, y - h2, z - l2}, {x - w2, y - h2, z + l2});
    rlEnd();
}

static void draw_footprint_ring(float x0, float y, float z0, float x1, float z1, Color col, Vector3 cam_pos, float bias) {
    Vector3 p0 = bias_pt({x0, y, z0}, cam_pos, bias);
    Vector3 p1 = bias_pt({x1, y, z0}, cam_pos, bias);
    Vector3 p2 = bias_pt({x1, y, z1}, cam_pos, bias);
    Vector3 p3 = bias_pt({x0, y, z1}, cam_pos, bias);
    rlBegin(RL_LINES);
    rlColor4ub(col.r, col.g, col.b, col.a);
    rlVertex3f(p0.x, p0.y, p0.z); rlVertex3f(p1.x, p1.y, p1.z);
    rlVertex3f(p1.x, p1.y, p1.z); rlVertex3f(p2.x, p2.y, p2.z);
    rlVertex3f(p2.x, p2.y, p2.z); rlVertex3f(p3.x, p3.y, p3.z);
    rlVertex3f(p3.x, p3.y, p3.z); rlVertex3f(p0.x, p0.y, p0.z);
    rlEnd();
}

static void draw_cardinal_face_highlight(Vector3 cell_center, Vector3 card_dir, Color col, Vector3 cam_pos, float bias) {
    float s = 0.44f;
    Vector3 fc = {
        cell_center.x + card_dir.x * 0.50f,
        cell_center.y + card_dir.y * 0.50f,
        cell_center.z + card_dir.z * 0.50f
    };
    Vector3 p0, p1, p2, p3;
    if (std::abs(card_dir.y) > 0.5f) {
        p0 = {fc.x - s, fc.y, fc.z - s}; p1 = {fc.x + s, fc.y, fc.z - s};
        p2 = {fc.x + s, fc.y, fc.z + s}; p3 = {fc.x - s, fc.y, fc.z + s};
    } else if (std::abs(card_dir.x) > 0.5f) {
        p0 = {fc.x, fc.y - s, fc.z - s}; p1 = {fc.x, fc.y - s, fc.z + s};
        p2 = {fc.x, fc.y + s, fc.z + s}; p3 = {fc.x, fc.y + s, fc.z - s};
    } else {
        p0 = {fc.x - s, fc.y - s, fc.z}; p1 = {fc.x + s, fc.y - s, fc.z};
        p2 = {fc.x + s, fc.y + s, fc.z}; p3 = {fc.x - s, fc.y + s, fc.z};
    }
    p0 = bias_pt(p0, cam_pos, bias); p1 = bias_pt(p1, cam_pos, bias);
    p2 = bias_pt(p2, cam_pos, bias); p3 = bias_pt(p3, cam_pos, bias);
    rlSetTexture(0);
    rlBegin(RL_QUADS);
    rlColor4ub(col.r, col.g, col.b, col.a);
    rlVertex3f(p0.x, p0.y, p0.z);
    rlVertex3f(p1.x, p1.y, p1.z);
    rlVertex3f(p2.x, p2.y, p2.z);
    rlVertex3f(p3.x, p3.y, p3.z);
    rlEnd();
}

struct CrackShaderState {
    Shader shader = {};
    int sunDirLoc = -1;
    int camPosLoc = -1;
    int lightLoc = -1;
    int originLoc = -1;
    bool attempted = false;
    bool ready = false;
};

static CrackShaderState& get_crack_shader() {
    static CrackShaderState st;
    if (!st.attempted) {
        st.attempted = true;
        static const char* CRACK_VS = R"(
#version 330
in vec3 vertexPosition;
in vec2 vertexTexCoord;
in vec4 vertexColor;

uniform mat4 mvp;
uniform vec3 originOffset;

out vec3 fragWorldPos;
out vec2 fragTexCoord;
out vec4 fragColor;

void main() {
    fragWorldPos = vertexPosition + originOffset;
    fragTexCoord = vertexTexCoord;
    fragColor = vertexColor;
    gl_Position = mvp * vec4(vertexPosition, 1.0);
}
)";
        static const char* CRACK_FS = R"(
#version 330
in vec3 fragWorldPos;
in vec2 fragTexCoord;
in vec4 fragColor;

uniform sampler2D texture0;
uniform vec3 sunDir;
uniform vec3 camPos;
uniform float lightLevel;

out vec4 finalColor;

void main() {
    vec3 dpdx = dFdx(fragWorldPos);
    vec3 dpdy = dFdy(fragWorldPos);
    vec2 dtdx = dFdx(fragTexCoord);
    vec2 dtdy = dFdy(fragTexCoord);

    vec3 viewDir = normalize(camPos - fragWorldPos);
    vec3 N = cross(dpdx, dpdy);
    float nLen2 = dot(N, N);
    N = (nLen2 > 1e-10) ? (N * inversesqrt(nLen2)) : vec3(0.0, 1.0, 0.0);
    if (dot(N, viewDir) < 0.0) N = -N;

    float det = dtdx.x * dtdy.y - dtdx.y * dtdy.x;
    vec3 T;
    vec3 B;
    if (abs(det) > 1e-6) {
        float invDet = 1.0 / det;
        T = (dpdx * dtdy.y - dpdy * dtdx.y) * invDet;
        B = (dpdy * dtdx.x - dpdx * dtdy.x) * invDet;
        T = T - N * dot(N, T);
        B = B - N * dot(N, B);
        float tL = dot(T, T);
        float bL = dot(B, B);
        T = (tL > 1e-8) ? (T * inversesqrt(tL)) : normalize(abs(N.y) < 0.9 ? cross(vec3(0.0, 1.0, 0.0), N) : cross(vec3(1.0, 0.0, 0.0), N));
        B = (bL > 1e-8) ? (B * inversesqrt(bL)) : normalize(cross(N, T));
    } else {
        T = normalize(abs(N.y) < 0.9 ? cross(vec3(0.0, 1.0, 0.0), N) : cross(vec3(1.0, 0.0, 0.0), N));
        B = normalize(cross(N, T));
    }

    vec3 viewTS = vec3(dot(viewDir, T), dot(viewDir, B), max(dot(viewDir, N), 0.35));
    vec2 parStep = (viewTS.xy / viewTS.z) * 0.012;

    vec4 m0 = texture(texture0, fragTexCoord);
    vec2 uv1 = clamp(fragTexCoord - parStep * (m0.b * 0.55), vec2(0.002), vec2(0.998));
    vec4 m1 = texture(texture0, uv1);
    vec2 uvP = clamp(fragTexCoord - parStep * ((m0.b + m1.b) * 0.5), vec2(0.002), vec2(0.998));
    vec4 m = texture(texture0, uvP);

    float mask = max(m.a, m0.a * 0.70);
    if (mask < 0.04) discard;

    vec3 nTS = normalize(vec3(m.rg * 2.0 - 1.0, 0.72));
    vec3 nWorld = normalize(T * nTS.x + B * nTS.y + N * nTS.z);
    float depth = max(m.b, m0.b * 0.55);

    vec3 sDir = normalize(sunDir);
    float ndlSurf = max(dot(N, sDir), 0.0);
    float ndlCrack = max(dot(nWorld, sDir), 0.0);
    float bevel = clamp((ndlCrack - ndlSurf) * 1.6, -1.0, 1.0);

    float ll = clamp(lightLevel, 0.16, 1.0);
    float deepK = smoothstep(0.18, 0.72, depth);

    // Grieta estrictamente hundida hacia adentro (nunca mas clara que la superficie exterior)
    vec3 floorCol   = vec3(0.035, 0.038, 0.045) * (0.40 + 0.60 * ll);
    vec3 shadowWall = vec3(0.055, 0.058, 0.068) * (0.42 + 0.58 * ll);
    vec3 litWall    = vec3(0.16,  0.17,  0.185) * (0.45 + 0.55 * ll);

    float litMix = smoothstep(0.05, 0.55, bevel) * (1.0 - deepK * 0.72);
    float darkWallMix = smoothstep(0.05, 0.55, -bevel) * 0.55;
    vec3 wallCol = mix(shadowWall, litWall, litMix);
    wallCol = mix(wallCol, shadowWall * 0.80, darkWallMix);
    vec3 outRGB = mix(wallCol, floorCol, deepK);
    float outA = clamp((0.36 + 0.56 * deepK) * mask, 0.0, 0.90);

    finalColor = vec4(outRGB, outA * fragColor.a);
}
)";
        st.shader = LoadShaderFromMemory(CRACK_VS, CRACK_FS);
        if (st.shader.id != 0) {
            st.sunDirLoc = GetShaderLocation(st.shader, "sunDir");
            st.camPosLoc = GetShaderLocation(st.shader, "camPos");
            st.lightLoc  = GetShaderLocation(st.shader, "lightLevel");
            st.originLoc = GetShaderLocation(st.shader, "originOffset");
            st.ready = true;
        }
    }
    return st;
}

static Texture2D get_block_crack_tex(int stage) {
    static Texture2D stages[10] = {};
    static bool initialized = false;
    int s_idx = std::clamp(stage, 0, 9);

    if (!initialized) {
        constexpr int SZ = 128;
        struct CrackSeg {
            float x0, y0, x1, y1;
            float hw0, hw1;
            float depth;
            int appear_stage;
        };

        auto hash_u = [](uint32_t x) -> float {
            x = (x ^ (x >> 16)) * 0x45d9f3bu;
            x = (x ^ (x >> 16)) * 0x45d9f3bu;
            x ^= (x >> 16);
            return static_cast<float>(x & 0xFFFFu) / 65535.0f;
        };

        std::vector<CrackSeg> segs;
        segs.reserve(64);

        static const float base_angles_deg[6] = { 24.0f, 84.0f, 142.0f, 204.0f, 266.0f, 324.0f };
        uint32_t sid = 202u;

        for (int arm = 0; arm < 6; ++arm) {
            float ang = base_angles_deg[arm] * DEG2RAD;
            float cx = 0.5f;
            float cy = 0.5f;
            int n_steps = 4;
            for (int st = 0; st < n_steps; ++st) {
                float u0 = static_cast<float>(st) / static_cast<float>(n_steps);
                float u1 = static_cast<float>(st + 1) / static_cast<float>(n_steps);
                float seg_len = 0.105f + hash_u(sid++) * 0.025f;
                float turn = ((st & 1) ? 1.0f : -1.0f) * (24.0f + hash_u(sid++) * 14.0f) * DEG2RAD;
                ang += turn;
                float nx = std::clamp(cx + std::cos(ang) * seg_len, 0.05f, 0.95f);
                float ny = std::clamp(cy + std::sin(ang) * seg_len, 0.05f, 0.95f);

                int app = std::min(7, st * 2 + (arm % 2));
                if (st == 0 && arm < 4) app = 0;
                float hw0 = (3.8f - 1.5f * u0) / static_cast<float>(SZ);
                float hw1 = (3.8f - 1.9f * u1) / static_cast<float>(SZ);
                float dep = 0.92f - 0.25f * u0;
                segs.push_back({ cx, cy, nx, ny, hw0, hw1, dep, app });

                // Una bifurcacion limpia y geometrica estilo Kenney
                if (st == 1 && (arm % 2 == 0)) {
                    float sign = (arm & 2) ? 1.0f : -1.0f;
                    float fang = ang + sign * (42.0f + hash_u(sid++) * 12.0f) * DEG2RAD;
                    float flen = 0.12f + hash_u(sid++) * 0.04f;
                    float fx = std::clamp(cx + std::cos(fang) * flen, 0.05f, 0.95f);
                    float fy = std::clamp(cy + std::sin(fang) * flen, 0.05f, 0.95f);
                    segs.push_back({ cx, cy, fx, fy, 2.7f / static_cast<float>(SZ), 1.6f / static_cast<float>(SZ), 0.78f, std::min(8, app + 3) });
                }
                cx = nx;
                cy = ny;
            }
        }

        // Uniones limpias formando fragmentos poligonales estilizados en etapas altas
        for (int k = 0; k < 3; ++k) {
            float a0 = (k * 120.0f + 26.0f) * DEG2RAD;
            float a1 = (k * 120.0f + 86.0f) * DEG2RAD;
            float r = 0.22f + 0.04f * (float)(k % 2);
            segs.push_back({
                0.5f + std::cos(a0) * r, 0.5f + std::sin(a0) * r,
                0.5f + std::cos(a1) * r, 0.5f + std::sin(a1) * r,
                2.2f / static_cast<float>(SZ), 1.8f / static_cast<float>(SZ),
                0.72f, 6 + k
            });
        }

        for (int s = 0; s < 10; ++s) {
            std::vector<float> height(SZ * SZ, 1.0f);
            std::vector<float> depth_buf(SZ * SZ, 0.0f);
            std::vector<float> mask_buf(SZ * SZ, 0.0f);
            float stage_grow = 0.88f + 0.030f * static_cast<float>(s);

            for (const auto& seg : segs) {
                if (seg.appear_stage > s) continue;

                float max_hw = std::max(seg.hw0, seg.hw1) * stage_grow;
                float pad = max_hw * 1.9f + (2.0f / static_cast<float>(SZ));
                int min_px = std::clamp(static_cast<int>(std::floor((std::min(seg.x0, seg.x1) - pad) * SZ)), 0, SZ - 1);
                int max_px = std::clamp(static_cast<int>(std::ceil((std::max(seg.x0, seg.x1) + pad) * SZ)), 0, SZ - 1);
                int min_py = std::clamp(static_cast<int>(std::floor((std::min(seg.y0, seg.y1) - pad) * SZ)), 0, SZ - 1);
                int max_py = std::clamp(static_cast<int>(std::ceil((std::max(seg.y0, seg.y1) + pad) * SZ)), 0, SZ - 1);

                float vx = seg.x1 - seg.x0;
                float vy = seg.y1 - seg.y0;
                float len2 = vx * vx + vy * vy;
                if (len2 < 1e-8f) continue;

                for (int y = min_py; y <= max_py; ++y) {
                    float py = (static_cast<float>(y) + 0.5f) / static_cast<float>(SZ);
                    for (int x = min_px; x <= max_px; ++x) {
                        float px = (static_cast<float>(x) + 0.5f) / static_cast<float>(SZ);
                        float wx = px - seg.x0;
                        float wy = py - seg.y0;
                        float t = std::clamp((wx * vx + wy * vy) / len2, 0.0f, 1.0f);
                        float cx_p = seg.x0 + vx * t;
                        float cy_p = seg.y0 + vy * t;
                        float dx = px - cx_p;
                        float dy = py - cy_p;
                        float d = std::sqrt(dx * dx + dy * dy);

                        float hw = (seg.hw0 * (1.0f - t) + seg.hw1 * t) * stage_grow;
                        float u = d / std::max(1e-5f, hw);
                        int idx = y * SZ + x;

                        if (u < 1.0f) {
                            // Trinchera hundida estrictamente por debajo de 1.0 (sin labio exterior elevado)
                            float dp = std::pow(1.0f - u, 0.82f) * seg.depth;
                            depth_buf[idx] = std::max(depth_buf[idx], dp);
                            height[idx] = std::min(height[idx], 1.0f - dp);
                            float sm = std::clamp((1.0f - u) / 0.16f, 0.0f, 1.0f);
                            sm = sm * sm * (3.0f - 2.0f * sm);
                            mask_buf[idx] = std::max(mask_buf[idx], sm);
                        }
                    }
                }
            }

            std::vector<Color> pixels(SZ * SZ);
            for (int y = 0; y < SZ; ++y) {
                int ym1 = std::max(0, y - 1);
                int yp1 = std::min(SZ - 1, y + 1);
                for (int x = 0; x < SZ; ++x) {
                    int xm1 = std::max(0, x - 1);
                    int xp1 = std::min(SZ - 1, x + 1);
                    int idx = y * SZ + x;

                    float nx = -(height[y * SZ + xp1] - height[y * SZ + xm1]) * 4.5f;
                    float ny = -(height[yp1 * SZ + x] - height[ym1 * SZ + x]) * 4.5f;
                    float nz = 1.0f;
                    float invL = 1.0f / std::sqrt(nx * nx + ny * ny + nz * nz);
                    nx *= invL; ny *= invL; nz *= invL;

                    unsigned char r = static_cast<unsigned char>(std::clamp((nx * 0.5f + 0.5f) * 255.0f, 0.0f, 255.0f));
                    unsigned char g = static_cast<unsigned char>(std::clamp((ny * 0.5f + 0.5f) * 255.0f, 0.0f, 255.0f));
                    unsigned char b = static_cast<unsigned char>(std::clamp(depth_buf[idx] * 255.0f, 0.0f, 255.0f));
                    unsigned char a = static_cast<unsigned char>(std::clamp(mask_buf[idx] * 255.0f, 0.0f, 255.0f));
                    pixels[idx] = { r, g, b, a };
                }
            }

            Image img = {};
            img.data = pixels.data();
            img.width = SZ;
            img.height = SZ;
            img.mipmaps = 1;
            img.format = PIXELFORMAT_UNCOMPRESSED_R8G8B8A8;
            stages[s] = LoadTextureFromImage(img);
            SetTextureFilter(stages[s], TEXTURE_FILTER_BILINEAR);
            SetTextureWrap(stages[s], TEXTURE_WRAP_CLAMP);
        }
        initialized = true;
    }

    return stages[s_idx];
}

static void apply_bh_blend(bool pixel_art_pass) {
    rlEnableColorBlend();
    if (pixel_art_pass) {
        rlSetBlendFactorsSeparate(RL_SRC_ALPHA, RL_ONE_MINUS_SRC_ALPHA,
                                  RL_ONE, RL_ONE_MINUS_SRC_ALPHA,
                                  RL_FUNC_ADD, RL_FUNC_ADD);
        rlSetBlendMode(RL_BLEND_CUSTOM_SEPARATE);
    }
}

static void draw_box_crack_overlay(Vector3 center, Vector3 size, float mp, Vector3 cam_pos, Vector3 sun_dir, float light_intensity, bool pixel_art_pass) {
    if (mp <= 0.02f) return;
    int stage = std::clamp(static_cast<int>(mp * 10.0f), 0, 9);
    Texture2D ctex = get_block_crack_tex(stage);
    CrackShaderState& cs = get_crack_shader();

    float hx = size.x * 0.5f;
    float hy = size.y * 0.5f;
    float hz = size.z * 0.5f;

    struct FaceSpec {
        Vector3 n;
        Vector3 p[4];
    };
    const FaceSpec faces[6] = {
        { { 0,  1,  0}, { {center.x - hx, center.y + hy, center.z - hz}, {center.x + hx, center.y + hy, center.z - hz}, {center.x + hx, center.y + hy, center.z + hz}, {center.x - hx, center.y + hy, center.z + hz} } },
        { { 0, -1,  0}, { {center.x - hx, center.y - hy, center.z + hz}, {center.x + hx, center.y - hy, center.z + hz}, {center.x + hx, center.y - hy, center.z - hz}, {center.x - hx, center.y - hy, center.z - hz} } },
        { { 1,  0,  0}, { {center.x + hx, center.y - hy, center.z + hz}, {center.x + hx, center.y - hy, center.z - hz}, {center.x + hx, center.y + hy, center.z - hz}, {center.x + hx, center.y + hy, center.z + hz} } },
        { {-1,  0,  0}, { {center.x - hx, center.y - hy, center.z - hz}, {center.x - hx, center.y - hy, center.z + hz}, {center.x - hx, center.y + hy, center.z + hz}, {center.x - hx, center.y + hy, center.z - hz} } },
        { { 0,  0,  1}, { {center.x - hx, center.y - hy, center.z + hz}, {center.x + hx, center.y - hy, center.z + hz}, {center.x + hx, center.y + hy, center.z + hz}, {center.x - hx, center.y + hy, center.z + hz} } },
        { { 0,  0, -1}, { {center.x + hx, center.y - hy, center.z - hz}, {center.x - hx, center.y - hy, center.z - hz}, {center.x - hx, center.y + hy, center.z - hz}, {center.x + hx, center.y + hy, center.z - hz} } }
    };

    rlDrawRenderBatchActive();
    rlDisableDepthTest();
    rlDisableBackfaceCulling();
    apply_bh_blend(pixel_art_pass);
    if (cs.ready) {
        BeginShaderMode(cs.shader);
        Vector3 zero_off = { 0.0f, 0.0f, 0.0f };
        if (cs.sunDirLoc >= 0) SetShaderValue(cs.shader, cs.sunDirLoc, &sun_dir, SHADER_UNIFORM_VEC3);
        if (cs.camPosLoc >= 0) SetShaderValue(cs.shader, cs.camPosLoc, &cam_pos, SHADER_UNIFORM_VEC3);
        if (cs.lightLoc >= 0)  SetShaderValue(cs.shader, cs.lightLoc, &light_intensity, SHADER_UNIFORM_FLOAT);
        if (cs.originLoc >= 0) SetShaderValue(cs.shader, cs.originLoc, &zero_off, SHADER_UNIFORM_VEC3);
    }
    rlSetTexture(ctex.id);
    rlBegin(RL_QUADS);
    rlColor4ub(255, 255, 255, 240);

    static const Vector2 uvs[4] = { {0.0f, 1.0f}, {1.0f, 1.0f}, {1.0f, 0.0f}, {0.0f, 0.0f} };
    for (int f = 0; f < 6; ++f) {
        Vector3 fc = {
            (faces[f].p[0].x + faces[f].p[2].x) * 0.5f,
            (faces[f].p[0].y + faces[f].p[2].y) * 0.5f,
            (faces[f].p[0].z + faces[f].p[2].z) * 0.5f
        };
        if (Vector3DotProduct(faces[f].n, Vector3Subtract(cam_pos, fc)) <= 0.0f) continue;

        for (int k = 0; k < 4; ++k) {
            Vector3 bp = bias_pt(faces[f].p[k], cam_pos, 0.013f);
            rlTexCoord2f(uvs[k].x, uvs[k].y);
            rlVertex3f(bp.x, bp.y, bp.z);
        }
    }

    rlEnd();
    rlDrawRenderBatchActive();
    rlSetTexture(0);
    if (cs.ready) {
        EndShaderMode();
        apply_bh_blend(pixel_art_pass);
    }
    rlEnableBackfaceCulling();
    rlEnableDepthTest();
}

static void draw_stair_direction_arrow(int bx, int by, int bz, uint8_t rot, Color col, Vector3 cam_pos) {
    // Flecha en el peldaño inferior indicando la dirección de subida
    float y = (float)by + 0.012f;
    Vector3 fwd = {0.0f, 0.0f, 0.0f};
    if (rot == 0) fwd = {0.0f, 0.0f, -1.0f};
    else if (rot == 1) fwd = {1.0f, 0.0f, 0.0f};
    else if (rot == 2) fwd = {0.0f, 0.0f, 1.0f};
    else fwd = {-1.0f, 0.0f, 0.0f};
    Vector3 right = {-fwd.z, 0.0f, fwd.x};

    Vector3 base_c = {(float)bx - fwd.x * 0.25f, y, (float)bz - fwd.z * 0.25f};
    Vector3 tip = bias_pt({base_c.x + fwd.x * 0.16f, y, base_c.z + fwd.z * 0.16f}, cam_pos, 0.012f);
    Vector3 tail = bias_pt({base_c.x - fwd.x * 0.14f, y, base_c.z - fwd.z * 0.14f}, cam_pos, 0.012f);
    Vector3 wing_l = bias_pt({base_c.x + fwd.x * 0.02f - right.x * 0.14f, y, base_c.z + fwd.z * 0.02f - right.z * 0.14f}, cam_pos, 0.012f);
    Vector3 wing_r = bias_pt({base_c.x + fwd.x * 0.02f + right.x * 0.14f, y, base_c.z + fwd.z * 0.02f + right.z * 0.14f}, cam_pos, 0.012f);

    rlBegin(RL_LINES);
    rlColor4ub(col.r, col.g, col.b, col.a);
    rlVertex3f(tail.x, tail.y, tail.z); rlVertex3f(tip.x, tip.y, tip.z);
    rlVertex3f(wing_l.x, wing_l.y, wing_l.z); rlVertex3f(tip.x, tip.y, tip.z);
    rlVertex3f(wing_r.x, wing_r.y, wing_r.z); rlVertex3f(tip.x, tip.y, tip.z);
    rlEnd();
}

static void draw_facing_marker(int bx, int by, int bz, uint8_t rot, Color col, Vector3 cam_pos) {
    // rot 0 -> +Z (Sur), rot 1 -> -X (Oeste), rot 2 -> -Z (Norte), rot 3 -> +X (Este)
    Vector3 f = {0.0f, 0.0f, 0.0f};
    if (rot == 0) f = {0.0f, 0.0f, 1.0f};
    else if (rot == 1) f = {-1.0f, 0.0f, 0.0f};
    else if (rot == 2) f = {0.0f, 0.0f, -1.0f};
    else f = {1.0f, 0.0f, 0.0f};
    Vector3 r = {f.z, 0.0f, -f.x};
    float dist = 0.506f;
    float s = 0.16f;
    Vector3 fc = {(float)bx + f.x * dist, (float)by, (float)bz + f.z * dist};
    Vector3 a = bias_pt({fc.x - r.x * s, fc.y - s, fc.z - r.z * s}, cam_pos, 0.012f);
    Vector3 b = bias_pt({fc.x + r.x * s, fc.y - s, fc.z + r.z * s}, cam_pos, 0.012f);
    Vector3 c = bias_pt({fc.x + r.x * s, fc.y + s, fc.z + r.z * s}, cam_pos, 0.012f);
    Vector3 d = bias_pt({fc.x - r.x * s, fc.y + s, fc.z - r.z * s}, cam_pos, 0.012f);
    rlBegin(RL_LINES);
    rlColor4ub(col.r, col.g, col.b, col.a);
    rlVertex3f(a.x, a.y, a.z); rlVertex3f(b.x, b.y, b.z);
    rlVertex3f(b.x, b.y, b.z); rlVertex3f(c.x, c.y, c.z);
    rlVertex3f(c.x, c.y, c.z); rlVertex3f(d.x, d.y, d.z);
    rlVertex3f(d.x, d.y, d.z); rlVertex3f(a.x, a.y, a.z);
    rlEnd();
}

static void draw_construction_guide(BlockShape shape, int bx, int by, int bz, uint8_t rot, float mp,
                                    Color wire_col, Color face_col, Vector3 hit_pt, Vector3 cam_pos, bool is_placing,
                                    Vector3 sun_dir, float light_intensity, bool pixel_art_pass) {
    float inflate = is_placing ? 0.002f : 0.008f;
    float bias = is_placing ? 0.004f : 0.012f;

    auto draw_part = [&](Vector3 c, Vector3 sz) {
        Vector3 box_sz = {sz.x + inflate, sz.y + inflate, sz.z + inflate};
        if (face_col.a > 0) {
            draw_flat_box(c, box_sz, face_col, cam_pos, bias * 0.6f);
        }
        draw_box_edges_front(c, box_sz, wire_col, cam_pos, bias);
        if (!is_placing && mp > 0.02f) {
            draw_box_crack_overlay(c, box_sz, mp, cam_pos, sun_dir, light_intensity, pixel_art_pass);
        }
    };

    if (shape == SHAPE_CHEST) {
        Vector3 body_c = {(float)bx, (float)by - 0.0625f, (float)bz};
        Vector3 body_sz = {0.875f, 0.875f, 0.875f};
        draw_part(body_c, body_sz);
        uint8_t f = rot & 3;
        Vector3 latch_c = {(float)bx, (float)by + 0.03125f, (float)bz};
        Vector3 latch_sz = {0.125f, 0.1875f, 0.0625f};
        if (f == 0)      { latch_c.z += 0.46875f; }
        else if (f == 1) { latch_c.x -= 0.46875f; latch_sz = {0.0625f, 0.1875f, 0.125f}; }
        else if (f == 2) { latch_c.z -= 0.46875f; }
        else             { latch_c.x += 0.46875f; latch_sz = {0.0625f, 0.1875f, 0.125f}; }
        draw_part(latch_c, latch_sz);
    } else if (shape == SHAPE_TORCH) {
        Vector3 c = {(float)bx, (float)by - 0.15f, (float)bz};
        Vector3 sz = {0.14f, 0.70f, 0.14f};
        draw_part(c, sz);
        if (is_placing) {
            draw_footprint_ring((float)bx - 0.46f, (float)by - 0.492f, (float)bz - 0.46f,
                                (float)bx + 0.46f, (float)bz + 0.46f, shade_color(wire_col, 1.0f, 130), cam_pos, 0.010f);
        }
    } else if (shape == SHAPE_FENCE) {
        Vector3 c = {(float)bx, (float)by, (float)bz};
        Vector3 sz = {0.25f, 1.0f, 0.25f};
        draw_part(c, sz);
        if (is_placing) {
            draw_footprint_ring((float)bx - 0.48f, (float)by - 0.492f, (float)bz - 0.48f,
                                (float)bx + 0.48f, (float)bz + 0.48f, shade_color(wire_col, 1.0f, 130), cam_pos, 0.010f);
        }
    } else if (shape == SHAPE_FENCE_GATE) {
        uint8_t facing = rot & 3;
        bool is_open = !is_placing && ((rot & 4) != 0);
        bool along_x = ((facing & 1) == 0);
        if (!is_open) {
            Vector3 c = {(float)bx, (float)by + 0.08f, (float)bz};
            Vector3 sz = along_x ? Vector3{1.0f, 0.76f, 0.14f} : Vector3{0.14f, 0.76f, 1.0f};
            draw_part(c, sz);
        } else if (along_x) {
            float cz = (float)bz + ((facing == 0) ? -0.25f : 0.25f);
            draw_part({(float)bx - 0.435f, (float)by + 0.08f, cz}, {0.13f, 0.76f, 0.38f});
            draw_part({(float)bx + 0.435f, (float)by + 0.08f, cz}, {0.13f, 0.76f, 0.38f});
        } else {
            float cx = (float)bx + ((facing == 3) ? -0.25f : 0.25f);
            draw_part({cx, (float)by + 0.08f, (float)bz - 0.435f}, {0.38f, 0.76f, 0.13f});
            draw_part({cx, (float)by + 0.08f, (float)bz + 0.435f}, {0.38f, 0.76f, 0.13f});
        }
        if (is_placing) {
            draw_footprint_ring((float)bx - 0.48f, (float)by - 0.492f, (float)bz - 0.48f,
                                (float)bx + 0.48f, (float)bz + 0.48f, shade_color(wire_col, 1.0f, 130), cam_pos, 0.010f);
        }
    } else if (shape == SHAPE_DOOR) {
        uint8_t facing = rot & 3;
        bool is_open = is_placing ? false : ((rot & 4) != 0);
        float T = 0.1875f;
        float h = is_placing ? 2.0f : 1.0f;
        float cy = is_placing ? (float)by + 0.5f : (float)by;
        Vector3 panel_c = {(float)bx, cy, (float)bz};
        Vector3 panel_sz = {1.0f, h, 1.0f};
        if (facing == 0) {
            if (!is_open) { panel_c.z -= 0.5f - T * 0.5f; panel_sz = {1.0f, h, T}; }
            else          { panel_c.x -= 0.5f - T * 0.5f; panel_sz = {T, h, 1.0f}; }
        } else if (facing == 1) {
            if (!is_open) { panel_c.x += 0.5f - T * 0.5f; panel_sz = {T, h, 1.0f}; }
            else          { panel_c.z -= 0.5f - T * 0.5f; panel_sz = {1.0f, h, T}; }
        } else if (facing == 2) {
            if (!is_open) { panel_c.z += 0.5f - T * 0.5f; panel_sz = {1.0f, h, T}; }
            else          { panel_c.x += 0.5f - T * 0.5f; panel_sz = {T, h, 1.0f}; }
        } else {
            if (!is_open) { panel_c.x -= 0.5f - T * 0.5f; panel_sz = {T, h, 1.0f}; }
            else          { panel_c.z += 0.5f - T * 0.5f; panel_sz = {1.0f, h, T}; }
        }
        draw_part(panel_c, panel_sz);
        if (is_placing) {
            draw_box_edges_front({(float)bx, (float)by + 0.5f, (float)bz}, {1.004f, 2.004f, 1.004f},
                                 shade_color(wire_col, 0.95f, 115), cam_pos, 0.010f);
        }
    } else if (shape == SHAPE_STAIRS) {
        uint8_t srot = rot & 3;
        Vector3 base_c = {(float)bx, (float)by - 0.25f, (float)bz};
        Vector3 base_sz = {1.0f, 0.5f, 1.0f};
        draw_part(base_c, base_sz);

        Vector3 step_c = {(float)bx, (float)by + 0.25f, (float)bz};
        Vector3 step_sz = {1.0f, 0.5f, 0.5f};
        if (srot == 0)      { step_c.z -= 0.25f; }
        else if (srot == 1) { step_c.x += 0.25f; step_sz = {0.5f, 0.5f, 1.0f}; }
        else if (srot == 2) { step_c.z += 0.25f; }
        else                { step_c.x -= 0.25f; step_sz = {0.5f, 0.5f, 1.0f}; }
        draw_part(step_c, step_sz);

        if (is_placing) {
            draw_stair_direction_arrow(bx, by, bz, srot, shade_color(wire_col, 1.08f, 220), cam_pos);
        }
    } else if (shape == SHAPE_BED) {
        uint8_t dir = rot & 3;
        int hdx = 0, hdz = 0;
        Config::bed_head_offset(dir, hdx, hdz);
        if (is_placing) {
            // Vista previa de 2 bloques completos (pies en bx,bz y cabecera en bx+hdx, bz+hdz)
            float min_x = std::min((float)bx, (float)(bx + hdx)) - 0.5f;
            float max_x = std::max((float)bx, (float)(bx + hdx)) + 0.5f;
            float min_z = std::min((float)bz, (float)(bz + hdz)) - 0.5f;
            float max_z = std::max((float)bz, (float)(bz + hdz)) + 0.5f;
            Vector3 full_c = { (min_x + max_x) * 0.5f, (float)by - 0.5f + 0.28125f, (min_z + max_z) * 0.5f };
            Vector3 full_sz = { max_x - min_x, 0.5625f, max_z - min_z };
            draw_part(full_c, full_sz);
            // Almohada guia en el extremo de la cabecera para ver la orientacion
            Vector3 pil_c = { (float)(bx + hdx) - (float)hdx * 0.14f, (float)by - 0.5f + 0.58f, (float)(bz + hdz) - (float)hdz * 0.14f };
            Vector3 pil_sz = { (hdx == 0) ? 0.68f : 0.44f, 0.06f, (hdz == 0) ? 0.68f : 0.44f };
            draw_box_edges_front(pil_c, pil_sz, shade_color(wire_col, 1.08f, 210), cam_pos, bias);
            draw_footprint_ring(min_x, (float)by - 0.492f, min_z, max_x, max_z, shade_color(wire_col, 1.0f, 155), cam_pos, 0.010f);
        } else {
            Vector3 half_c = { (float)bx, (float)by - 0.5f + 0.28125f, (float)bz };
            Vector3 half_sz = { 1.0f, 0.5625f, 1.0f };
            draw_part(half_c, half_sz);
        }
    } else if (shape == SHAPE_PLANT) {
        Vector3 c = {(float)bx, (float)by - 0.175f, (float)bz};
        Vector3 sz = {0.52f, 0.65f, 0.52f};
        draw_part(c, sz);
        draw_footprint_ring((float)bx - 0.30f, (float)by - 0.492f, (float)bz - 0.30f,
                            (float)bx + 0.30f, (float)bz + 0.30f, shade_color(wire_col, 1.0f, 145), cam_pos, 0.010f);
    } else {
        Vector3 c = {(float)bx, (float)by, (float)bz};
        Vector3 sz = {1.0f, 1.0f, 1.0f};
        draw_part(c, sz);
        if (is_placing && shape == SHAPE_FURNACE) {
            draw_facing_marker(bx, by, bz, rot & 3, shade_color(wire_col, 1.08f, 225), cam_pos);
        }
    }
}

void DrawBlockHighlight(const BlockHighlightParams& p) {
    if (p.ui.is_open) return;

    bool is_valid_tool = false;
    if (p.ui.selected_slot == 0) {
        is_valid_tool = true;
    } else {
        uint8_t held_id = p.ui.slots[p.ui.selected_slot].id;
        if (held_id != AIR && held_id != 254 && p.ui.slots[p.ui.selected_slot].count > 0 && BLOCKS.find(held_id) != BLOCKS.end()) {
            is_valid_tool = true;
        }
    }
    if (!is_valid_tool || !p.ray_hit_valid) return;

    if (!p.pixel_art_pass) BeginMode3D(p.camera);
    rlEnableDepthTest();
    glDepthFunc(GL_LEQUAL);
    rlDisableDepthMask();
    rlDisableBackfaceCulling();
    apply_bh_blend(p.pixel_art_pass);
    rlSetTexture(0);
    rlSetLineWidth(p.pixel_art_pass ? 1.0f : 2.0f);

    if (p.plant_hit && p.plant_hit->hit && p.ui.selected_slot == 0) {
        const auto& ph = *p.plant_hit;
        Vector3 pc = { ph.base.x, ph.base.y + ph.height * 0.5f, ph.base.z };
        Vector3 psz = { ph.half_w * 2.0f, ph.height, ph.half_w * 2.0f };
        Color wire_c = Color{ 215, 245, 195, 210 };
        Color face_c = Color{ 195, 240, 175, 28 };
        draw_flat_box(pc, psz, face_c, p.camera.position, 0.008f);
        draw_box_edges_front(pc, psz, wire_c, p.camera.position, 0.012f);
        draw_footprint_ring(ph.base.x - ph.half_w, ph.base.y + 0.01f, ph.base.z - ph.half_w,
                            ph.base.x + ph.half_w, ph.base.z + ph.half_w, Color{ 225, 250, 205, 170 }, p.camera.position, 0.010f);
        rlDrawRenderBatchActive();
        rlSetTexture(0);
        rlSetLineWidth(1.0f);
        glDepthFunc(GL_LESS);
        rlEnableDepthTest();
        rlEnableDepthMask();
        rlEnableBackfaceCulling();
        if (!p.pixel_art_pass) {
            EndMode3D();
        } else {
            apply_bh_blend(true);
        }
        return;
    }

    Vector3 target_node = (p.ui.selected_slot == 0) ? p.target_solid : p.target_empty;

    int bx = std::floor(target_node.x);
    int by = std::floor(target_node.y);
    int bz = std::floor(target_node.z);

    ToolSlot* active_tool = (p.ui.selected_slot == 0) ? p.ui.get_active_tool() : nullptr;
    bool is_hammer = (active_tool && active_tool->type == TOOL_HAMMER);

    HammerArea h_area;
    if (is_hammer) {
        h_area = get_hammer_area((int)active_tool->tier, p.hit, bx, bz);
    } else {
        h_area = {0, 0, 0, 0, 0};
    }

    int off_min_x = h_area.min_dx - 1;
    int off_max_x = h_area.max_dx + 1;
    int off_min_z = h_area.min_dz - 1;
    int off_max_z = h_area.max_dz + 1;
    int size_x = off_max_x - off_min_x + 1;
    int size_z = off_max_z - off_min_z + 1;
    int size_y = is_hammer ? (h_area.max_h + 3) : 3;

    uint8_t held_b = (p.ui.selected_slot != 0) ? p.ui.slots[p.ui.selected_slot].id : AIR;
    bool is_construction_held = (p.ui.selected_slot != 0 && held_b != AIR && held_b != 254 && BLOCKS.find(held_b) != BLOCKS.end() && BLOCKS.at(held_b).shape != SHAPE_TERRAIN);

    uint8_t target_b = (p.ui.selected_slot == 0) ? p.world.get_block(bx, by, bz) : AIR;
    bool is_construction_targeted = (p.ui.selected_slot == 0 && target_b != AIR && target_b != WATER && BLOCKS.count(target_b) && BLOCKS.at(target_b).shape != SHAPE_TERRAIN);

    if (is_hammer && !is_construction_targeted && p.ui.hammer_mode == 0 && p.hammer_flatten_y >= 0) {
        by = p.hammer_flatten_y;
    }

    uint8_t target_rot = 0;
    if (is_construction_targeted) {
        int cx = std::floor((float)bx / CHUNK_SIZE);
        int cz = std::floor((float)bz / CHUNK_SIZE);
        Chunk* chk = p.world.get_chunk(cx, cz);
        if (chk) {
            int lx = bx - cx * CHUNK_SIZE;
            int lz = bz - cz * CHUNK_SIZE;
            if (lx >= 0 && lx <= CHUNK_SIZE && lz >= 0 && lz <= CHUNK_SIZE && by >= 0 && by < GRID_Y) {
                std::lock_guard<std::mutex> lock(chk->chunk_mutex);
                target_rot = chk->voxels[chk->get_idx(lx, by, lz)].rotation;
            }
        }
    }

    if (is_construction_held) {
        Vector3 forward = Vector3Normalize(Vector3Subtract(p.camera.target, p.camera.position));
        uint8_t place_rot = (std::abs(forward.z) >= std::abs(forward.x))
            ? ((forward.z > 0.0f) ? 2 : 0)
            : ((forward.x > 0.0f) ? 1 : 3);

        auto shape = BLOCKS.at(held_b).shape;
        bool blocked_door = (shape == SHAPE_DOOR && (by + 1 >= GRID_Y || p.world.get_block(bx, by + 1, bz) != AIR));
        bool blocked_bed = false;
        if (held_b == BED) {
            int hdx = 0, hdz = 0;
            bed_head_offset(place_rot, hdx, hdz);
            int hx = bx + hdx, hz = bz + hdz;
            auto cell_free = [&](int cx, int cy, int cz) -> bool {
                if (cy < 1 || cy >= GRID_Y - 1) return false;
                uint8_t cb = p.world.get_block(cx, cy, cz);
                return (cb == AIR || is_fluid_block(cb));
            };
            bool cells_ok = cell_free(bx, by, bz) && cell_free(hx, by, hz);
            bool overlap_p = false;
            auto hits_player = [&](int cx, int cy, int cz) {
                float p_min_x = p.camera.position.x - 0.28f, p_max_x = p.camera.position.x + 0.28f;
                float p_min_z = p.camera.position.z - 0.28f, p_max_z = p.camera.position.z + 0.28f;
                float p_min_y = p.camera.position.y - Config::PLAYER_EYE_HEIGHT;
                float p_max_y = p.camera.position.y + Config::PLAYER_HEAD_OFFSET;
                return (p_max_x > cx - 0.5f && p_min_x < cx + 0.5f &&
                        p_max_y > cy - 0.5f && p_min_y < cy + 0.0625f &&
                        p_max_z > cz - 0.5f && p_min_z < cz + 0.5f);
            };
            overlap_p = hits_player(bx, by, bz) || hits_player(hx, by, hz);
            blocked_bed = !cells_ok || overlap_p;
        }
        bool blocked_place = blocked_door || blocked_bed;

        Color wire_col = blocked_place ? Color{240, 120, 105, 225} : Color{175, 240, 215, 220};
        Color face_col = blocked_place ? Color{235, 105, 90, 46}   : Color{150, 230, 195, 42};

        Vector3 diff = Vector3Subtract(p.target_empty, p.target_solid);
        float manh = std::abs(diff.x) + std::abs(diff.y) + std::abs(diff.z);
        if (manh > 0.5f && manh < 1.5f) {
            draw_cardinal_face_highlight(p.target_solid, diff, Color{205, 248, 228, 36}, p.camera.position, 0.008f);
        }

        draw_construction_guide(shape, bx, by, bz, place_rot, 0.0f, wire_col, face_col, p.hit, p.camera.position, true, p.sun_dir, p.light_intensity, p.pixel_art_pass);
    } else if (is_construction_targeted) {
        float mp = std::clamp(p.mining_progress, 0.0f, 1.0f);
        rlSetLineWidth(p.pixel_art_pass ? 1.0f : (2.0f + mp * 0.8f));
        Color wire_col = Color{ 240, 246, 255, 210 };
        Color face_col = (mp > 0.01f) ? Color{ 255, 255, 255, 0 } : Color{ 235, 245, 255, 16 };

        auto shape = BLOCKS.at(target_b).shape;
        draw_construction_guide(shape, bx, by, bz, target_rot, mp, wire_col, face_col, p.hit, p.camera.position, false, p.sun_dir, p.light_intensity, p.pixel_art_pass);
    } else {
        std::vector<float> d_before(size_x * size_y * size_z, -1.0f);
        for (int dx = off_min_x; dx <= off_max_x; dx++) {
            for (int dz = off_min_z; dz <= off_max_z; dz++) {
                for (int dy = -1; dy <= size_y - 2; dy++) {
                    int idx = (dy + 1) * (size_x * size_z) + (dz - off_min_z) * size_x + (dx - off_min_x);
                    d_before[idx] = p.world.get_density(bx + dx, by + dy, bz + dz);
                }
            }
        }

        std::vector<float> d_after = d_before;

        bool is_mining = (!is_hammer && p.ui.selected_slot == 0);

        const bool density_mode = (is_hammer && p.ui.hammer_mode == 1);
        if (density_mode) {
            // Modo Densidad: mismo pincel que usa World::smooth_terrain_density -> la vista previa es exacta
            hammer_density_brush(d_before, d_after, size_x, size_y, size_z,
                                 h_area.min_dx - off_min_x, h_area.max_dx - off_min_x,
                                 h_area.min_dz - off_min_z, h_area.max_dz - off_min_z,
                                 1, 1 + h_area.max_h);
        } else if (is_hammer) {
            for (int dx = h_area.min_dx; dx <= h_area.max_dx; dx++) {
                for (int dz = h_area.min_dz; dz <= h_area.max_dz; dz++) {
                    for (int dy = 1; dy <= h_area.max_h; dy++) {
                        if (dy + 1 < size_y) {
                            uint8_t b = p.world.get_block(bx + dx, by + dy, bz + dz);
                            if (b != AIR && b != WATER && BLOCKS.count(b)) {
                                const auto& bt = BLOCKS.at(b);
                                if ((bt.shape == SHAPE_TERRAIN || bt.shape == SHAPE_PLANT) &&
                                    (bt.require_tier == 255 || bt.require_tier <= active_tool->tier)) {
                                    int idx = (dy + 1) * (size_x * size_z) + (dz - off_min_z) * size_x + (dx - off_min_x);
                                    d_after[idx] = -1.0f;
                                }
                            } else {
                                int idx = (dy + 1) * (size_x * size_z) + (dz - off_min_z) * size_x + (dx - off_min_x);
                                d_after[idx] = -1.0f;
                            }
                        }
                    }
                    // Base plana en dy = 0 (Y = by + 0.50f)
                    uint8_t b0 = p.world.get_block(bx + dx, by, bz + dz);
                    bool solid_base = (b0 != AIR && b0 != WATER && BLOCKS.count(b0) && BLOCKS.at(b0).shape == SHAPE_TERRAIN);
                    bool fillable_dip = (!solid_base && by > 1 &&
                        (b0 == AIR || (BLOCKS.count(b0) && BLOCKS.at(b0).shape == SHAPE_PLANT)) &&
                        p.world.get_density(bx + dx, by - 1, bz + dz) >= Config::ISO_SURFACE);
                    if (solid_base || fillable_dip) {
                        int idx0 = 1 * (size_x * size_z) + (dz - off_min_z) * size_x + (dx - off_min_x);
                        d_after[idx0] = 1.0f;
                    }
                }
            }
        } else if (is_mining) {
            // Quitar: el bloque pasa a ser aire (-1.0f) en d_after para calcular la cavidad / apertura interior
            d_after[1 * (size_x * size_z) + 1 * size_x + 1] = -1.0f;
        } else {
            // Colocar: el bloque pasa a ser sólido (1.0f)
            d_after[1 * (size_x * size_z) + 1 * size_x + 1] = 1.0f;
        }

        std::vector<Vector3> g_verts, g_norms;
        std::vector<Vector2> g_uvs, g_uvs2;
        std::vector<Color> g_cols;
        std::vector<Vector3> dummy_t_verts, dummy_t_norms;
        std::vector<Vector2> dummy_t_uvs, dummy_t_uvs2;
        std::vector<Color> dummy_t_cols;

        // Al minar bloque individual generamos primero desde d_before para extraer las caras exteriores existentes
        const float* mc_data = is_mining ? d_before.data() : d_after.data();
        mc::generate(nullptr, mc_data, size_x, size_y, size_z, 0.0f, AIR, 
                     g_verts, g_norms, g_uvs, g_uvs2, g_cols,
                     dummy_t_verts, dummy_t_norms, dummy_t_uvs, dummy_t_uvs2, dummy_t_cols);

        // Muestreo trilineal en la cuadrícula previa para comparar densidades matemáticas
        auto sample_density = [&](const std::vector<float>& grid, float sx, float sy, float sz) -> float {
            int ix = std::clamp((int)std::floor(sx), 0, size_x - 2);
            int iy = std::clamp((int)std::floor(sy), 0, size_y - 2);
            int iz = std::clamp((int)std::floor(sz), 0, size_z - 2);
            float fx = sx - (float)ix;
            float fy = sy - (float)iy;
            float fz = sz - (float)iz;

            auto get = [&](int x, int y, int z) -> float {
                return grid[y * (size_x * size_z) + z * size_x + x];
            };

            float d000 = get(ix,   iy,   iz);
            float d100 = get(ix+1, iy,   iz);
            float d010 = get(ix,   iy+1, iz);
            float d110 = get(ix+1, iy+1, iz);
            float d001 = get(ix,   iy,   iz+1);
            float d101 = get(ix+1, iy,   iz+1);
            float d011 = get(ix,   iy+1, iz+1);
            float d111 = get(ix+1, iy+1, iz+1);

            float c00 = d000 * (1.0f - fx) + d100 * fx;
            float c10 = d010 * (1.0f - fx) + d110 * fx;
            float c01 = d001 * (1.0f - fx) + d101 * fx;
            float c11 = d011 * (1.0f - fx) + d111 * fx;
            float c0  = c00  * (1.0f - fz) + c01  * fz;
            float c1  = c10  * (1.0f - fz) + c11  * fz;
            return c0 * (1.0f - fy) + c1 * fy;
        };

        Vector3 origin_world = { (float)bx + (float)off_min_x, (float)by - 1.0f, (float)bz + (float)off_min_z };
        Vector3 cam_local = {
            p.camera.position.x - origin_world.x,
            p.camera.position.y - origin_world.y,
            p.camera.position.z - origin_world.z
        };

        std::vector<Vector3> f_verts;
        std::vector<Vector2> f_uvs;
        std::vector<Vector3> f_outer_verts;
        std::vector<Vector2> f_outer_uvs;
        std::vector<Vector3> f_inner_verts;
        std::vector<Vector2> f_inner_uvs;
        size_t f_outer_count = 0;
        f_verts.reserve(g_verts.size());
        f_uvs.reserve(g_uvs.size());

        if (density_mode) {
            // Malla resultante completa dentro del area: las caras que cambian se rellenan (internas),
            // el resto solo muestra la rejilla de aristas (externas, con descarte de caras traseras)
            float x_min = (float)(h_area.min_dx - off_min_x) - 0.2f;
            float x_max = (float)(h_area.max_dx - off_min_x) + 1.2f;
            float z_min = (float)(h_area.min_dz - off_min_z) - 0.2f;
            float z_max = (float)(h_area.max_dz - off_min_z) + 1.2f;
            std::vector<size_t> changed_idx;
            for (size_t i = 0; i < g_verts.size(); i += 3) {
                Vector3 vc = {
                    (g_verts[i].x + g_verts[i+1].x + g_verts[i+2].x) / 3.0f,
                    (g_verts[i].y + g_verts[i+1].y + g_verts[i+2].y) / 3.0f,
                    (g_verts[i].z + g_verts[i+1].z + g_verts[i+2].z) / 3.0f
                };
                if (vc.x < x_min || vc.x > x_max || vc.z < z_min || vc.z > z_max) continue;
                float old_d = sample_density(d_before, vc.x, vc.y, vc.z);
                if (std::abs(old_d) > 0.02f) {
                    changed_idx.push_back(i);
                } else {
                    for (int k = 0; k < 3; ++k) { f_verts.push_back(g_verts[i+k]); f_uvs.push_back(g_uvs[i+k]); }
                }
            }
            f_outer_count = f_verts.size();
            for (size_t i : changed_idx) {
                for (int k = 0; k < 3; ++k) {
                    f_verts.push_back(g_verts[i+k]);
                    f_uvs.push_back(g_uvs[i+k]);
                    f_inner_verts.push_back(g_verts[i+k]);
                    f_inner_uvs.push_back(g_uvs[i+k]);
                }
            }
        } else if (is_hammer) {
            // Vista previa del volumen rebajado en Aplanar / esculpido en Densidad (centrada sobre los bloques)
            float x_min = (float)(h_area.min_dx - off_min_x) - 0.5f;
            float x_max = (float)(h_area.max_dx - off_min_x) + 0.5f;
            float z_min = (float)(h_area.min_dz - off_min_z) - 0.5f;
            float z_max = (float)(h_area.max_dz - off_min_z) + 0.5f;

            for (size_t i = 0; i < g_verts.size(); i += 3) {
                Vector3 vc = {
                    (g_verts[i].x + g_verts[i+1].x + g_verts[i+2].x) / 3.0f,
                    (g_verts[i].y + g_verts[i+1].y + g_verts[i+2].y) / 3.0f,
                    (g_verts[i].z + g_verts[i+1].z + g_verts[i+2].z) / 3.0f
                };
                if (vc.x >= x_min && vc.x <= x_max && vc.z >= z_min && vc.z <= z_max) {
                    float old_d = sample_density(d_before, vc.x, vc.y, vc.z);
                    if (old_d > 0.03f) {
                        f_verts.push_back(g_verts[i]);
                        f_verts.push_back(g_verts[i+1]);
                        f_verts.push_back(g_verts[i+2]);
                        f_uvs.push_back(g_uvs[i]);
                        f_uvs.push_back(g_uvs[i+1]);
                        f_uvs.push_back(g_uvs[i+2]);

                        f_inner_verts.push_back(g_verts[i]);
                        f_inner_verts.push_back(g_verts[i+1]);
                        f_inner_verts.push_back(g_verts[i+2]);
                        f_inner_uvs.push_back(g_uvs[i]);
                        f_inner_uvs.push_back(g_uvs[i+1]);
                        f_inner_uvs.push_back(g_uvs[i+2]);
                    }
                }
            }
        } else if (is_mining) {
            // Minar bloque individual: extraer la piel exterior real que desaparece al quitar el bloque,
            // colapsar abanicos hacia esquinas lejanas y conservar únicamente caras visibles hacia la cámara
            auto wall_zeros = [](const Vector3& v) -> int {
                int c = 0;
                if (std::abs(v.x) < 0.002f || std::abs(v.x - 2.0f) < 0.002f) c++;
                if (std::abs(v.y) < 0.002f || std::abs(v.y - 2.0f) < 0.002f) c++;
                if (std::abs(v.z) < 0.002f || std::abs(v.z - 2.0f) < 0.002f) c++;
                return c;
            };
            auto center_ones = [](const Vector3& v) -> int {
                int c = 0;
                if (std::abs(v.x - 1.0f) < 0.002f) c++;
                if (std::abs(v.y - 1.0f) < 0.002f) c++;
                if (std::abs(v.z - 1.0f) < 0.002f) c++;
                return c;
            };
            auto is_center_vert = [&](const Vector3& v) -> bool {
                return center_ones(v) >= 2 && wall_zeros(v) == 0;
            };
            auto is_far_corner = [&](const Vector3& v) -> bool {
                return center_ones(v) == 0 && wall_zeros(v) >= 2;
            };
            auto same_pt = [](const Vector3& a, const Vector3& b) -> bool {
                return std::abs(a.x - b.x) < 0.005f &&
                       std::abs(a.y - b.y) < 0.005f &&
                       std::abs(a.z - b.z) < 0.005f;
            };

            struct RawTri {
                Vector3 v[3];
                Vector2 uv[3];
            };
            std::vector<RawTri> raw_outer;
            raw_outer.reserve(32);

            // 1. Recolectar triángulos candidatos que tocan el nodo central
            for (size_t i = 0; i < g_verts.size(); i += 3) {
                if (is_center_vert(g_verts[i]) || is_center_vert(g_verts[i + 1]) || is_center_vert(g_verts[i + 2])) {
                    RawTri t;
                    t.v[0] = g_verts[i];     t.uv[0] = g_uvs[i];
                    t.v[1] = g_verts[i + 1]; t.uv[1] = g_uvs[i + 1];
                    t.v[2] = g_verts[i + 2]; t.uv[2] = g_uvs[i + 2];
                    raw_outer.push_back(t);
                }
            }

            // 2. Colapsar abanicos (2 o 3 triángulos) alrededor de esquinas lejanas C
            std::vector<bool> deleted(raw_outer.size(), false);
            std::vector<Vector3> handled_corners;
            bool collapsed_any = true;
            while (collapsed_any) {
                collapsed_any = false;
                for (size_t i = 0; i < raw_outer.size(); i++) {
                    if (deleted[i]) continue;
                    for (int k = 0; k < 3; k++) {
                        if (deleted[i]) break;
                        Vector3 C = raw_outer[i].v[k];
                        if (!is_far_corner(C)) continue;

                        bool already = false;
                        for (const auto& hc : handled_corners) {
                            if (same_pt(hc, C)) { already = true; break; }
                        }
                        if (already) continue;
                        handled_corners.push_back(C);

                        std::vector<size_t> fan;
                        for (size_t ti = 0; ti < raw_outer.size(); ti++) {
                            if (deleted[ti]) continue;
                            if (same_pt(raw_outer[ti].v[0], C) ||
                                same_pt(raw_outer[ti].v[1], C) ||
                                same_pt(raw_outer[ti].v[2], C)) {
                                fan.push_back(ti);
                            }
                        }
                        if (fan.size() < 2) continue;

                        struct FanVert {
                            Vector3 pos;
                            Vector2 uv;
                            int count;
                            bool is_center;
                        };
                        std::vector<FanVert> fverts;
                        for (size_t ti : fan) {
                            for (int m = 0; m < 3; m++) {
                                const Vector3& pv = raw_outer[ti].v[m];
                                if (same_pt(pv, C)) continue;
                                bool found = false;
                                for (auto& fv : fverts) {
                                    if (same_pt(fv.pos, pv)) {
                                        fv.count++;
                                        found = true;
                                        break;
                                    }
                                }
                                if (!found) {
                                    fverts.push_back({ pv, raw_outer[ti].uv[m], 1, is_center_vert(pv) });
                                }
                            }
                        }

                        int b_count = 0;
                        int b_idx = -1;
                        for (int fi = 0; fi < (int)fverts.size(); fi++) {
                            if (fverts[fi].count == 1 && !fverts[fi].is_center) {
                                b_count++;
                                b_idx = fi;
                            }
                        }
                        if (b_count >= 2 && b_idx >= 0) {
                            Vector3 B = fverts[b_idx].pos;
                            Vector2 uB = fverts[b_idx].uv;
                            for (size_t ti : fan) {
                                bool has_B = false;
                                for (int m = 0; m < 3; m++) {
                                    if (same_pt(raw_outer[ti].v[m], B)) {
                                        has_B = true;
                                        break;
                                    }
                                }
                                if (has_B) {
                                    deleted[ti] = true;
                                } else {
                                    for (int m = 0; m < 3; m++) {
                                        if (same_pt(raw_outer[ti].v[m], C)) {
                                            raw_outer[ti].v[m] = B;
                                            raw_outer[ti].uv[m] = uB;
                                            break;
                                        }
                                    }
                                }
                            }
                            collapsed_any = true;
                        }
                    }
                }
            }

            // 3. Filtrar triángulos visibles desde la cámara (sin caras traseras ni degeneradas)
            for (size_t i = 0; i < raw_outer.size(); i++) {
                if (deleted[i]) continue;
                const Vector3& v0 = raw_outer[i].v[0];
                const Vector3& v1 = raw_outer[i].v[1];
                const Vector3& v2 = raw_outer[i].v[2];

                Vector3 eu = { v1.x - v0.x, v1.y - v0.y, v1.z - v0.z };
                Vector3 ev = { v2.x - v0.x, v2.y - v0.y, v2.z - v0.z };
                Vector3 n = {
                    eu.y * ev.z - eu.z * ev.y,
                    eu.z * ev.x - eu.x * ev.z,
                    eu.x * ev.y - eu.y * ev.x
                };
                float nlen = std::sqrt(n.x * n.x + n.y * n.y + n.z * n.z);
                if (nlen <= 1e-6f) continue;
                n.x /= nlen; n.y /= nlen; n.z /= nlen;

                Vector3 vc = { (v0.x + v1.x + v2.x) / 3.0f, (v0.y + v1.y + v2.y) / 3.0f, (v0.z + v1.z + v2.z) / 3.0f };
                Vector3 to_cam = { cam_local.x - vc.x, cam_local.y - vc.y, cam_local.z - vc.z };
                float clen = std::sqrt(to_cam.x * to_cam.x + to_cam.y * to_cam.y + to_cam.z * to_cam.z);
                if (clen <= 1e-6f) continue;
                Vector3 to_cam_dir = { to_cam.x / clen, to_cam.y / clen, to_cam.z / clen };

                float ndotc = n.x * to_cam_dir.x + n.y * to_cam_dir.y + n.z * to_cam_dir.z;
                if (!(ndotc > -0.15f || (n.y > 0.35f && cam_local.y > vc.y))) continue;

                f_verts.push_back(v0); f_verts.push_back(v1); f_verts.push_back(v2);
                f_uvs.push_back(raw_outer[i].uv[0]);
                f_uvs.push_back(raw_outer[i].uv[1]);
                f_uvs.push_back(raw_outer[i].uv[2]);

                f_outer_verts.push_back(v0); f_outer_verts.push_back(v1); f_outer_verts.push_back(v2);
                f_outer_uvs.push_back(raw_outer[i].uv[0]);
                f_outer_uvs.push_back(raw_outer[i].uv[1]);
                f_outer_uvs.push_back(raw_outer[i].uv[2]);
            }
            f_outer_count = f_verts.size();
        } else {
            // Construcción (colocar bloque individual): solo nuevos vértices creados en el aire (old_d < -0.03)
            for (size_t i = 0; i < g_verts.size(); i += 3) {
                Vector3 vc = {
                    (g_verts[i].x + g_verts[i+1].x + g_verts[i+2].x) / 3.0f,
                    (g_verts[i].y + g_verts[i+1].y + g_verts[i+2].y) / 3.0f,
                    (g_verts[i].z + g_verts[i+1].z + g_verts[i+2].z) / 3.0f
                };
                float dist_sq = (vc.x - 1.0f)*(vc.x - 1.0f) + (vc.y - 1.0f)*(vc.y - 1.0f) + (vc.z - 1.0f)*(vc.z - 1.0f);
                if (dist_sq <= 1.25f * 1.25f) {
                    float old_d = sample_density(d_before, vc.x, vc.y, vc.z);
                    if (old_d < -0.03f) {
                        f_verts.push_back(g_verts[i]);
                        f_verts.push_back(g_verts[i+1]);
                        f_verts.push_back(g_verts[i+2]);
                        f_uvs.push_back(g_uvs[i]);
                        f_uvs.push_back(g_uvs[i+1]);
                        f_uvs.push_back(g_uvs[i+2]);

                        f_inner_verts.push_back(g_verts[i]);
                        f_inner_verts.push_back(g_verts[i+1]);
                        f_inner_verts.push_back(g_verts[i+2]);
                        f_inner_uvs.push_back(g_uvs[i]);
                        f_inner_uvs.push_back(g_uvs[i+1]);
                        f_inner_uvs.push_back(g_uvs[i+2]);
                    }
                }
            }
        }

        float mp = (p.ui.selected_slot == 0) ? std::clamp(p.mining_progress, 0.0f, 1.0f) : 0.0f;

        // Borde perimetral adaptado a la topografía del terreno para el martillo
        auto get_terrain_height_local = [&](float lx, float lz) -> float {
            float best_y = 1.5f;
            float prev_d = sample_density(d_before, lx, 0.5f, lz);
            for (float sy = 0.7f; sy <= (float)size_y - 1.2f; sy += 0.2f) {
                float cur_d = sample_density(d_before, lx, sy, lz);
                if ((prev_d >= 0.0f && cur_d < 0.0f) || (prev_d < 0.0f && cur_d >= 0.0f)) {
                    float denom = prev_d - cur_d;
                    float t = (std::abs(denom) > 1e-4f) ? (prev_d / denom) : 0.5f;
                    return (sy - 0.2f) + t * 0.2f;
                }
                prev_d = cur_d;
            }
            return best_y;
        };

        std::vector<Vector3> hammer_border_pts;
        if (is_hammer) {
            float x_min = (float)(h_area.min_dx - off_min_x) - 0.5f;
            float x_max = (float)(h_area.max_dx - off_min_x) + 0.5f;
            float z_min = (float)(h_area.min_dz - off_min_z) - 0.5f;
            float z_max = (float)(h_area.max_dz - off_min_z) + 0.5f;

            if (density_mode) {
                float step = 0.25f;
                for (float x = x_min; x < x_max; x += step) {
                    hammer_border_pts.push_back({ x, get_terrain_height_local(x, z_min) + 0.03f, z_min });
                }
                hammer_border_pts.push_back({ x_max, get_terrain_height_local(x_max, z_min) + 0.03f, z_min });
                for (float z = z_min; z < z_max; z += step) {
                    hammer_border_pts.push_back({ x_max, get_terrain_height_local(x_max, z) + 0.03f, z });
                }
                hammer_border_pts.push_back({ x_max, get_terrain_height_local(x_max, z_max) + 0.03f, z_max });
                for (float x = x_max; x > x_min; x -= step) {
                    hammer_border_pts.push_back({ x, get_terrain_height_local(x, z_max) + 0.03f, z_max });
                }
                hammer_border_pts.push_back({ x_min, get_terrain_height_local(x_min, z_max) + 0.03f, z_max });
                for (float z = z_max; z > z_min; z -= step) {
                    hammer_border_pts.push_back({ x_min, get_terrain_height_local(x_min, z) + 0.03f, z });
                }
                hammer_border_pts.push_back({ x_min, get_terrain_height_local(x_min, z_min) + 0.03f, z_min });
            }
        }

        // === Extracción de aristas limpias separando contorno exterior vs interior ===
        struct EdgeInfo {
            Vector3 v0;
            Vector3 v1;
            Vector3 n1;
            Vector3 n2;
            int count = 0;
            int outer_count = 0;
            int inner_count = 0;
            Vector3 outer_n1 = {0.0f, 0.0f, 0.0f};
            Vector3 outer_n2 = {0.0f, 0.0f, 0.0f};
        };

        auto point_to_key = [](const Vector3& pt) -> std::tuple<int, int, int> {
            return {
                (int)std::floor(pt.x * 200.0f + 0.5f),
                (int)std::floor(pt.y * 200.0f + 0.5f),
                (int)std::floor(pt.z * 200.0f + 0.5f)
            };
        };

        std::map<std::pair<std::tuple<int, int, int>, std::tuple<int, int, int>>, EdgeInfo> edge_map;

        for (size_t i = 0; i + 2 < f_verts.size(); i += 3) {
            bool is_inner_tri = (i >= f_outer_count);
            Vector3 v0 = f_verts[i];
            Vector3 v1 = f_verts[i + 1];
            Vector3 v2 = f_verts[i + 2];
            Vector3 n = compute_tri_normal(v0, v1, v2);

            Vector3 tri_edges[3][2] = { {v0, v1}, {v1, v2}, {v2, v0} };
            for (int e = 0; e < 3; ++e) {
                auto k1 = point_to_key(tri_edges[e][0]);
                auto k2 = point_to_key(tri_edges[e][1]);
                if (k1 == k2) continue;
                auto edge_key = (k1 < k2) ? std::make_pair(k1, k2) : std::make_pair(k2, k1);

                auto& info = edge_map[edge_key];
                if (info.count == 0) {
                    info.v0 = tri_edges[e][0];
                    info.v1 = tri_edges[e][1];
                    info.n1 = n;
                } else if (info.count == 1) {
                    info.n2 = n;
                }
                if (is_inner_tri) {
                    info.inner_count++;
                } else {
                    if (info.outer_count == 0) info.outer_n1 = n;
                    else if (info.outer_count == 1) info.outer_n2 = n;
                    info.outer_count++;
                }
                info.count++;
            }
        }

        struct StyledEdge {
            Vector3 v0;
            Vector3 v1;
            bool is_outer;
            bool is_seam;
        };
        std::vector<StyledEdge> clean_edges;
        clean_edges.reserve(edge_map.size());

        for (const auto& kv : edge_map) {
            const auto& info = kv.second;
            bool is_outer = (info.outer_count > 0);
            bool is_seam = is_outer ? (info.outer_count == 1) : (info.count == 1);

            if (is_mining && !is_seam) continue;

            if (is_outer) {
                if (!is_mining) {
                    if (info.outer_count >= 2) {
                        float dot = info.outer_n1.x * info.outer_n2.x + info.outer_n1.y * info.outer_n2.y + info.outer_n1.z * info.outer_n2.z;
                        if (dot >= 0.88f) continue;
                    }
                    Vector3 mid_local = {
                        (info.v0.x + info.v1.x) * 0.5f,
                        (info.v0.y + info.v1.y) * 0.5f,
                        (info.v0.z + info.v1.z) * 0.5f
                    };
                    Vector3 to_cam = {
                        cam_local.x - mid_local.x,
                        cam_local.y - mid_local.y,
                        cam_local.z - mid_local.z
                    };
                    float cam_dot1 = info.outer_n1.x * to_cam.x + info.outer_n1.y * to_cam.y + info.outer_n1.z * to_cam.z;
                    float cam_dot2 = (info.outer_count >= 2) ? (info.outer_n2.x * to_cam.x + info.outer_n2.y * to_cam.y + info.outer_n2.z * to_cam.z) : cam_dot1;
                    if (cam_dot1 <= 0.0f && cam_dot2 <= 0.0f) continue;
                }
            } else {
                if (info.count == 2) {
                    float dot = info.n1.x * info.n2.x + info.n1.y * info.n2.y + info.n1.z * info.n2.z;
                    if (dot >= 0.88f) continue;
                }
            }

            clean_edges.push_back({ info.v0, info.v1, is_outer, is_seam });
        }

        rlPushMatrix();
        rlTranslatef(origin_world.x, origin_world.y, origin_world.z);
        rlSetTexture(0);

        auto draw_shaded_tris = [&](const std::vector<Vector3>& tris, Color base_col, float bias, bool front_only) {
            if (tris.empty()) return;
            rlBegin(RL_TRIANGLES);
            for (size_t i = 0; i + 2 < tris.size(); i += 3) {
                Vector3 v0 = tris[i], v1 = tris[i + 1], v2 = tris[i + 2];
                Vector3 n = compute_tri_normal(v0, v1, v2);
                if (front_only) {
                    Vector3 vc = { (v0.x + v1.x + v2.x) / 3.0f, (v0.y + v1.y + v2.y) / 3.0f, (v0.z + v1.z + v2.z) / 3.0f };
                    Vector3 to_cam = { cam_local.x - vc.x, cam_local.y - vc.y, cam_local.z - vc.z };
                    if (n.x * to_cam.x + n.y * to_cam.y + n.z * to_cam.z <= 0.0f) continue;
                }
                float shade = 0.80f + 0.20f * std::clamp(n.y, -1.0f, 1.0f);
                Color tc = shade_color(base_col, shade, base_col.a);
                rlColor4ub(tc.r, tc.g, tc.b, tc.a);
                v0 = bias_pt(v0, cam_local, bias);
                v1 = bias_pt(v1, cam_local, bias);
                v2 = bias_pt(v2, cam_local, bias);
                rlVertex3f(v0.x, v0.y, v0.z);
                rlVertex3f(v1.x, v1.y, v1.z);
                rlVertex3f(v2.x, v2.y, v2.z);
            }
            rlEnd();
        };

        auto draw_edge_group = [&](Color col, float width, float bias, auto pred) {
            rlDrawRenderBatchActive();
            rlSetLineWidth(p.pixel_art_pass ? 1.0f : width);
            rlBegin(RL_LINES);
            rlColor4ub(col.r, col.g, col.b, col.a);
            for (const auto& edge : clean_edges) {
                if (!pred(edge)) continue;
                Vector3 p0 = bias_pt(edge.v0, cam_local, bias);
                Vector3 p1 = bias_pt(edge.v1, cam_local, bias);
                rlVertex3f(p0.x, p0.y, p0.z);
                rlVertex3f(p1.x, p1.y, p1.z);
            }
            rlEnd();
        };

        if (is_hammer) {
            Color surf_col = density_mode
                ? Color{ 115, 210, 248, (unsigned char)(38 + (int)(36.0f * mp)) }
                : Color{ 245, 195, 95,  (unsigned char)(34 + (int)(36.0f * mp)) };
            Color wire_col = density_mode ? Color{ 130, 225, 255, 235 } : Color{ 255, 212, 102, 240 };

            draw_shaded_tris(f_inner_verts, surf_col, 0.007f, false);

            if (density_mode && !hammer_border_pts.empty()) {
                rlDrawRenderBatchActive();
                rlSetLineWidth(p.pixel_art_pass ? 1.0f : (2.6f + mp * 0.8f));
                rlBegin(RL_LINES);
                rlColor4ub(wire_col.r, wire_col.g, wire_col.b, wire_col.a);
                for (size_t i = 0; i + 1 < hammer_border_pts.size(); ++i) {
                    Vector3 p0 = bias_pt(hammer_border_pts[i], cam_local, 0.015f);
                    Vector3 p1 = bias_pt(hammer_border_pts[i + 1], cam_local, 0.015f);
                    rlVertex3f(p0.x, p0.y, p0.z);
                    rlVertex3f(p1.x, p1.y, p1.z);
                }
                rlEnd();
            } else if (!density_mode) {
                // Plano objetivo plano y horizontal en Y = by + 0.50f (local y = 1.50f)
                float x_min = (float)(h_area.min_dx - off_min_x) - 0.5f;
                float x_max = (float)(h_area.max_dx - off_min_x) + 0.5f;
                float z_min = (float)(h_area.min_dz - off_min_z) - 0.5f;
                float z_max = (float)(h_area.max_dz - off_min_z) + 0.5f;
                float py_loc = 1.515f;

                Vector3 q0 = bias_pt({ x_min, py_loc, z_min }, cam_local, 0.008f);
                Vector3 q1 = bias_pt({ x_max, py_loc, z_min }, cam_local, 0.008f);
                Vector3 q2 = bias_pt({ x_max, py_loc, z_max }, cam_local, 0.008f);
                Vector3 q3 = bias_pt({ x_min, py_loc, z_max }, cam_local, 0.008f);

                rlBegin(RL_TRIANGLES);
                    rlColor4ub(255, 205, 90, (unsigned char)(32 + (int)(30.0f * mp)));
                    rlVertex3f(q0.x, q0.y, q0.z); rlVertex3f(q2.x, q2.y, q2.z); rlVertex3f(q1.x, q1.y, q1.z);
                    rlVertex3f(q0.x, q0.y, q0.z); rlVertex3f(q3.x, q3.y, q3.z); rlVertex3f(q2.x, q2.y, q2.z);
                rlEnd();

                auto draw_flat_grid = [&](Color lc, float width) {
                    rlDrawRenderBatchActive();
                    rlSetLineWidth(p.pixel_art_pass ? 1.0f : width);
                    rlBegin(RL_LINES);
                    rlColor4ub(lc.r, lc.g, lc.b, lc.a);
                    rlVertex3f(q0.x, q0.y, q0.z); rlVertex3f(q1.x, q1.y, q1.z);
                    rlVertex3f(q1.x, q1.y, q1.z); rlVertex3f(q2.x, q2.y, q2.z);
                    rlVertex3f(q2.x, q2.y, q2.z); rlVertex3f(q3.x, q3.y, q3.z);
                    rlVertex3f(q3.x, q3.y, q3.z); rlVertex3f(q0.x, q0.y, q0.z);
                    for (float gx_i = x_min + 1.0f; gx_i < x_max - 0.1f; gx_i += 1.0f) {
                        Vector3 a = bias_pt({ gx_i, py_loc, z_min }, cam_local, 0.008f);
                        Vector3 b = bias_pt({ gx_i, py_loc, z_max }, cam_local, 0.008f);
                        rlVertex3f(a.x, a.y, a.z); rlVertex3f(b.x, b.y, b.z);
                    }
                    for (float gz_i = z_min + 1.0f; gz_i < z_max - 0.1f; gz_i += 1.0f) {
                        Vector3 a = bias_pt({ x_min, py_loc, gz_i }, cam_local, 0.008f);
                        Vector3 b = bias_pt({ x_max, py_loc, gz_i }, cam_local, 0.008f);
                        rlVertex3f(a.x, a.y, a.z); rlVertex3f(b.x, b.y, b.z);
                    }
                    rlEnd();
                };

                // Pasada tenue sin depth-test para ver el plano incluso si un montículo lo atraviesa
                rlDrawRenderBatchActive();
                rlDisableDepthTest();
                draw_flat_grid(Color{ 255, 200, 90, 75 }, 1.6f);
                rlDrawRenderBatchActive();
                rlEnableDepthTest();
                draw_flat_grid(wire_col, 2.6f + mp * 0.8f);
            }
        } else if (is_mining) {
            bool active_mine = (mp > 0.01f);
            Color rim_col = active_mine
                ? Color{ 240, 246, 255, static_cast<unsigned char>(190 + static_cast<int>(45.0f * mp)) }
                : Color{ 235, 245, 255, 190 };

            // 1. Selección limpia (apuntando) sin oscurecer el bloque mientras se mina
            rlDrawRenderBatchActive();
            rlDisableDepthTest();
            rlSetTexture(0);
            if (!active_mine) {
                draw_shaded_tris(f_outer_verts, Color{ 255, 255, 255, 14 }, 0.007f, false);
            }
            draw_edge_group(rim_col, active_mine ? (2.1f + mp * 0.6f) : 1.9f, 0.015f, [](const StyledEdge& e) { return e.is_outer && e.is_seam; });

            // 2. Grietas de fractura 3D con mapa de normales + parallax sin oscurecer el bloque
            if (active_mine && !f_outer_verts.empty()) {
                int stage = std::clamp(static_cast<int>(mp * 10.0f), 0, 9);
                Texture2D ctex = get_block_crack_tex(stage);
                CrackShaderState& cs = get_crack_shader();

                rlDrawRenderBatchActive();
                rlDisableDepthTest();
                rlDisableBackfaceCulling();
                apply_bh_blend(p.pixel_art_pass);
                if (cs.ready) {
                    BeginShaderMode(cs.shader);
                    if (cs.sunDirLoc >= 0) SetShaderValue(cs.shader, cs.sunDirLoc, &p.sun_dir, SHADER_UNIFORM_VEC3);
                    if (cs.camPosLoc >= 0) SetShaderValue(cs.shader, cs.camPosLoc, &p.camera.position, SHADER_UNIFORM_VEC3);
                    if (cs.lightLoc >= 0)  SetShaderValue(cs.shader, cs.lightLoc, &p.light_intensity, SHADER_UNIFORM_FLOAT);
                    if (cs.originLoc >= 0) SetShaderValue(cs.shader, cs.originLoc, &origin_world, SHADER_UNIFORM_VEC3);
                }
                rlBegin(RL_TRIANGLES);
                rlSetTexture(ctex.id); // despues de rlBegin: raylib 5.5 (Linux) resetea la textura al cambiar de modo
                rlColor4ub(255, 255, 255, 242);
                for (size_t i = 0; i + 2 < f_outer_verts.size(); i += 3) {
                    const Vector3& a = f_outer_verts[i];
                    const Vector3& b = f_outer_verts[i + 1];
                    const Vector3& c = f_outer_verts[i + 2];
                    Vector3 tri_n = compute_tri_normal(a, b, c);
                    Vector3 vc = { (a.x + b.x + c.x) / 3.0f, (a.y + b.y + c.y) / 3.0f, (a.z + b.z + c.z) / 3.0f };
                    if (Vector3DotProduct(tri_n, Vector3Subtract(cam_local, vc)) <= -0.15f) continue;

                    float ax = std::abs(tri_n.x), ay = std::abs(tri_n.y), az = std::abs(tri_n.z);
                    const Vector3 verts[3] = { a, b, c };
                    for (int k = 0; k < 3; ++k) {
                        float u, tv;
                        if (ay >= ax && ay >= az) {
                            u = (verts[k].x - 1.0f) * 0.55f + 0.5f;
                            tv = (verts[k].z - 1.0f) * 0.55f + 0.5f;
                        } else if (ax >= ay && ax >= az) {
                            u = (verts[k].z - 1.0f) * 0.55f + 0.5f;
                            tv = (1.0f - verts[k].y) * 0.55f + 0.5f;
                        } else {
                            u = (verts[k].x - 1.0f) * 0.55f + 0.5f;
                            tv = (1.0f - verts[k].y) * 0.55f + 0.5f;
                        }
                        Vector3 bp = bias_pt(verts[k], cam_local, 0.013f);
                        rlTexCoord2f(u, tv);
                        rlVertex3f(bp.x, bp.y, bp.z);
                    }
                }
                rlEnd();
                rlDrawRenderBatchActive();
                rlSetTexture(0);
                if (cs.ready) {
                    EndShaderMode();
                    apply_bh_blend(p.pixel_art_pass);
                }
                rlEnableBackfaceCulling();
            }
            rlEnableDepthTest();
        } else {
            // Colocar terreno suave: fantasma volumétrico limpio + anillo brillante donde se une al suelo
            Color ghost_col = Color{ 160, 238, 208, 52 };
            Color seam_col  = Color{ 220, 252, 238, 240 };

            draw_shaded_tris(f_inner_verts, ghost_col, 0.004f, false);
            draw_edge_group(seam_col, 2.3f, 0.014f, [](const StyledEdge& e) { return e.is_seam; });
        }

        rlPopMatrix();
    }

    rlDrawRenderBatchActive();
    rlSetTexture(0);
    rlSetLineWidth(1.0f);
    glDepthFunc(GL_LESS);
    rlEnableDepthTest();
    rlEnableDepthMask();
    rlEnableBackfaceCulling();
    if (!p.pixel_art_pass) {
        EndMode3D();
    } else {
        apply_bh_blend(true);
    }
}
