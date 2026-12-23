#include "gameplay/MobSystem.hpp"

#include "core/AudioManager.hpp"
#include "core/Config.hpp"
#include "data/MobRegistry.hpp"
#include "gameplay/ItemDrop.hpp"
#include "gameplay/ItemModel3D.hpp"
#include "ui/UI.hpp"
#include "world/VoxelLighting.hpp"
#include "world/World.hpp"

#include <raymath.h>
#include <rlgl.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iostream>

namespace {

constexpr int kMaxHostileMobs = 18;
constexpr int kMaxPassiveMobs = 18;
constexpr float kGravity = 26.0f;
constexpr float kArrowGravity = 16.0f;
constexpr float kDeathDuration = 0.85f;
constexpr float kTwoPi = 6.28318530718f;
constexpr float kHalfPi = 1.57079632679f;

inline Vector3 solve_grip_pos(Vector3 grip_target, Vector3 anchor_uv, Vector3 rot_deg, Vector3 scale) {
    Vector3 p = { anchor_uv.x * scale.x, anchor_uv.y * scale.y, anchor_uv.z * scale.z };
    p = Vector3RotateByAxisAngle(p, { 0.0f, 0.0f, 1.0f }, rot_deg.z * DEG2RAD);
    p = Vector3RotateByAxisAngle(p, { 0.0f, 1.0f, 0.0f }, rot_deg.y * DEG2RAD);
    p = Vector3RotateByAxisAngle(p, { 1.0f, 0.0f, 0.0f }, rot_deg.x * DEG2RAD);
    return { grip_target.x - p.x, grip_target.y - p.y, grip_target.z - p.z };
}

inline float angle_wrap_deg(float a) {
    while (a > 180.0f) a -= 360.0f;
    while (a < -180.0f) a += 360.0f;
    return a;
}

inline float lerp_angle_deg(float a, float b, float t) {
    return a + angle_wrap_deg(b - a) * t;
}

void play_mob_hurt_sound(const MobEntity& m, const MobDefinition& def) {
    float pitch = def.base_pitch + static_cast<float>(std::max(0, 3 - m.slime_size)) * def.pitch_per_size_down;
    Vector3 snd_pos = { m.pos.x, m.pos.y + m.height * 0.5f, m.pos.z };
    AudioManager::get().play_at(def.hurt_sound, snd_pos, 0.82f, 22.0f, 0.09f, pitch);
}

void play_mob_death_sound(const MobEntity& m, const MobDefinition& def) {
    float pitch = def.base_pitch + static_cast<float>(std::max(0, 3 - m.slime_size)) * def.pitch_per_size_down;
    Vector3 snd_pos = { m.pos.x, m.pos.y + m.height * 0.5f, m.pos.z };
    AudioManager::get().play_at(def.death_sound, snd_pos, 0.88f, 24.0f, 0.08f, pitch);
}

void begin_mob_death(MobEntity& m, const MobDefinition& def) {
    if (m.is_dying) return;
    m.is_dying = true;
    m.health = 0;
    m.death_timer = 0.0f;
    m.prev_death_timer = 0.0f;
    m.hurt_timer = kDeathDuration;
    m.is_aggro = false;
    m.death_fall_dir = ((m.id & 1) == 0) ? 1.0f : -1.0f;
    play_mob_death_sound(m, def);
}

Texture2D get_mob_fire_tex() {
    static Texture2D tex = {};
    static bool initialized = false;
    if (!initialized) {
        constexpr int W = 16;
        constexpr int FRAMES = 8;
        constexpr int H = W * FRAMES;
        std::vector<Color> pixels(W * H, Color{ 0, 0, 0, 0 });

        for (int f = 0; f < FRAMES; ++f) {
            float phase = (static_cast<float>(f) / static_cast<float>(FRAMES)) * kTwoPi;
            for (int y = 0; y < W; ++y) {
                // ny: 0.0 en la base (y = W-1), 1.0 en la punta superior (y = 0)
                float ny = static_cast<float>(W - 1 - y) / static_cast<float>(W - 1);
                for (int x = 0; x < W; ++x) {
                    float nx = (static_cast<float>(x) + 0.5f) / static_cast<float>(W);
                    // Tres lenguas de fuego animadas tipo pixel-art ascendente
                    float sway1 = std::sin(phase - ny * 4.2f + 0.6f) * 0.08f * ny;
                    float sway2 = std::sin(phase - ny * 5.0f + 2.4f) * 0.09f * ny;
                    float sway3 = std::sin(phase - ny * 4.6f + 4.3f) * 0.08f * ny;

                    float h1 = 0.64f + 0.14f * std::sin(phase + 0.3f);
                    float h2 = 0.88f + 0.10f * std::sin(phase + 2.1f);
                    float h3 = 0.68f + 0.14f * std::sin(phase + 4.2f);

                    auto tongue_heat = [&](float cx, float max_h, float base_w) -> float {
                        if (ny > max_h) return 0.0f;
                        float t = ny / std::max(0.05f, max_h);
                        float half_w = base_w * (1.0f - 0.82f * t * t);
                        float d = std::abs(nx - cx);
                        if (d >= half_w) return 0.0f;
                        return (1.0f - d / half_w) * (1.0f - 0.58f * t);
                    };

                    float heat = std::max({
                        tongue_heat(0.22f + sway1, h1, 0.22f),
                        tongue_heat(0.50f + sway2, h2, 0.28f),
                        tongue_heat(0.78f + sway3, h3, 0.22f)
                    });
                    // Base conectada de fuego en la fila inferior
                    if (ny < 0.26f) {
                        float base_fill = (1.0f - ny / 0.26f) * 0.85f;
                        heat = std::max(heat, base_fill);
                    }

                    if (heat <= 0.12f) continue;

                    Color c;
                    if (heat > 0.72f) {
                        c = { 255, 244, 150, 250 }; // Nucleo amarillo casi blanco
                    } else if (heat > 0.50f) {
                        c = { 255, 198, 42, 245 };  // Dorado vibrante
                    } else if (heat > 0.30f) {
                        c = { 255, 126, 20, 240 };  // Naranja vivo
                    } else {
                        c = { 222, 58, 12, 225 };   // Punta naranja rojiza
                    }
                    pixels[(f * W + y) * W + x] = c;
                }
            }
        }

        Image img = {};
        img.data = pixels.data();
        img.width = W;
        img.height = H;
        img.mipmaps = 1;
        img.format = PIXELFORMAT_UNCOMPRESSED_R8G8B8A8;
        tex = LoadTextureFromImage(img);
        SetTextureFilter(tex, TEXTURE_FILTER_POINT);
        SetTextureWrap(tex, TEXTURE_WRAP_CLAMP);
        initialized = true;
    }
    return tex;
}

Texture2D get_mob_shadow_tex() {
    static Texture2D tex = {};
    static bool initialized = false;
    if (!initialized) {
        constexpr int S = 64;
        std::vector<Color> pixels(S * S, Color{ 0, 0, 0, 0 });
        for (int y = 0; y < S; ++y) {
            for (int x = 0; x < S; ++x) {
                float dx = (static_cast<float>(x) + 0.5f) / 32.0f - 1.0f;
                float dy = (static_cast<float>(y) + 0.5f) / 32.0f - 1.0f;
                float r = std::hypot(dx, dy);
                if (r < 0.96f) {
                    float falloff = std::pow(std::max(0.0f, 1.0f - r * r), 1.35f);
                    unsigned char a = static_cast<unsigned char>(std::clamp(falloff * 168.0f, 0.0f, 168.0f));
                    pixels[y * S + x] = Color{ 14, 18, 28, a };
                }
            }
        }
        Image img = {};
        img.data = pixels.data();
        img.width = S;
        img.height = S;
        img.mipmaps = 1;
        img.format = PIXELFORMAT_UNCOMPRESSED_R8G8B8A8;
        tex = LoadTextureFromImage(img);
        SetTextureFilter(tex, TEXTURE_FILTER_BILINEAR);
        SetTextureWrap(tex, TEXTURE_WRAP_CLAMP);
        initialized = true;
    }
    return tex;
}

Texture2D get_mob_shadow_tex_pixelart() {
    static Texture2D tex = {};
    static bool initialized = false;
    if (!initialized) {
        constexpr int S = 64;
        std::vector<Color> pixels(S * S, Color{ 0, 0, 0, 0 });
        for (int y = 0; y < S; ++y) {
            for (int x = 0; x < S; ++x) {
                float dx = (static_cast<float>(x) + 0.5f) / 32.0f - 1.0f;
                float dy = (static_cast<float>(y) + 0.5f) / 32.0f - 1.0f;
                float r = std::hypot(dx, dy);
                if (r <= 0.68f) {
                    pixels[y * S + x] = Color{ 14, 18, 28, 138 };
                } else if (r <= 0.94f) {
                    pixels[y * S + x] = Color{ 14, 18, 28, 68 };
                }
            }
        }
        Image img = {};
        img.data = pixels.data();
        img.width = S;
        img.height = S;
        img.mipmaps = 1;
        img.format = PIXELFORMAT_UNCOMPRESSED_R8G8B8A8;
        tex = LoadTextureFromImage(img);
        SetTextureFilter(tex, TEXTURE_FILTER_BILINEAR);
        SetTextureWrap(tex, TEXTURE_WRAP_CLAMP);
        initialized = true;
    }
    return tex;
}

void draw_mob_fire_planes(const MobEntity& m, float time_sec) {
    constexpr int FRAMES = 8;
    float w = std::max(0.38f, m.half_width * 1.25f);
    float h = std::max(1.05f, m.height * 0.94f);
    float y0 = 0.02f;
    float y1 = h;
    float top_in = w * 0.22f; // Inclinación leve hacia adentro como el fuego de entidades en Minecraft

    int base_frame = static_cast<int>(time_sec * 13.0f + static_cast<float>(m.id) * 3.0f) % FRAMES;

    auto emit_quad = [&](Vector3 b0, Vector3 b1, Vector3 t1, Vector3 t0, int frame_off, unsigned char alpha) {
        int f = (base_frame + frame_off) % FRAMES;
        float v0 = static_cast<float>(f) / static_cast<float>(FRAMES);
        float v1 = static_cast<float>(f + 1) / static_cast<float>(FRAMES);
        rlBegin(RL_QUADS);
        rlColor4ub(255, 255, 255, alpha);
        rlTexCoord2f(0.0f, v1); rlVertex3f(b0.x, b0.y, b0.z);
        rlTexCoord2f(1.0f, v1); rlVertex3f(b1.x, b1.y, b1.z);
        rlTexCoord2f(1.0f, v0); rlVertex3f(t1.x, t1.y, t1.z);
        rlTexCoord2f(0.0f, v0); rlVertex3f(t0.x, t0.y, t0.z);
        rlEnd();
    };

    // Dos planos cruzados interiores + cuatro planos perimetrales ligeramente inclinados
    float d = w * 0.85f;
    emit_quad({ -d, y0, -d }, {  d, y0,  d }, {  d * 0.9f, y1,  d * 0.9f }, { -d * 0.9f, y1, -d * 0.9f }, 0, 235);
    emit_quad({ -d, y0,  d }, {  d, y0, -d }, {  d * 0.9f, y1, -d * 0.9f }, { -d * 0.9f, y1,  d * 0.9f }, 3, 235);

    emit_quad({ -w, y0,  w }, {  w, y0,  w }, {  w - top_in, y1,  w - top_in }, { -w + top_in, y1,  w - top_in }, 1, 245);
    emit_quad({  w, y0, -w }, { -w, y0, -w }, { -w + top_in, y1, -w + top_in }, {  w - top_in, y1, -w + top_in }, 4, 245);
    emit_quad({  w, y0,  w }, {  w, y0, -w }, {  w - top_in, y1, -w + top_in }, {  w - top_in, y1,  w - top_in }, 2, 245);
    emit_quad({ -w, y0, -w }, { -w, y0,  w }, { -w + top_in, y1,  w - top_in }, { -w + top_in, y1, -w + top_in }, 5, 245);
}

void apply_definition_stats(MobEntity& m, const MobDefinition& def, int size_override, bool reset_health) {
    m.type_id = def.id;
    if (!def.size_variants.empty()) {
        int want_size = (size_override > 0) ? size_override : def.size_variants.front().size;
        const MobSizeVariant* sv = def.find_variant(want_size);
        if (!sv) sv = &def.size_variants.front();
        m.slime_size = sv->size;
        m.max_health = sv->health;
        m.half_width = sv->half_width;
        m.height = sv->height;
    } else {
        m.slime_size = 1;
        m.max_health = def.health;
        m.half_width = def.half_width;
        m.height = def.height;
    }
    if (reset_health) {
        m.health = m.max_health;
    } else {
        m.health = std::clamp(m.health, 1, m.max_health);
    }
}

// =========================================================================
// Primitivas low-poly organicas (flat-shaded por normal geometrica + UVs)
// =========================================================================
inline Color shade_face_color(Color base, float light, Vector3 p0, Vector3 p1, Vector3 p2, float hurt_mix, unsigned char alpha_override) {
    Vector3 e1 = Vector3Subtract(p1, p0);
    Vector3 e2 = Vector3Subtract(p2, p0);
    Vector3 n = Vector3CrossProduct(e1, e2);
    float len = Vector3Length(n);
    if (len > 1e-6f) {
        n.x /= len;
        n.y /= len;
        n.z /= len;
    } else {
        n = { 0.0f, 1.0f, 0.0f };
    }
    float sun_dot = std::max(0.0f, n.x * 0.42f + n.y * 0.78f + n.z * 0.46f);
    float td = (sun_dot > 0.55f) ? 1.0f : ((sun_dot > 0.16f) ? 0.55f : 0.0f);
    float th = (n.y > 0.35f) ? 0.85f : ((n.y > -0.25f) ? 0.50f : 0.15f);
    float mul = std::clamp(0.54f + 0.22f * th + 0.38f * td, 0.46f, 1.12f) * light;
    float tr = 1.0f, tg = 1.0f, tb = 1.0f;
    if (td > 0.7f)      { tr = 1.05f; tg = 1.02f; tb = 0.94f; }
    else if (td < 0.2f) { tr = 0.86f; tg = 0.92f; tb = 1.08f; }

    float r = static_cast<float>(base.r) * mul * tr;
    float g = static_cast<float>(base.g) * mul * tg;
    float b = static_cast<float>(base.b) * mul * tb;
    if (hurt_mix > 1.0f) {
        float w = std::clamp(hurt_mix - 1.0f, 0.0f, 1.0f);
        r = r + (255.0f - r) * w;
        g = g + (255.0f - g) * w;
        b = b + (255.0f - b) * w;
    } else if (hurt_mix > 0.0f) {
        r = r + (245.0f - r) * hurt_mix;
        g = g + (75.0f - g) * hurt_mix;
        b = b + (75.0f - b) * hurt_mix;
    }
    return Color{
        static_cast<unsigned char>(std::clamp(static_cast<int>(r), 0, 255)),
        static_cast<unsigned char>(std::clamp(static_cast<int>(g), 0, 255)),
        static_cast<unsigned char>(std::clamp(static_cast<int>(b), 0, 255)),
        alpha_override
    };
}

inline void emit_tri_uv(Vector3 p0, Vector2 uv0, Vector3 p1, Vector2 uv1, Vector3 p2, Vector2 uv2,
                        Color col, float light, float hurt_mix, unsigned char alpha) {
    Color c = shade_face_color(col, light, p0, p1, p2, hurt_mix, alpha);
    rlColor4ub(c.r, c.g, c.b, c.a);
    rlTexCoord2f(uv0.x, uv0.y); rlVertex3f(p0.x, p0.y, p0.z);
    rlTexCoord2f(uv1.x, uv1.y); rlVertex3f(p1.x, p1.y, p1.z);
    rlTexCoord2f(uv2.x, uv2.y); rlVertex3f(p2.x, p2.y, p2.z);
}

inline void emit_quad_tris_uv(Vector3 p0, Vector2 uv0, Vector3 p1, Vector2 uv1,
                              Vector3 p2, Vector2 uv2, Vector3 p3, Vector2 uv3,
                              Color col, float light, float hurt_mix, unsigned char alpha) {
    emit_tri_uv(p0, uv0, p1, uv1, p2, uv2, col, light, hurt_mix, alpha);
    emit_tri_uv(p0, uv0, p2, uv2, p3, uv3, col, light, hurt_mix, alpha);
}

inline Vector2 map_part_uv(float u, float v_bot_to_top, Vector2 uv_min, Vector2 uv_max) {
    // v=0 (base/sur) -> uv_max.y, v=1 (cima/norte) -> uv_min.y para que la parte superior del PNG quede arriba
    return {
        uv_min.x + (uv_max.x - uv_min.x) * u,
        uv_max.y + (uv_min.y - uv_max.y) * v_bot_to_top
    };
}

void draw_faceted_ellipsoid(Vector3 center, float rx, float ry, float rz, int rings, int segs,
                            Color col, float light, float hurt_mix, unsigned char alpha,
                            Vector2 uv_min, Vector2 uv_max) {
    rlBegin(RL_TRIANGLES);
    for (int r = 0; r < rings; ++r) {
        float v0 = static_cast<float>(r) / static_cast<float>(rings);
        float v1 = static_cast<float>(r + 1) / static_cast<float>(rings);
        float phi0 = -kHalfPi + v0 * 3.14159265f;
        float phi1 = -kHalfPi + v1 * 3.14159265f;
        float y0 = center.y + ry * std::sin(phi0);
        float y1 = center.y + ry * std::sin(phi1);
        float c0 = std::cos(phi0);
        float c1 = std::cos(phi1);

        for (int s = 0; s < segs; ++s) {
            float u0 = static_cast<float>(s) / static_cast<float>(segs);
            float u1 = static_cast<float>(s + 1) / static_cast<float>(segs);
            float th0 = u0 * kTwoPi;
            float th1 = u1 * kTwoPi;

            Vector3 p00 = { center.x + rx * c0 * std::cos(th0), y0, center.z + rz * c0 * std::sin(th0) };
            Vector3 p01 = { center.x + rx * c0 * std::cos(th1), y0, center.z + rz * c0 * std::sin(th1) };
            Vector3 p10 = { center.x + rx * c1 * std::cos(th0), y1, center.z + rz * c1 * std::sin(th0) };
            Vector3 p11 = { center.x + rx * c1 * std::cos(th1), y1, center.z + rz * c1 * std::sin(th1) };

            Vector2 t00 = map_part_uv(u0, v0, uv_min, uv_max);
            Vector2 t01 = map_part_uv(u1, v0, uv_min, uv_max);
            Vector2 t10 = map_part_uv(u0, v1, uv_min, uv_max);
            Vector2 t11 = map_part_uv(u1, v1, uv_min, uv_max);

            if (r == 0) {
                emit_tri_uv(p00, t00, p10, t10, p11, t11, col, light, hurt_mix, alpha);
            } else if (r == rings - 1) {
                emit_tri_uv(p00, t00, p10, t10, p01, t01, col, light, hurt_mix, alpha);
            } else {
                emit_quad_tris_uv(p00, t00, p10, t10, p11, t11, p01, t01, col, light, hurt_mix, alpha);
            }
        }
    }
    rlEnd();
}

void draw_faceted_dome(Vector3 base_center, float rx, float ry, float rz, int rings, int segs,
                       Color col, float light, float hurt_mix, unsigned char alpha,
                       Vector2 uv_min, Vector2 uv_max) {
    rlBegin(RL_TRIANGLES);
    Vector3 base_mid = base_center;
    Vector2 t_bot_mid = map_part_uv(0.5f, 0.0f, uv_min, uv_max);
    for (int r = 0; r < rings; ++r) {
        float v0 = static_cast<float>(r) / static_cast<float>(rings);
        float v1 = static_cast<float>(r + 1) / static_cast<float>(rings);
        float phi0 = v0 * kHalfPi;
        float phi1 = v1 * kHalfPi;
        float y0 = base_center.y + ry * std::sin(phi0);
        float y1 = base_center.y + ry * std::sin(phi1);
        float c0 = std::cos(phi0);
        float c1 = std::cos(phi1);

        for (int s = 0; s < segs; ++s) {
            float u0 = static_cast<float>(s) / static_cast<float>(segs);
            float u1 = static_cast<float>(s + 1) / static_cast<float>(segs);
            float th0 = u0 * kTwoPi;
            float th1 = u1 * kTwoPi;

            Vector3 p00 = { base_center.x + rx * c0 * std::cos(th0), y0, base_center.z + rz * c0 * std::sin(th0) };
            Vector3 p01 = { base_center.x + rx * c0 * std::cos(th1), y0, base_center.z + rz * c0 * std::sin(th1) };
            Vector3 p10 = { base_center.x + rx * c1 * std::cos(th0), y1, base_center.z + rz * c1 * std::sin(th0) };
            Vector3 p11 = { base_center.x + rx * c1 * std::cos(th1), y1, base_center.z + rz * c1 * std::sin(th1) };

            Vector2 t00 = map_part_uv(u0, v0, uv_min, uv_max);
            Vector2 t01 = map_part_uv(u1, v0, uv_min, uv_max);
            Vector2 t10 = map_part_uv(u0, v1, uv_min, uv_max);
            Vector2 t11 = map_part_uv(u1, v1, uv_min, uv_max);

            if (r == 0) {
                emit_tri_uv(base_mid, t_bot_mid, p00, t00, p01, t01, col, light, hurt_mix, alpha);
            }
            if (r == rings - 1) {
                emit_tri_uv(p00, t00, p10, t10, p01, t01, col, light, hurt_mix, alpha);
            } else {
                emit_quad_tris_uv(p00, t00, p10, t10, p11, t11, p01, t01, col, light, hurt_mix, alpha);
            }
        }
    }
    rlEnd();
}

void draw_faceted_taper(Vector3 base, Vector3 top, float rx_bot, float rz_bot, float rx_top, float rz_top, int segs,
                        Color col, float light, float hurt_mix, unsigned char alpha,
                        Vector2 uv_min, Vector2 uv_max) {
    Vector3 axis = Vector3Subtract(top, base);
    float axis_len = Vector3Length(axis);
    if (axis_len < 1e-5f) return;
    Vector3 up = Vector3Scale(axis, 1.0f / axis_len);
    Vector3 ref = (std::abs(up.y) < 0.92f) ? Vector3{ 0.0f, 1.0f, 0.0f } : Vector3{ 0.0f, 0.0f, 1.0f };
    Vector3 side = Vector3Normalize(Vector3CrossProduct(up, ref));
    Vector3 fwd = Vector3Normalize(Vector3CrossProduct(up, side));

    Vector2 t_bot_c = map_part_uv(0.5f, 0.0f, uv_min, uv_max);
    Vector2 t_top_c = map_part_uv(0.5f, 1.0f, uv_min, uv_max);
    rlBegin(RL_TRIANGLES);
    for (int s = 0; s < segs; ++s) {
        float u0 = static_cast<float>(s) / static_cast<float>(segs);
        float u1 = static_cast<float>(s + 1) / static_cast<float>(segs);
        float th0 = u0 * kTwoPi;
        float th1 = u1 * kTwoPi;
        float c0 = std::cos(th0), s0 = std::sin(th0);
        float c1 = std::cos(th1), s1 = std::sin(th1);

        Vector3 b0 = Vector3Add(base, Vector3Add(Vector3Scale(side, rx_bot * c0), Vector3Scale(fwd, rz_bot * s0)));
        Vector3 b1 = Vector3Add(base, Vector3Add(Vector3Scale(side, rx_bot * c1), Vector3Scale(fwd, rz_bot * s1)));
        Vector3 t0 = Vector3Add(top,  Vector3Add(Vector3Scale(side, rx_top * c0), Vector3Scale(fwd, rz_top * s0)));
        Vector3 t1 = Vector3Add(top,  Vector3Add(Vector3Scale(side, rx_top * c1), Vector3Scale(fwd, rz_top * s1)));

        Vector2 tb0 = map_part_uv(u0, 0.0f, uv_min, uv_max);
        Vector2 tb1 = map_part_uv(u1, 0.0f, uv_min, uv_max);
        Vector2 tt0 = map_part_uv(u0, 1.0f, uv_min, uv_max);
        Vector2 tt1 = map_part_uv(u1, 1.0f, uv_min, uv_max);

        emit_quad_tris_uv(b0, tb0, b1, tb1, t1, tt1, t0, tt0, col, light, hurt_mix, alpha);
        emit_tri_uv(base, t_bot_c, b1, tb1, b0, tb0, col, light, hurt_mix, alpha);
        emit_tri_uv(top,  t_top_c, t0, tt0, t1, tt1, col, light, hurt_mix, alpha);
    }
    rlEnd();
}

void draw_faceted_cone(Vector3 base, Vector3 tip, float radius, int segs,
                       Color col, float light, float hurt_mix, unsigned char alpha,
                       Vector2 uv_min, Vector2 uv_max) {
    Vector3 axis = Vector3Subtract(tip, base);
    float axis_len = Vector3Length(axis);
    if (axis_len < 1e-5f) return;
    Vector3 up = Vector3Scale(axis, 1.0f / axis_len);
    Vector3 ref = (std::abs(up.y) < 0.92f) ? Vector3{ 0.0f, 1.0f, 0.0f } : Vector3{ 0.0f, 0.0f, 1.0f };
    Vector3 side = Vector3Normalize(Vector3CrossProduct(up, ref));
    Vector3 fwd = Vector3Normalize(Vector3CrossProduct(up, side));

    Vector2 t_bot_c = map_part_uv(0.5f, 0.0f, uv_min, uv_max);
    Vector2 t_tip   = map_part_uv(0.5f, 1.0f, uv_min, uv_max);
    rlBegin(RL_TRIANGLES);
    for (int s = 0; s < segs; ++s) {
        float u0 = static_cast<float>(s) / static_cast<float>(segs);
        float u1 = static_cast<float>(s + 1) / static_cast<float>(segs);
        float th0 = u0 * kTwoPi;
        float th1 = u1 * kTwoPi;
        Vector3 b0 = Vector3Add(base, Vector3Add(Vector3Scale(side, radius * std::cos(th0)), Vector3Scale(fwd, radius * std::sin(th0))));
        Vector3 b1 = Vector3Add(base, Vector3Add(Vector3Scale(side, radius * std::cos(th1)), Vector3Scale(fwd, radius * std::sin(th1))));
        Vector2 tb0 = map_part_uv(u0, 0.0f, uv_min, uv_max);
        Vector2 tb1 = map_part_uv(u1, 0.0f, uv_min, uv_max);
        emit_tri_uv(b0, tb0, b1, tb1, tip, t_tip, col, light, hurt_mix, alpha);
        emit_tri_uv(base, t_bot_c, b1, tb1, b0, tb0, col, light, hurt_mix, alpha);
    }
    rlEnd();
}

void draw_quadruped_leg(Vector3 hip, float length, float r_top, float r_bot, float hoof_h,
                        float swing_deg, Color leg_col, Color hoof_col, float light, float hurt_mix,
                        Vector2 uv_min, Vector2 uv_max) {
    rlPushMatrix();
        rlTranslatef(hip.x, hip.y, hip.z);
        rlRotatef(swing_deg, 1.0f, 0.0f, 0.0f);
        float upper_len = std::max(0.08f, length - hoof_h);
        draw_faceted_taper({ 0.0f, 0.0f, 0.0f }, { 0.0f, -upper_len, 0.0f }, r_top, r_top, r_bot, r_bot, 6, leg_col, light, hurt_mix, 255, uv_min, uv_max);
        if (hoof_h > 0.01f) {
            draw_faceted_taper({ 0.0f, -upper_len, 0.0f }, { 0.0f, -length, 0.0f }, r_bot * 1.05f, r_bot * 1.15f, r_bot * 1.15f, r_bot * 1.25f, 6, hoof_col, light, hurt_mix, 255, uv_min, uv_max);
        }
    rlPopMatrix();
}

void render_model_group(const MobEntity& m,
                        const MobDefinition& def,
                        const MobModelGroup& grp,
                        float light,
                        float hurt_mix) {
    if (grp.anim == MobAnimType::BURN_ONLY && m.burn_timer <= 0.0f) return;

    float rot_x = grp.base_rot_x;
    float rot_z = grp.base_rot_z;
    float swing_deg = 0.0f;
    float graze = 0.0f;

    if (!m.is_dying) {
        if (grp.anim == MobAnimType::BIPED_LEG) {
            rot_x += std::sin(m.walk_phase) * grp.amp * grp.phase_sign;
        } else if (grp.anim == MobAnimType::BIPED_ARM) {
            rot_x += std::cos(m.walk_phase * 0.5f) * grp.amp * grp.phase_sign;
        } else if (grp.anim == MobAnimType::QUAD_LEG) {
            swing_deg = std::sin(m.walk_phase) * grp.amp * grp.phase_sign;
        } else if (grp.anim == MobAnimType::GRAZE_HEAD) {
            graze = m.wander_paused
                ? (std::sin(m.head_bob_phase) * grp.pause_amp + grp.pause_bias)
                : (std::sin(m.walk_phase) * grp.walk_amp);
        }
    }

    const float scale_k = def.scale_by_half_width ? m.half_width : 1.0f;
    const bool has_pivot = (grp.anim == MobAnimType::BIPED_LEG || grp.anim == MobAnimType::BIPED_ARM);
    const float time_sec = static_cast<float>(GetTime());

    if (has_pivot) {
        rlPushMatrix();
        rlTranslatef(grp.pivot.x * scale_k, grp.pivot.y * scale_k, grp.pivot.z * scale_k);
        if (std::abs(rot_z) > 0.01f) rlRotatef(rot_z, 0.0f, 0.0f, 1.0f);
        if (std::abs(rot_x) > 0.01f) rlRotatef(rot_x, 1.0f, 0.0f, 0.0f);
    }

    for (const auto& part : grp.parts) {
        Vector3 p0 = Vector3Scale(part.p0, scale_k);
        Vector3 p1 = Vector3Scale(part.p1, scale_k);
        Vector3 rad = Vector3Scale(part.radii, scale_k);
        Vector2 rt = { part.r_top.x * scale_k, part.r_top.y * scale_k };
        float ext = part.extra * scale_k;

        if (grp.anim == MobAnimType::GRAZE_HEAD) {
            p0.y += graze * part.p0_graze_y;
            p1.y += graze * part.p1_graze_y;
        }
        if (part.tip_flicker_y != 0.0f) {
            p1.y += std::sin(time_sec * 18.0f + static_cast<float>(m.id)) * part.tip_flicker_y;
        }

        float p_light = part.emissive ? 1.0f : light;
        float p_hurt = part.no_hurt_tint ? 0.0f : hurt_mix;
        Color col = part.resolved_color;
        Color col2 = part.resolved_secondary_color;

        switch (part.type) {
            case MobPrimType::ELLIPSOID:
                draw_faceted_ellipsoid(p0, rad.x, rad.y, rad.z, part.rings, part.segs, col, p_light, p_hurt, part.alpha, part.uv_min, part.uv_max);
                break;
            case MobPrimType::DOME:
                draw_faceted_dome(p0, rad.x, rad.y, rad.z, part.rings, part.segs, col, p_light, p_hurt, part.alpha, part.uv_min, part.uv_max);
                break;
            case MobPrimType::TAPER:
                draw_faceted_taper(p0, p1, rad.x, rad.y, rt.x, rt.y, part.segs, col, p_light, p_hurt, part.alpha, part.uv_min, part.uv_max);
                break;
            case MobPrimType::CONE:
                draw_faceted_cone(p0, p1, ext, part.segs, col, p_light, p_hurt, part.alpha, part.uv_min, part.uv_max);
                break;
            case MobPrimType::QUAD_LEG:
                draw_quadruped_leg(p0, rad.x, rt.x, rt.y, ext, swing_deg, col, col2, p_light, p_hurt, part.uv_min, part.uv_max);
                break;
        }
    }

    if (has_pivot) {
        rlPopMatrix();
    }
}

void render_articulated_node(const MobEntity& m,
                             const MobDefinition& def,
                             const ArticulatedModel& model,
                             const std::string& parent_name,
                             bool translucent_pass,
                             float light,
                             float hurt_mix,
                             float scale_k,
                             bool has_neck,
                             float partial_ticks) {
    const float skel_draw = (def.ranged_attack && !m.is_dying)
        ? std::clamp(m.prev_ranged_charge + (m.ranged_charge - m.prev_ranged_charge) * partial_ticks, 0.0f, 1.0f)
        : 0.0f;
    const float aim_k = (def.ranged_attack && !m.is_dying)
        ? (m.is_aggro ? ((skel_draw > 0.01f) ? 1.0f : 0.72f) : 0.15f)
        : 0.0f;

    for (const auto& part : model.parts) {
        if (part.parent != parent_name) continue;

        float anim_rx = 0.0f;
        float anim_ry = 0.0f;
        float anim_rz = 0.0f;

        if (!m.is_dying) {
            if (part.name == "leg_left") {
                anim_rx = std::sin(m.walk_phase) * 32.0f;
            } else if (part.name == "leg_right") {
                anim_rx = -std::sin(m.walk_phase) * 32.0f;
            } else if (part.name == "arm_left") {
                if (def.ranged_attack) {
                    anim_rx = -24.0f * aim_k - std::cos(m.walk_phase * 0.5f) * 3.0f;
                    anim_ry = -26.0f * aim_k - skel_draw * 10.0f;
                } else {
                    anim_rx = -std::cos(m.walk_phase * 0.5f) * 7.5f;
                }
            } else if (part.name == "arm_right") {
                if (def.ranged_attack) {
                    anim_rx = -20.0f * aim_k + std::cos(m.walk_phase * 0.5f) * 3.0f;
                    anim_ry = 12.0f * aim_k;
                } else {
                    anim_rx = std::cos(m.walk_phase * 0.5f) * 7.5f;
                }
            } else if (part.name == "leg_fr" || part.name == "leg_bl") {
                anim_rx = std::sin(m.walk_phase) * 24.0f;
            } else if (part.name == "leg_fl" || part.name == "leg_br") {
                anim_rx = -std::sin(m.walk_phase) * 24.0f;
            } else if (part.name == "neck") {
                float graze = m.wander_paused
                    ? (18.0f + std::sin(m.head_bob_phase) * 5.5f)
                    : (std::sin(m.walk_phase) * 4.5f);
                anim_rx = graze;
            } else if (part.name == "head") {
                if (def.can_graze_pause) {
                    float graze = m.wander_paused
                        ? (20.0f + std::sin(m.head_bob_phase) * 6.0f)
                        : (std::sin(m.walk_phase) * 4.0f);
                    anim_rx = has_neck ? (graze * 0.45f) : graze;
                } else {
                    anim_ry = std::sin(m.walk_phase * 0.45f) * 4.5f;
                }
            }
        }

        rlPushMatrix();
        rlTranslatef(part.pivot.x * scale_k, part.pivot.y * scale_k, part.pivot.z * scale_k);
        float ry = part.base_rot_deg.y + anim_ry;
        float rx = part.base_rot_deg.x + anim_rx;
        float rz = part.base_rot_deg.z + anim_rz;
        if (std::abs(ry) > 0.01f) rlRotatef(ry, 0.0f, 1.0f, 0.0f);
        if (std::abs(rx) > 0.01f) rlRotatef(rx, 1.0f, 0.0f, 0.0f);
        if (std::abs(rz) > 0.01f) rlRotatef(rz, 0.0f, 0.0f, 1.0f);

        if (part.translucent == translucent_pass && !part.tris.empty()) {
            ArticulatedMeshLoader::draw_part(part, light, hurt_mix, scale_k);
        }

        if (!translucent_pass && def.ranged_attack && !m.is_dying && part.name == "arm_right") {
            rlPushMatrix();
                rlTranslatef(0.0f, -0.52f * scale_k, 0.025f * scale_k);
                rlRotatef(-part.base_rot_deg.z, 0.0f, 0.0f, 1.0f);
                Vector3 b_rot = { 90.0f, -90.0f, -45.0f };
                float bs = 0.62f * scale_k;
                Vector3 b_sc = { bs, bs, bs };
                Vector3 b_pos = solve_grip_pos({ 0.0f, 0.0f, 0.0f }, { 0.68f, 0.65f, 0.0f }, b_rot, b_sc);
                unsigned char uc = static_cast<unsigned char>(std::clamp(static_cast<int>(light * 255.0f), 0, 255));
                float r_tint = 1.0f - std::clamp(hurt_mix, 0.0f, 1.0f) * 0.55f;
                Color b_tint = {
                    uc,
                    static_cast<unsigned char>(uc * r_tint),
                    static_cast<unsigned char>(uc * r_tint),
                    255
                };
                ItemModel3D::get().draw_bow(skel_draw, b_pos, b_rot, b_sc, b_tint);
            rlPopMatrix();
            rlSetTexture(0);
        }

        render_articulated_node(m, def, model, part.name, translucent_pass, light, hurt_mix, scale_k, has_neck, partial_ticks);
        rlPopMatrix();
    }
}

void render_articulated_mob(const MobEntity& m,
                            const MobDefinition& def,
                            bool translucent_pass,
                            float light,
                            float hurt_mix,
                            float partial_ticks) {
    if (!def.mesh_model) return;
    const float scale_k = def.scale_by_half_width ? m.half_width : 1.0f;
    const bool has_neck = (def.mesh_model->find_part("neck") != nullptr);
    render_articulated_node(m, def, *def.mesh_model, "root", translucent_pass, light, hurt_mix, scale_k, has_neck, partial_ticks);
}

// =========================================================================
// Fisicas suaves compartidas con PlayerPhysics (sin rebotes en pendientes)
// =========================================================================
static bool is_in_closed_door_mob(World& world, int bx, int by, int bz, float x, float z) {
    uint8_t rot = world.get_rotation(bx, by, bz);
    if (rot & 4) return false;
    uint8_t facing = rot & 3;
    const float T = 0.1875f;
    float x0 = static_cast<float>(bx) - 0.5f, x1 = static_cast<float>(bx) + 0.5f;
    float z0 = static_cast<float>(bz) - 0.5f, z1 = static_cast<float>(bz) + 0.5f;
    if (facing == 0) z1 = z0 + T;
    else if (facing == 1) x0 = x1 - T;
    else if (facing == 2) z0 = z1 - T;
    else x1 = x0 + T;
    return (x >= x0 && x <= x1 && z >= z0 && z <= z1);
}

bool is_solid_for_mob(World& world, float x, float y, float z) {
    int bx = static_cast<int>(std::floor(x + 0.5f));
    int by = static_cast<int>(std::floor(y + 0.5f));
    int bz = static_cast<int>(std::floor(z + 0.5f));
    uint8_t b = world.get_block(bx, by, bz);
    if (b != Config::AIR && !Config::is_fluid_block(b) && Config::BLOCKS.count(b)) {
        const auto& bt = Config::BLOCKS.at(b);
        if (bt.shape != Config::SHAPE_TERRAIN) {
            if (bt.shape == Config::SHAPE_TORCH || bt.shape == Config::SHAPE_FLUID) return false;
            if (Config::is_plant_block(b)) return false;
            if (bt.shape == Config::SHAPE_DOOR) return is_in_closed_door_mob(world, bx, by, bz, x, z);
            if (bt.shape == Config::SHAPE_FENCE_GATE && (world.get_rotation(bx, by, bz) & 4)) return false;
            return true;
        }
    }
    if (by > 0) {
        uint8_t below = world.get_block(bx, by - 1, bz);
        if (below != Config::AIR && Config::BLOCKS.count(below)) {
            const auto& bbt = Config::BLOCKS.at(below);
            bool fence_barrier = (bbt.shape == Config::SHAPE_FENCE) ||
                                 (bbt.shape == Config::SHAPE_FENCE_GATE && !(world.get_rotation(bx, by - 1, bz) & 4));
            if (fence_barrier && y <= static_cast<float>(by - 1) + 1.0f) {
                return true;
            }
        }
    }
    return world.sample_density_trilinear(x, y, z) >= Config::ISO_SURFACE;
}

bool check_wall_slice(World& world, float vx, float vz, float r, float y) {
    return is_solid_for_mob(world, vx - r, y, vz - r) || is_solid_for_mob(world, vx + r, y, vz - r) ||
           is_solid_for_mob(world, vx - r, y, vz + r) || is_solid_for_mob(world, vx + r, y, vz + r) ||
           is_solid_for_mob(world, vx - r, y, vz)     || is_solid_for_mob(world, vx + r, y, vz)     ||
           is_solid_for_mob(world, vx, y, vz - r)     || is_solid_for_mob(world, vx, y, vz + r);
}

bool check_mob_wall(World& world, float vx, float vz, float feet_y, float hw, float h) {
    float r = std::clamp(hw, 0.22f, 0.46f);
    float step_h = std::min(0.55f, h * 0.45f);
    float mid_y = feet_y + std::max(step_h + 0.10f, h * 0.62f);
    float top_y = feet_y + std::max(mid_y - feet_y + 0.05f, h - 0.16f);
    return check_wall_slice(world, vx, vz, r, feet_y + step_h) ||
           check_wall_slice(world, vx, vz, r, mid_y) ||
           check_wall_slice(world, vx, vz, r, top_y);
}

float sample_mob_surface_at(World& world, float px, float pz, float ref_feet_y) {
    float ground_y = -999.0f;
    float scan_top = ref_feet_y + 0.85f;
    float scan_bot = ref_feet_y - 1.25f;

    float prev_y = scan_bot;
    float prev_d = world.sample_density_trilinear(px, prev_y, pz);

    for (float y = scan_bot + 0.12f; y <= scan_top + 0.05f; y += 0.12f) {
        float d = world.sample_density_trilinear(px, y, pz);
        if (prev_d >= Config::ISO_SURFACE && d < Config::ISO_SURFACE) {
            float lo = prev_y;
            float hi = y;
            for (int i = 0; i < 8; ++i) {
                float mid = (lo + hi) * 0.5f;
                if (world.sample_density_trilinear(px, mid, pz) >= Config::ISO_SURFACE) lo = mid;
                else hi = mid;
            }
            ground_y = (lo + hi) * 0.5f;
            break;
        }
        prev_y = y;
        prev_d = d;
    }

    if (ground_y < -900.0f) {
        float d_bot = world.sample_density_trilinear(px, scan_bot, pz);
        float d_top = world.sample_density_trilinear(px, scan_top, pz);
        if (d_bot >= Config::ISO_SURFACE && d_top < Config::ISO_SURFACE) {
            float lo = scan_bot;
            float hi = scan_top;
            for (int i = 0; i < 10; ++i) {
                float mid = (lo + hi) * 0.5f;
                if (world.sample_density_trilinear(px, mid, pz) >= Config::ISO_SURFACE) lo = mid;
                else hi = mid;
            }
            ground_y = (lo + hi) * 0.5f;
        }
    }

    int bx = static_cast<int>(std::floor(px + 0.5f));
    int bz = static_cast<int>(std::floor(pz + 0.5f));
    for (int dy = -1; dy <= 1; ++dy) {
        int by = static_cast<int>(std::floor(ref_feet_y + 0.5f)) + dy;
        uint8_t b = world.get_block(bx, by, bz);
        if (b != Config::AIR && !Config::is_fluid_block(b) && Config::BLOCKS.count(b)) {
            const auto& bt = Config::BLOCKS.at(b);
            if (bt.shape != Config::SHAPE_TERRAIN && bt.shape != Config::SHAPE_TORCH && bt.shape != Config::SHAPE_FLUID) {
                if (Config::is_plant_block(b)) continue;
                if (bt.shape == Config::SHAPE_DOOR && !is_in_closed_door_mob(world, bx, by, bz, px, pz)) continue;
                if (bt.shape == Config::SHAPE_FENCE_GATE && (world.get_rotation(bx, by, bz) & 4)) continue;
                float block_top = static_cast<float>(by) + 0.5f;
                if (block_top > ground_y && block_top <= ref_feet_y + 0.85f) {
                    ground_y = block_top;
                }
            }
        }
    }
    return ground_y;
}

float get_mob_surface_height(World& world, float px, float pz, float ref_feet_y, float hw) {
    float max_g = sample_mob_surface_at(world, px, pz, ref_feet_y);
    float off = std::clamp(hw * 0.72f, 0.16f, 0.34f);
    max_g = std::max(max_g, sample_mob_surface_at(world, px - off, pz - off, ref_feet_y));
    max_g = std::max(max_g, sample_mob_surface_at(world, px + off, pz - off, ref_feet_y));
    max_g = std::max(max_g, sample_mob_surface_at(world, px - off, pz + off, ref_feet_y));
    max_g = std::max(max_g, sample_mob_surface_at(world, px + off, pz + off, ref_feet_y));
    return max_g;
}

static bool is_spawnable_ground_block(uint8_t b) {
    if (b == Config::AIR || Config::is_fluid_block(b) || b == Config::CACTUS || Config::is_wooden_log(b)) {
        return false;
    }
    auto it = Config::BLOCKS.find(b);
    if (it == Config::BLOCKS.end()) return false;
    const auto& bt = it->second;
    if (bt.transparent) return false;
    if (bt.shape == Config::SHAPE_GLASS || bt.shape == Config::SHAPE_TORCH ||
        bt.shape == Config::SHAPE_FLUID || bt.shape == Config::SHAPE_PLANT ||
        bt.shape == Config::SHAPE_FENCE || bt.shape == Config::SHAPE_FENCE_GATE ||
        bt.shape == Config::SHAPE_DOOR  || bt.shape == Config::SHAPE_BED) {
        return false;
    }
    return true;
}

static bool is_fluid_hazard_at(World& world, float x, float feet_y, float z) {
    bool fw = false, bw = false, hw = false;
    world.query_water_state({ x, feet_y + 0.9f, z }, feet_y, fw, bw, hw);
    if (fw || bw || hw) return true;

    bool in_lava = false, head_lava = false;
    world.query_lava_state({ x, feet_y + 0.9f, z }, feet_y, in_lava, head_lava);
    if (in_lava || head_lava) return true;

    int bx = static_cast<int>(std::floor(x + 0.5f));
    int bz = static_cast<int>(std::floor(z + 0.5f));
    int by_top = std::clamp(static_cast<int>(std::floor(feet_y + 0.5f)) + 1, 0, Config::GRID_Y - 1);
    int by_bot = std::clamp(static_cast<int>(std::floor(feet_y + 0.5f)) - 2, 0, Config::GRID_Y - 1);
    for (int y = by_top; y >= by_bot; --y) {
        uint8_t b = world.get_block(bx, y, bz);
        if (Config::is_fluid_block(b) || world.get_water_level(bx, y, bz) > 0) {
            return true;
        }
        if (static_cast<float>(y) <= feet_y + 0.15f &&
            b != Config::AIR && !Config::is_plant_block(b) &&
            b != Config::GLASS && b != Config::LEAVES &&
            is_solid_for_mob(world, x, static_cast<float>(y) + 0.25f, z)) {
            break;
        }
    }
    return false;
}

static bool check_mob_fluid_boundary(World& world, float vx, float vz, float feet_y, float hw) {
    float r = std::clamp(hw + 0.16f, 0.36f, 0.62f);
    return is_fluid_hazard_at(world, vx, feet_y, vz) ||
           is_fluid_hazard_at(world, vx - r, feet_y, vz) ||
           is_fluid_hazard_at(world, vx + r, feet_y, vz) ||
           is_fluid_hazard_at(world, vx, feet_y, vz - r) ||
           is_fluid_hazard_at(world, vx, feet_y, vz + r);
}

static bool is_valid_mob_spawn_spot(World& world, float fx, float fy, float fz, bool is_cave) {
    if (check_mob_fluid_boundary(world, fx, fz, fy, 0.45f)) return false;

    int bwx = static_cast<int>(std::round(fx));
    int bwy = static_cast<int>(std::round(fy));
    int bwz = static_cast<int>(std::round(fz));
    for (int dx = -1; dx <= 1; ++dx) {
        for (int dz = -1; dz <= 1; ++dz) {
            for (int dy = -1; dy <= 1; ++dy) {
                int cy = std::clamp(bwy + dy, 0, Config::GRID_Y - 1);
                uint8_t b = world.get_block(bwx + dx, cy, bwz + dz);
                if (Config::is_fluid_block(b) || world.get_water_level(bwx + dx, cy, bwz + dz) > 0) {
                    return false;
                }
            }
        }
    }

    int gx = static_cast<int>(std::floor(fx + 0.5f));
    int gz = static_cast<int>(std::floor(fz + 0.5f));
    int gy_sup = std::clamp(static_cast<int>(std::floor(fy - 0.05f)), 0, Config::GRID_Y - 1);
    uint8_t b_ground = world.get_block(gx, gy_sup, gz);
    if ((b_ground == Config::AIR || Config::is_plant_block(b_ground)) && gy_sup > 0) {
        b_ground = world.get_block(gx, gy_sup - 1, gz);
    }
    if (!is_spawnable_ground_block(b_ground)) return false;

    // Verificar que las 4 esquinas de apoyo no caigan sobre vidrio, hojas o fluidos
    static const float kOff[4][2] = { { -0.34f, -0.34f }, { 0.34f, -0.34f }, { -0.34f, 0.34f }, { 0.34f, 0.34f } };
    for (const auto& o : kOff) {
        int cx = static_cast<int>(std::floor(fx + o[0] + 0.5f));
        int cz = static_cast<int>(std::floor(fz + o[1] + 0.5f));
        uint8_t bc = world.get_block(cx, gy_sup, cz);
        if ((bc == Config::AIR || Config::is_plant_block(bc)) && gy_sup > 0) {
            bc = world.get_block(cx, gy_sup - 1, cz);
        }
        if (bc != Config::AIR && !Config::is_plant_block(bc) && !is_spawnable_ground_block(bc)) {
            return false;
        }
    }

    // Verificar espacio libre en pies y cabeza (sin vidrio, hojas, cactus ni solidos)
    int by_feet = std::clamp(static_cast<int>(std::floor(fy + 0.55f)), 0, Config::GRID_Y - 1);
    int by_head = std::clamp(by_feet + 1, 0, Config::GRID_Y - 1);
    uint8_t b_feet = world.get_block(gx, by_feet, gz);
    uint8_t b_head = world.get_block(gx, by_head, gz);
    auto is_body_blocked_voxel = [](uint8_t bv) -> bool {
        return Config::is_fluid_block(bv) || bv == Config::GLASS || bv == Config::LEAVES ||
               bv == Config::CACTUS || bv == Config::FENCE_WOOD || bv == Config::FENCE_BIRCH ||
               bv == Config::DOOR_WOOD || bv == Config::DOOR_BIRCH || bv == Config::BED;
    };
    if (is_body_blocked_voxel(b_feet) || is_body_blocked_voxel(b_head)) return false;
    if (!is_cave && world.get_block(gx, std::min(Config::GRID_Y - 1, by_head + 1), gz) == Config::GLASS) {
        // Evitar spawnear pegado bajo techos de cristal si no es cueva
    }
    if (is_solid_for_mob(world, fx, fy + 0.55f, fz) ||
        is_solid_for_mob(world, fx, fy + 1.45f, fz)) {
        return false;
    }
    return true;
}

static float find_clear_heading_yaw(World& world, Vector3 pos, float base_yaw_deg,
                                    float hw, float h, float bias, bool avoid_fluid, bool* out_found = nullptr) {
    const float kOffsets[] = {
        0.0f, 38.0f * bias, -38.0f * bias, 72.0f * bias, -72.0f * bias,
        105.0f * bias, -105.0f * bias, 140.0f * bias, -140.0f * bias, 175.0f * bias
    };
    for (float off : kOffsets) {
        float cy = base_yaw_deg + off;
        float rad = cy * DEG2RAD;
        float dx = std::sin(rad);
        float dz = std::cos(rad);
        float p1x = pos.x + dx * 0.90f;
        float p1z = pos.z + dz * 0.90f;
        float p2x = pos.x + dx * 1.70f;
        float p2z = pos.z + dz * 1.70f;

        if (avoid_fluid && (check_mob_fluid_boundary(world, p1x, p1z, pos.y, hw) ||
                            check_mob_fluid_boundary(world, p2x, p2z, pos.y, hw))) {
            continue;
        }
        bool clear1 = !check_mob_wall(world, p1x, p1z, pos.y, hw, h) ||
                      !check_mob_wall(world, p1x, p1z, pos.y + 1.05f, hw, h);
        bool clear2 = !check_mob_wall(world, p2x, p2z, pos.y, hw, h) ||
                      !check_mob_wall(world, p2x, p2z, pos.y + 1.05f, hw, h);
        if (clear1 && clear2) {
            if (out_found) *out_found = true;
            return cy;
        }
    }
    if (out_found) *out_found = false;
    return base_yaw_deg + 145.0f * bias;
}

static float find_dry_shore_yaw(World& world, Vector3 pos, float fallback_yaw, float hw, float h) {
    float best_yaw = fallback_yaw;
    float best_dist = 1e9f;
    for (float radius : { 1.4f, 2.8f, 4.4f }) {
        for (int k = 0; k < 12; ++k) {
            float ang = static_cast<float>(k) * (360.0f / 12.0f);
            float rad = ang * DEG2RAD;
            float tx = pos.x + std::sin(rad) * radius;
            float tz = pos.z + std::cos(rad) * radius;
            if (!is_fluid_hazard_at(world, tx, pos.y + 0.5f, tz) &&
                !check_mob_wall(world, tx, tz, pos.y + 0.5f, hw, h)) {
                if (radius < best_dist) {
                    best_dist = radius;
                    best_yaw = ang;
                }
            }
        }
        if (best_dist < 1e8f) return best_yaw;
    }
    return best_yaw;
}

float sample_mob_shadow_ground(World& world, float px, float pz, float ref_feet_y) {
    float ground_y = -999.0f;
    float scan_top = ref_feet_y + 0.45f;
    float scan_bot = ref_feet_y - 3.60f;

    float prev_y = scan_top;
    float prev_d = world.sample_density_trilinear(px, prev_y, pz);
    for (float y = scan_top - 0.15f; y >= scan_bot - 0.05f; y -= 0.15f) {
        float d = world.sample_density_trilinear(px, y, pz);
        if (prev_d < Config::ISO_SURFACE && d >= Config::ISO_SURFACE) {
            float lo = y;
            float hi = prev_y;
            for (int i = 0; i < 7; ++i) {
                float mid = (lo + hi) * 0.5f;
                if (world.sample_density_trilinear(px, mid, pz) >= Config::ISO_SURFACE) lo = mid;
                else hi = mid;
            }
            ground_y = (lo + hi) * 0.5f;
            break;
        }
        prev_y = y;
        prev_d = d;
    }

    int bx = static_cast<int>(std::floor(px + 0.5f));
    int bz = static_cast<int>(std::floor(pz + 0.5f));
    int base_by = static_cast<int>(std::floor(ref_feet_y + 0.5f));
    for (int dy = 0; dy >= -4; --dy) {
        int by = base_by + dy;
        uint8_t b = world.get_block(bx, by, bz);
        if (b != Config::AIR && !Config::is_fluid_block(b) && Config::BLOCKS.count(b)) {
            const auto& bt = Config::BLOCKS.at(b);
            if (bt.shape != Config::SHAPE_TERRAIN && bt.shape != Config::SHAPE_TORCH && bt.shape != Config::SHAPE_FLUID) {
                if (Config::is_plant_block(b)) continue;
                if (bt.shape == Config::SHAPE_DOOR && !is_in_closed_door_mob(world, bx, by, bz, px, pz)) continue;
                if (bt.shape == Config::SHAPE_FENCE_GATE && (world.get_rotation(bx, by, bz) & 4)) continue;
                float block_top = static_cast<float>(by) + 0.5f;
                if (block_top > ground_y && block_top <= ref_feet_y + 0.45f) {
                    ground_y = block_top;
                }
            }
        }
    }
    return ground_y;
}

void draw_mob_shadow(World& world, const MobEntity& m, Vector3 rpos, float light, float death_u) {
    float gy_c = sample_mob_shadow_ground(world, rpos.x, rpos.z, rpos.y);
    if (gy_c < -900.0f || gy_c > rpos.y + 0.40f) return;

    float height_above = std::max(0.0f, rpos.y - gy_c);
    if (height_above > 3.2f) return;

    float height_fade = 1.0f - height_above / 3.2f;
    float rad = std::clamp(m.half_width * 1.48f, 0.36f, 1.35f) * std::max(0.45f, 1.0f - height_above * 0.16f);
    float alpha_k = height_fade * (1.0f - death_u) * std::clamp(light * 0.85f + 0.20f, 0.25f, 1.0f);
    unsigned char a_byte = static_cast<unsigned char>(std::clamp(alpha_k * 230.0f, 0.0f, 230.0f));
    if (a_byte < 6) return;

    const float offs[3] = { -rad, 0.0f, rad };
    const float uvs[3]  = { 0.0f, 0.5f, 1.0f };
    const float y_lift  = Config::PIXEL_ART_ENABLED ? 0.065f : 0.035f;

    float gy[3][3] = {};
    for (int j = 0; j < 3; ++j) {
        for (int i = 0; i < 3; ++i) {
            if (i == 1 && j == 1) {
                gy[j][i] = gy_c;
            } else {
                float s = sample_mob_shadow_ground(world, rpos.x + offs[i], rpos.z + offs[j], gy_c + 0.45f);
                if (s < -900.0f) s = gy_c;
                else if (std::fabs(s - gy_c) > 0.65f) s = std::clamp(s, gy_c - 0.55f, gy_c + 0.55f);
                gy[j][i] = s;
            }
        }
    }

    rlBegin(RL_QUADS);
    rlColor4ub(255, 255, 255, a_byte);
    for (int j = 0; j < 2; ++j) {
        for (int i = 0; i < 2; ++i) {
            float x0 = rpos.x + offs[i];
            float x1 = rpos.x + offs[i + 1];
            float z0 = rpos.z + offs[j];
            float z1 = rpos.z + offs[j + 1];

            rlTexCoord2f(uvs[i],     uvs[j]);     rlVertex3f(x0, gy[j][i]         + y_lift, z0);
            rlTexCoord2f(uvs[i],     uvs[j + 1]); rlVertex3f(x0, gy[j + 1][i]     + y_lift, z1);
            rlTexCoord2f(uvs[i + 1], uvs[j + 1]); rlVertex3f(x1, gy[j + 1][i + 1] + y_lift, z1);
            rlTexCoord2f(uvs[i + 1], uvs[j]);     rlVertex3f(x1, gy[j][i + 1]     + y_lift, z0);
        }
    }
    rlEnd();
}

void drop_mob_loot(const MobEntity& m, const MobDefinition& def, ItemDropManager& drops) {
    Vector3 origin = { m.pos.x, m.pos.y + m.height * 0.45f, m.pos.z };
    auto rand_vel = []() -> Vector3 {
        return Vector3{
            Config::rand_float(-1.4f, 1.4f),
            Config::rand_float(2.2f, 3.8f),
            Config::rand_float(-1.4f, 1.4f)
        };
    };

    for (const auto& dr : def.drops) {
        if (m.slime_size > dr.max_size_filter) continue;
        if (dr.chance < 1.0f && Config::rand_float(0.0f, 1.0f) > dr.chance) continue;
        int cnt = dr.min_count;
        if (dr.max_count > dr.min_count) {
            float t = Config::rand_float(0.0f, static_cast<float>(dr.max_count - dr.min_count + 1) - 0.001f);
            cnt = dr.min_count + static_cast<int>(std::floor(t));
        }
        drops.spawn(origin, dr.id, dr.is_item, cnt, rand_vel(), 0.25f);
    }
}

int pick_weighted_mob(const std::vector<int>& indices, const std::vector<MobDefinition>& defs) {
    if (indices.empty()) return -1;
    float total = 0.0f;
    for (int idx : indices) total += std::max(0.01f, defs[idx].spawn_weight);
    float r = Config::rand_float(0.0f, total);
    float acc = 0.0f;
    for (int idx : indices) {
        acc += std::max(0.01f, defs[idx].spawn_weight);
        if (r <= acc) return idx;
    }
    return indices.back();
}

int pick_weighted_pack_size(const MobDefinition& def) {
    if (def.pack_options.empty()) return 1;
    float total = 0.0f;
    for (const auto& opt : def.pack_options) total += std::max(0.01f, opt.weight);
    float r = Config::rand_float(0.0f, total);
    float acc = 0.0f;
    for (const auto& opt : def.pack_options) {
        acc += std::max(0.01f, opt.weight);
        if (r <= acc) return opt.count;
    }
    return def.pack_options.back().count;
}

bool segment_intersects_aabb(Vector3 a, Vector3 b, Vector3 bmin, Vector3 bmax, float& out_t, Vector3& out_pt) {
    Vector3 d = Vector3Subtract(b, a);
    float tmin = 0.0f;
    float tmax = 1.0f;
    const float ao[3] = { a.x, a.y, a.z };
    const float dd[3] = { d.x, d.y, d.z };
    const float mn[3] = { bmin.x, bmin.y, bmin.z };
    const float mx[3] = { bmax.x, bmax.y, bmax.z };
    for (int axis = 0; axis < 3; ++axis) {
        if (std::abs(dd[axis]) < 1e-6f) {
            if (ao[axis] < mn[axis] || ao[axis] > mx[axis]) return false;
        } else {
            float inv = 1.0f / dd[axis];
            float t1 = (mn[axis] - ao[axis]) * inv;
            float t2 = (mx[axis] - ao[axis]) * inv;
            if (t1 > t2) std::swap(t1, t2);
            tmin = std::max(tmin, t1);
            tmax = std::min(tmax, t2);
            if (tmin > tmax) return false;
        }
    }
    out_t = tmin;
    out_pt = Vector3Add(a, Vector3Scale(d, tmin));
    return true;
}

bool has_clear_los(World& world, Vector3 from, Vector3 to) {
    Vector3 delta = Vector3Subtract(to, from);
    float dist = Vector3Length(delta);
    if (dist <= 0.35f) return true;
    Vector3 dir = Vector3Scale(delta, 1.0f / dist);
    const float step = 0.28f;
    for (float s = 0.35f; s < dist - 0.35f; s += step) {
        Vector3 p = Vector3Add(from, Vector3Scale(dir, s));
        if (is_solid_for_mob(world, p.x, p.y, p.z)) {
            return false;
        }
    }
    return true;
}

void draw_arrow_3d(const ArrowProjectile& a, Vector3 rpos, float light) {
    Vector3 d = (Vector3LengthSqr(a.dir) > 1e-6f) ? Vector3Normalize(a.dir) : Vector3{ 0.0f, 0.0f, 1.0f };
    float yaw = std::atan2(d.x, d.z) * RAD2DEG;
    float pitch = -std::asin(std::clamp(d.y, -1.0f, 1.0f)) * RAD2DEG;

    auto mul_l = [&](Color c) -> Color {
        return {
            static_cast<unsigned char>(std::clamp(static_cast<int>(c.r * light), 0, 255)),
            static_cast<unsigned char>(std::clamp(static_cast<int>(c.g * light), 0, 255)),
            static_cast<unsigned char>(std::clamp(static_cast<int>(c.b * light), 0, 255)),
            c.a
        };
    };

    Color wood_col  = mul_l({ 166, 114, 62, 255 });
    Color wood_dark = mul_l({ 124, 82, 42, 255 });
    Color tip_col   = mul_l(a.crit ? Color{ 224, 232, 238, 255 } : Color{ 164, 178, 184, 255 });
    Color fletch_col = mul_l({ 238, 236, 228, 255 });
    Color fletch_red = mul_l({ 196, 74, 64, 255 });

    rlPushMatrix();
        rlTranslatef(rpos.x, rpos.y, rpos.z);
        rlRotatef(yaw, 0.0f, 1.0f, 0.0f);
        rlRotatef(pitch, 1.0f, 0.0f, 0.0f);
        if (a.shake_timer > 0.0f) {
            float vib = std::sin(a.age * 78.0f) * a.shake_timer * 14.0f;
            rlRotatef(vib, 1.0f, 0.0f, 0.0f);
            rlRotatef(vib * 0.7f, 0.0f, 1.0f, 0.0f);
        }

        // Shaft centered along Z (-0.36 tail -> +0.16 head tip)
        const float z0 = -0.34f, z1 = 0.08f, r = 0.018f;
        rlBegin(RL_QUADS);
            // Shaft (4 sides)
            rlColor4ub(wood_col.r, wood_col.g, wood_col.b, 255);
            rlVertex3f(-r,  r, z0); rlVertex3f( r,  r, z0); rlVertex3f( r,  r, z1); rlVertex3f(-r,  r, z1);
            rlColor4ub(wood_dark.r, wood_dark.g, wood_dark.b, 255);
            rlVertex3f( r, -r, z0); rlVertex3f(-r, -r, z0); rlVertex3f(-r, -r, z1); rlVertex3f( r, -r, z1);
            rlColor4ub(wood_col.r, wood_col.g, wood_col.b, 255);
            rlVertex3f( r,  r, z0); rlVertex3f( r, -r, z0); rlVertex3f( r, -r, z1); rlVertex3f( r,  r, z1);
            rlColor4ub(wood_dark.r, wood_dark.g, wood_dark.b, 255);
            rlVertex3f(-r, -r, z0); rlVertex3f(-r,  r, z0); rlVertex3f(-r,  r, z1); rlVertex3f(-r, -r, z1);

            // Broadhead pyramid-like blade (+Z)
            const float hr = 0.044f, zt = 0.20f;
            rlColor4ub(tip_col.r, tip_col.g, tip_col.b, 255);
            rlVertex3f(-hr, 0.0f, z1); rlVertex3f(0.0f,  hr, z1); rlVertex3f(0.0f, 0.0f, zt); rlVertex3f(0.0f, 0.0f, zt);
            rlVertex3f(0.0f,  hr, z1); rlVertex3f( hr, 0.0f, z1); rlVertex3f(0.0f, 0.0f, zt); rlVertex3f(0.0f, 0.0f, zt);
            rlVertex3f( hr, 0.0f, z1); rlVertex3f(0.0f, -hr, z1); rlVertex3f(0.0f, 0.0f, zt); rlVertex3f(0.0f, 0.0f, zt);
            rlVertex3f(0.0f, -hr, z1); rlVertex3f(-hr, 0.0f, z1); rlVertex3f(0.0f, 0.0f, zt); rlVertex3f(0.0f, 0.0f, zt);

            // Feather fletching crossed vanes at tail
            const float f0 = -0.36f, f1 = -0.22f, fw = 0.056f;
            rlColor4ub(fletch_col.r, fletch_col.g, fletch_col.b, 255);
            rlVertex3f(-fw, -fw, f0); rlVertex3f( fw,  fw, f0); rlVertex3f( fw * 0.7f,  fw * 0.7f, f1); rlVertex3f(-fw * 0.7f, -fw * 0.7f, f1);
            rlVertex3f( fw, -fw, f0); rlVertex3f(-fw,  fw, f0); rlVertex3f(-fw * 0.7f,  fw * 0.7f, f1); rlVertex3f( fw * 0.7f, -fw * 0.7f, f1);

            // Red collar band at fletch root
            rlColor4ub(fletch_red.r, fletch_red.g, fletch_red.b, 255);
            rlVertex3f(-r * 1.3f,  r * 1.3f, f1); rlVertex3f( r * 1.3f,  r * 1.3f, f1); rlVertex3f( r * 1.3f,  r * 1.3f, f1 + 0.03f); rlVertex3f(-r * 1.3f,  r * 1.3f, f1 + 0.03f);
            rlVertex3f( r * 1.3f, -r * 1.3f, f1); rlVertex3f(-r * 1.3f, -r * 1.3f, f1); rlVertex3f(-r * 1.3f, -r * 1.3f, f1 + 0.03f); rlVertex3f( r * 1.3f, -r * 1.3f, f1 + 0.03f);
        rlEnd();
    rlPopMatrix();
}

} // namespace

void MobSystem::clear() {
    mobs.clear();
    arrows.clear();
    next_id = 1;
    spawn_timer = 0.0f;
}

int MobSystem::clear_all() {
    int count = static_cast<int>(mobs.size());
    mobs.clear();
    arrows.clear();
    return count;
}

void MobSystem::spawn_arrow(Vector3 origin, Vector3 velocity, int damage, bool from_player, bool crit, int shooter_id) {
    ArrowProjectile a;
    a.pos = origin;
    a.prev_pos = origin;
    a.vel = velocity;
    float sp = Vector3Length(velocity);
    a.dir = (sp > 1e-4f) ? Vector3Scale(velocity, 1.0f / sp) : Vector3{ 0.0f, 0.0f, 1.0f };
    a.damage = std::max(1, damage);
    a.from_player = from_player;
    a.crit = crit;
    a.shooter_id = shooter_id;
    arrows.push_back(a);
    if (arrows.size() > 96) {
        arrows.erase(arrows.begin());
    }
}

int MobSystem::active_count() const {
    int c = 0;
    for (const auto& m : mobs) {
        if (!m.is_dying) c++;
    }
    return c;
}

bool MobSystem::spawn_mob(const std::string& id_or_alias, Vector3 feet_pos, int size_override) {
    int idx = MobRegistry::find(id_or_alias);
    if (idx < 0) return false;
    spawn_mob_idx(idx, feet_pos, size_override);
    return true;
}

void MobSystem::spawn_mob_idx(int def_idx, Vector3 feet_pos, int size_override) {
    const MobDefinition& def = MobRegistry::get(def_idx);
    if (def.id.empty()) return;

    MobEntity m;
    m.id = next_id++;
    m.def_idx = def_idx;
    m.pos = feet_pos;
    m.prev_pos = feet_pos;
    m.yaw = Config::rand_float(-180.0f, 180.0f);
    m.prev_yaw = m.yaw;
    m.wander_yaw = m.yaw;
    m.wander_timer = Config::rand_float(0.8f, 3.0f);
    m.jump_timer = Config::rand_float(0.3f, 1.4f);
    m.strafe_dir = (m.id & 1) ? 1.0f : -1.0f;
    m.strafe_timer = Config::rand_float(1.2f, 2.8f);

    apply_definition_stats(m, def, size_override, true);
    mobs.push_back(std::move(m));
}

bool MobSystem::restore_mob(const std::string& type_id, Vector3 feet_pos, float yaw, int health, int slime_size) {
    int def_idx = MobRegistry::find(type_id);
    if (def_idx < 0) return false;
    const MobDefinition& def = MobRegistry::get(def_idx);
    if (def.id.empty()) return false;

    MobEntity m;
    m.id = next_id++;
    m.def_idx = def_idx;
    m.pos = feet_pos;
    m.prev_pos = feet_pos;
    m.yaw = yaw;
    m.prev_yaw = yaw;
    m.wander_yaw = yaw;
    m.wander_timer = Config::rand_float(0.8f, 3.0f);
    m.jump_timer = Config::rand_float(0.3f, 1.4f);
    m.strafe_dir = (m.id & 1) ? 1.0f : -1.0f;
    m.strafe_timer = Config::rand_float(1.2f, 2.8f);

    apply_definition_stats(m, def, slime_size, false);
    m.health = std::clamp(health, 1, m.max_health);
    mobs.push_back(std::move(m));
    return true;
}

void MobSystem::on_definitions_reloaded() {
    for (auto& m : mobs) {
        int new_idx = MobRegistry::find(m.type_id);
        if (new_idx < 0 && !MobRegistry::all().empty()) new_idx = 0;
        m.def_idx = new_idx;
        if (new_idx >= 0) {
            const MobDefinition& def = MobRegistry::get(new_idx);
            apply_definition_stats(m, def, m.slime_size, false);
        }
    }
}

MobHitResult MobSystem::raycast(Vector3 origin, Vector3 dir, float max_dist) const {
    MobHitResult best;
    best.dist = max_dist;
    Vector3 d = Vector3Normalize(dir);

    for (const auto& m : mobs) {
        if (m.is_dying) continue;
        float pad = 0.14f;
        Vector3 bmin = { m.pos.x - m.half_width - pad, m.pos.y - 0.05f, m.pos.z - m.half_width - pad };
        Vector3 bmax = { m.pos.x + m.half_width + pad, m.pos.y + m.height + pad, m.pos.z + m.half_width + pad };

        float tmin = 0.0f;
        float tmax = best.dist;
        bool intersect = true;
        const float o[3] = { origin.x, origin.y, origin.z };
        const float dv[3] = { d.x, d.y, d.z };
        const float mn[3] = { bmin.x, bmin.y, bmin.z };
        const float mx[3] = { bmax.x, bmax.y, bmax.z };

        for (int axis = 0; axis < 3; ++axis) {
            if (std::abs(dv[axis]) < 1e-6f) {
                if (o[axis] < mn[axis] || o[axis] > mx[axis]) {
                    intersect = false;
                    break;
                }
            } else {
                float inv = 1.0f / dv[axis];
                float t1 = (mn[axis] - o[axis]) * inv;
                float t2 = (mx[axis] - o[axis]) * inv;
                if (t1 > t2) std::swap(t1, t2);
                tmin = std::max(tmin, t1);
                tmax = std::min(tmax, t2);
                if (tmin > tmax) {
                    intersect = false;
                    break;
                }
            }
        }

        if (intersect && tmin >= 0.0f && tmin < best.dist) {
            best.hit = true;
            best.mob_id = m.id;
            best.dist = tmin;
            best.hit_point = Vector3Add(origin, Vector3Scale(d, tmin));
        }
    }
    return best;
}

const MobEntity* MobSystem::find_mob(int mob_id) const {
    for (const auto& m : mobs) {
        if (m.id == mob_id && !m.is_dying) return &m;
    }
    return nullptr;
}

bool MobSystem::damage_mob(int mob_id,
                           int amount,
                           Vector3 knockback_dir,
                           float knockback_strength,
                           bool is_crit,
                           ItemDropManager& drops,
                           Vector3& out_hit_pos,
                           Color& out_hit_color) {
    (void)drops;
    for (size_t i = 0; i < mobs.size(); ++i) {
        MobEntity& m = mobs[i];
        if (m.id != mob_id || m.is_dying) continue;
        if (m.hurt_timer > 0.0f) return false;

        const MobDefinition& def = MobRegistry::get(m.def_idx);
        int dmg = std::max(1, amount);
        if (is_crit) dmg = static_cast<int>(std::round(dmg * 1.5f));

        m.health -= dmg;
        m.hurt_timer = 0.42f;
        m.squash_y = def.squash_stretch ? 0.62f : 1.0f;

        Vector3 kb = { knockback_dir.x, 0.0f, knockback_dir.z };
        float len = std::sqrt(kb.x * kb.x + kb.z * kb.z);
        if (len > 1e-4f) {
            kb.x /= len;
            kb.z /= len;
        } else {
            kb = { 0.0f, 0.0f, 1.0f };
        }
        m.vel.x += kb.x * knockback_strength;
        m.vel.z += kb.z * knockback_strength;
        m.vel.y = std::max(m.vel.y, 4.2f);
        m.grounded = false;

        if (def.hostile) {
            m.is_aggro = true;
        } else {
            m.flee_timer = 5.0f;
            m.flee_yaw = std::atan2(kb.x, kb.z) * RAD2DEG;
            m.wander_paused = false;
        }

        out_hit_pos = { m.pos.x, m.pos.y + m.height * 0.55f, m.pos.z };
        out_hit_color = def.hit_particle_color;

        if (m.health <= 0) {
            begin_mob_death(m, def);
        } else {
            play_mob_hurt_sound(m, def);
        }
        return true;
    }
    return false;
}

void MobSystem::update(float dt,
                       World& world,
                       Vector3 player_eye_pos,
                       bool player_alive,
                       bool player_spectator,
                       float day_time,
                       ItemDropManager& drops,
                       const std::function<void(int, const std::string&)>& damage_player_cb,
                       std::vector<Vector3>* out_death_poofs,
                       UI* player_ui,
                       const std::function<void(Vector3, Color, bool)>& on_player_arrow_hit_cb,
                       bool player_holding_wheat) {
    const auto& defs = MobRegistry::all();
    if (defs.empty()) return;

    float sun_y = std::sin(day_time);
    float day_factor = std::clamp(sun_y * 2.0f + 0.2f, 0.0f, 1.0f);
    bool is_daylight = (day_factor >= 0.55f);

    const int p_cx = static_cast<int>(std::floor(player_eye_pos.x / static_cast<float>(Config::CHUNK_SIZE)));
    const int p_cz = static_cast<int>(std::floor(player_eye_pos.z / static_cast<float>(Config::CHUNK_SIZE)));
    const int sim_chunks = Config::get_simulation_distance();
    const float sim_max_dist = std::max(18.0f, static_cast<float>(sim_chunks * Config::CHUNK_SIZE) - 4.0f);

    // 1. Spawning natural data-driven en manadas/grupos y cuevas dentro de chunks simulados
    spawn_timer += dt;
    if (spawn_timer >= 1.35f) {
        spawn_timer = 0.0f;
        int hostile_cnt = 0;
        int passive_cnt = 0;
        for (const auto& m : mobs) {
            if (m.is_dying) continue;
            if (MobRegistry::get(m.def_idx).hostile) hostile_cnt++;
            else passive_cnt++;
        }

        std::vector<int> hostile_pool;
        std::vector<int> passive_pool;
        for (int idx = 0; idx < static_cast<int>(defs.size()); ++idx) {
            if (!defs[idx].natural_spawn) continue;
            if (defs[idx].hostile) hostile_pool.push_back(idx);
            else passive_pool.push_back(idx);
        }

        const int near_chunks = std::min(sim_chunks, 4);
        const int max_attempts = (hostile_cnt < (kMaxHostileMobs * 2) / 5 || passive_cnt < (kMaxPassiveMobs * 2) / 5) ? 6 : 4;

        for (int attempt = 0; attempt < max_attempts; ++attempt) {
            if ((hostile_pool.empty() || hostile_cnt >= kMaxHostileMobs) &&
                (passive_pool.empty() || passive_cnt >= kMaxPassiveMobs)) {
                break;
            }

            int ring = (Config::rand_float(0.0f, 1.0f) < 0.80f) ? near_chunks : sim_chunks;
            int dcx = std::clamp(static_cast<int>(std::floor(Config::rand_float(static_cast<float>(-ring), static_cast<float>(ring) + 0.9999f))), -ring, ring);
            int dcz = std::clamp(static_cast<int>(std::floor(Config::rand_float(static_cast<float>(-ring), static_cast<float>(ring) + 0.9999f))), -ring, ring);
            if (sim_chunks > 1 && dcx == 0 && dcz == 0) continue;

            Chunk* ch = world.get_chunk(p_cx + dcx, p_cz + dcz);
            if (!ch || !ch->is_ready) continue;

            float sx = static_cast<float>((p_cx + dcx) * Config::CHUNK_SIZE) + Config::rand_float(1.5f, static_cast<float>(Config::CHUNK_SIZE) - 1.5f);
            float sz = static_cast<float>((p_cz + dcz) * Config::CHUNK_SIZE) + Config::rand_float(1.5f, static_cast<float>(Config::CHUNK_SIZE) - 1.5f);
            float dpx = sx - player_eye_pos.x;
            float dpz = sz - player_eye_pos.z;
            float dist_p = std::sqrt(dpx * dpx + dpz * dpz);
            float spawn_cap_dist = std::min(64.0f, sim_max_dist);
            if (dist_p > spawn_cap_dist) continue;

            float sy = world.get_spawn_surface_y(sx, sz);

            int wx = static_cast<int>(std::floor(sx + 0.5f));
            int wy = static_cast<int>(std::floor(sy + 0.55f));
            int wz = static_cast<int>(std::floor(sz + 0.5f));
            int wy_ground = std::max(0, static_cast<int>(std::floor(sy - 0.05f)));
            uint8_t blk_at = world.get_block(wx, wy, wz);
            uint8_t blk_below = world.get_block(wx, wy_ground, wz);
            if ((blk_below == Config::AIR || Config::is_plant_block(blk_below)) && wy_ground > 0) {
                blk_below = world.get_block(wx, wy_ground - 1, wz);
            }
            bool surf_clear = is_valid_mob_spawn_spot(world, sx, sy, sz, false);

            uint8_t raw_l = world.get_light(wx, std::min(Config::GRID_Y - 1, wy + 1), wz);
            uint8_t sky_l = VoxelLighting::get_sunlight(raw_l);
            uint8_t blk_l = VoxelLighting::get_blocklight(raw_l);

            auto has_nearby_same_group = [&](bool want_hostile, float radius) -> bool {
                float r2 = radius * radius;
                for (const auto& ex : mobs) {
                    if (ex.is_dying || MobRegistry::get(ex.def_idx).hostile != want_hostile) continue;
                    float ex_dx = ex.pos.x - sx;
                    float ex_dz = ex.pos.z - sz;
                    if (ex_dx * ex_dx + ex_dz * ex_dz < r2) return true;
                }
                return false;
            };

            auto validate_chunk_ready = [&](float x, float z) -> bool {
                int ccx = static_cast<int>(std::floor(x / static_cast<float>(Config::CHUNK_SIZE)));
                int ccz = static_cast<int>(std::floor(z / static_cast<float>(Config::CHUNK_SIZE)));
                Chunk* c_ptr = world.get_chunk(ccx, ccz);
                return c_ptr && c_ptr->is_ready;
            };

            float min_passive_dist = std::min(18.0f, std::max(12.0f, sim_max_dist * 0.35f));
            float min_hostile_dist = std::min(22.0f, std::max(14.0f, sim_max_dist * 0.45f));

            bool day_surface = surf_clear && is_daylight && sky_l >= 10 &&
                               (blk_below == Config::GRASS || blk_below == Config::DIRT || blk_below == Config::SAND ||
                                blk_at == Config::TALL_GRASS || blk_at == Config::FIREFLY_GRASS);
            bool dark_surface = surf_clear && ((!is_daylight && blk_l < 8) || (sky_l < 6 && blk_l < 8));

            bool spawned_here = false;

            if (day_surface && !passive_pool.empty() && passive_cnt < kMaxPassiveMobs &&
                dist_p >= min_passive_dist && !has_nearby_same_group(false, 18.0f)) {
                int spec_idx = pick_weighted_mob(passive_pool, defs);
                const MobDefinition& spec = defs[spec_idx];
                int herd_size = pick_weighted_pack_size(spec);

                for (int m_i = 0; m_i < herd_size && passive_cnt < kMaxPassiveMobs; ++m_i) {
                    float mx = sx + ((m_i == 0) ? 0.0f : Config::rand_float(-4.4f, 4.4f));
                    float mz = sz + ((m_i == 0) ? 0.0f : Config::rand_float(-4.4f, 4.4f));
                    if (!validate_chunk_ready(mx, mz)) continue;
                    float mdx = mx - player_eye_pos.x, mdz = mz - player_eye_pos.z;
                    if (mdx * mdx + mdz * mdz < min_passive_dist * min_passive_dist) continue;

                    float my = world.get_spawn_surface_y(mx, mz);
                    if (!is_valid_mob_spawn_spot(world, mx, my, mz, false)) continue;

                    spawn_mob_idx(spec_idx, { mx, my + 0.04f, mz });
                    passive_cnt++;
                    spawned_here = true;
                }
            }

            if (!spawned_here && !hostile_pool.empty() && hostile_cnt < kMaxHostileMobs &&
                dist_p >= min_hostile_dist && !has_nearby_same_group(true, 18.0f)) {
                bool found_hostile_spot = false;
                float host_y = sy;
                bool is_cave_spot = false;

                if (dark_surface) {
                    found_hostile_spot = true;
                } else {
                    int max_cave_y = std::min(wy - 5, Config::GRID_Y - 12);
                    for (int cy = max_cave_y; cy >= 8; --cy) {
                        uint8_t b_floor = world.get_block(wx, cy - 1, wz);
                        if (!is_spawnable_ground_block(b_floor)) continue;
                        if (is_valid_mob_spawn_spot(world, sx, static_cast<float>(cy) - 0.5f, sz, true)) {
                            uint8_t cr = world.get_light(wx, cy + 1, wz);
                            if (VoxelLighting::get_sunlight(cr) <= 3 && VoxelLighting::get_blocklight(cr) < 7) {
                                host_y = static_cast<float>(cy) - 0.5f;
                                found_hostile_spot = true;
                                is_cave_spot = true;
                                break;
                            }
                        }
                    }
                }

                if (found_hostile_spot) {
                    int spec_idx = pick_weighted_mob(hostile_pool, defs);
                    const MobDefinition& spec = defs[spec_idx];
                    int pack_size = pick_weighted_pack_size(spec);
                    int size_choice = 0;
                    if (!spec.spawn_sizes.empty()) {
                        int si = std::clamp(static_cast<int>(std::floor(Config::rand_float(0.0f, static_cast<float>(spec.spawn_sizes.size()) - 0.001f))),
                                            0, static_cast<int>(spec.spawn_sizes.size()) - 1);
                        size_choice = spec.spawn_sizes[si];
                    }

                    for (int h_i = 0; h_i < pack_size && hostile_cnt < kMaxHostileMobs; ++h_i) {
                        float mx = sx + ((h_i == 0) ? 0.0f : Config::rand_float(-4.2f, 4.2f));
                        float mz = sz + ((h_i == 0) ? 0.0f : Config::rand_float(-4.2f, 4.2f));
                        if (!validate_chunk_ready(mx, mz)) continue;
                        float mdx = mx - player_eye_pos.x, mdz = mz - player_eye_pos.z;
                        if (mdx * mdx + mdz * mdz < min_hostile_dist * min_hostile_dist) continue;

                        float my = host_y;
                        bool member_ok = false;

                        if (!is_cave_spot) {
                            my = world.get_spawn_surface_y(mx, mz);
                            member_ok = is_valid_mob_spawn_spot(world, mx, my, mz, false);
                        } else {
                            int base_cy = static_cast<int>(std::round(host_y));
                            for (int dy = 2; dy >= -3; --dy) {
                                int ty = base_cy + dy;
                                if (ty < 4 || ty + 2 >= Config::GRID_Y) continue;
                                float cand_y = static_cast<float>(ty) - 0.5f;
                                if (is_valid_mob_spawn_spot(world, mx, cand_y, mz, true)) {
                                    my = cand_y;
                                    member_ok = true;
                                    break;
                                }
                            }
                        }

                        if (!member_ok) continue;
                        spawn_mob_idx(spec_idx, { mx, my + 0.04f, mz }, size_choice);
                        hostile_cnt++;
                    }
                }
            }
        }
    }

    Vector3 player_feet = { player_eye_pos.x, player_eye_pos.y - Config::PLAYER_EYE_HEIGHT, player_eye_pos.z };

    // 2. Actualizacion de animacion de muerte, IA, movimiento suave y combate por mob
    // Emparejar mobs pasivos en celo antes de iterar (evita invalidar indices al spawnear cria)
    {
        int passive_total = 0;
        for (const auto& pm : mobs) {
            if (!pm.is_dying && pm.def_idx >= 0 && pm.def_idx < (int)defs.size() && !defs[pm.def_idx].hostile) {
                ++passive_total;
            }
        }
        std::vector<std::pair<int, Vector3>> pending_births;
        for (size_t a = 0; a < mobs.size() && passive_total + (int)pending_births.size() < 24; ++a) {
            auto& ma = mobs[a];
            if (ma.is_dying || ma.love_timer <= 0.0f || ma.def_idx < 0 || ma.def_idx >= (int)defs.size()) continue;
            if (defs[ma.def_idx].hostile) continue;
            for (size_t b = a + 1; b < mobs.size(); ++b) {
                auto& mb = mobs[b];
                if (mb.is_dying || mb.love_timer <= 0.0f || mb.def_idx != ma.def_idx) continue;
                float dx = ma.pos.x - mb.pos.x;
                float dy = ma.pos.y - mb.pos.y;
                float dz = ma.pos.z - mb.pos.z;
                if (dx * dx + dz * dz <= 4.5f * 4.5f && std::abs(dy) < 2.5f) {
                    Vector3 mid = { (ma.pos.x + mb.pos.x) * 0.5f, std::max(ma.pos.y, mb.pos.y) + 0.12f, (ma.pos.z + mb.pos.z) * 0.5f };
                    pending_births.push_back({ ma.def_idx, mid });
                    ma.love_timer = 0.0f;
                    mb.love_timer = 0.0f;
                    ma.breed_cooldown = 60.0f;
                    mb.breed_cooldown = 60.0f;
                    break;
                }
            }
        }
        for (const auto& [didx, pos] : pending_births) {
            spawn_mob_idx(didx, pos, 0);
        }
    }

    for (size_t i = 0; i < mobs.size();) {
        MobEntity& m = mobs[i];
        const MobDefinition& def = MobRegistry::get(m.def_idx);

        m.prev_pos = m.pos;
        m.prev_yaw = m.yaw;
        m.prev_squash_y = m.squash_y;
        m.prev_death_timer = m.death_timer;
        m.prev_ranged_charge = m.ranged_charge;

        if (m.is_dying) {
            m.death_timer += dt;
            m.vel.x *= std::max(0.0f, 1.0f - 6.0f * dt);
            m.vel.z *= std::max(0.0f, 1.0f - 6.0f * dt);
            m.vel.y -= kGravity * dt;
            m.vel.y = std::max(m.vel.y, -35.0f);

            float cx = m.pos.x + m.vel.x * dt;
            if (!check_mob_wall(world, cx, m.pos.z, m.pos.y, m.half_width, m.height)) m.pos.x = cx;
            else m.vel.x = 0.0f;

            float cz = m.pos.z + m.vel.z * dt;
            if (!check_mob_wall(world, m.pos.x, cz, m.pos.y, m.half_width, m.height)) m.pos.z = cz;
            else m.vel.z = 0.0f;

            m.pos.y += m.vel.y * dt;
            float gy = get_mob_surface_height(world, m.pos.x, m.pos.z, m.pos.y, m.half_width);
            if (m.vel.y <= 0.0f && gy > -900.0f && (gy - m.pos.y) >= -0.45f && (gy - m.pos.y) <= 0.85f) {
                m.pos.y = gy;
                m.vel.y = 0.0f;
            }

            if (m.death_timer >= kDeathDuration) {
                MobEntity dead = m;
                int dead_idx = m.def_idx;
                mobs.erase(mobs.begin() + i);
                drop_mob_loot(dead, def, drops);
                if (out_death_poofs) {
                    out_death_poofs->push_back({ dead.pos.x, dead.pos.y + dead.height * 0.45f, dead.pos.z });
                }
                const MobSizeVariant* sv = def.find_variant(dead.slime_size);
                if (sv && sv->split_count > 0 && dead.slime_size > 1) {
                    int child_size = dead.slime_size - 1;
                    for (int c = 0; c < sv->split_count; ++c) {
                        float ang = static_cast<float>(c) * (kTwoPi / static_cast<float>(sv->split_count));
                        float ox = std::cos(ang + 0.6f) * 0.45f;
                        float oz = std::sin(ang + 0.6f) * 0.45f;
                        spawn_mob_idx(dead_idx, { dead.pos.x + ox, dead.pos.y + 0.1f, dead.pos.z + oz }, child_size);
                        if (!mobs.empty()) {
                            mobs.back().vel = { ox * 4.0f, 3.8f, oz * 4.0f };
                            mobs.back().hurt_timer = 0.25f;
                        }
                    }
                }
            } else {
                ++i;
            }
            continue;
        }

        float dx_p = player_feet.x - m.pos.x;
        float dy_p = player_feet.y - m.pos.y;
        float dz_p = player_feet.z - m.pos.z;

        int m_cx = static_cast<int>(std::floor(m.pos.x / static_cast<float>(Config::CHUNK_SIZE)));
        int m_cz = static_cast<int>(std::floor(m.pos.z / static_cast<float>(Config::CHUNK_SIZE)));
        float far_xz_sq = dx_p * dx_p + dz_p * dz_p;
        bool far_hostile_despawn = def.hostile && !m.is_aggro && far_xz_sq > 52.0f * 52.0f &&
                                   (Config::rand_float(0.0f, 1.0f) < 0.008f);
        if (std::max(std::abs(m_cx - p_cx), std::abs(m_cz - p_cz)) > sim_chunks + 1 || m.pos.y < -15.0f || far_hostile_despawn) {
            mobs.erase(mobs.begin() + i);
            continue;
        }

        if (m.hurt_timer > 0.0f)      m.hurt_timer = std::max(0.0f, m.hurt_timer - dt);
        if (m.attack_cooldown > 0.0f) m.attack_cooldown = std::max(0.0f, m.attack_cooldown - dt);
        if (m.jump_cooldown > 0.0f)   m.jump_cooldown = std::max(0.0f, m.jump_cooldown - dt);
        if (m.flee_timer > 0.0f)      m.flee_timer = std::max(0.0f, m.flee_timer - dt);
        if (m.love_timer > 0.0f)      m.love_timer = std::max(0.0f, m.love_timer - dt);
        if (m.breed_cooldown > 0.0f)  m.breed_cooldown = std::max(0.0f, m.breed_cooldown - dt);

        bool feet_w = false, body_w = false, head_w = false;
        Vector3 m_eye = { m.pos.x, m.pos.y + m.height * 0.82f, m.pos.z };
        world.query_water_state(m_eye, m.pos.y, feet_w, body_w, head_w);
        bool head_lava = false;
        world.query_lava_state(m_eye, m.pos.y, m.in_lava, head_lava);
        m.in_water = feet_w || body_w;

        if (def.burns_in_daylight && is_daylight && !m.in_water) {
            uint8_t raw_l = world.get_light(static_cast<int>(std::round(m.pos.x)),
                                            std::clamp(static_cast<int>(std::round(m.pos.y + m.height)), 0, Config::GRID_Y - 1),
                                            static_cast<int>(std::round(m.pos.z)));
            if (VoxelLighting::get_sunlight(raw_l) >= 13) {
                m.burn_timer = std::max(m.burn_timer, 2.5f);
            }
        }
        if (m.in_lava) {
            m.burn_timer = 4.0f;
            m.lava_tick_timer += dt;
            if (m.lava_tick_timer >= 0.45f) {
                m.lava_tick_timer = 0.0f;
                m.health -= 4;
                m.hurt_timer = 0.35f;
            }
        } else {
            m.lava_tick_timer = 0.45f;
        }

        if (m.in_water) {
            m.burn_timer = 0.0f;
            m.burn_tick_timer = 0.0f;
        } else if (m.burn_timer > 0.0f) {
            m.burn_timer = std::max(0.0f, m.burn_timer - dt);
            m.burn_tick_timer += dt;
            if (m.burn_tick_timer >= 0.95f) {
                m.burn_tick_timer = 0.0f;
                m.health -= 2;
                m.hurt_timer = 0.30f;
            }
        }

        if (m.health <= 0) {
            begin_mob_death(m, def);
            ++i;
            continue;
        }

        float dist_xz = std::sqrt(dx_p * dx_p + dz_p * dz_p);
        bool chasing = false;
        float target_yaw = m.wander_yaw;
        float move_speed = 0.0f;
        bool custom_move_vec = false;
        float wish_dir_x = 0.0f;
        float wish_dir_z = 0.0f;

        if (def.hostile) {
            if (!player_alive || player_spectator || std::abs(dy_p) >= 12.0f) {
                m.is_aggro = false;
            } else if (!m.is_aggro && dist_xz <= def.aggro_start) {
                m.is_aggro = true;
            } else if (m.is_aggro && dist_xz > def.aggro_lose) {
                m.is_aggro = false;
            }
            chasing = m.is_aggro;
            if (chasing) {
                if (def.ranged_attack) {
                    Vector3 skel_eye = { m.pos.x, m.pos.y + m.height * 0.84f, m.pos.z };
                    Vector3 aim_target = { player_eye_pos.x, player_eye_pos.y - 0.16f, player_eye_pos.z };
                    m.has_los = (dist_xz <= def.aggro_lose) && has_clear_los(world, skel_eye, aim_target);

                    target_yaw = std::atan2(dx_p, dz_p) * RAD2DEG;
                    m.strafe_timer -= dt;
                    if (m.strafe_timer <= 0.0f) {
                        m.strafe_dir = -m.strafe_dir;
                        m.strafe_timer = Config::rand_float(1.6f, 3.2f);
                    }

                    float nx_p = dx_p / std::max(dist_xz, 0.001f);
                    float nz_p = dz_p / std::max(dist_xz, 0.001f);
                    float perp_x = -nz_p * m.strafe_dir;
                    float perp_z =  nx_p * m.strafe_dir;
                    custom_move_vec = true;

                    if (!m.has_los || dist_xz > def.preferred_max_dist) {
                        wish_dir_x = nx_p + perp_x * 0.25f;
                        wish_dir_z = nz_p + perp_z * 0.25f;
                        move_speed = def.active_speed;
                    } else if (dist_xz < def.preferred_min_dist) {
                        wish_dir_x = -nx_p * 0.72f + perp_x * 0.68f;
                        wish_dir_z = -nz_p * 0.72f + perp_z * 0.68f;
                        move_speed = def.active_speed * 0.78f;
                    } else {
                        wish_dir_x = perp_x;
                        wish_dir_z = perp_z;
                        move_speed = def.active_speed * 0.54f;
                    }
                    float wl = std::sqrt(wish_dir_x * wish_dir_x + wish_dir_z * wish_dir_z);
                    if (wl > 1e-4f) {
                        wish_dir_x /= wl;
                        wish_dir_z /= wl;
                    }

                    // Carga y disparo de flecha balística con arco
                    if (m.has_los && dist_xz <= def.aggro_lose * 0.90f) {
                        if (m.ranged_cooldown > 0.0f) {
                            m.ranged_cooldown = std::max(0.0f, m.ranged_cooldown - dt);
                            m.ranged_charge = 0.0f;
                        } else {
                            m.ranged_charge += dt / std::max(0.20f, def.bow_draw_duration);
                            if (m.ranged_charge >= 1.0f) {
                                Vector3 launch_pos = {
                                    m.pos.x + nx_p * 0.36f,
                                    m.pos.y + 1.38f,
                                    m.pos.z + nz_p * 0.36f
                                };
                                Vector3 dvec = Vector3Subtract(aim_target, launch_pos);
                                float dlen = std::max(0.5f, Vector3Length(dvec));
                                float spd = def.arrow_speed;
                                float flight_t = dlen / spd;
                                Vector3 lead_pt = aim_target;
                                lead_pt.y += 0.5f * kArrowGravity * flight_t * flight_t;

                                Vector3 sdir = Vector3Normalize(Vector3Subtract(lead_pt, launch_pos));
                                sdir.x += Config::rand_float(-0.026f, 0.026f);
                                sdir.y += Config::rand_float(-0.016f, 0.016f);
                                sdir.z += Config::rand_float(-0.026f, 0.026f);
                                sdir = Vector3Normalize(sdir);

                                spawn_arrow(launch_pos, Vector3Scale(sdir, spd), std::max(1, def.attack_damage), false, false, m.id);
                                AudioManager::get().play_at(SoundType::BOW_SHOOT, launch_pos, 0.85f, 26.0f, 0.10f, 1.05f);
                                m.ranged_charge = 0.0f;
                                m.ranged_cooldown = (dist_xz < def.preferred_min_dist)
                                    ? (def.attack_cooldown * 0.78f)
                                    : def.attack_cooldown;
                            }
                        }
                    } else {
                        m.ranged_charge = std::max(0.0f, m.ranged_charge - dt * 2.5f);
                    }
                } else {
                    float tx = dx_p;
                    float tz = dz_p;
                    if (dist_xz > 1.3f && dist_xz < 7.5f) {
                        float nx = dx_p / std::max(dist_xz, 0.001f);
                        float nz = dz_p / std::max(dist_xz, 0.001f);
                        float flank = static_cast<float>((m.id % 5) - 2) * 0.55f;
                        tx += (-nz) * flank;
                        tz += nx * flank;
                    }
                    target_yaw = std::atan2(tx, tz) * RAD2DEG;
                    move_speed = def.active_speed + def.active_speed_per_size * static_cast<float>(m.slime_size);
                }
            } else {
                m.has_los = false;
                m.ranged_charge = std::max(0.0f, m.ranged_charge - dt * 3.0f);
                m.wander_timer -= dt;
                if (m.wander_timer <= 0.0f) {
                    m.wander_timer = Config::rand_float(1.6f, 4.2f);
                    if (def.burns_in_daylight && m.burn_timer > 0.0f) {
                        // Buscar sombra seca cercana cuando arde de dia (nunca dirigirse al agua)
                        float best_yaw = m.wander_yaw + Config::rand_float(-110.0f, 110.0f);
                        int best_score = 99;
                        for (int s = 0; s < 6; ++s) {
                            float ang = static_cast<float>(s) * (kTwoPi / 6.0f);
                            float px = m.pos.x + std::sin(ang) * 4.5f;
                            float pz = m.pos.z + std::cos(ang) * 4.5f;
                            if (check_mob_fluid_boundary(world, px, pz, m.pos.y, m.half_width)) continue;
                            int wx_s = static_cast<int>(std::round(px));
                            int wy_s = std::clamp(static_cast<int>(std::round(m.pos.y + 1.0f)), 0, Config::GRID_Y - 1);
                            int wz_s = static_cast<int>(std::round(pz));
                            int sc = static_cast<int>(VoxelLighting::get_sunlight(world.get_light(wx_s, wy_s, wz_s)));
                            if (sc < best_score) {
                                best_score = sc;
                                best_yaw = ang * RAD2DEG;
                            }
                        }
                        m.wander_yaw = best_yaw;
                    } else {
                        m.wander_yaw += Config::rand_float(-110.0f, 110.0f);
                    }
                }
                move_speed = (def.burns_in_daylight && m.burn_timer > 0.0f) ? def.active_speed * 0.95f : def.idle_speed;
            }
        } else {
            if (m.flee_timer > 0.0f) {
                target_yaw = m.flee_yaw + std::sin(m.flee_timer * 2.5f) * 18.0f;
                move_speed = def.active_speed;
            } else if (player_holding_wheat && player_alive && dist_xz <= 10.0f && std::abs(dy_p) < 5.0f) {
                target_yaw = std::atan2(dx_p, dz_p) * RAD2DEG;
                m.wander_paused = false;
                move_speed = (dist_xz > 2.2f) ? (def.idle_speed * 1.35f) : 0.0f;
            } else {
                m.wander_timer -= dt;
                if (m.wander_timer <= 0.0f) {
                    m.wander_paused = def.can_graze_pause && (Config::rand_float(0.0f, 1.0f) < 0.38f);
                    m.wander_timer = m.wander_paused ? Config::rand_float(1.5f, 3.6f) : Config::rand_float(2.0f, 4.8f);
                    if (!m.wander_paused) {
                        m.wander_yaw += Config::rand_float(-95.0f, 95.0f);
                    }
                }
                move_speed = m.wander_paused ? 0.0f : def.idle_speed;
            }
        }

        if (m.avoid_timer > 0.0f) {
            m.avoid_timer = std::max(0.0f, m.avoid_timer - dt);
        }

        if (m.in_water || m.in_lava) {
            // Si fue empujado al agua/lava, nadar directo hacia la orilla seca mas cercana
            custom_move_vec = false;
            target_yaw = find_dry_shore_yaw(world, m.pos, target_yaw, m.half_width, m.height);
            move_speed = std::max(move_speed, def.active_speed * 0.95f);
            m.avoid_timer = 0.0f;
        } else if (move_speed > 0.05f) {
            if (m.avoid_timer > 0.0f && (chasing || m.flee_timer > 0.0f)) {
                custom_move_vec = false;
                target_yaw = m.avoid_yaw;
            }
            float base_heading_rad = custom_move_vec ? std::atan2(wish_dir_x, wish_dir_z) : (target_yaw * DEG2RAD);
            float probe_dx = std::sin(base_heading_rad);
            float probe_dz = std::cos(base_heading_rad);
            float ahead1_x = m.pos.x + probe_dx * 0.90f;
            float ahead1_z = m.pos.z + probe_dz * 0.90f;
            float ahead2_x = m.pos.x + probe_dx * 1.55f;
            float ahead2_z = m.pos.z + probe_dz * 1.55f;

            bool water_ahead = check_mob_fluid_boundary(world, ahead1_x, ahead1_z, m.pos.y, m.half_width) ||
                               check_mob_fluid_boundary(world, ahead2_x, ahead2_z, m.pos.y, m.half_width);
            bool wall_ahead = check_mob_wall(world, ahead1_x, ahead1_z, m.pos.y, m.half_width, m.height) &&
                              check_mob_wall(world, ahead1_x, ahead1_z, m.pos.y + 1.05f, m.half_width, m.height);

            if (water_ahead || wall_ahead) {
                bool found_detour = false;
                float detour_yaw = find_clear_heading_yaw(world, m.pos, base_heading_rad * RAD2DEG,
                                                          m.half_width, m.height, m.strafe_dir, true, &found_detour);
                if (!chasing && m.flee_timer <= 0.0f) {
                    m.wander_yaw = detour_yaw;
                    target_yaw = detour_yaw;
                    m.wander_timer = Config::rand_float(1.8f, 3.8f);
                    custom_move_vec = false;
                } else if (found_detour) {
                    m.avoid_yaw = detour_yaw;
                    m.avoid_timer = 0.55f;
                    target_yaw = detour_yaw;
                    custom_move_vec = false;
                } else if (water_ahead) {
                    move_speed = 0.0f;
                }
            }
        }

        m.yaw = lerp_angle_deg(m.yaw, target_yaw, std::min(1.0f, 10.0f * dt));
        float rad = m.yaw * DEG2RAD;
        float dir_x = custom_move_vec ? wish_dir_x : std::sin(rad);
        float dir_z = custom_move_vec ? wish_dir_z : std::cos(rad);

        if (def.behavior == MobBehavior::WALKER) {
            float accel = m.grounded ? 14.0f : 5.0f;
            float want_vx = dir_x * move_speed;
            float want_vz = dir_z * move_speed;
            m.vel.x += (want_vx - m.vel.x) * std::min(1.0f, accel * dt);
            m.vel.z += (want_vz - m.vel.z) * std::min(1.0f, accel * dt);
        } else {
            m.jump_timer -= dt;
            if (m.grounded && m.jump_timer <= 0.0f) {
                float hop_tx = m.pos.x + dir_x * 1.15f;
                float hop_tz = m.pos.z + dir_z * 1.15f;
                if (!m.in_water && check_mob_fluid_boundary(world, hop_tx, hop_tz, m.pos.y, m.half_width)) {
                    float safe_yaw = find_clear_heading_yaw(world, m.pos, m.yaw, m.half_width, m.height, m.strafe_dir, true);
                    m.wander_yaw = safe_yaw;
                    m.yaw = safe_yaw;
                    rad = safe_yaw * DEG2RAD;
                    dir_x = std::sin(rad);
                    dir_z = std::cos(rad);
                }
                if (m.in_water || !check_mob_fluid_boundary(world, m.pos.x + dir_x * 1.15f, m.pos.z + dir_z * 1.15f, m.pos.y, m.half_width)) {
                    m.vel.y = def.hop_vel_base + def.hop_vel_per_size * static_cast<float>(m.slime_size);
                    m.vel.x = dir_x * move_speed;
                    m.vel.z = dir_z * move_speed;
                    m.grounded = false;
                    m.squash_y = def.squash_stretch ? 1.32f : 1.0f;
                }
                m.jump_timer = chasing ? Config::rand_float(0.45f, 0.75f) : Config::rand_float(0.95f, 1.85f);
            } else if (m.grounded) {
                m.vel.x *= std::max(0.0f, 1.0f - 10.0f * dt);
                m.vel.z *= std::max(0.0f, 1.0f - 10.0f * dt);
            }
        }

        if (m.in_water) {
            m.vel.y = std::min(3.4f, m.vel.y + 18.0f * dt);
            m.vel.x *= 0.88f;
            m.vel.z *= 0.88f;
        } else {
            m.vel.y -= kGravity * dt;
            m.vel.y = std::max(m.vel.y, -35.0f);
        }

        bool cur_near_water = !m.in_water && check_mob_fluid_boundary(world, m.pos.x, m.pos.z, m.pos.y, m.half_width);
        auto blocks_fluid_step = [&](float nx, float nz) -> bool {
            if (m.in_water) return false;
            if (is_fluid_hazard_at(world, nx, m.pos.y, nz)) return true;
            return !cur_near_water && check_mob_fluid_boundary(world, nx, nz, m.pos.y, m.half_width);
        };

        bool blocked_x = false;
        bool blocked_z = false;
        float cand_x = m.pos.x + m.vel.x * dt;
        bool water_x = blocks_fluid_step(cand_x, m.pos.z);
        if (!water_x && !check_mob_wall(world, cand_x, m.pos.z, m.pos.y, m.half_width, m.height)) {
            m.pos.x = cand_x;
        } else {
            blocked_x = true;
            m.vel.x = 0.0f;
        }

        float cand_z = m.pos.z + m.vel.z * dt;
        bool water_z = blocks_fluid_step(m.pos.x, cand_z);
        if (!water_z && !check_mob_wall(world, m.pos.x, cand_z, m.pos.y, m.half_width, m.height)) {
            m.pos.z = cand_z;
        } else {
            blocked_z = true;
            m.vel.z = 0.0f;
        }

        if ((blocked_x || blocked_z) && def.ranged_attack && chasing) {
            m.strafe_dir = -m.strafe_dir;
        }
        bool tried_step_jump = false;
        if (def.behavior == MobBehavior::WALKER && m.jump_cooldown <= 0.0f && (blocked_x || blocked_z)) {
            if (m.in_water) {
                m.vel.y = 6.4f;
                m.jump_cooldown = 0.55f;
                tried_step_jump = true;
            } else if (m.grounded && !(water_x || water_z)) {
                float probe_x = m.pos.x + dir_x * 0.50f;
                float probe_z = m.pos.z + dir_z * 0.50f;
                if (!check_mob_fluid_boundary(world, probe_x, probe_z, m.pos.y + 1.05f, m.half_width) &&
                    !check_mob_wall(world, probe_x, probe_z, m.pos.y + 1.05f, m.half_width, m.height)) {
                    m.vel.y = 7.6f;
                    m.grounded = false;
                    m.jump_cooldown = 0.85f;
                    tried_step_jump = true;
                }
            }
        }
        if ((blocked_x || blocked_z) && !tried_step_jump && !m.in_water) {
            float detour = find_clear_heading_yaw(world, m.pos, target_yaw, m.half_width, m.height, m.strafe_dir, true);
            if (!chasing && m.flee_timer <= 0.0f) {
                m.wander_yaw = detour;
                m.wander_timer = Config::rand_float(1.6f, 3.4f);
            } else {
                m.avoid_yaw = detour;
                m.avoid_timer = 0.65f;
            }
        }

        float moved_dx = m.pos.x - m.prev_pos.x;
        float moved_dz = m.pos.z - m.prev_pos.z;
        float moved_h = std::sqrt(moved_dx * moved_dx + moved_dz * moved_dz);
        if (move_speed > 0.35f && moved_h < 0.25f * move_speed * dt) {
            m.stuck_timer += dt;
            if (m.stuck_timer >= 0.45f) {
                m.strafe_dir = -m.strafe_dir;
                float esc = find_clear_heading_yaw(world, m.pos, target_yaw + 100.0f * m.strafe_dir,
                                                   m.half_width, m.height, m.strafe_dir, !m.in_water);
                if (!chasing && m.flee_timer <= 0.0f) {
                    m.wander_yaw = esc;
                    m.wander_timer = Config::rand_float(1.8f, 3.6f);
                } else {
                    m.avoid_yaw = esc;
                    m.avoid_timer = 0.85f;
                }
                m.stuck_timer = 0.0f;
            }
        } else {
            m.stuck_timer = std::max(0.0f, m.stuck_timer - dt * 2.0f);
        }

        m.pos.y += m.vel.y * dt;
        m.grounded = false;
        float ground_y = get_mob_surface_height(world, m.pos.x, m.pos.z, m.pos.y, m.half_width);
        if (m.vel.y <= 0.0f && ground_y > -900.0f) {
            float diff = ground_y - m.pos.y;
            if (diff >= -0.45f && diff <= 0.85f) {
                if (m.vel.y < -2.2f && def.squash_stretch) {
                    m.squash_y = 0.62f;
                }
                m.pos.y = ground_y;
                m.vel.y = 0.0f;
                m.grounded = true;
            }
        }

        m.squash_y += (1.0f - m.squash_y) * std::min(1.0f, 10.0f * dt);
        float hspeed = std::sqrt(m.vel.x * m.vel.x + m.vel.z * m.vel.z);
        m.walk_phase += hspeed * dt * 3.1f;
        m.head_bob_phase += dt * (m.wander_paused ? 3.2f : 1.6f);

        ++i;
    }

    // 3. Separacion anti-amontonamiento mob-vs-mob y mob-vs-jugador
    const size_t count = mobs.size();
    for (int iter = 0; iter < 2; ++iter) {
        for (size_t i = 0; i < count; ++i) {
            for (size_t j = i + 1; j < count; ++j) {
                MobEntity& a = mobs[i];
                MobEntity& b = mobs[j];
                if (a.is_dying || b.is_dying) continue;
                if (a.pos.y >= b.pos.y + b.height || b.pos.y >= a.pos.y + a.height) continue;

                float dx = b.pos.x - a.pos.x;
                float dz = b.pos.z - a.pos.z;
                float d2 = dx * dx + dz * dz;
                float min_dist = (a.half_width + b.half_width) * 1.18f;
                if (d2 >= min_dist * min_dist) continue;

                float d = std::sqrt(d2);
                float nx = 0.0f, nz = 0.0f;
                if (d > 1e-4f) {
                    nx = dx / d;
                    nz = dz / d;
                } else {
                    float ang = static_cast<float>((a.id * 17 - b.id * 9) % 360) * DEG2RAD;
                    nx = std::cos(ang);
                    nz = std::sin(ang);
                }

                float push = (min_dist - d) * 0.52f;
                float ax = a.pos.x - nx * push;
                float az = a.pos.z - nz * push;
                if (!check_mob_wall(world, ax, az, a.pos.y, a.half_width, a.height) &&
                    (a.in_water || !check_mob_fluid_boundary(world, ax, az, a.pos.y, a.half_width))) {
                    a.pos.x = ax;
                    a.pos.z = az;
                }
                float bx = b.pos.x + nx * push;
                float bz = b.pos.z + nz * push;
                if (!check_mob_wall(world, bx, bz, b.pos.y, b.half_width, b.height) &&
                    (b.in_water || !check_mob_fluid_boundary(world, bx, bz, b.pos.y, b.half_width))) {
                    b.pos.x = bx;
                    b.pos.z = bz;
                }

                float rel_v = (b.vel.x - a.vel.x) * nx + (b.vel.z - a.vel.z) * nz;
                if (rel_v < 0.0f) {
                    float imp = -rel_v * 0.5f;
                    a.vel.x -= nx * imp; a.vel.z -= nz * imp;
                    b.vel.x += nx * imp; b.vel.z += nz * imp;
                }
            }
        }
    }

    if (player_alive && !player_spectator) {
        for (auto& m : mobs) {
            if (m.is_dying) continue;
            const MobDefinition& def = MobRegistry::get(m.def_idx);

            if (m.pos.y < player_feet.y + Config::PLAYER_HEIGHT && player_feet.y < m.pos.y + m.height) {
                float dx = m.pos.x - player_feet.x;
                float dz = m.pos.z - player_feet.z;
                float d2 = dx * dx + dz * dz;
                float min_p = m.half_width + 0.42f;
                if (d2 < min_p * min_p) {
                    float d = std::sqrt(d2);
                    float nx = (d > 1e-4f) ? (dx / d) : std::sin(m.id * 1.1f);
                    float nz = (d > 1e-4f) ? (dz / d) : std::cos(m.id * 1.1f);
                    float px = player_feet.x + nx * min_p;
                    float pz = player_feet.z + nz * min_p;
                    if (!check_mob_wall(world, px, pz, m.pos.y, m.half_width, m.height)) {
                        m.pos.x = px;
                        m.pos.z = pz;
                    }
                }
            }

            if (def.hostile && !def.ranged_attack && m.attack_cooldown <= 0.0f) {
                float dx_p = player_feet.x - m.pos.x;
                float dz_p = player_feet.z - m.pos.z;
                float dist_xz = std::sqrt(dx_p * dx_p + dz_p * dz_p);
                float reach = m.half_width + def.attack_reach;
                float dy_hit = std::abs((player_feet.y + 0.9f) - (m.pos.y + m.height * 0.5f));
                if (dist_xz <= reach && dy_hit <= 1.65f) {
                    const MobSizeVariant* sv = def.find_variant(m.slime_size);
                    int atk_dmg = sv ? sv->attack_damage : def.attack_damage;
                    if (atk_dmg > 0) {
                        damage_player_cb(atk_dmg, def.death_message);
                        m.attack_cooldown = def.attack_cooldown;
                    }
                }
            }
        }
    }

    // 4. Proyectiles (flechas del jugador y esqueletos)
    Vector3 player_collect_c = { player_feet.x, player_feet.y + 0.85f, player_feet.z };
    for (size_t ai = 0; ai < arrows.size();) {
        ArrowProjectile& a = arrows[ai];
        a.prev_pos = a.pos;
        a.age += dt;
        if (a.shake_timer > 0.0f) {
            a.shake_timer = std::max(0.0f, a.shake_timer - dt);
        }

        if (a.stuck) {
            a.stuck_timer -= dt;
            // Si minaron el terreno bajo la flecha clavada, vuelve a caer
            Vector3 probe = Vector3Add(a.pos, Vector3Scale(a.dir, 0.14f));
            if (!is_solid_for_mob(world, probe.x, probe.y, probe.z) &&
                !is_solid_for_mob(world, a.pos.x, a.pos.y, a.pos.z)) {
                a.stuck = false;
                a.vel = { 0.0f, -1.0f, 0.0f };
            } else if (a.from_player && player_ui && player_alive && !player_spectator && a.age > 0.35f &&
                       Vector3DistanceSqr(a.pos, player_collect_c) <= 1.55f * 1.55f) {
                player_ui->add_item(Config::ITEM_ARROW, 1);
                player_ui->push_pickup_toast_item(Config::ITEM_ARROW, 1);
                AudioManager::get().play(SoundType::PICKUP_ITEM, 0.72f, 0.14f);
                arrows.erase(arrows.begin() + ai);
                continue;
            } else if (a.stuck_timer <= 0.0f || a.pos.y < -15.0f) {
                arrows.erase(arrows.begin() + ai);
                continue;
            }
            ++ai;
            continue;
        }

        bool arrow_removed = false;
        constexpr int kArrowSubSteps = 4;
        float sub_dt = dt / static_cast<float>(kArrowSubSteps);

        for (int s = 0; s < kArrowSubSteps; ++s) {
            int wx = static_cast<int>(std::floor(a.pos.x + 0.5f));
            int wy = static_cast<int>(std::floor(a.pos.y + 0.5f));
            int wz = static_cast<int>(std::floor(a.pos.z + 0.5f));
            bool in_w = (world.get_water_level(wx, wy, wz) > 0);
            if (in_w) {
                a.vel.x *= std::max(0.0f, 1.0f - 4.5f * sub_dt);
                a.vel.z *= std::max(0.0f, 1.0f - 4.5f * sub_dt);
                a.vel.y -= (kArrowGravity * 0.45f) * sub_dt;
            } else {
                a.vel.y -= kArrowGravity * sub_dt;
            }

            float spd = Vector3Length(a.vel);
            if (spd > 0.25f) {
                a.dir = Vector3Scale(a.vel, 1.0f / spd);
            }

            Vector3 seg_a = a.pos;
            Vector3 seg_b = Vector3Add(a.pos, Vector3Scale(a.vel, sub_dt));

            // Comprobar primer impacto con terreno sólido a lo largo del sub-paso
            float terrain_t = 2.0f;
            Vector3 terrain_pt = seg_b;
            constexpr int kTerrainSamples = 4;
            for (int k = 1; k <= kTerrainSamples; ++k) {
                float u = static_cast<float>(k) / static_cast<float>(kTerrainSamples);
                Vector3 p = Vector3Lerp(seg_a, seg_b, u);
                if (is_solid_for_mob(world, p.x, p.y, p.z)) {
                    terrain_t = u;
                    terrain_pt = Vector3Lerp(seg_a, seg_b, std::max(0.0f, u - 0.12f));
                    break;
                }
            }

            // Comprobar impacto contra mobs activos
            int hit_mob_id = -1;
            float best_t = terrain_t;
            Vector3 hit_pt = terrain_pt;
            for (const auto& m : mobs) {
                if (m.is_dying) continue;
                if (!a.from_player && m.id == a.shooter_id && a.age < 0.25f) continue;
                float pad = 0.08f;
                Vector3 bmin = { m.pos.x - m.half_width - pad, m.pos.y, m.pos.z - m.half_width - pad };
                Vector3 bmax = { m.pos.x + m.half_width + pad, m.pos.y + m.height + pad, m.pos.z + m.half_width + pad };
                float mt = 2.0f;
                Vector3 mpt = {};
                if (segment_intersects_aabb(seg_a, seg_b, bmin, bmax, mt, mpt) && mt < best_t) {
                    best_t = mt;
                    hit_pt = mpt;
                    hit_mob_id = m.id;
                }
            }

            // Comprobar impacto contra jugador
            bool hit_player = false;
            if (!a.from_player && player_alive && !player_spectator) {
                Vector3 pmin = { player_feet.x - 0.34f, player_feet.y, player_feet.z - 0.34f };
                Vector3 pmax = { player_feet.x + 0.34f, player_feet.y + Config::PLAYER_HEIGHT, player_feet.z + 0.34f };
                float pt = 2.0f;
                Vector3 ppt = {};
                if (segment_intersects_aabb(seg_a, seg_b, pmin, pmax, pt, ppt) && pt < best_t) {
                    best_t = pt;
                    hit_pt = ppt;
                    hit_mob_id = -1;
                    hit_player = true;
                }
            }

            if (hit_player) {
                damage_player_cb(a.damage, "Abatido por una flecha de Esqueleto");
                AudioManager::get().play_at(SoundType::ARROW_HIT, hit_pt, 0.90f, 24.0f, 0.08f, 1.0f);
                arrows.erase(arrows.begin() + ai);
                arrow_removed = true;
                break;
            }

            if (hit_mob_id >= 0) {
                Vector3 out_hp = hit_pt;
                Color out_hc = Color{ 205, 55, 55, 255 };
                if (damage_mob(hit_mob_id, a.damage, a.dir, a.crit ? 8.5f : 5.5f, a.crit, drops, out_hp, out_hc)) {
                    AudioManager::get().play_at(SoundType::ARROW_HIT, hit_pt, 0.92f, 26.0f, 0.08f, a.crit ? 1.25f : 1.05f);
                    if (a.from_player && on_player_arrow_hit_cb) {
                        on_player_arrow_hit_cb(hit_pt, out_hc, a.crit);
                    }
                }
                arrows.erase(arrows.begin() + ai);
                arrow_removed = true;
                break;
            }

            if (terrain_t <= 1.0f) {
                a.pos = terrain_pt;
                a.vel = { 0.0f, 0.0f, 0.0f };
                a.stuck = true;
                a.shake_timer = 0.36f;
                a.stuck_timer = a.from_player ? 20.0f : 8.0f;
                AudioManager::get().play_at(SoundType::ARROW_HIT, terrain_pt, 0.72f, 22.0f, 0.12f, 0.92f);
                break;
            }

            a.pos = seg_b;
        }

        if (!arrow_removed) {
            if (a.pos.y < -15.0f || a.age > 30.0f) {
                arrows.erase(arrows.begin() + ai);
            } else {
                ++ai;
            }
        }
    }
}

bool MobSystem::try_feed_mob(int mob_id, Vector3& out_fx_pos) {
    for (auto& m : mobs) {
        if (m.id != mob_id || m.is_dying) continue;
        if (m.def_idx < 0 || m.def_idx >= (int)MobRegistry::all().size()) return false;
        const MobDefinition& def = MobRegistry::get(m.def_idx);
        if (def.hostile) return false;
        if (m.breed_cooldown > 0.0f || m.love_timer > 0.0f) return false;
        m.love_timer = 20.0f;
        m.health = std::min(m.max_health, m.health + 2);
        out_fx_pos = { m.pos.x, m.pos.y + m.height * 0.85f, m.pos.z };
        return true;
    }
    return false;
}

bool MobSystem::has_nearby_hostile(Vector3 pos, float radius) const {
    float r2 = radius * radius;
    for (const auto& m : mobs) {
        if (m.is_dying || m.def_idx < 0) continue;
        if (!MobRegistry::get(m.def_idx).hostile) continue;
        float dx = m.pos.x - pos.x;
        float dy = (m.pos.y + m.height * 0.5f) - pos.y;
        float dz = m.pos.z - pos.z;
        if (dx * dx + dy * dy + dz * dz <= r2) {
            return true;
        }
    }
    return false;
}

void MobSystem::draw(const Camera3D& camera, World& world, float day_light_intensity, float partial_ticks,
                     Vector3 dyn_light_pos, Vector3 /*dyn_light_col*/, float dyn_light_radius) const {
    if (mobs.empty() && arrows.empty()) return;

    rlSetTexture(0);
    rlEnableDepthTest();
    rlEnableDepthMask();
    rlEnableBackfaceCulling();

    auto sample_mob_light = [&](Vector3 p) -> float {
        int wx = static_cast<int>(std::round(p.x));
        int wy = std::clamp(static_cast<int>(std::round(p.y)), 0, Config::GRID_Y - 1);
        int wz = static_cast<int>(std::round(p.z));
        uint8_t raw = world.get_light(wx, wy, wz);
        float sun_l = (static_cast<float>(VoxelLighting::get_sunlight(raw)) / 15.0f) * day_light_intensity;
        float blk_l = static_cast<float>(VoxelLighting::get_blocklight(raw)) / 15.0f;
        float dyn_l = 0.0f;
        if (dyn_light_radius > 0.1f) {
            float d = Vector3Distance(p, dyn_light_pos);
            float att = std::clamp(1.0f - d / dyn_light_radius, 0.0f, 1.0f);
            dyn_l = att * att;
        }
        return std::clamp(std::max({ sun_l, blk_l, dyn_l }), 0.16f, 1.0f);
    };

    auto draw_pass = [&](bool translucent_pass) {
        unsigned int bound_tex = 0;
        rlSetTexture(0);
        for (const auto& m : mobs) {
            const MobDefinition& def = MobRegistry::get(m.def_idx);
            const bool use_art = (def.mesh_model && !def.mesh_model->parts.empty());
            bool has_pass_groups = false;
            if (use_art) {
                for (const auto& part : def.mesh_model->parts) {
                    if (part.translucent == translucent_pass) {
                        has_pass_groups = true;
                        break;
                    }
                }
            } else {
                for (const auto& grp : def.groups) {
                    if (grp.translucent_pass == translucent_pass) {
                        has_pass_groups = true;
                        break;
                    }
                }
            }
            if (!has_pass_groups) continue;

            Vector3 rpos = Vector3Lerp(m.prev_pos, m.pos, partial_ticks);
            if (Vector3DistanceSqr(rpos, camera.position) > 84.0f * 84.0f) continue;

            unsigned int want_tex = (!use_art && def.has_texture) ? def.texture.id : 0;
            if (want_tex != bound_tex) {
                rlDrawRenderBatchActive();
                rlSetTexture(want_tex);
                bound_tex = want_tex;
            }

            float ryaw = lerp_angle_deg(m.prev_yaw, m.yaw, partial_ticks);
            float light = sample_mob_light({ rpos.x, rpos.y + m.height * 0.55f, rpos.z });
            float death_u = m.is_dying
                ? std::clamp((m.prev_death_timer + (m.death_timer - m.prev_death_timer) * partial_ticks) / kDeathDuration, 0.0f, 1.0f)
                : 0.0f;
            float death_roll = m.is_dying ? ((1.0f - (1.0f - death_u) * (1.0f - death_u)) * 90.0f * m.death_fall_dir) : 0.0f;
            float hurt_mix = 0.0f;
            if (!m.is_dying && m.hurt_timer > 0.33f) {
                hurt_mix = translucent_pass ? 1.65f : 1.82f;
            } else if (m.is_dying || m.hurt_timer > 0.20f) {
                hurt_mix = translucent_pass ? 0.55f : 0.68f;
            }

            rlPushMatrix();
                rlTranslatef(rpos.x, rpos.y, rpos.z);
                rlRotatef(ryaw, 0.0f, 1.0f, 0.0f);
                if (death_roll != 0.0f) rlRotatef(death_roll, 0.0f, 0.0f, 1.0f);
                if (def.squash_stretch) {
                    float rsq = m.prev_squash_y + (m.squash_y - m.prev_squash_y) * partial_ticks;
                    float inv_xz = 1.0f / std::sqrt(std::max(0.35f, rsq));
                    rlScalef(inv_xz, rsq, inv_xz);
                }
                if (use_art) {
                    render_articulated_mob(m, def, translucent_pass, light, hurt_mix, partial_ticks);
                } else {
                    for (const auto& grp : def.groups) {
                        if (grp.translucent_pass == translucent_pass) {
                            render_model_group(m, def, grp, light, hurt_mix);
                        }
                    }
                }
            rlPopMatrix();
        }
    };

    // Pass 0: Sombras basicas estilo Minecraft conformadas al terreno bajo cada mob
    if (!mobs.empty()) {
        rlDrawRenderBatchActive();
        rlDisableDepthMask();
        rlEnableColorBlend();
        rlDisableBackfaceCulling();
        rlSetTexture(Config::PIXEL_ART_ENABLED ? get_mob_shadow_tex_pixelart().id : get_mob_shadow_tex().id);
        for (const auto& m : mobs) {
            Vector3 rpos = Vector3Lerp(m.prev_pos, m.pos, partial_ticks);
            if (Vector3DistanceSqr(rpos, camera.position) > 48.0f * 48.0f) continue;
            float light = sample_mob_light({ rpos.x, rpos.y + m.height * 0.55f, rpos.z });
            float death_u = m.is_dying
                ? std::clamp((m.prev_death_timer + (m.death_timer - m.prev_death_timer) * partial_ticks) / kDeathDuration, 0.0f, 1.0f)
                : 0.0f;
            draw_mob_shadow(world, m, rpos, light, death_u);
        }
        rlDrawRenderBatchActive();
        rlSetTexture(0);
        rlEnableBackfaceCulling();
        rlEnableDepthMask();
    }

    // Pass 1: Grupos opacos + flechas en vuelo/clavadas
    draw_pass(false);
    if (!arrows.empty()) {
        rlDrawRenderBatchActive();
        rlSetTexture(0);
        rlDisableBackfaceCulling();
        for (const auto& a : arrows) {
            Vector3 rpos = a.stuck ? a.pos : Vector3Lerp(a.prev_pos, a.pos, partial_ticks);
            if (Vector3DistanceSqr(rpos, camera.position) > 90.0f * 90.0f) continue;
            float l = sample_mob_light(rpos);
            draw_arrow_3d(a, rpos, l);
        }
        rlDrawRenderBatchActive();
        rlEnableBackfaceCulling();
    }

    // Pass 2: Grupos translucidos (ej. capa externa del Slime)
    rlDrawRenderBatchActive();
    rlDisableDepthMask();
    rlEnableColorBlend();
    draw_pass(true);
    rlDrawRenderBatchActive();

    // Pass 3: Planos animados de fuego estilo Minecraft sobre mobs incendiados
    Texture2D fire_tex = get_mob_fire_tex();
    float fire_time = static_cast<float>(GetTime());
    bool drew_fire = false;
    for (const auto& m : mobs) {
        if (m.burn_timer <= 0.0f) continue;
        Vector3 rpos = Vector3Lerp(m.prev_pos, m.pos, partial_ticks);
        if (Vector3DistanceSqr(rpos, camera.position) > 84.0f * 84.0f) continue;

        if (!drew_fire) {
            rlDrawRenderBatchActive();
            rlDisableBackfaceCulling();
            rlSetTexture(fire_tex.id);
            drew_fire = true;
        }
        const MobDefinition& def = MobRegistry::get(m.def_idx);
        float ryaw = lerp_angle_deg(m.prev_yaw, m.yaw, partial_ticks);
        float death_u = m.is_dying
            ? std::clamp((m.prev_death_timer + (m.death_timer - m.prev_death_timer) * partial_ticks) / kDeathDuration, 0.0f, 1.0f)
            : 0.0f;
        float death_roll = m.is_dying ? ((1.0f - (1.0f - death_u) * (1.0f - death_u)) * 90.0f * m.death_fall_dir) : 0.0f;

        rlPushMatrix();
            rlTranslatef(rpos.x, rpos.y, rpos.z);
            rlRotatef(ryaw, 0.0f, 1.0f, 0.0f);
            if (death_roll != 0.0f) rlRotatef(death_roll, 0.0f, 0.0f, 1.0f);
            if (def.squash_stretch) {
                float rsq = m.prev_squash_y + (m.squash_y - m.prev_squash_y) * partial_ticks;
                float inv_xz = 1.0f / std::sqrt(std::max(0.35f, rsq));
                rlScalef(inv_xz, rsq, inv_xz);
            }
            draw_mob_fire_planes(m, fire_time);
        rlPopMatrix();
    }
    if (drew_fire) {
        rlDrawRenderBatchActive();
    }

    rlEnableDepthMask();
    rlEnableBackfaceCulling();
    rlSetTexture(0);
}

void MobSystem::draw_health_bars(const Camera3D& camera) const {
    for (const auto& m : mobs) {
        if (m.is_dying) continue;
        if (m.health >= m.max_health && m.hurt_timer <= 0.0f) continue;
        float d2 = Vector3DistanceSqr(m.pos, camera.position);
        if (d2 > 28.0f * 28.0f) continue;

        Vector3 head = { m.pos.x, m.pos.y + m.height + 0.35f, m.pos.z };
        Vector3 to_head = Vector3Subtract(head, camera.position);
        Vector3 fwd = Vector3Normalize(Vector3Subtract(camera.target, camera.position));
        if (Vector3DotProduct(to_head, fwd) <= 0.1f) continue;

        Vector2 screen = GetWorldToScreen(head, camera);
        if (screen.x < -60 || screen.x > GetScreenWidth() + 60 || screen.y < -60 || screen.y > GetScreenHeight() + 60) continue;

        int bar_w = 52;
        int bar_h = 6;
        int bx = static_cast<int>(screen.x) - bar_w / 2;
        int by = static_cast<int>(screen.y);
        float frac = std::clamp(static_cast<float>(m.health) / static_cast<float>(m.max_health), 0.0f, 1.0f);

        DrawRectangle(bx - 1, by - 1, bar_w + 2, bar_h + 2, Fade(BLACK, 0.72f));
        DrawRectangle(bx, by, static_cast<int>(bar_w * frac), bar_h, (frac > 0.45f) ? Color{ 70, 210, 80, 240 } : Color{ 230, 65, 55, 240 });
    }
}

bool MobSystem::run_ai_spawn_self_test() {
    World world(Material{}, Material{}, Material{});
    for (int cx = 0; cx <= 2; ++cx) {
        auto ch = std::make_shared<Chunk>(cx, 0);
        for (int lx = 0; lx <= Config::CHUNK_SIZE; ++lx) {
            for (int lz = 0; lz <= Config::CHUNK_SIZE; ++lz) {
                for (int y = 0; y < Config::GRID_Y; ++y) {
                    auto& v = ch->voxels[ch->get_idx(lx, y, lz)];
                    if (y < 40) {
                        v.block = Config::STONE;
                        v.density = 1.0f;
                    } else if (y == 40) {
                        v.block = Config::GRASS;
                        v.density = 1.0f;
                    } else {
                        v.block = Config::AIR;
                        v.density = -1.0f;
                    }
                    v.water = 0;
                    v.rotation = 0;
                }
            }
        }
        ch->is_ready = true;
        world.insert_chunk_for_test(cx, 0, std::move(ch));
    }

    auto set_vox = [&](int wx, int wy, int wz, uint8_t blk, float dens, uint8_t wat = 0) {
        int cx = static_cast<int>(std::floor(static_cast<float>(wx) / static_cast<float>(Config::CHUNK_SIZE)));
        int cz = static_cast<int>(std::floor(static_cast<float>(wz) / static_cast<float>(Config::CHUNK_SIZE)));
        int lx = wx - cx * Config::CHUNK_SIZE;
        int lz = wz - cz * Config::CHUNK_SIZE;
        if (Chunk* c = world.get_chunk(cx, cz)) {
            auto& v = c->voxels[c->get_idx(lx, wy, lz)];
            v.block = blk;
            v.density = dens;
            v.water = wat;
        }
    };

    // 1. Lago de agua en x=7..10, z=6..10, y=40
    for (int x = 7; x <= 10; ++x) {
        for (int z = 6; z <= 10; ++z) {
            set_vox(x, 40, z, Config::WATER, -1.0f, 8);
        }
    }

    // 2. Vidrio en el suelo (x=13,y=40,z=8) y plataforma flotante de vidrio (x=15,y=43,z=8)
    set_vox(13, 40, 8, Config::GLASS, -1.0f, 0);
    set_vox(15, 43, 8, Config::GLASS, -1.0f, 0);

    // 3. Arbol completo en (21, 41..46, 8) con tronco WOOD y copa LEAVES
    for (int ty = 41; ty <= 44; ++ty) {
        set_vox(21, ty, 8, Config::WOOD, 0.38f, 0);
    }
    for (int dx = -2; dx <= 2; ++dx) {
        for (int dz = -2; dz <= 2; ++dz) {
            for (int ly = 43; ly <= 45; ++ly) {
                if (dx == 0 && dz == 0 && ly <= 44) continue;
                set_vox(21 + dx, ly, 8 + dz, Config::LEAVES, 0.55f, 0);
            }
        }
    }

    // --- Verificaciones de spawn ---
    float grass_y = world.get_spawn_surface_y(3.0f, 3.0f);
    if (!is_valid_mob_spawn_spot(world, 3.0f, grass_y, 3.0f, false)) {
        std::cerr << "[VERIFY-MOBS] FAIL: grass spot rejected (y=" << grass_y << ")\n";
        return false;
    }

    float water_y = world.get_spawn_surface_y(8.5f, 8.0f);
    if (is_valid_mob_spawn_spot(world, 8.5f, water_y, 8.0f, false)) {
        std::cerr << "[VERIFY-MOBS] FAIL: allowed spawn on water\n";
        return false;
    }

    float glass_floor_y = world.get_spawn_surface_y(13.0f, 8.0f);
    if (is_valid_mob_spawn_spot(world, 13.0f, glass_floor_y, 8.0f, false)) {
        std::cerr << "[VERIFY-MOBS] FAIL: allowed spawn on glass floor\n";
        return false;
    }

    float glass_roof_y = world.get_spawn_surface_y(15.0f, 8.0f);
    if (is_valid_mob_spawn_spot(world, 15.0f, glass_roof_y, 8.0f, false)) {
        std::cerr << "[VERIFY-MOBS] FAIL: allowed spawn on glass roof\n";
        return false;
    }

    // Copa del arbol (con o sin bloqueo de tronco) no debe spawnear sobre hojas ni sobre tronco
    float tree_leaf_y = world.get_spawn_surface_y(22.0f, 8.0f);
    set_vox(22, 42, 8, Config::LEAVES, 0.55f, 0);
    if (is_valid_mob_spawn_spot(world, 22.0f, tree_leaf_y, 8.0f, false) ||
        is_valid_mob_spawn_spot(world, 22.0f, 42.5f, 8.0f, false) ||
        is_valid_mob_spawn_spot(world, 22.0f, 45.5f, 8.0f, false)) {
        std::cerr << "[VERIFY-MOBS] FAIL: allowed spawn on leaves\n";
        return false;
    }
    if (is_valid_mob_spawn_spot(world, 21.0f, 44.5f, 8.0f, false)) {
        std::cerr << "[VERIFY-MOBS] FAIL: allowed spawn on wood trunk\n";
        return false;
    }

    // --- Verificacion de movimiento evitando agua ---
    MobSystem ms;
    ItemDropManager drops;
    ms.spawn_mob("cow", { 4.2f, 40.5f, 8.0f });
    ms.mobs.back().yaw = 90.0f;
    ms.mobs.back().wander_yaw = 90.0f;
    ms.mobs.back().wander_paused = false;
    ms.mobs.back().wander_timer = 5.0f;

    ms.spawn_mob("slime", { 4.2f, 40.5f, 9.5f }, 2);
    ms.mobs.back().yaw = 90.0f;
    ms.mobs.back().wander_yaw = 90.0f;

    ms.spawn_mob("zombie", { 5.0f, 40.5f, 8.0f });
    ms.mobs.back().is_aggro = true;

    for (int t = 0; t < 100; ++t) {
        ms.update(0.05f, world, { 11.5f, 40.5f + Config::PLAYER_EYE_HEIGHT, 8.0f }, true, false, 4.7f, drops,
                  [](int, const std::string&) {}, nullptr, nullptr, nullptr);
        for (const auto& mob : ms.mobs) {
            if (mob.in_water) {
                std::cerr << "[VERIFY-MOBS] FAIL: mob '" << mob.type_id << "' entered water at tick " << t
                          << " pos=(" << mob.pos.x << "," << mob.pos.y << "," << mob.pos.z << ")\n";
                return false;
            }
        }
    }

    // --- Verificacion de evasion de arbol ---
    ms.clear();
    ms.spawn_mob("zombie", { 18.0f, 40.5f, 8.0f });
    ms.mobs.back().is_aggro = true;
    for (int t = 0; t < 120; ++t) {
        ms.update(0.05f, world, { 26.0f, 40.5f + Config::PLAYER_EYE_HEIGHT, 8.0f }, true, false, 4.7f, drops,
                  [](int, const std::string&) {}, nullptr, nullptr, nullptr);
    }
    if (ms.mobs.empty() || ms.mobs.front().pos.x <= 21.5f) {
        float xfin = ms.mobs.empty() ? -1.0f : ms.mobs.front().pos.x;
        std::cerr << "[VERIFY-MOBS] FAIL: zombie got stuck on tree (final x=" << xfin << ")\n";
        return false;
    }

    // --- Verificacion de que colocar/romper pasto o setas no deforma pesos de Marching Cubes ---
    set_vox(2, 40, 2, Config::GRASS, 0.35f, 0);
    set_vox(2, 41, 2, Config::AIR, -0.18f, 0);
    world.set_block(2, 41, 2, Config::RED_MUSHROOM, 0);
    if (std::abs(world.get_density(2, 41, 2) - (-0.18f)) > 1e-4f) {
        std::cerr << "[VERIFY-MOBS] FAIL: placing mushroom changed MC density to " << world.get_density(2, 41, 2) << "\n";
        return false;
    }
    world.set_block(2, 41, 2, Config::AIR, 0);
    if (std::abs(world.get_density(2, 41, 2) - (-0.18f)) > 1e-4f) {
        std::cerr << "[VERIFY-MOBS] FAIL: breaking placed mushroom changed MC density to " << world.get_density(2, 41, 2) << "\n";
        return false;
    }
    world.set_block(2, 41, 2, Config::TALL_GRASS, 0);
    world.set_block(2, 41, 2, Config::AIR, 0x80);
    if (std::abs(world.get_density(2, 41, 2) - (-0.18f)) > 1e-4f) {
        std::cerr << "[VERIFY-MOBS] FAIL: breaking tall grass with 0x80 changed MC density to " << world.get_density(2, 41, 2) << "\n";
        return false;
    }
    world.set_block(2, 40, 2, Config::AIR, 0x80);
    if (world.get_block(2, 40, 2) != Config::GRASS || std::abs(world.get_density(2, 40, 2) - 0.35f) > 1e-4f) {
        std::cerr << "[VERIFY-MOBS] FAIL: 0x80 plant clear carved solid terrain voxel (block="
                  << (int)world.get_block(2, 40, 2) << ", d=" << world.get_density(2, 40, 2) << ")\n";
        return false;
    }

    std::cout << "[VERIFY-MOBS] AI spawn, water avoidance, tree detour, and plant MC density self-test PASSED! (zombie cleared tree to x="
              << ms.mobs.front().pos.x << ")\n";
    return true;
}
