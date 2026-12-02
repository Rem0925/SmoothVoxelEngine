#include "gameplay/MobSystem.hpp"

#include "core/AudioManager.hpp"
#include "core/Config.hpp"
#include "gameplay/ItemDrop.hpp"
#include "world/VoxelLighting.hpp"
#include "world/World.hpp"

#include <raymath.h>
#include <rlgl.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace {

constexpr int kMaxHostileMobs = 18;
constexpr int kMaxPassiveMobs = 18;
constexpr float kGravity = 26.0f;
constexpr float kDeathDuration = 0.85f;
constexpr float kTwoPi = 6.28318530718f;
constexpr float kHalfPi = 1.57079632679f;

inline float angle_wrap_deg(float a) {
    while (a > 180.0f) a -= 360.0f;
    while (a < -180.0f) a += 360.0f;
    return a;
}

inline float lerp_angle_deg(float a, float b, float t) {
    return a + angle_wrap_deg(b - a) * t;
}

void play_mob_hurt_sound(const MobEntity& m) {
    switch (m.type) {
        case MobType::ZOMBIE:
            AudioManager::get().play(SoundType::MOB_ZOMBIE_HURT, 0.85f, 0.10f, 1.0f);
            break;
        case MobType::SLIME: {
            float pitch = 0.85f + static_cast<float>(3 - m.slime_size) * 0.22f;
            AudioManager::get().play(SoundType::MOB_SLIME_HURT, 0.82f, 0.10f, pitch);
            break;
        }
        case MobType::DEER:
            AudioManager::get().play(SoundType::MOB_ANIMAL_HURT, 0.80f, 0.08f, 1.18f);
            break;
        case MobType::SHEEP:
            AudioManager::get().play(SoundType::MOB_ANIMAL_HURT, 0.80f, 0.08f, 1.0f);
            break;
        case MobType::BOAR:
            AudioManager::get().play(SoundType::MOB_ANIMAL_HURT, 0.82f, 0.08f, 0.72f);
            break;
    }
}

void play_mob_death_sound(const MobEntity& m) {
    switch (m.type) {
        case MobType::ZOMBIE:
            AudioManager::get().play(SoundType::MOB_ZOMBIE_DEATH, 0.90f, 0.08f, 1.0f);
            break;
        case MobType::SLIME: {
            float pitch = 0.85f + static_cast<float>(3 - m.slime_size) * 0.22f;
            AudioManager::get().play(SoundType::MOB_SLIME_DEATH, 0.85f, 0.09f, pitch);
            break;
        }
        case MobType::DEER:
            AudioManager::get().play(SoundType::MOB_ANIMAL_DEATH, 0.85f, 0.07f, 1.18f);
            break;
        case MobType::SHEEP:
            AudioManager::get().play(SoundType::MOB_ANIMAL_DEATH, 0.85f, 0.07f, 1.0f);
            break;
        case MobType::BOAR:
            AudioManager::get().play(SoundType::MOB_ANIMAL_DEATH, 0.86f, 0.07f, 0.72f);
            break;
    }
}

void begin_mob_death(MobEntity& m) {
    if (m.is_dying) return;
    m.is_dying = true;
    m.health = 0;
    m.death_timer = 0.0f;
    m.prev_death_timer = 0.0f;
    m.hurt_timer = kDeathDuration;
    m.is_aggro = false;
    m.death_fall_dir = ((m.id & 1) == 0) ? 1.0f : -1.0f;
    play_mob_death_sound(m);
}

// =========================================================================
// Primitivas low-poly organicas (flat-shaded por normal geometrica)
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
    // Luz estilizada: principal arriba-adelante-derecha + rebote calido suave
    float sun_dot = std::max(0.0f, n.x * 0.42f + n.y * 0.78f + n.z * 0.46f);
    float hemi = 0.56f + 0.24f * n.y + 0.34f * sun_dot;
    float mul = std::clamp(hemi, 0.48f, 1.12f) * light;

    float r = static_cast<float>(base.r) * mul;
    float g = static_cast<float>(base.g) * mul;
    float b = static_cast<float>(base.b) * mul;
    if (hurt_mix > 0.0f) {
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

inline void emit_tri(Vector3 p0, Vector3 p1, Vector3 p2, Color col, float light, float hurt_mix, unsigned char alpha) {
    Color c = shade_face_color(col, light, p0, p1, p2, hurt_mix, alpha);
    rlColor4ub(c.r, c.g, c.b, c.a);
    rlVertex3f(p0.x, p0.y, p0.z);
    rlVertex3f(p1.x, p1.y, p1.z);
    rlVertex3f(p2.x, p2.y, p2.z);
}

inline void emit_quad_tris(Vector3 p0, Vector3 p1, Vector3 p2, Vector3 p3, Color col, float light, float hurt_mix, unsigned char alpha) {
    emit_tri(p0, p1, p2, col, light, hurt_mix, alpha);
    emit_tri(p0, p2, p3, col, light, hurt_mix, alpha);
}

void draw_faceted_ellipsoid(Vector3 center, float rx, float ry, float rz, int rings, int segs,
                            Color col, float light, float hurt_mix, unsigned char alpha = 255) {
    rlBegin(RL_TRIANGLES);
    for (int r = 0; r < rings; ++r) {
        float phi0 = -kHalfPi + static_cast<float>(r) * (3.14159265f / static_cast<float>(rings));
        float phi1 = -kHalfPi + static_cast<float>(r + 1) * (3.14159265f / static_cast<float>(rings));
        float y0 = center.y + ry * std::sin(phi0);
        float y1 = center.y + ry * std::sin(phi1);
        float c0 = std::cos(phi0);
        float c1 = std::cos(phi1);

        for (int s = 0; s < segs; ++s) {
            float th0 = static_cast<float>(s) * (kTwoPi / static_cast<float>(segs));
            float th1 = static_cast<float>(s + 1) * (kTwoPi / static_cast<float>(segs));

            Vector3 v00 = { center.x + rx * c0 * std::cos(th0), y0, center.z + rz * c0 * std::sin(th0) };
            Vector3 v01 = { center.x + rx * c0 * std::cos(th1), y0, center.z + rz * c0 * std::sin(th1) };
            Vector3 v10 = { center.x + rx * c1 * std::cos(th0), y1, center.z + rz * c1 * std::sin(th0) };
            Vector3 v11 = { center.x + rx * c1 * std::cos(th1), y1, center.z + rz * c1 * std::sin(th1) };

            if (r == 0) {
                emit_tri(v00, v10, v11, col, light, hurt_mix, alpha);
            } else if (r == rings - 1) {
                emit_tri(v00, v10, v01, col, light, hurt_mix, alpha);
            } else {
                emit_quad_tris(v00, v10, v11, v01, col, light, hurt_mix, alpha);
            }
        }
    }
    rlEnd();
}

// Domo suave redondeado con base plana en center.y
void draw_faceted_dome(Vector3 base_center, float rx, float ry, float rz, int rings, int segs,
                       Color col, float light, float hurt_mix, unsigned char alpha = 255) {
    rlBegin(RL_TRIANGLES);
    Vector3 base_mid = base_center;
    for (int r = 0; r < rings; ++r) {
        float phi0 = static_cast<float>(r) * (kHalfPi / static_cast<float>(rings));
        float phi1 = static_cast<float>(r + 1) * (kHalfPi / static_cast<float>(rings));
        float y0 = base_center.y + ry * std::sin(phi0);
        float y1 = base_center.y + ry * std::sin(phi1);
        float c0 = std::cos(phi0);
        float c1 = std::cos(phi1);

        for (int s = 0; s < segs; ++s) {
            float th0 = static_cast<float>(s) * (kTwoPi / static_cast<float>(segs));
            float th1 = static_cast<float>(s + 1) * (kTwoPi / static_cast<float>(segs));

            Vector3 v00 = { base_center.x + rx * c0 * std::cos(th0), y0, base_center.z + rz * c0 * std::sin(th0) };
            Vector3 v01 = { base_center.x + rx * c0 * std::cos(th1), y0, base_center.z + rz * c0 * std::sin(th1) };
            Vector3 v10 = { base_center.x + rx * c1 * std::cos(th0), y1, base_center.z + rz * c1 * std::sin(th0) };
            Vector3 v11 = { base_center.x + rx * c1 * std::cos(th1), y1, base_center.z + rz * c1 * std::sin(th1) };

            if (r == 0) {
                emit_tri(base_mid, v00, v01, col, light, hurt_mix, alpha);
            }
            if (r == rings - 1) {
                emit_tri(v00, v10, v01, col, light, hurt_mix, alpha);
            } else {
                emit_quad_tris(v00, v10, v11, v01, col, light, hurt_mix, alpha);
            }
        }
    }
    rlEnd();
}

// Prisma / cilindro poligonal con seccion eliptica variable (extremidades, cuellos, torsos)
void draw_faceted_taper(Vector3 base, Vector3 top, float rx_bot, float rz_bot, float rx_top, float rz_top, int segs,
                        Color col, float light, float hurt_mix, unsigned char alpha = 255) {
    Vector3 axis = Vector3Subtract(top, base);
    float axis_len = Vector3Length(axis);
    if (axis_len < 1e-5f) return;
    Vector3 up = Vector3Scale(axis, 1.0f / axis_len);
    Vector3 ref = (std::abs(up.y) < 0.92f) ? Vector3{ 0.0f, 1.0f, 0.0f } : Vector3{ 0.0f, 0.0f, 1.0f };
    Vector3 side = Vector3Normalize(Vector3CrossProduct(up, ref));
    Vector3 fwd = Vector3Normalize(Vector3CrossProduct(up, side));

    rlBegin(RL_TRIANGLES);
    for (int s = 0; s < segs; ++s) {
        float th0 = static_cast<float>(s) * (kTwoPi / static_cast<float>(segs));
        float th1 = static_cast<float>(s + 1) * (kTwoPi / static_cast<float>(segs));
        float c0 = std::cos(th0), s0 = std::sin(th0);
        float c1 = std::cos(th1), s1 = std::sin(th1);

        Vector3 b0 = Vector3Add(base, Vector3Add(Vector3Scale(side, rx_bot * c0), Vector3Scale(fwd, rz_bot * s0)));
        Vector3 b1 = Vector3Add(base, Vector3Add(Vector3Scale(side, rx_bot * c1), Vector3Scale(fwd, rz_bot * s1)));
        Vector3 t0 = Vector3Add(top,  Vector3Add(Vector3Scale(side, rx_top * c0), Vector3Scale(fwd, rz_top * s0)));
        Vector3 t1 = Vector3Add(top,  Vector3Add(Vector3Scale(side, rx_top * c1), Vector3Scale(fwd, rz_top * s1)));

        emit_quad_tris(b0, b1, t1, t0, col, light, hurt_mix, alpha);
        emit_tri(base, b1, b0, col, light, hurt_mix, alpha);
        emit_tri(top,  t0, t1, col, light, hurt_mix, alpha);
    }
    rlEnd();
}

void draw_faceted_cone(Vector3 base, Vector3 tip, float radius, int segs,
                       Color col, float light, float hurt_mix, unsigned char alpha = 255) {
    Vector3 axis = Vector3Subtract(tip, base);
    float axis_len = Vector3Length(axis);
    if (axis_len < 1e-5f) return;
    Vector3 up = Vector3Scale(axis, 1.0f / axis_len);
    Vector3 ref = (std::abs(up.y) < 0.92f) ? Vector3{ 0.0f, 1.0f, 0.0f } : Vector3{ 0.0f, 0.0f, 1.0f };
    Vector3 side = Vector3Normalize(Vector3CrossProduct(up, ref));
    Vector3 fwd = Vector3Normalize(Vector3CrossProduct(up, side));

    rlBegin(RL_TRIANGLES);
    for (int s = 0; s < segs; ++s) {
        float th0 = static_cast<float>(s) * (kTwoPi / static_cast<float>(segs));
        float th1 = static_cast<float>(s + 1) * (kTwoPi / static_cast<float>(segs));
        Vector3 b0 = Vector3Add(base, Vector3Add(Vector3Scale(side, radius * std::cos(th0)), Vector3Scale(fwd, radius * std::sin(th0))));
        Vector3 b1 = Vector3Add(base, Vector3Add(Vector3Scale(side, radius * std::cos(th1)), Vector3Scale(fwd, radius * std::sin(th1))));
        emit_tri(b0, b1, tip, col, light, hurt_mix, alpha);
        emit_tri(base, b1, b0, col, light, hurt_mix, alpha);
    }
    rlEnd();
}

void draw_quadruped_leg(Vector3 hip, float length, float r_top, float r_bot, float hoof_h,
                        float swing_deg, Color leg_col, Color hoof_col, float light, float hurt_mix) {
    rlPushMatrix();
        rlTranslatef(hip.x, hip.y, hip.z);
        rlRotatef(swing_deg, 1.0f, 0.0f, 0.0f);
        float upper_len = std::max(0.08f, length - hoof_h);
        draw_faceted_taper({ 0.0f, 0.0f, 0.0f }, { 0.0f, -upper_len, 0.0f }, r_top, r_top, r_bot, r_bot, 6, leg_col, light, hurt_mix);
        if (hoof_h > 0.01f) {
            draw_faceted_taper({ 0.0f, -upper_len, 0.0f }, { 0.0f, -length, 0.0f }, r_bot * 1.05f, r_bot * 1.15f, r_bot * 1.15f, r_bot * 1.25f, 6, hoof_col, light, hurt_mix);
        }
    rlPopMatrix();
}

// =========================================================================
// Fisicas suaves compartidas con PlayerPhysics (sin rebotes en pendientes)
// =========================================================================
bool is_solid_for_mob(World& world, float x, float y, float z) {
    int bx = static_cast<int>(std::floor(x + 0.5f));
    int by = static_cast<int>(std::floor(y + 0.5f));
    int bz = static_cast<int>(std::floor(z + 0.5f));
    uint8_t b = world.get_block(bx, by, bz);
    if (b != Config::AIR && !Config::is_fluid_block(b) && Config::BLOCKS.count(b)) {
        const auto& bt = Config::BLOCKS.at(b);
        if (bt.shape != Config::SHAPE_TERRAIN) {
            if (bt.shape == Config::SHAPE_TORCH || bt.shape == Config::SHAPE_FLUID) return false;
            if (b == Config::TALL_GRASS || b == Config::RED_MUSHROOM ||
                b == Config::BROWN_MUSHROOM || b == Config::DEAD_BUSH) return false;
            if (bt.shape == Config::SHAPE_DOOR && (world.get_rotation(bx, by, bz) & 4)) return false;
            return true;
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
    float top_y = feet_y + std::max(mid_y - feet_y + 0.05f, h - 0.10f);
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
                if (b == Config::TALL_GRASS || b == Config::RED_MUSHROOM ||
                    b == Config::BROWN_MUSHROOM || b == Config::DEAD_BUSH) continue;
                if (b == Config::DOOR_WOOD && (world.get_rotation(bx, by, bz) & 4)) continue;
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

void drop_mob_loot(const MobEntity& m, ItemDropManager& drops) {
    Vector3 origin = { m.pos.x, m.pos.y + m.height * 0.45f, m.pos.z };
    auto rand_vel = []() -> Vector3 {
        return Vector3{
            Config::rand_float(-1.4f, 1.4f),
            Config::rand_float(2.2f, 3.8f),
            Config::rand_float(-1.4f, 1.4f)
        };
    };

    switch (m.type) {
        case MobType::ZOMBIE: {
            int coal_cnt = (Config::rand_float(0.0f, 1.0f) < 0.7f) ? 1 : 2;
            drops.spawn(origin, Config::ITEM_COAL, true, coal_cnt, rand_vel(), 0.25f);
            if (Config::rand_float(0.0f, 1.0f) < 0.18f) {
                drops.spawn(origin, Config::ITEM_IRON_INGOT, true, 1, rand_vel(), 0.25f);
            }
            if (Config::rand_float(0.0f, 1.0f) < 0.22f) {
                drops.spawn(origin, Config::TORCH, false, 1, rand_vel(), 0.25f);
            }
            break;
        }
        case MobType::SLIME: {
            if (m.slime_size <= 1) {
                drops.spawn(origin, Config::ITEM_SLIMEBALL, true, 1, rand_vel(), 0.25f);
                if (Config::rand_float(0.0f, 1.0f) < 0.20f) {
                    drops.spawn(origin, Config::ITEM_APPLE, true, 1, rand_vel(), 0.25f);
                }
            }
            break;
        }
        case MobType::DEER: {
            int meat_cnt = (Config::rand_float(0.0f, 1.0f) < 0.5f) ? 1 : 2;
            drops.spawn(origin, Config::ITEM_RAW_MEAT, true, meat_cnt, rand_vel(), 0.25f);
            if (Config::rand_float(0.0f, 1.0f) < 0.75f) {
                drops.spawn(origin, Config::ITEM_LEATHER, true, 1, rand_vel(), 0.25f);
            }
            break;
        }
        case MobType::SHEEP: {
            int wool_cnt = (Config::rand_float(0.0f, 1.0f) < 0.5f) ? 1 : 2;
            drops.spawn(origin, Config::ITEM_WOOL, true, wool_cnt, rand_vel(), 0.25f);
            if (Config::rand_float(0.0f, 1.0f) < 0.70f) {
                drops.spawn(origin, Config::ITEM_RAW_MEAT, true, 1, rand_vel(), 0.25f);
            }
            break;
        }
        case MobType::BOAR: {
            int meat_cnt = (Config::rand_float(0.0f, 1.0f) < 0.6f) ? 1 : 2;
            drops.spawn(origin, Config::ITEM_RAW_MEAT, true, meat_cnt, rand_vel(), 0.25f);
            if (Config::rand_float(0.0f, 1.0f) < 0.45f) {
                drops.spawn(origin, Config::ITEM_LEATHER, true, 1, rand_vel(), 0.25f);
            }
            break;
        }
    }
}

} // namespace

void MobSystem::clear() {
    mobs.clear();
    next_id = 1;
    spawn_timer = 0.0f;
}

int MobSystem::clear_all() {
    int count = static_cast<int>(mobs.size());
    mobs.clear();
    return count;
}

int MobSystem::active_count() const {
    int c = 0;
    for (const auto& m : mobs) {
        if (!m.is_dying) c++;
    }
    return c;
}

void MobSystem::spawn_mob(MobType type, Vector3 feet_pos, int slime_size) {
    MobEntity m;
    m.id = next_id++;
    m.type = type;
    m.pos = feet_pos;
    m.prev_pos = feet_pos;
    m.yaw = Config::rand_float(-180.0f, 180.0f);
    m.prev_yaw = m.yaw;
    m.wander_yaw = m.yaw;
    m.wander_timer = Config::rand_float(0.8f, 3.0f);
    m.jump_timer = Config::rand_float(0.3f, 1.4f);

    switch (type) {
        case MobType::ZOMBIE:
            m.health = 20; m.max_health = 20; m.half_width = 0.34f; m.height = 1.92f;
            break;
        case MobType::SLIME:
            m.slime_size = std::clamp(slime_size, 1, 3);
            if (m.slime_size == 3) {
                m.health = 16; m.max_health = 16; m.half_width = 0.56f; m.height = 1.04f;
            } else if (m.slime_size == 2) {
                m.health = 8;  m.max_health = 8;  m.half_width = 0.38f; m.height = 0.72f;
            } else {
                m.health = 4;  m.max_health = 4;  m.half_width = 0.24f; m.height = 0.46f;
            }
            break;
        case MobType::DEER:
            m.health = 10; m.max_health = 10; m.half_width = 0.42f; m.height = 1.48f;
            break;
        case MobType::SHEEP:
            m.health = 8;  m.max_health = 8;  m.half_width = 0.42f; m.height = 1.10f;
            break;
        case MobType::BOAR:
            m.health = 10; m.max_health = 10; m.half_width = 0.40f; m.height = 0.92f;
            break;
    }
    mobs.push_back(m);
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

bool MobSystem::damage_mob(int mob_id,
                           int amount,
                           Vector3 knockback_dir,
                           float knockback_strength,
                           bool is_crit,
                           ItemDropManager& drops,
                           Vector3& out_hit_pos,
                           MobType& out_type) {
    for (size_t i = 0; i < mobs.size(); ++i) {
        MobEntity& m = mobs[i];
        if (m.id != mob_id || m.is_dying) continue;
        if (m.hurt_timer > 0.0f) return false;

        int dmg = std::max(1, amount);
        if (is_crit) dmg = static_cast<int>(std::round(dmg * 1.5f));

        m.health -= dmg;
        m.hurt_timer = 0.42f;
        m.squash_y = (m.type == MobType::SLIME) ? 0.62f : 1.0f;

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

        if (is_hostile_mob(m.type)) {
            m.is_aggro = true;
        } else {
            m.flee_timer = 5.0f;
            m.flee_yaw = std::atan2(kb.x, kb.z) * RAD2DEG;
            m.wander_paused = false;
        }

        out_hit_pos = { m.pos.x, m.pos.y + m.height * 0.55f, m.pos.z };
        out_type = m.type;

        if (m.health <= 0) {
            begin_mob_death(m);
        } else {
            play_mob_hurt_sound(m);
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
                       std::vector<Vector3>* out_death_poofs) {
    float sun_y = std::sin(day_time);
    float day_factor = std::clamp(sun_y * 2.0f + 0.2f, 0.0f, 1.0f);
    bool is_daylight = (day_factor >= 0.55f);

    const int p_cx = static_cast<int>(std::floor(player_eye_pos.x / static_cast<float>(Config::CHUNK_SIZE)));
    const int p_cz = static_cast<int>(std::floor(player_eye_pos.z / static_cast<float>(Config::CHUNK_SIZE)));
    const int sim_chunks = Config::get_simulation_distance();
    const float sim_max_dist = std::max(18.0f, static_cast<float>(sim_chunks * Config::CHUNK_SIZE) - 4.0f);

    // 1. Spawning natural estilo Minecraft en manadas/grupos y cuevas, dentro de chunks simulados
    spawn_timer += dt;
    if (spawn_timer >= 1.35f) {
        spawn_timer = 0.0f;
        int hostile_cnt = 0;
        int passive_cnt = 0;
        for (const auto& m : mobs) {
            if (m.is_dying) continue;
            if (is_hostile_mob(m.type)) hostile_cnt++;
            else passive_cnt++;
        }

        const int near_chunks = std::min(sim_chunks, 4);
        const int max_attempts = (hostile_cnt < (kMaxHostileMobs * 2) / 5 || passive_cnt < (kMaxPassiveMobs * 2) / 5) ? 6 : 4;

        for (int attempt = 0; attempt < max_attempts; ++attempt) {
            if (hostile_cnt >= kMaxHostileMobs && passive_cnt >= kMaxPassiveMobs) break;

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

            int wx = static_cast<int>(std::round(sx));
            int wy = static_cast<int>(std::round(sy));
            int wz = static_cast<int>(std::round(sz));
            uint8_t blk_at = world.get_block(wx, wy, wz);
            uint8_t blk_below = world.get_block(wx, std::max(0, wy - 1), wz);
            bool surf_clear = !Config::is_fluid_block(blk_at) && !Config::is_fluid_block(blk_below) &&
                              !is_solid_for_mob(world, sx, sy + 0.85f, sz) && !is_solid_for_mob(world, sx, sy + 1.65f, sz);

            uint8_t raw_l = world.get_light(wx, std::min(Config::GRID_Y - 1, wy + 1), wz);
            uint8_t sky_l = VoxelLighting::get_sunlight(raw_l);
            uint8_t blk_l = VoxelLighting::get_blocklight(raw_l);

            auto has_nearby_same_group = [&](bool want_hostile, float radius) -> bool {
                float r2 = radius * radius;
                for (const auto& ex : mobs) {
                    if (ex.is_dying || is_hostile_mob(ex.type) != want_hostile) continue;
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
                                blk_at == Config::GRASS || blk_at == Config::TALL_GRASS);
            bool dark_surface = surf_clear && ((!is_daylight && blk_l < 8) || (sky_l < 6 && blk_l < 8));

            bool spawned_here = false;

            if (day_surface && passive_cnt < kMaxPassiveMobs && dist_p >= min_passive_dist && !has_nearby_same_group(false, 18.0f)) {
                float r = Config::rand_float(0.0f, 1.0f);
                MobType species = (r < 0.36f) ? MobType::DEER : ((r < 0.72f) ? MobType::SHEEP : MobType::BOAR);
                int herd_size = (species == MobType::SHEEP) ? ((Config::rand_float(0.0f, 1.0f) < 0.55f) ? 3 : 2)
                              : (species == MobType::DEER)  ? 2
                              : ((Config::rand_float(0.0f, 1.0f) < 0.55f) ? 2 : 1);

                for (int m_i = 0; m_i < herd_size && passive_cnt < kMaxPassiveMobs; ++m_i) {
                    float mx = sx + ((m_i == 0) ? 0.0f : Config::rand_float(-4.4f, 4.4f));
                    float mz = sz + ((m_i == 0) ? 0.0f : Config::rand_float(-4.4f, 4.4f));
                    if (!validate_chunk_ready(mx, mz)) continue;
                    float mdx = mx - player_eye_pos.x, mdz = mz - player_eye_pos.z;
                    if (mdx * mdx + mdz * mdz < min_passive_dist * min_passive_dist) continue;

                    float my = world.get_spawn_surface_y(mx, mz);
                    int mwx = static_cast<int>(std::round(mx));
                    int mwy = static_cast<int>(std::round(my));
                    int mwz = static_cast<int>(std::round(mz));
                    uint8_t mb_at = world.get_block(mwx, mwy, mwz);
                    uint8_t mb_below = world.get_block(mwx, std::max(0, mwy - 1), mwz);
                    if (Config::is_fluid_block(mb_at) || Config::is_fluid_block(mb_below)) continue;
                    if (is_solid_for_mob(world, mx, my + 0.85f, mz) || is_solid_for_mob(world, mx, my + 1.65f, mz)) continue;

                    spawn_mob(species, { mx, my + 0.04f, mz });
                    passive_cnt++;
                    spawned_here = true;
                }
            }

            if (!spawned_here && hostile_cnt < kMaxHostileMobs && dist_p >= min_hostile_dist && !has_nearby_same_group(true, 18.0f)) {
                bool found_hostile_spot = false;
                float host_y = sy;
                bool is_cave_spot = false;

                if (dark_surface) {
                    found_hostile_spot = true;
                } else {
                    // Sondear cuevas subterraneas oscuras debajo del punto de muestra
                    int max_cave_y = std::min(wy - 5, Config::GRID_Y - 12);
                    for (int cy = max_cave_y; cy >= 8; --cy) {
                        uint8_t b_floor = world.get_block(wx, cy - 1, wz);
                        uint8_t b_feet  = world.get_block(wx, cy, wz);
                        uint8_t b_head  = world.get_block(wx, cy + 1, wz);
                        if (Config::is_fluid_block(b_floor) || Config::is_fluid_block(b_feet) || Config::is_fluid_block(b_head)) continue;
                        if (is_solid_for_mob(world, sx, static_cast<float>(cy) - 0.5f, sz) &&
                            !is_solid_for_mob(world, sx, static_cast<float>(cy) + 0.35f, sz) &&
                            !is_solid_for_mob(world, sx, static_cast<float>(cy) + 1.45f, sz)) {
                            uint8_t cr = world.get_light(wx, cy + 1, wz);
                            if (VoxelLighting::get_sunlight(cr) <= 3 && VoxelLighting::get_blocklight(cr) < 7) {
                                host_y = static_cast<float>(cy);
                                found_hostile_spot = true;
                                is_cave_spot = true;
                                break;
                            }
                        }
                    }
                }

                if (found_hostile_spot) {
                    bool is_zombie = (Config::rand_float(0.0f, 1.0f) < 0.72f);
                    float pack_r = Config::rand_float(0.0f, 1.0f);
                    int pack_size = is_zombie ? ((pack_r < 0.25f) ? 3 : ((pack_r < 0.70f) ? 2 : 1))
                                              : ((pack_r < 0.40f) ? 2 : 1);
                    int sl_sz = (Config::rand_float(0.0f, 1.0f) < 0.45f) ? 3 : 2;

                    for (int h_i = 0; h_i < pack_size && hostile_cnt < kMaxHostileMobs; ++h_i) {
                        float mx = sx + ((h_i == 0) ? 0.0f : Config::rand_float(-4.2f, 4.2f));
                        float mz = sz + ((h_i == 0) ? 0.0f : Config::rand_float(-4.2f, 4.2f));
                        if (!validate_chunk_ready(mx, mz)) continue;
                        float mdx = mx - player_eye_pos.x, mdz = mz - player_eye_pos.z;
                        if (mdx * mdx + mdz * mdz < min_hostile_dist * min_hostile_dist) continue;

                        float my = host_y;
                        bool member_ok = false;
                        int mwx = static_cast<int>(std::round(mx));
                        int mwz = static_cast<int>(std::round(mz));

                        if (!is_cave_spot) {
                            my = world.get_spawn_surface_y(mx, mz);
                            int mwy = static_cast<int>(std::round(my));
                            uint8_t mb_at = world.get_block(mwx, mwy, mwz);
                            uint8_t mb_below = world.get_block(mwx, std::max(0, mwy - 1), mwz);
                            member_ok = !Config::is_fluid_block(mb_at) && !Config::is_fluid_block(mb_below) &&
                                        !is_solid_for_mob(world, mx, my + 0.85f, mz) && !is_solid_for_mob(world, mx, my + 1.65f, mz);
                        } else {
                            int base_cy = static_cast<int>(std::round(host_y));
                            for (int dy = 2; dy >= -3; --dy) {
                                int ty = base_cy + dy;
                                if (ty < 4 || ty + 2 >= Config::GRID_Y) continue;
                                uint8_t bf = world.get_block(mwx, ty - 1, mwz);
                                uint8_t bt = world.get_block(mwx, ty, mwz);
                                uint8_t bh = world.get_block(mwx, ty + 1, mwz);
                                if (Config::is_fluid_block(bf) || Config::is_fluid_block(bt) || Config::is_fluid_block(bh)) continue;
                                if (is_solid_for_mob(world, mx, static_cast<float>(ty) - 0.5f, mz) &&
                                    !is_solid_for_mob(world, mx, static_cast<float>(ty) + 0.35f, mz) &&
                                    !is_solid_for_mob(world, mx, static_cast<float>(ty) + 1.45f, mz)) {
                                    my = static_cast<float>(ty);
                                    member_ok = true;
                                    break;
                                }
                            }
                        }

                        if (!member_ok) continue;
                        if (is_zombie) {
                            spawn_mob(MobType::ZOMBIE, { mx, my + 0.04f, mz });
                        } else {
                            spawn_mob(MobType::SLIME, { mx, my + 0.04f, mz }, sl_sz);
                        }
                        hostile_cnt++;
                    }
                }
            }
        }
    }

    Vector3 player_feet = { player_eye_pos.x, player_eye_pos.y - Config::PLAYER_EYE_HEIGHT, player_eye_pos.z };

    // 2. Actualizacion de animacion de muerte, IA, movimiento suave y combate por mob
    for (size_t i = 0; i < mobs.size();) {
        MobEntity& m = mobs[i];
        m.prev_pos = m.pos;
        m.prev_yaw = m.yaw;
        m.prev_squash_y = m.squash_y;
        m.prev_death_timer = m.death_timer;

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
                mobs.erase(mobs.begin() + i);
                drop_mob_loot(dead, drops);
                if (out_death_poofs) {
                    out_death_poofs->push_back({ dead.pos.x, dead.pos.y + dead.height * 0.45f, dead.pos.z });
                }
                if (dead.type == MobType::SLIME && dead.slime_size > 1) {
                    int child_size = dead.slime_size - 1;
                    for (int c = 0; c < 2; ++c) {
                        float ox = (c == 0) ? -0.40f : 0.40f;
                        float oz = (c == 0) ? 0.28f : -0.28f;
                        spawn_mob(MobType::SLIME, { dead.pos.x + ox, dead.pos.y + 0.1f, dead.pos.z + oz }, child_size);
                        if (!mobs.empty()) {
                            mobs.back().vel = { ox * 4.2f, 3.8f, oz * 4.2f };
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
        bool far_hostile_despawn = is_hostile_mob(m.type) && !m.is_aggro && far_xz_sq > 52.0f * 52.0f &&
                                   (Config::rand_float(0.0f, 1.0f) < 0.008f);
        if (std::max(std::abs(m_cx - p_cx), std::abs(m_cz - p_cz)) > sim_chunks + 1 || m.pos.y < -15.0f || far_hostile_despawn) {
            mobs.erase(mobs.begin() + i);
            continue;
        }

        if (m.hurt_timer > 0.0f)      m.hurt_timer = std::max(0.0f, m.hurt_timer - dt);
        if (m.attack_cooldown > 0.0f) m.attack_cooldown = std::max(0.0f, m.attack_cooldown - dt);
        if (m.jump_cooldown > 0.0f)   m.jump_cooldown = std::max(0.0f, m.jump_cooldown - dt);
        if (m.flee_timer > 0.0f)      m.flee_timer = std::max(0.0f, m.flee_timer - dt);

        // Fluido en la posicion del mob
        bool feet_w = false, body_w = false, head_w = false;
        Vector3 m_eye = { m.pos.x, m.pos.y + m.height * 0.82f, m.pos.z };
        world.query_water_state(m_eye, m.pos.y, feet_w, body_w, head_w);
        bool head_lava = false;
        world.query_lava_state(m_eye, m.pos.y, m.in_lava, head_lava);
        m.in_water = feet_w || body_w;

        // Quemadura solar en Zombies (de dia y expuestos al cielo fuera del agua)
        if (m.type == MobType::ZOMBIE && is_daylight && !m.in_water) {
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
            begin_mob_death(m);
            ++i;
            continue;
        }

        // IA por tipo (hostil con rango de aggro e histeresis; pasivo pasta o huye si fue herido)
        float dist_xz = std::sqrt(dx_p * dx_p + dz_p * dz_p);
        bool chasing = false;
        float target_yaw = m.wander_yaw;
        float move_speed = 0.0f;

        if (is_hostile_mob(m.type)) {
            float aggro_start = (m.type == MobType::ZOMBIE) ? 13.0f : 10.0f;
            float aggro_lose  = (m.type == MobType::ZOMBIE) ? 20.0f : 16.0f;
            if (!player_alive || player_spectator || std::abs(dy_p) >= 12.0f) {
                m.is_aggro = false;
            } else if (!m.is_aggro && dist_xz <= aggro_start) {
                m.is_aggro = true;
            } else if (m.is_aggro && dist_xz > aggro_lose) {
                m.is_aggro = false;
            }
            chasing = m.is_aggro;
            if (chasing) {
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
                move_speed = (m.type == MobType::ZOMBIE) ? 3.25f : (2.35f + 0.35f * m.slime_size);
            } else {
                m.wander_timer -= dt;
                if (m.wander_timer <= 0.0f) {
                    m.wander_timer = Config::rand_float(1.6f, 4.2f);
                    m.wander_yaw += Config::rand_float(-110.0f, 110.0f);
                }
                move_speed = (m.type == MobType::ZOMBIE) ? 1.45f : 1.50f;
            }
        } else {
            if (m.flee_timer > 0.0f) {
                target_yaw = m.flee_yaw + std::sin(m.flee_timer * 2.5f) * 18.0f;
                move_speed = (m.type == MobType::DEER) ? 5.2f : (m.type == MobType::BOAR ? 4.4f : 4.0f);
            } else {
                m.wander_timer -= dt;
                if (m.wander_timer <= 0.0f) {
                    m.wander_paused = (Config::rand_float(0.0f, 1.0f) < 0.38f);
                    m.wander_timer = m.wander_paused ? Config::rand_float(1.5f, 3.6f) : Config::rand_float(2.0f, 4.8f);
                    if (!m.wander_paused) {
                        m.wander_yaw += Config::rand_float(-95.0f, 95.0f);
                    }
                }
                move_speed = m.wander_paused ? 0.0f : ((m.type == MobType::DEER) ? 1.85f : 1.35f);
            }
        }

        m.yaw = lerp_angle_deg(m.yaw, target_yaw, std::min(1.0f, 10.0f * dt));
        float rad = m.yaw * DEG2RAD;
        float dir_x = std::sin(rad);
        float dir_z = std::cos(rad);

        if (m.type != MobType::SLIME) {
            float accel = m.grounded ? 14.0f : 5.0f;
            float want_vx = dir_x * move_speed;
            float want_vz = dir_z * move_speed;
            m.vel.x += (want_vx - m.vel.x) * std::min(1.0f, accel * dt);
            m.vel.z += (want_vz - m.vel.z) * std::min(1.0f, accel * dt);
        } else {
            m.jump_timer -= dt;
            if (m.grounded && m.jump_timer <= 0.0f) {
                m.vel.y = 5.4f + 0.45f * m.slime_size;
                m.vel.x = dir_x * move_speed;
                m.vel.z = dir_z * move_speed;
                m.grounded = false;
                m.squash_y = 1.32f;
                m.jump_timer = chasing ? Config::rand_float(0.45f, 0.75f) : Config::rand_float(0.95f, 1.85f);
            } else if (m.grounded) {
                m.vel.x *= std::max(0.0f, 1.0f - 10.0f * dt);
                m.vel.z *= std::max(0.0f, 1.0f - 10.0f * dt);
            }
        }

        // Gravedad y flotacion en agua
        if (m.in_water) {
            m.vel.y = std::min(3.4f, m.vel.y + 18.0f * dt);
            m.vel.x *= 0.88f;
            m.vel.z *= 0.88f;
        } else {
            m.vel.y -= kGravity * dt;
            m.vel.y = std::max(m.vel.y, -35.0f);
        }

        // Movimiento horizontal X y Z por separado sobre la misma pared suave que el jugador (no colisiona con rampas)
        bool blocked_x = false;
        bool blocked_z = false;
        float cand_x = m.pos.x + m.vel.x * dt;
        if (!check_mob_wall(world, cand_x, m.pos.z, m.pos.y, m.half_width, m.height)) {
            m.pos.x = cand_x;
        } else {
            blocked_x = true;
            m.vel.x = 0.0f;
        }

        float cand_z = m.pos.z + m.vel.z * dt;
        if (!check_mob_wall(world, m.pos.x, cand_z, m.pos.y, m.half_width, m.height)) {
            m.pos.z = cand_z;
        } else {
            blocked_z = true;
            m.vel.z = 0.0f;
        }

        // Salto controlado solo ante obstaculos de 1 bloque reales (nunca sobre rampas suaves!)
        if (m.type != MobType::SLIME && m.grounded && m.jump_cooldown <= 0.0f &&
            (blocked_x || blocked_z) && (chasing || m.flee_timer > 0.0f)) {
            float probe_x = m.pos.x + dir_x * 0.45f;
            float probe_z = m.pos.z + dir_z * 0.45f;
            if (!check_mob_wall(world, probe_x, probe_z, m.pos.y + 1.05f, m.half_width, m.height)) {
                m.vel.y = 7.6f;
                m.grounded = false;
                m.jump_cooldown = 0.85f;
            }
        }

        // Movimiento vertical + ajuste suave al terreno trilineal (estilo PlayerPhysics)
        m.pos.y += m.vel.y * dt;
        m.grounded = false;
        float ground_y = get_mob_surface_height(world, m.pos.x, m.pos.z, m.pos.y, m.half_width);
        if (m.vel.y <= 0.0f && ground_y > -900.0f) {
            float diff = ground_y - m.pos.y;
            if (diff >= -0.45f && diff <= 0.85f) {
                if (m.vel.y < -2.2f && m.type == MobType::SLIME) {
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
                if (!check_mob_wall(world, ax, az, a.pos.y, a.half_width, a.height)) {
                    a.pos.x = ax;
                    a.pos.z = az;
                }
                float bx = b.pos.x + nx * push;
                float bz = b.pos.z + nz * push;
                if (!check_mob_wall(world, bx, bz, b.pos.y, b.half_width, b.height)) {
                    b.pos.x = bx;
                    b.pos.z = bz;
                }

                // Amortiguar velocidad relativa entrante
                float rel_v = (b.vel.x - a.vel.x) * nx + (b.vel.z - a.vel.z) * nz;
                if (rel_v < 0.0f) {
                    float imp = -rel_v * 0.5f;
                    a.vel.x -= nx * imp; a.vel.z -= nz * imp;
                    b.vel.x += nx * imp; b.vel.z += nz * imp;
                }
            }
        }
    }

    // Separacion con el jugador + ataque cuerpo a cuerpo de mobs hostiles
    if (player_alive && !player_spectator) {
        for (auto& m : mobs) {
            if (m.is_dying) continue;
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

            if (is_hostile_mob(m.type) && m.attack_cooldown <= 0.0f) {
                float dx_p = player_feet.x - m.pos.x;
                float dz_p = player_feet.z - m.pos.z;
                float dist_xz = std::sqrt(dx_p * dx_p + dz_p * dz_p);
                float reach = m.half_width + 0.88f;
                float dy_hit = std::abs((player_feet.y + 0.9f) - (m.pos.y + m.height * 0.5f));
                if (dist_xz <= reach && dy_hit <= 1.65f) {
                    int atk_dmg = (m.type == MobType::ZOMBIE) ? 3 : ((m.slime_size == 3) ? 3 : (m.slime_size == 2 ? 2 : 1));
                    std::string reason = (m.type == MobType::ZOMBIE) ? "Eliminado por un Zombie" : "Aplastado por un Slime";
                    damage_player_cb(atk_dmg, reason);
                    m.attack_cooldown = (m.type == MobType::ZOMBIE) ? 1.0f : 0.85f;
                }
            }
        }
    }
}

void MobSystem::draw(const Camera3D& camera, World& world, float day_light_intensity, float partial_ticks) const {
    if (mobs.empty()) return;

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
        return std::clamp(std::max(sun_l, blk_l), 0.16f, 1.0f);
    };

    // Pass 1: Modelos low-poly opacos (Zombis, animales y nucleo/ojos del Slime)
    for (const auto& m : mobs) {
        Vector3 rpos = Vector3Lerp(m.prev_pos, m.pos, partial_ticks);
        if (Vector3DistanceSqr(rpos, camera.position) > 84.0f * 84.0f) continue;

        float ryaw = lerp_angle_deg(m.prev_yaw, m.yaw, partial_ticks);
        float light = sample_mob_light({ rpos.x, rpos.y + m.height * 0.55f, rpos.z });
        float death_u = m.is_dying
            ? std::clamp((m.prev_death_timer + (m.death_timer - m.prev_death_timer) * partial_ticks) / kDeathDuration, 0.0f, 1.0f)
            : 0.0f;
        float death_roll = m.is_dying ? ((1.0f - (1.0f - death_u) * (1.0f - death_u)) * 90.0f * m.death_fall_dir) : 0.0f;
        float hurt_mix = m.is_dying ? 0.68f : ((m.hurt_timer > 0.20f) ? 0.68f : 0.0f);
        float swing = m.is_dying ? 0.0f : (std::sin(m.walk_phase) * 32.0f);
        float quad_swing = m.is_dying ? 0.0f : (std::sin(m.walk_phase) * 24.0f);

        if (m.type == MobType::ZOMBIE) {
            // "Caminante Musgoso": silueta encorvada, tunica desgarrada, extremidades ahusadas, brotes de musgo
            const Color skin_col   = { 86, 134, 76, 255 };
            const Color skin_dark  = { 54, 88, 48, 255 };
            const Color moss_col   = { 68, 122, 46, 255 };
            const Color eye_glow   = { 196, 238, 98, 255 };
            const Color rag_col    = { 52, 112, 114, 255 };
            const Color shawl_col  = { 68, 76, 86, 255 };
            const Color pants_col  = { 44, 52, 92, 255 };
            const Color boot_col   = { 36, 34, 38, 255 };

            float arm_bob = m.is_dying ? 0.0f : (std::cos(m.walk_phase * 0.5f) * 6.0f);
            rlPushMatrix();
                rlTranslatef(rpos.x, rpos.y, rpos.z);
                rlRotatef(ryaw, 0.0f, 1.0f, 0.0f);
                if (death_roll != 0.0f) rlRotatef(death_roll, 0.0f, 0.0f, 1.0f);

                // Piernas articuladas (muslo + pantorrilla + bota) encajadas en la cadera
                auto draw_z_leg = [&](float lx, float phase) {
                    rlPushMatrix();
                        rlTranslatef(lx, 0.82f, 0.0f);
                        rlRotatef(phase, 1.0f, 0.0f, 0.0f);
                        draw_faceted_taper({ 0.0f, 0.0f, 0.0f }, { 0.0f, -0.40f, 0.0f }, 0.115f, 0.115f, 0.095f, 0.095f, 6, pants_col, light, hurt_mix);
                        draw_faceted_taper({ 0.0f, -0.40f, 0.0f }, { 0.0f, -0.74f, 0.0f }, 0.092f, 0.092f, 0.078f, 0.085f, 6, skin_dark, light, hurt_mix);
                        draw_faceted_ellipsoid({ 0.0f, -0.77f, 0.03f }, 0.09f, 0.06f, 0.13f, 3, 6, boot_col, light, hurt_mix);
                    rlPopMatrix();
                };
                draw_z_leg(-0.12f, swing);
                draw_z_leg( 0.12f, -swing);

                // Torso ligeramente encorvado hacia adelante (+Z)
                draw_faceted_taper({ 0.0f, 0.76f, -0.02f }, { 0.0f, 1.42f, 0.06f }, 0.19f, 0.12f, 0.25f, 0.14f, 8, rag_col, light, hurt_mix);
                // Manto asimetrico en los hombros y placa dorsal musgosa
                draw_faceted_ellipsoid({ 0.0f, 1.38f, 0.05f }, 0.27f, 0.11f, 0.17f, 3, 8, shawl_col, light, hurt_mix);
                draw_faceted_ellipsoid({ -0.17f, 1.44f, 0.02f }, 0.11f, 0.08f, 0.10f, 3, 6, moss_col, light, hurt_mix);
                draw_faceted_cone({ -0.19f, 1.49f, 0.02f }, { -0.26f, 1.62f, -0.02f }, 0.045f, 5, moss_col, light, hurt_mix);

                // Brazos largos ahusados con garras extendidas
                auto draw_z_arm = [&](float ax, float rot_x, float rot_z) {
                    rlPushMatrix();
                        rlTranslatef(ax, 1.36f, 0.05f);
                        rlRotatef(rot_z, 0.0f, 0.0f, 1.0f);
                        rlRotatef(rot_x, 1.0f, 0.0f, 0.0f);
                        draw_faceted_taper({ 0.0f, 0.0f, 0.0f }, { 0.0f, -0.34f, 0.0f }, 0.095f, 0.095f, 0.078f, 0.078f, 6, rag_col, light, hurt_mix);
                        draw_faceted_taper({ 0.0f, -0.34f, 0.0f }, { 0.0f, -0.64f, 0.03f }, 0.075f, 0.075f, 0.058f, 0.068f, 6, skin_col, light, hurt_mix);
                        draw_faceted_cone({ 0.0f, -0.63f, 0.03f }, { 0.0f, -0.74f, 0.07f }, 0.05f, 5, skin_dark, light, hurt_mix);
                    rlPopMatrix();
                };
                draw_z_arm(-0.31f, -72.0f + arm_bob,  5.0f);
                draw_z_arm( 0.31f, -72.0f - arm_bob, -5.0f);

                // Cuello continuo y cabeza craneal esculpida con ojos luminosos
                draw_faceted_taper({ 0.0f, 1.38f, 0.06f }, { 0.0f, 1.56f, 0.11f }, 0.115f, 0.105f, 0.10f, 0.095f, 6, skin_dark, light, hurt_mix);
                draw_faceted_ellipsoid({ 0.0f, 1.70f, 0.12f }, 0.21f, 0.23f, 0.23f, 4, 8, skin_col, light, hurt_mix);
                // Mandibula inferior / entrecejo
                draw_faceted_ellipsoid({ 0.0f, 1.78f, 0.28f }, 0.17f, 0.04f, 0.06f, 2, 6, skin_dark, light, hurt_mix);
                // Ojos hundidos palido-verdosos emisivos
                draw_faceted_ellipsoid({ -0.09f, 1.71f, 0.32f }, 0.042f, 0.030f, 0.028f, 2, 6, eye_glow, 1.0f, hurt_mix);
                draw_faceted_ellipsoid({  0.09f, 1.71f, 0.32f }, 0.042f, 0.030f, 0.028f, 2, 6, eye_glow, 1.0f, hurt_mix);

                // Conos de fuego al arder
                if (m.burn_timer > 0.0f) {
                    float f = static_cast<float>(std::sin(GetTime() * 18.0 + m.id)) * 0.07f;
                    draw_faceted_cone({ -0.14f, 0.90f,  0.14f }, { -0.18f, 1.50f + f,  0.16f }, 0.11f, 5, Color{ 255, 115, 20, 255 }, 1.0f, 0.0f);
                    draw_faceted_cone({  0.15f, 0.96f, -0.10f }, {  0.17f, 1.58f - f, -0.12f }, 0.10f, 5, Color{ 255, 205, 45, 255 }, 1.0f, 0.0f);
                }
            rlPopMatrix();
        } else if (m.type == MobType::SLIME) {
            // Nucleo cristalino interno + burbujas + ojos/boca dentro del domo de gel
            float rsq = m.prev_squash_y + (m.squash_y - m.prev_squash_y) * partial_ticks;
            float inv_xz = 1.0f / std::sqrt(std::max(0.35f, rsq));
            float r = m.half_width;

            const Color core_col   = { 46, 128, 62, 255 };
            const Color bubble_col = { 132, 224, 138, 255 };
            const Color eye_col    = { 14, 28, 18, 255 };

            rlPushMatrix();
                rlTranslatef(rpos.x, rpos.y, rpos.z);
                rlRotatef(ryaw, 0.0f, 1.0f, 0.0f);
                if (death_roll != 0.0f) rlRotatef(death_roll, 0.0f, 0.0f, 1.0f);
                rlScalef(inv_xz, rsq, inv_xz);

                draw_faceted_ellipsoid({ 0.0f, r * 0.72f, -r * 0.04f }, r * 0.44f, r * 0.42f, r * 0.42f, 3, 7, core_col, light, hurt_mix);
                draw_faceted_ellipsoid({ -r * 0.34f, r * 0.46f, r * 0.18f }, r * 0.12f, r * 0.12f, r * 0.12f, 2, 5, bubble_col, light, hurt_mix);
                draw_faceted_ellipsoid({  r * 0.32f, r * 0.98f, -r * 0.15f }, r * 0.10f, r * 0.10f, r * 0.10f, 2, 5, bubble_col, light, hurt_mix);

                draw_faceted_ellipsoid({ -r * 0.26f, r * 0.86f, r * 0.56f }, r * 0.10f, r * 0.12f, r * 0.06f, 2, 6, eye_col, 1.0f, hurt_mix);
                draw_faceted_ellipsoid({  r * 0.26f, r * 0.86f, r * 0.56f }, r * 0.10f, r * 0.12f, r * 0.06f, 2, 6, eye_col, 1.0f, hurt_mix);
                draw_faceted_ellipsoid({  0.0f,      r * 0.52f, r * 0.62f }, r * 0.16f, r * 0.07f, r * 0.05f, 2, 6, eye_col, 1.0f, hurt_mix);
            rlPopMatrix();
        } else if (m.type == MobType::DEER) {
            // "Ciervo": cuerpo esbelto castano, pecho crema, cola blanca, patas con pezuñas, astas ramificadas
            const Color coat_col   = { 156, 98, 56, 255 };
            const Color belly_col  = { 226, 206, 174, 255 };
            const Color tail_col   = { 244, 240, 232, 255 };
            const Color hoof_col   = { 44, 34, 28, 255 };
            const Color nose_col   = { 38, 28, 24, 255 };
            const Color antler_col = { 218, 198, 152, 255 };

            float graze = m.is_dying ? 0.0f : (m.wander_paused ? (std::sin(m.head_bob_phase) * 0.10f - 0.18f) : (std::sin(m.walk_phase) * 0.03f));
            rlPushMatrix();
                rlTranslatef(rpos.x, rpos.y, rpos.z);
                rlRotatef(ryaw, 0.0f, 1.0f, 0.0f);
                if (death_roll != 0.0f) rlRotatef(death_roll, 0.0f, 0.0f, 1.0f);

                // 4 patas delgadas encajadas en hombros y cuartos traseros
                draw_quadruped_leg({ -0.14f, 0.76f,  0.30f }, 0.76f, 0.075f, 0.048f, 0.08f,  quad_swing, coat_col, hoof_col, light, hurt_mix);
                draw_quadruped_leg({  0.14f, 0.76f,  0.30f }, 0.76f, 0.075f, 0.048f, 0.08f, -quad_swing, coat_col, hoof_col, light, hurt_mix);
                draw_quadruped_leg({ -0.14f, 0.76f, -0.30f }, 0.76f, 0.082f, 0.048f, 0.08f, -quad_swing, coat_col, hoof_col, light, hurt_mix);
                draw_quadruped_leg({  0.14f, 0.76f, -0.30f }, 0.76f, 0.082f, 0.048f, 0.08f,  quad_swing, coat_col, hoof_col, light, hurt_mix);

                // Cuerpo y vientre crema suave
                draw_faceted_ellipsoid({ 0.0f, 0.80f, 0.0f }, 0.25f, 0.24f, 0.50f, 4, 8, coat_col, light, hurt_mix);
                draw_faceted_ellipsoid({ 0.0f, 0.69f, 0.08f }, 0.18f, 0.14f, 0.34f, 3, 7, belly_col, light, hurt_mix);

                // Cola blanca levantada
                draw_faceted_cone({ 0.0f, 0.86f, -0.46f }, { 0.0f, 1.02f, -0.62f }, 0.075f, 6, tail_col, light, hurt_mix);

                // Cuello elegante + cabeza esculpida + orejas + astas
                Vector3 neck_top = { 0.0f, 1.24f + graze, 0.45f };
                draw_faceted_taper({ 0.0f, 0.88f, 0.32f }, neck_top, 0.15f, 0.16f, 0.10f, 0.11f, 7, coat_col, light, hurt_mix);
                draw_faceted_ellipsoid({ 0.0f, 1.26f + graze, 0.50f }, 0.125f, 0.12f, 0.16f, 3, 7, coat_col, light, hurt_mix);
                // Hocico en cuña
                draw_faceted_taper({ 0.0f, 1.25f + graze, 0.58f }, { 0.0f, 1.20f + graze, 0.76f }, 0.09f, 0.085f, 0.055f, 0.05f, 6, belly_col, light, hurt_mix);
                draw_faceted_ellipsoid({ 0.0f, 1.21f + graze, 0.76f }, 0.045f, 0.036f, 0.036f, 2, 5, nose_col, light, hurt_mix);
                // Ojos
                draw_faceted_ellipsoid({ -0.095f, 1.29f + graze, 0.56f }, 0.025f, 0.028f, 0.025f, 2, 5, nose_col, 1.0f, hurt_mix);
                draw_faceted_ellipsoid({  0.095f, 1.29f + graze, 0.56f }, 0.025f, 0.028f, 0.025f, 2, 5, nose_col, 1.0f, hurt_mix);
                // Orejas punteadas
                draw_faceted_cone({ -0.10f, 1.34f + graze, 0.45f }, { -0.22f, 1.46f + graze, 0.40f }, 0.05f, 5, coat_col, light, hurt_mix);
                draw_faceted_cone({  0.10f, 1.34f + graze, 0.45f }, {  0.22f, 1.46f + graze, 0.40f }, 0.05f, 5, coat_col, light, hurt_mix);
                // Astas ramificadas
                draw_faceted_taper({ -0.06f, 1.36f + graze, 0.48f }, { -0.16f, 1.62f + graze, 0.43f }, 0.024f, 0.024f, 0.016f, 0.016f, 5, antler_col, light, hurt_mix);
                draw_faceted_cone({ -0.12f, 1.50f + graze, 0.45f }, { -0.24f, 1.65f + graze, 0.52f }, 0.018f, 4, antler_col, light, hurt_mix);
                draw_faceted_cone({ -0.15f, 1.58f + graze, 0.44f }, { -0.11f, 1.74f + graze, 0.38f }, 0.015f, 4, antler_col, light, hurt_mix);
                draw_faceted_taper({  0.06f, 1.36f + graze, 0.48f }, {  0.16f, 1.62f + graze, 0.43f }, 0.024f, 0.024f, 0.016f, 0.016f, 5, antler_col, light, hurt_mix);
                draw_faceted_cone({  0.12f, 1.50f + graze, 0.45f }, {  0.24f, 1.65f + graze, 0.52f }, 0.018f, 4, antler_col, light, hurt_mix);
                draw_faceted_cone({  0.15f, 1.58f + graze, 0.44f }, {  0.11f, 1.74f + graze, 0.38f }, 0.015f, 4, antler_col, light, hurt_mix);
            rlPopMatrix();
        } else if (m.type == MobType::SHEEP) {
            // "Oveja": vellon esponjoso de multiples elipsoides crema + cara oscura con orejas suaves
            const Color wool_col   = { 240, 236, 226, 255 };
            const Color wool_warm  = { 226, 220, 208, 255 };
            const Color face_col   = { 76, 64, 58, 255 };
            const Color leg_col    = { 64, 54, 50, 255 };
            const Color eye_col    = { 24, 22, 22, 255 };

            float graze = m.is_dying ? 0.0f : (m.wander_paused ? (std::sin(m.head_bob_phase) * 0.08f - 0.14f) : (std::sin(m.walk_phase) * 0.02f));
            rlPushMatrix();
                rlTranslatef(rpos.x, rpos.y, rpos.z);
                rlRotatef(ryaw, 0.0f, 1.0f, 0.0f);
                if (death_roll != 0.0f) rlRotatef(death_roll, 0.0f, 0.0f, 1.0f);

                // 4 patas cortas oscuras encajadas en el vellon
                draw_quadruped_leg({ -0.15f, 0.56f,  0.20f }, 0.56f, 0.075f, 0.055f, 0.05f,  quad_swing, leg_col, eye_col, light, hurt_mix);
                draw_quadruped_leg({  0.15f, 0.56f,  0.20f }, 0.56f, 0.075f, 0.055f, 0.05f, -quad_swing, leg_col, eye_col, light, hurt_mix);
                draw_quadruped_leg({ -0.15f, 0.56f, -0.20f }, 0.56f, 0.075f, 0.055f, 0.05f, -quad_swing, leg_col, eye_col, light, hurt_mix);
                draw_quadruped_leg({  0.15f, 0.56f, -0.20f }, 0.56f, 0.075f, 0.055f, 0.05f,  quad_swing, leg_col, eye_col, light, hurt_mix);

                // Cuerpo nube de lana
                draw_faceted_ellipsoid({  0.0f,  0.68f,  0.0f  }, 0.34f, 0.28f, 0.42f, 4, 8, wool_col,  light, hurt_mix);
                draw_faceted_ellipsoid({ -0.16f, 0.72f,  0.10f }, 0.24f, 0.23f, 0.26f, 3, 7, wool_warm, light, hurt_mix);
                draw_faceted_ellipsoid({  0.16f, 0.72f, -0.08f }, 0.24f, 0.23f, 0.26f, 3, 7, wool_warm, light, hurt_mix);
                draw_faceted_ellipsoid({  0.0f,  0.80f, -0.14f }, 0.26f, 0.22f, 0.26f, 3, 7, wool_col,  light, hurt_mix);
                draw_faceted_ellipsoid({  0.0f,  0.68f, -0.43f }, 0.11f, 0.11f, 0.11f, 3, 6, wool_col,  light, hurt_mix); // colita

                // Cabeza oscura + copete de lana + orejas caidas
                draw_faceted_ellipsoid({ 0.0f, 0.84f + graze, 0.44f }, 0.15f, 0.14f, 0.18f, 3, 7, face_col, light, hurt_mix);
                draw_faceted_ellipsoid({ 0.0f, 0.96f + graze, 0.41f }, 0.14f, 0.08f, 0.14f, 3, 6, wool_col, light, hurt_mix);
                draw_faceted_taper({ -0.14f, 0.86f + graze, 0.42f }, { -0.23f, 0.74f + graze, 0.40f }, 0.045f, 0.055f, 0.030f, 0.035f, 5, face_col, light, hurt_mix);
                draw_faceted_taper({  0.14f, 0.86f + graze, 0.42f }, {  0.23f, 0.74f + graze, 0.40f }, 0.045f, 0.055f, 0.030f, 0.035f, 5, face_col, light, hurt_mix);
                draw_faceted_ellipsoid({ -0.11f, 0.87f + graze, 0.54f }, 0.028f, 0.028f, 0.025f, 2, 5, eye_col, 1.0f, hurt_mix);
                draw_faceted_ellipsoid({  0.11f, 0.87f + graze, 0.54f }, 0.028f, 0.028f, 0.025f, 2, 5, eye_col, 1.0f, hurt_mix);
            rlPopMatrix();
        } else if (m.type == MobType::BOAR) {
            // "Jabali": cuerpo robusto pardo, cresta de cerdas dorsal, hocico inclinado y colmillos curvados de marfil
            const Color hide_col   = { 116, 72, 48, 255 };
            const Color mane_col   = { 62, 38, 26, 255 };
            const Color snout_col  = { 166, 108, 92, 255 };
            const Color tusk_col   = { 242, 232, 200, 255 };
            const Color hoof_col   = { 38, 28, 24, 255 };

            float graze = m.is_dying ? 0.0f : (m.wander_paused ? (std::sin(m.head_bob_phase) * 0.06f - 0.10f) : 0.0f);
            rlPushMatrix();
                rlTranslatef(rpos.x, rpos.y, rpos.z);
                rlRotatef(ryaw, 0.0f, 1.0f, 0.0f);
                if (death_roll != 0.0f) rlRotatef(death_roll, 0.0f, 0.0f, 1.0f);

                // 4 patas robustas encajadas en el cuerpo
                draw_quadruped_leg({ -0.15f, 0.48f,  0.24f }, 0.48f, 0.085f, 0.060f, 0.06f,  quad_swing, hide_col, hoof_col, light, hurt_mix);
                draw_quadruped_leg({  0.15f, 0.48f,  0.24f }, 0.48f, 0.085f, 0.060f, 0.06f, -quad_swing, hide_col, hoof_col, light, hurt_mix);
                draw_quadruped_leg({ -0.15f, 0.48f, -0.24f }, 0.48f, 0.085f, 0.060f, 0.06f, -quad_swing, hide_col, hoof_col, light, hurt_mix);
                draw_quadruped_leg({  0.15f, 0.48f, -0.24f }, 0.48f, 0.085f, 0.060f, 0.06f,  quad_swing, hide_col, hoof_col, light, hurt_mix);

                // Barril del cuerpo y cresta dorsal de puas/cerdas
                draw_faceted_ellipsoid({ 0.0f, 0.56f, 0.0f }, 0.28f, 0.24f, 0.42f, 4, 8, hide_col, light, hurt_mix);
                draw_faceted_cone({ 0.0f, 0.74f,  0.18f }, { 0.0f, 0.89f,  0.10f }, 0.065f, 5, mane_col, light, hurt_mix);
                draw_faceted_cone({ 0.0f, 0.76f,  0.00f }, { 0.0f, 0.90f, -0.07f }, 0.062f, 5, mane_col, light, hurt_mix);
                draw_faceted_cone({ 0.0f, 0.74f, -0.17f }, { 0.0f, 0.86f, -0.24f }, 0.055f, 5, mane_col, light, hurt_mix);
                // Colita corta
                draw_faceted_cone({ 0.0f, 0.60f, -0.40f }, { 0.03f, 0.70f, -0.50f }, 0.035f, 5, mane_col, light, hurt_mix);

                // Cabeza ancha, hocico y colmillos de marfil
                draw_faceted_ellipsoid({ 0.0f, 0.62f + graze, 0.40f }, 0.19f, 0.17f, 0.18f, 3, 7, hide_col, light, hurt_mix);
                draw_faceted_taper({ 0.0f, 0.58f + graze, 0.48f }, { 0.0f, 0.54f + graze, 0.68f }, 0.13f, 0.11f, 0.09f, 0.075f, 7, snout_col, light, hurt_mix);
                draw_faceted_cone({ -0.09f, 0.52f + graze, 0.61f }, { -0.17f, 0.66f + graze, 0.67f }, 0.028f, 5, tusk_col, light, hurt_mix);
                draw_faceted_cone({  0.09f, 0.52f + graze, 0.61f }, {  0.17f, 0.66f + graze, 0.67f }, 0.028f, 5, tusk_col, light, hurt_mix);
                // Orejas y ojos
                draw_faceted_cone({ -0.14f, 0.74f + graze, 0.34f }, { -0.24f, 0.84f + graze, 0.30f }, 0.055f, 5, mane_col, light, hurt_mix);
                draw_faceted_cone({  0.14f, 0.74f + graze, 0.34f }, {  0.24f, 0.84f + graze, 0.30f }, 0.055f, 5, mane_col, light, hurt_mix);
                draw_faceted_ellipsoid({ -0.14f, 0.66f + graze, 0.49f }, 0.028f, 0.026f, 0.024f, 2, 5, hoof_col, 1.0f, hurt_mix);
                draw_faceted_ellipsoid({  0.14f, 0.66f + graze, 0.49f }, 0.028f, 0.026f, 0.024f, 2, 5, hoof_col, 1.0f, hurt_mix);
            rlPopMatrix();
        }
    }

    // Pass 2: Capa gel translucida de los Slimes ("Gota Gelatinosa")
    rlDisableDepthMask();
    rlEnableColorBlend();
    for (const auto& m : mobs) {
        if (m.type != MobType::SLIME) continue;
        Vector3 rpos = Vector3Lerp(m.prev_pos, m.pos, partial_ticks);
        if (Vector3DistanceSqr(rpos, camera.position) > 84.0f * 84.0f) continue;

        float ryaw = lerp_angle_deg(m.prev_yaw, m.yaw, partial_ticks);
        float light = sample_mob_light({ rpos.x, rpos.y + m.height * 0.55f, rpos.z });
        float death_u = m.is_dying
            ? std::clamp((m.prev_death_timer + (m.death_timer - m.prev_death_timer) * partial_ticks) / kDeathDuration, 0.0f, 1.0f)
            : 0.0f;
        float death_roll = m.is_dying ? ((1.0f - (1.0f - death_u) * (1.0f - death_u)) * 90.0f * m.death_fall_dir) : 0.0f;
        float hurt_mix = m.is_dying ? 0.55f : ((m.hurt_timer > 0.20f) ? 0.55f : 0.0f);
        float rsq = m.prev_squash_y + (m.squash_y - m.prev_squash_y) * partial_ticks;
        float inv_xz = 1.0f / std::sqrt(std::max(0.35f, rsq));
        float r = m.half_width;

        rlPushMatrix();
            rlTranslatef(rpos.x, rpos.y, rpos.z);
            rlRotatef(ryaw, 0.0f, 1.0f, 0.0f);
            if (death_roll != 0.0f) rlRotatef(death_roll, 0.0f, 0.0f, 1.0f);
            rlScalef(inv_xz, rsq, inv_xz);
            draw_faceted_dome({ 0.0f, 0.0f, 0.0f }, r, r * 1.82f, r, 4, 8, Color{ 92, 214, 114, 155 }, light, hurt_mix, 155);
        rlPopMatrix();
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
