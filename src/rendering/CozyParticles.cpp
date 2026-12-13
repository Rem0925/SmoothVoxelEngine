#include "rendering/CozyParticles.hpp"
#include "rendering/PixelArtBasePalette.hpp"
#include "world/World.hpp"
#include "world/Chunk.hpp"
#include "world/VoxelLighting.hpp"
#include "ui/UI.hpp"
#include "core/Config.hpp"
#include "rlgl.h"
#include <raymath.h>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <iostream>

using namespace Config;

namespace {
static Texture2D load_particle_tex(const char* path, int& loaded_count) {
    if (std::filesystem::exists(path)) {
        Texture2D t = LoadTexture(path);
        if (t.id != 0) {
            SetTextureFilter(t, TEXTURE_FILTER_BILINEAR);
            ++loaded_count;
            return t;
        }
    }
    return {};
}

static bool is_weather_blocking_block(uint8_t id) {
    if (id == AIR || id == WATER || Config::is_plant_block(id) || id == TORCH) {
        return false;
    }
    return true;
}

static void find_exact_rain_surface(World& world, float wx, float wz, int max_y, float& out_y, uint8_t& out_block) {
    int bx = (int)std::floor(wx + 0.5f);
    int bz = (int)std::floor(wz + 0.5f);
    int top_y = std::min(max_y, GRID_Y - 1);
    for (int y = top_y; y >= 1; --y) {
        uint8_t id = world.get_block(bx, y, bz);
        if (id == WATER || is_weather_blocking_block(id)) {
            out_block = id;
            if (id == WATER) {
                out_y = (float)y + 0.42f;
                return;
            }
            if (BLOCKS.count(id) && BLOCKS.at(id).shape != SHAPE_TERRAIN) {
                out_y = (float)y + 0.50f;
                return;
            }
            float lo = std::max(0.5f, (float)y - 0.5f);
            float hi = std::min((float)(GRID_Y - 1), (float)y + 1.0f);
            float d_top = world.sample_density_trilinear(wx, hi, wz);
            float d_bot = world.sample_density_trilinear(wx, lo, wz);
            if (d_top >= ISO_SURFACE) {
                out_y = hi;
            } else if (d_bot < ISO_SURFACE) {
                out_y = (float)y + 0.05f;
            } else {
                for (int step = 0; step < 6; ++step) {
                    float mid = (lo + hi) * 0.5f;
                    if (world.sample_density_trilinear(wx, mid, wz) >= ISO_SURFACE) lo = mid;
                    else hi = mid;
                }
                out_y = (lo + hi) * 0.5f;
            }
            return;
        }
    }
    out_block = AIR;
    out_y = 0.0f;
}

static bool has_solid_roof_column(World& world, int bx, int start_y, int bz) {
    int max_scan = std::min(GRID_Y - 1, start_y + 48);
    for (int y = start_y; y <= max_scan; ++y) {
        if (is_weather_blocking_block(world.get_block(bx, y, bz))) {
            return true;
        }
    }
    return false;
}

static Color snap_particle_128(unsigned char r, unsigned char g, unsigned char b, unsigned char a) {
    int best_d2 = 0x7FFFFFFF;
    uint32_t best_hex = 0xFFFFFFu;
    for (uint32_t hex : kPixelArtBasePaletteHex) {
        int pr = static_cast<int>((hex >> 16) & 0xFFu);
        int pg = static_cast<int>((hex >> 8) & 0xFFu);
        int pb = static_cast<int>(hex & 0xFFu);
        int dr = static_cast<int>(r) - pr;
        int dg = static_cast<int>(g) - pg;
        int db = static_cast<int>(b) - pb;
        // Luminancia perceptual aproximada (2*R, 4*G, 1*B)
        int d2 = 2 * dr * dr + 4 * dg * dg + db * db;
        if (d2 < best_d2) {
            best_d2 = d2;
            best_hex = hex;
        }
    }
    unsigned char pr = static_cast<unsigned char>((best_hex >> 16) & 0xFFu);
    unsigned char pg = static_cast<unsigned char>((best_hex >> 8) & 0xFFu);
    unsigned char pb = static_cast<unsigned char>(best_hex & 0xFFu);
    // Punto medio: acerca un 60% a la paleta de 128 colores sin matar el brillo nocturno ni el tinte suave
    auto mix_ch = [](unsigned char orig, unsigned char pal) -> unsigned char {
        int v = (static_cast<int>(orig) * 40 + static_cast<int>(pal) * 60 + 50) / 100;
        return static_cast<unsigned char>(std::clamp(v, 0, 255));
    };
    return Color{ mix_ch(r, pr), mix_ch(g, pg), mix_ch(b, pb), a };
}
} // namespace

void CozySystem::init() {
    if (initialized) return;
    int loaded_count = 0;
    tex_light       = load_particle_tex("assets/minecraft/textures/particle/firefly_kenney.png", loaded_count);
    tex_smoke       = load_particle_tex("assets/minecraft/textures/particle/smoke_01.png", loaded_count);
    tex_spark       = load_particle_tex("assets/minecraft/textures/particle/spark_flame_kenney.png", loaded_count);
    tex_leaf        = load_particle_tex("assets/minecraft/textures/particle/leaf_kenney.png", loaded_count);
    tex_splash      = load_particle_tex("assets/minecraft/textures/particle/circle_01.png", loaded_count);
    tex_rain_drop   = load_particle_tex("assets/minecraft/textures/particle/rain_drop_kenney.png", loaded_count);
    tex_rain_ripple = load_particle_tex("assets/minecraft/textures/particle/rain_ripple_kenney.png", loaded_count);
    tex_star        = load_particle_tex("assets/minecraft/textures/particle/star_07.png", loaded_count);
    if (tex_rain_drop.id == 0) tex_rain_drop = tex_splash;
    if (tex_rain_ripple.id == 0) tex_rain_ripple = tex_splash;

    std::cout << "[Cozy] Loaded " << loaded_count << "/8 Kenney particle textures" << std::endl;

    rain_drops.resize(500);
    for (auto& d : rain_drops) d.active = false;
    particles.reserve(720);
    initialized = true;
}

void CozySystem::cleanup() {
    if (!initialized) return;
    auto unload_if = [](Texture2D& t) {
        if (t.id != 0) { UnloadTexture(t); t = {}; }
    };
    if (tex_rain_drop.id != tex_splash.id) unload_if(tex_rain_drop);
    else tex_rain_drop = {};
    if (tex_rain_ripple.id != tex_splash.id) unload_if(tex_rain_ripple);
    else tex_rain_ripple = {};
    unload_if(tex_light);
    unload_if(tex_smoke);
    unload_if(tex_spark);
    unload_if(tex_leaf);
    unload_if(tex_splash);
    unload_if(tex_star);
    particles.clear();
    rain_drops.clear();
    cached_torches.clear();
    cached_firefly_bushes.clear();
    initialized = false;
}

void CozySystem::reset() {
    particles.clear();
    cached_torches.clear();
    cached_firefly_bushes.clear();
    for (auto& d : rain_drops) d.active = false;
    is_raining = false;
    rain_intensity = 0.0f;
    weather_timer = Config::rand_float(220.0f, 380.0f);
    rain_shelter = 0.0f;
    leaf_accum = 0.0f;
    firefly_accum = 0.0f;
    furnace_accum = 0.0f;
    torch_scan_accum = 0.0f;
    torch_emit_accum = 0.0f;
    bush_scan_accum = 0.0f;
}

void CozySystem::set_raining(bool rain) {
    is_raining = rain;
    weather_timer = rain ? Config::rand_float(90.0f, 180.0f) : Config::rand_float(240.0f, 420.0f);
}

void CozySystem::spawn_land_dust(Vector3 feet_pos, float impact_speed) {
    if (particles.size() > 680) return;
    int count = std::clamp((int)(impact_speed * 0.75f), 5, 12);
    for (int i = 0; i < count; ++i) {
        float ang = Config::rand_float(0.0f, 2.0f * PI);
        float spd = Config::rand_float(0.8f, 2.3f);
        CozyParticle p;
        p.pos = { feet_pos.x + std::cos(ang) * 0.18f, feet_pos.y + 0.08f, feet_pos.z + std::sin(ang) * 0.18f };
        p.vel = { std::cos(ang) * spd, Config::rand_float(0.35f, 0.95f), std::sin(ang) * spd };
        p.color = Color{ 230, 224, 210, 175 };
        p.size = Config::rand_float(0.22f, 0.36f);
        p.max_life = Config::rand_float(0.38f, 0.65f);
        p.life = p.max_life;
        p.phase = Config::rand_float(0.0f, 6.28f);
        p.kind = CozyParticleKind::DUST;
        particles.push_back(p);
    }
}

void CozySystem::spawn_place_burst(Vector3 block_center, Color tint) {
    if (particles.size() > 680) return;
    for (int i = 0; i < 8; ++i) {
        float ang = Config::rand_float(0.0f, 2.0f * PI);
        float elev = Config::rand_float(-0.25f, 0.95f);
        CozyParticle p;
        p.pos = {
            block_center.x + std::cos(ang) * 0.44f,
            block_center.y + Config::rand_float(-0.20f, 0.48f),
            block_center.z + std::sin(ang) * 0.44f
        };
        p.vel = { std::cos(ang) * 0.95f, elev * 1.15f + 0.45f, std::sin(ang) * 0.95f };
        p.color = tint;
        p.size = Config::rand_float(0.18f, 0.28f);
        p.max_life = Config::rand_float(0.30f, 0.52f);
        p.life = p.max_life;
        p.phase = Config::rand_float(0.0f, 6.28f);
        p.kind = (i % 2 == 0) ? CozyParticleKind::STAR : CozyParticleKind::DUST;
        particles.push_back(p);
    }
}

void CozySystem::spawn_hit_sparks(Vector3 hit_pos, Color tint, bool is_crit) {
    if (particles.size() > 680) return;
    int count = is_crit ? 12 : 7;
    for (int i = 0; i < count; ++i) {
        float ang = Config::rand_float(0.0f, 2.0f * PI);
        float spd = Config::rand_float(1.4f, is_crit ? 3.8f : 2.6f);
        CozyParticle p;
        p.pos = hit_pos;
        p.vel = { std::cos(ang) * spd, Config::rand_float(0.8f, 2.6f), std::sin(ang) * spd };
        p.color = is_crit ? Color{ 255, 224, 96, 255 } : tint;
        p.size = is_crit ? Config::rand_float(0.22f, 0.36f) : Config::rand_float(0.16f, 0.26f);
        p.max_life = Config::rand_float(0.28f, 0.48f);
        p.life = p.max_life;
        p.phase = Config::rand_float(0.0f, 6.28f);
        p.kind = is_crit ? CozyParticleKind::STAR : CozyParticleKind::SPARK;
        particles.push_back(p);
    }
}

void CozySystem::update(float dt, World& world, const UI& ui, Vector3 player_pos,
                        float day_factor, bool is_paused) {
    if (!initialized || is_paused) return;

    // 1. Ciclo automatico de clima tipo Minecraft
    weather_timer -= dt;
    if (weather_timer <= 0.0f) {
        set_raining(!is_raining);
    }
    float target_rain = is_raining ? 1.0f : 0.0f;
    float fade_speed = 0.24f;
    if (rain_intensity < target_rain) {
        rain_intensity = std::min(target_rain, rain_intensity + fade_speed * dt);
    } else if (rain_intensity > target_rain) {
        rain_intensity = std::max(target_rain, rain_intensity - fade_speed * dt);
    }

    int px_i = (int)std::floor(player_pos.x + 0.5f);
    int py_i = (int)std::floor(player_pos.y + 0.5f);
    int pz_i = (int)std::floor(player_pos.z + 0.5f);

    float target_shelter = 0.0f;
    static const float probe_offsets[5][3] = {
        {  0.0f,  0.0f, 0.40f },
        {  1.2f,  0.0f, 0.15f },
        { -1.2f,  0.0f, 0.15f },
        {  0.0f,  1.2f, 0.15f },
        {  0.0f, -1.2f, 0.15f }
    };
    for (int k = 0; k < 5; ++k) {
        int bx = (int)std::floor(player_pos.x + probe_offsets[k][0] + 0.5f);
        int bz = (int)std::floor(player_pos.z + probe_offsets[k][1] + 0.5f);
        if (has_solid_roof_column(world, bx, py_i + 1, bz)) {
            target_shelter += probe_offsets[k][2];
        }
    }
    rain_shelter += (target_shelter - rain_shelter) * (1.0f - std::exp(-std::clamp(dt, 0.0f, 0.1f) * 2.4f));

    // 2. Gotas de lluvia alrededor del jugador (respetando techos y superficie exacta)
    if (rain_intensity > 0.02f) {
        int active_budget = (int)(rain_drops.size() * rain_intensity);
        for (int i = 0; i < active_budget; ++i) {
            auto& d = rain_drops[i];
            if (!d.active) {
                float ox = Config::rand_float(-14.0f, 14.0f);
                float oz = Config::rand_float(-14.0f, 14.0f);
                float rx = player_pos.x + ox;
                float rz = player_pos.z + oz;
                float surf_y = 0.0f;
                uint8_t surf_b = AIR;
                find_exact_rain_surface(world, rx, rz, GRID_Y - 1, surf_y, surf_b);
                float spawn_y = std::max(player_pos.y + Config::rand_float(10.0f, 17.0f), surf_y + Config::rand_float(2.0f, 9.0f));
                d.pos = { rx, spawn_y, rz };
                d.target_y = surf_y;
                d.target_block = surf_b;
                d.speed = Config::rand_float(21.0f, 27.0f);
                d.length = Config::rand_float(0.85f, 1.25f);
                d.active = true;
            }
            d.pos.x += 0.9f * dt;
            d.pos.y -= d.speed * dt;

            int bx = (int)std::floor(d.pos.x + 0.5f);
            int by = (int)std::floor(d.pos.y + 0.5f);
            int bz = (int)std::floor(d.pos.z + 0.5f);
            uint8_t hit_id = world.get_block(bx, by, bz);
            if (d.pos.y <= d.target_y || hit_id == WATER || is_weather_blocking_block(hit_id)) {
                float impact_y = (d.pos.y <= d.target_y) ? d.target_y : std::max(d.target_y, (float)by + 0.5f);
                uint8_t surf_id = (d.pos.y <= d.target_y) ? d.target_block : hit_id;
                if (particles.size() < 640 && impact_y >= player_pos.y - 10.0f) {
                    if (Config::rand_float(0.0f, 1.0f) < 0.32f) {
                        for (int k = 0; k < 2; ++k) {
                            float ang = Config::rand_float(0.0f, 2.0f * PI);
                            float spd = Config::rand_float(0.35f, 0.85f);
                            CozyParticle sp;
                            sp.pos = { d.pos.x, impact_y + 0.03f, d.pos.z };
                            sp.vel = { std::cos(ang) * spd, Config::rand_float(1.0f, 1.9f), std::sin(ang) * spd };
                            sp.color = (surf_id == WATER) ? Color{ 205, 238, 255, 210 } : Color{ 218, 234, 250, 175 };
                            sp.size = Config::rand_float(0.048f, 0.078f);
                            sp.max_life = Config::rand_float(0.16f, 0.26f);
                            sp.life = sp.max_life;
                            sp.phase = 0.0f;
                            sp.kind = CozyParticleKind::SPLASH;
                            particles.push_back(sp);
                        }
                    }
                    float ripple_prob = (surf_id == WATER) ? 0.55f : 0.16f;
                    if (particles.size() < 640 && Config::rand_float(0.0f, 1.0f) < ripple_prob) {
                        CozyParticle rp;
                        rp.pos = { d.pos.x, impact_y + 0.028f, d.pos.z };
                        rp.vel = { 0.0f, 0.0f, 0.0f };
                        rp.color = (surf_id == WATER) ? Color{ 200, 232, 255, 165 } : Color{ 210, 228, 245, 95 };
                        rp.size = 0.07f;
                        rp.max_life = 0.28f;
                        rp.life = rp.max_life;
                        rp.phase = 0.0f;
                        rp.kind = CozyParticleKind::RAIN_RIPPLE;
                        particles.push_back(rp);
                    }
                }
                d.active = false;
            } else if (d.pos.y < player_pos.y - 12.0f) {
                d.active = false;
            }
        }
    } else {
        for (auto& d : rain_drops) d.active = false;
    }

    // 3. Humo suave en hornos encendidos
    furnace_accum += dt;
    if (furnace_accum >= 0.24f) {
        furnace_accum = 0.0f;
        for (const auto& [fpos, fdata] : ui.world_furnaces) {
            if (fdata.burn_ticks <= 0) continue;
            float fx = (float)std::get<0>(fpos) + 0.5f;
            float fy = (float)std::get<1>(fpos) + 1.08f;
            float fz = (float)std::get<2>(fpos) + 0.5f;
            float dx = fx - player_pos.x, dy = fy - player_pos.y, dz = fz - player_pos.z;
            if (dx * dx + dy * dy + dz * dz < 48.0f * 48.0f && particles.size() < 680) {
                CozyParticle sm;
                sm.pos = { fx + Config::rand_float(-0.14f, 0.14f), fy, fz + Config::rand_float(-0.14f, 0.14f) };
                sm.vel = { Config::rand_float(-0.10f, 0.18f), Config::rand_float(0.70f, 1.10f), Config::rand_float(-0.10f, 0.18f) };
                sm.color = Color{ 212, 212, 220, 145 };
                sm.size = Config::rand_float(0.48f, 0.82f);
                sm.max_life = Config::rand_float(1.8f, 2.8f);
                sm.life = sm.max_life;
                sm.phase = Config::rand_float(0.0f, 6.28f);
                sm.kind = CozyParticleKind::SMOKE;
                particles.push_back(sm);
            }
        }
    }

    // 4. Escaneo periodico de antorchas cercanas + chispas calidas
    torch_scan_accum += dt;
    if (torch_scan_accum >= 0.75f) {
        torch_scan_accum = 0.0f;
        cached_torches.clear();
        int min_y = std::max(1, py_i - 8);
        int max_y = std::min(GRID_Y - 2, py_i + 8);
        for (int tx = px_i - 14; tx <= px_i + 14; ++tx) {
            for (int tz = pz_i - 14; tz <= pz_i + 14; ++tz) {
                for (int ty = min_y; ty <= max_y; ++ty) {
                    if (world.get_block(tx, ty, tz) == TORCH) {
                        cached_torches.push_back({ (float)tx, (float)ty + 0.14f, (float)tz });
                    }
                }
            }
        }
    }
    torch_emit_accum += dt;
    if (torch_emit_accum >= 0.14f) {
        torch_emit_accum = 0.0f;
        for (const Vector3& tp : cached_torches) {
            if (particles.size() >= 680) break;
            CozyParticle sp;
            sp.pos = { tp.x + Config::rand_float(-0.045f, 0.045f), tp.y, tp.z + Config::rand_float(-0.045f, 0.045f) };
            sp.vel = { Config::rand_float(-0.09f, 0.09f), Config::rand_float(0.38f, 0.72f), Config::rand_float(-0.09f, 0.09f) };
            sp.color = Color{ 255, 192, 78, 235 };
            sp.size = Config::rand_float(0.11f, 0.17f);
            sp.max_life = Config::rand_float(0.45f, 0.80f);
            sp.life = sp.max_life;
            sp.phase = Config::rand_float(0.0f, 6.28f);
            sp.kind = CozyParticleKind::SPARK;
            particles.push_back(sp);

            if (Config::rand_float(0.0f, 1.0f) < 0.25f && particles.size() < 680) {
                CozyParticle wisp;
                wisp.pos = { tp.x, tp.y + 0.06f, tp.z };
                wisp.vel = { Config::rand_float(-0.06f, 0.06f), Config::rand_float(0.45f, 0.70f), Config::rand_float(-0.06f, 0.06f) };
                wisp.color = Color{ 210, 210, 218, 95 };
                wisp.size = Config::rand_float(0.22f, 0.34f);
                wisp.max_life = Config::rand_float(0.8f, 1.2f);
                wisp.life = wisp.max_life;
                wisp.phase = 0.0f;
                wisp.kind = CozyParticleKind::SMOKE;
                particles.push_back(wisp);
            }
        }
    }

    // 5. Escaneo de arbustos de Pasto con Luciernagas (solo las luciernagas aparecen aqui, estilo Minecraft)
    bush_scan_accum += dt;
    if (bush_scan_accum >= 0.85f) {
        bush_scan_accum = 0.0f;
        cached_firefly_bushes.clear();
        int pcx = (int)std::floor(player_pos.x / (float)CHUNK_SIZE);
        int pcz = (int)std::floor(player_pos.z / (float)CHUNK_SIZE);
        for (int dcx = -1; dcx <= 1; ++dcx) {
            for (int dcz = -1; dcz <= 1; ++dcz) {
                auto c_ptr = world.get_chunk_shared(pcx + dcx, pcz + dcz);
                if (!c_ptr || !c_ptr->is_ready) continue;
                for (int s = 0; s < NUM_SUBCHUNKS; ++s) {
                    const auto& hbs = c_ptr->subchunks[s].plant_hitboxes;
                    for (const auto& ph : hbs) {
                        if (ph.plant_id != Config::FIREFLY_GRASS) continue;
                        float dx = ph.base.x - player_pos.x;
                        float dz = ph.base.z - player_pos.z;
                        if (dx * dx + dz * dz <= 22.0f * 22.0f) {
                            cached_firefly_bushes.push_back(ph.base);
                        }
                    }
                }
            }
        }
    }

    // 6. Hojas cayendo suavemente debajo de copas de arboles (con sprite real de hoja y balanceo)
    int active_leaves = 0;
    int active_fireflies = 0;
    for (const auto& p : particles) {
        if (p.kind == CozyParticleKind::LEAF) ++active_leaves;
        else if (p.kind == CozyParticleKind::FIREFLY) ++active_fireflies;
    }

    if (Config::COZY_PARTICLES_ENABLED) {
    leaf_accum += dt;
    if (leaf_accum >= 0.08f && active_leaves < 45 && particles.size() < 660) {
        leaf_accum = 0.0f;
        int min_y = std::max(2, py_i - 2);
        int max_y = std::min(GRID_Y - 2, py_i + 16);
        for (int s = 0; s < 4; ++s) {
            int sx = px_i + (int)std::round(Config::rand_float(-18.0f, 18.0f));
            int sz = pz_i + (int)std::round(Config::rand_float(-18.0f, 18.0f));
            for (int sy = max_y; sy >= min_y; --sy) {
                if (world.get_block(sx, sy, sz) == LEAVES && world.get_block(sx, sy - 1, sz) == AIR) {
                    CozyParticle lf;
                    lf.pos = { (float)sx + Config::rand_float(0.15f, 0.85f), (float)sy - 0.06f, (float)sz + Config::rand_float(0.15f, 0.85f) };
                    lf.vel = { Config::rand_float(-0.22f, 0.26f), Config::rand_float(-0.76f, -0.44f), Config::rand_float(-0.22f, 0.26f) };
                    lf.color = (s % 2 == 0) ? Color{ 76, 168, 58, 240 } : Color{ 98, 184, 66, 240 };
                    lf.size = Config::rand_float(0.18f, 0.26f);
                    lf.max_life = Config::rand_float(2.8f, 4.6f);
                    lf.life = lf.max_life;
                    lf.phase = Config::rand_float(0.0f, 6.28f);
                    lf.angle = Config::rand_float(-0.6f, 0.6f);
                    lf.spin_speed = Config::rand_float(1.6f, 2.8f);
                    lf.kind = CozyParticleKind::LEAF;
                    particles.push_back(lf);
                    break;
                }
            }
        }
    }

    // 7. Luciernagas raras estilo Minecraft: SOLO cerca de arbustos FIREFLY_GRASS al atardecer/noche
    firefly_accum += dt;
    if (firefly_accum >= 0.28f && !cached_firefly_bushes.empty() && day_factor < 0.62f && rain_intensity < 0.40f && active_fireflies < 14 && particles.size() < 660) {
        firefly_accum = 0.0f;
        int bidx = rand() % (int)cached_firefly_bushes.size();
        const Vector3& bpos = cached_firefly_bushes[bidx];
        int near_count = 0;
        for (const auto& p : particles) {
            if (p.kind != CozyParticleKind::FIREFLY) continue;
            float dx = p.pos.x - bpos.x;
            float dy = p.pos.y - bpos.y;
            float dz = p.pos.z - bpos.z;
            if (dx * dx + dy * dy + dz * dz < 2.5f * 2.5f) {
                ++near_count;
            }
        }
        if (near_count < 3) {
            CozyParticle ff;
            ff.pos = {
                bpos.x + Config::rand_float(-1.1f, 1.1f),
                bpos.y + Config::rand_float(0.35f, 1.65f),
                bpos.z + Config::rand_float(-1.1f, 1.1f)
            };
            ff.vel = {
                Config::rand_float(-0.16f, 0.16f),
                Config::rand_float(-0.08f, 0.14f),
                Config::rand_float(-0.16f, 0.16f)
            };
            ff.color = Color{ 238, 255, 145, 245 };
            ff.size = Config::rand_float(0.13f, 0.19f);
            ff.max_life = Config::rand_float(3.2f, 5.5f);
            ff.life = ff.max_life;
            ff.phase = Config::rand_float(0.0f, 6.28f);
            ff.kind = CozyParticleKind::FIREFLY;
            particles.push_back(ff);
        }
    }
    }

    // 8. Actualizar particulas activas
    for (size_t i = 0; i < particles.size();) {
        auto& p = particles[i];
        p.life -= dt;
        if (p.life <= 0.0f) {
            particles[i] = particles.back();
            particles.pop_back();
            continue;
        }
        p.phase += dt * 3.2f;

        if (p.kind == CozyParticleKind::FIREFLY) {
            p.pos.x += (p.vel.x + std::sin(p.phase * 0.85f) * 0.14f) * dt;
            p.pos.y += (p.vel.y + std::cos(p.phase * 1.15f) * 0.10f) * dt;
            p.pos.z += (p.vel.z + std::cos(p.phase * 0.75f) * 0.14f) * dt;
        } else if (p.kind == CozyParticleKind::LEAF) {
            p.pos.x += (p.vel.x + std::sin(p.phase) * 0.42f) * dt;
            p.pos.y += p.vel.y * dt;
            p.pos.z += (p.vel.z + std::cos(p.phase) * 0.42f) * dt;
            p.angle = std::sin(p.phase * 0.9f) * 0.65f;
            if (is_weather_blocking_block(world.get_block((int)std::floor(p.pos.x), (int)std::floor(p.pos.y), (int)std::floor(p.pos.z)))) {
                p.life = std::min(p.life, 0.15f);
            }
        } else if (p.kind == CozyParticleKind::SMOKE) {
            p.pos.x += p.vel.x * dt;
            p.pos.y += p.vel.y * dt;
            p.pos.z += p.vel.z * dt;
            p.size += dt * 0.22f;
        } else if (p.kind == CozyParticleKind::SPLASH) {
            p.vel.y -= 9.5f * dt;
            p.pos.x += p.vel.x * dt;
            p.pos.y += p.vel.y * dt;
            p.pos.z += p.vel.z * dt;
        } else if (p.kind == CozyParticleKind::RAIN_RIPPLE) {
            p.size += dt * 0.95f;
        } else {
            if (p.kind == CozyParticleKind::DUST || p.kind == CozyParticleKind::STAR) {
                p.vel.y -= 2.8f * dt;
            }
            p.pos.x += p.vel.x * dt;
            p.pos.y += p.vel.y * dt;
            p.pos.z += p.vel.z * dt;
        }
        ++i;
    }
}

void CozySystem::draw(Camera3D camera, World& world, float light_intensity,
                      Vector3 dyn_light_pos, Vector3 dyn_light_col, float dyn_light_radius) const {
    if (!initialized) return;

    Vector3 fwd = Vector3Normalize(Vector3Subtract(camera.target, camera.position));
    Vector3 right = Vector3Normalize(Vector3CrossProduct(fwd, camera.up));
    Vector3 up = Vector3Normalize(Vector3CrossProduct(right, fwd));

    // 1. Gotas de lluvia en quads verticales finos orientados horizontalmente hacia la camara con desvanecimiento superior
    if (rain_intensity > 0.02f) {
        rlDrawRenderBatchActive();
        rlDisableDepthMask();
        rlDisableBackfaceCulling();
        rlEnableColorBlend();
        rlSetBlendFactorsSeparate(RL_SRC_ALPHA, RL_ONE_MINUS_SRC_ALPHA,
                                  RL_ONE, RL_ONE_MINUS_SRC_ALPHA,
                                  RL_FUNC_ADD, RL_FUNC_ADD);
        rlSetBlendMode(RL_BLEND_CUSTOM_SEPARATE);
        rlSetTexture(0);

        Vector3 r_horiz = Vector3CrossProduct(fwd, { 0.0f, 1.0f, 0.0f });
        float rlen2 = Vector3LengthSqr(r_horiz);
        r_horiz = (rlen2 > 1e-6f) ? Vector3Scale(r_horiz, 1.0f / std::sqrt(rlen2)) : Vector3{ 1.0f, 0.0f, 0.0f };
        float drop_hw = Config::PIXEL_ART_ENABLED ? 0.024f : 0.011f;
        Vector3 hw = Vector3Scale(r_horiz, drop_hw);

        float alpha_base = Config::PIXEL_ART_ENABLED ? 165.0f : 115.0f;
        unsigned char r_alpha = (unsigned char)std::clamp((int)(alpha_base * rain_intensity), 0, 255);
        unsigned char r_rgb = (unsigned char)std::clamp((int)(168.0f + 70.0f * light_intensity), 95, 240);
        unsigned char r_g = (unsigned char)std::min(255, r_rgb + 15);
        Color rc = Config::PIXEL_ART_ENABLED ? snap_particle_128(r_rgb, r_g, 255, r_alpha) : Color{ r_rgb, r_g, 255, r_alpha };

        rlBegin(RL_QUADS);
        for (const auto& d : rain_drops) {
            if (!d.active) continue;
            Vector3 bot = d.pos;
            Vector3 top = { d.pos.x - 0.055f, d.pos.y + d.length, d.pos.z };
            Vector3 v0 = Vector3Subtract(top, hw);
            Vector3 v1 = Vector3Subtract(bot, hw);
            Vector3 v2 = Vector3Add(bot, hw);
            Vector3 v3 = Vector3Add(top, hw);
            rlColor4ub(rc.r, rc.g, rc.b, 0);
            rlVertex3f(v0.x, v0.y, v0.z);
            rlColor4ub(rc.r, rc.g, rc.b, rc.a);
            rlVertex3f(v1.x, v1.y, v1.z);
            rlVertex3f(v2.x, v2.y, v2.z);
            rlColor4ub(rc.r, rc.g, rc.b, 0);
            rlVertex3f(v3.x, v3.y, v3.z);
        }
        rlEnd();
        rlDrawRenderBatchActive();
        rlSetBlendMode(RL_BLEND_ALPHA);
        rlEnableBackfaceCulling();
        rlEnableDepthMask();
    }

    if (particles.empty()) return;

    auto draw_pass = [&](bool additive_pass) {
        rlDrawRenderBatchActive();
        rlDisableDepthMask();
        rlDisableBackfaceCulling();
        rlEnableColorBlend();
        if (additive_pass) {
            rlSetBlendFactorsSeparate(RL_SRC_ALPHA, RL_ONE,
                                      RL_ZERO, RL_ONE,
                                      RL_FUNC_ADD, RL_FUNC_ADD);
        } else {
            rlSetBlendFactorsSeparate(RL_SRC_ALPHA, RL_ONE_MINUS_SRC_ALPHA,
                                      RL_ONE, RL_ONE_MINUS_SRC_ALPHA,
                                      RL_FUNC_ADD, RL_FUNC_ADD);
        }
        rlSetBlendMode(RL_BLEND_CUSTOM_SEPARATE);

        for (const auto& p : particles) {
            bool is_add = (p.kind == CozyParticleKind::SPARK || p.kind == CozyParticleKind::STAR);
            if (is_add != additive_pass) continue;

            Texture2D tex = tex_smoke;
            switch (p.kind) {
                case CozyParticleKind::FIREFLY:     tex = tex_light; break;
                case CozyParticleKind::SMOKE:       tex = tex_smoke; break;
                case CozyParticleKind::SPARK:       tex = tex_spark; break;
                case CozyParticleKind::LEAF:        tex = tex_leaf;  break;
                case CozyParticleKind::SPLASH:      tex = tex_rain_drop; break;
                case CozyParticleKind::RAIN_RIPPLE: tex = tex_rain_ripple; break;
                case CozyParticleKind::DUST:        tex = tex_smoke; break;
                case CozyParticleKind::STAR:        tex = tex_star;  break;
            }
            if (tex.id == 0) continue;

            float t = std::clamp(p.life / std::max(0.01f, p.max_life), 0.0f, 1.0f);
            float alpha_mul = std::sin(t * PI);
            if (p.kind == CozyParticleKind::FIREFLY) {
                float blink = std::pow(0.5f + 0.5f * std::sin(p.phase * 1.8f), 1.6f);
                alpha_mul *= (0.18f + 0.82f * blink);
            }
            if (Config::PIXEL_ART_ENABLED && !additive_pass) {
                alpha_mul = std::clamp(std::floor(alpha_mul * 5.0f + 0.5f) / 5.0f, 0.20f, 1.0f);
            }
            unsigned char a = (unsigned char)std::clamp((int)(p.color.a * alpha_mul), 0, 255);
            if (a == 0) continue;

            float r_mul = 1.0f, g_mul = 1.0f, b_mul = 1.0f;
            bool is_emissive = (p.kind == CozyParticleKind::FIREFLY || p.kind == CozyParticleKind::SPARK || p.kind == CozyParticleKind::STAR);
            if (!is_emissive) {
                int lwx = (int)std::floor(p.pos.x + 0.5f);
                int lwy = std::clamp((int)std::floor(p.pos.y + 0.5f), 0, GRID_Y - 1);
                int lwz = (int)std::floor(p.pos.z + 0.5f);
                uint8_t raw = world.get_light(lwx, lwy, lwz);
                float sun_l = (static_cast<float>(VoxelLighting::get_sunlight(raw)) / 15.0f) * light_intensity;
                float blk_l = (static_cast<float>(VoxelLighting::get_blocklight(raw)) / 15.0f) * 1.15f;
                float dyn_l = 0.0f;
                if (dyn_light_radius > 0.1f) {
                    float d = Vector3Distance(p.pos, dyn_light_pos);
                    float att = std::clamp(1.0f - d / dyn_light_radius, 0.0f, 1.0f);
                    dyn_l = att * att;
                }
                float lit = std::clamp(std::max({ sun_l, blk_l, dyn_l }), 0.09f, 1.0f);
                r_mul = lit;
                g_mul = lit;
                b_mul = lit;
                if (dyn_l >= blk_l && dyn_l > sun_l) {
                    r_mul = std::min(1.0f, lit * dyn_light_col.x);
                    g_mul = std::min(1.0f, lit * dyn_light_col.y);
                    b_mul = std::min(1.0f, lit * dyn_light_col.z);
                } else if (blk_l > sun_l) {
                    r_mul = std::min(1.0f, lit * (1.0f + 0.08f * blk_l));
                    b_mul = lit * (1.0f - 0.10f * blk_l);
                }
            }
            unsigned char cr = (unsigned char)std::clamp((int)(p.color.r * r_mul), 0, 255);
            unsigned char cg = (unsigned char)std::clamp((int)(p.color.g * g_mul), 0, 255);
            unsigned char cb = (unsigned char)std::clamp((int)(p.color.b * b_mul), 0, 255);
            if (Config::PIXEL_ART_ENABLED) {
                Color snapped = snap_particle_128(cr, cg, cb, a);
                cr = snapped.r;
                cg = snapped.g;
                cb = snapped.b;
            }

            float hs = p.size * 0.5f;
            Vector3 v0, v1, v2, v3;
            if (p.kind == CozyParticleKind::RAIN_RIPPLE) {
                v0 = { p.pos.x - hs, p.pos.y, p.pos.z - hs };
                v1 = { p.pos.x - hs, p.pos.y, p.pos.z + hs };
                v2 = { p.pos.x + hs, p.pos.y, p.pos.z + hs };
                v3 = { p.pos.x + hs, p.pos.y, p.pos.z - hs };
            } else {
                Vector3 rx = Vector3Scale(right, hs);
                Vector3 uy = Vector3Scale(up, hs);
                if (p.kind == CozyParticleKind::LEAF && std::abs(p.angle) > 0.001f) {
                    float ca = std::cos(p.angle);
                    float sa = std::sin(p.angle);
                    rx = Vector3Add(Vector3Scale(right, ca * hs), Vector3Scale(up, sa * hs));
                    uy = Vector3Add(Vector3Scale(right, -sa * hs), Vector3Scale(up, ca * hs));
                }
                v0 = Vector3Add(Vector3Subtract(p.pos, rx), uy);
                v1 = Vector3Subtract(Vector3Subtract(p.pos, rx), uy);
                v2 = Vector3Subtract(Vector3Add(p.pos, rx), uy);
                v3 = Vector3Add(Vector3Add(p.pos, rx), uy);
            }

            rlSetTexture(tex.id);
            rlBegin(RL_QUADS);
            rlColor4ub(cr, cg, cb, a);
            rlTexCoord2f(0.0f, 0.0f); rlVertex3f(v0.x, v0.y, v0.z);
            rlTexCoord2f(0.0f, 1.0f); rlVertex3f(v1.x, v1.y, v1.z);
            rlTexCoord2f(1.0f, 1.0f); rlVertex3f(v2.x, v2.y, v2.z);
            rlTexCoord2f(1.0f, 0.0f); rlVertex3f(v3.x, v3.y, v3.z);
            rlEnd();
        }
        rlSetTexture(0);
        rlDrawRenderBatchActive();
        rlSetBlendMode(RL_BLEND_ALPHA);
        rlEnableBackfaceCulling();
        rlEnableDepthMask();
    };

    draw_pass(false);
    draw_pass(true);
}
