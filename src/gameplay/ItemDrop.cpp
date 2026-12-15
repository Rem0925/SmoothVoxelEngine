#include "gameplay/ItemDrop.hpp"
#include "gameplay/ItemModel3D.hpp"
#include "data/MobRegistry.hpp"
#include "rendering/Viewmodel.hpp"
#include "world/World.hpp"
#include "core/AudioManager.hpp"
#include <rlgl.h>
#include <raymath.h>
#include <cmath>
#include <algorithm>
#include <iostream>

void ItemDropManager::spawn(Vector3 pos, uint8_t id, bool is_item, int count, Vector3 initial_vel, float pickup_delay) {
    if (id == Config::AIR) return;
    ItemDrop drop;
    drop.position = pos;
    drop.prev_position = pos;
    drop.velocity = initial_vel;
    drop.id = id;
    drop.is_item = is_item;
    drop.is_tool = false;
    drop.count = count;
    drop.lifetime = Config::rand_float(0.0f, 5.0f);
    drop.pickup_delay = pickup_delay;
    drop.rot_y = Config::rand_float(0.0f, 360.0f);
    drops.push_back(drop);
}

void ItemDropManager::spawn_mob_egg(Vector3 pos, int mob_def_idx, int count, Vector3 initial_vel, float pickup_delay) {
    if (mob_def_idx < 0) return;
    ItemDrop drop;
    drop.position = pos;
    drop.prev_position = pos;
    drop.velocity = initial_vel;
    drop.id = static_cast<uint8_t>(std::clamp(mob_def_idx, 0, 250));
    drop.is_item = false;
    drop.is_tool = false;
    drop.is_mob_egg = true;
    drop.count = count;
    drop.lifetime = Config::rand_float(0.0f, 5.0f);
    drop.pickup_delay = pickup_delay;
    drop.rot_y = Config::rand_float(0.0f, 360.0f);
    drops.push_back(drop);
}

void ItemDropManager::spawn_tool(Vector3 pos, Config::ToolType type, Config::ToolTier tier, int durability, Vector3 initial_vel, float pickup_delay) {
    ItemDrop drop;
    drop.position = pos;
    drop.prev_position = pos;
    drop.velocity = initial_vel;
    drop.id = 0;
    drop.is_item = false;
    drop.is_tool = true;
    drop.tool_type = type;
    drop.tool_tier = tier;
    drop.durability = durability;
    drop.count = 1;
    drop.lifetime = Config::rand_float(0.0f, 5.0f);
    drop.pickup_delay = pickup_delay;
    drop.rot_y = Config::rand_float(0.0f, 360.0f);
    drops.push_back(drop);
}

void ItemDropManager::clear() {
    drops.clear();
}

void ItemDropManager::update(float dt, World& world, Vector3 player_pos, UI& ui) {
    // Interpolación trilineal para físicas del drop en terreno suave


    auto get_ground_y = [&](float px, float pz, float ref_y) -> float {
        float ground_y = -999.0f;
        float scan_top = ref_y + 0.8f;
        float scan_bot = ref_y - 1.0f;
        float prev_y = scan_bot;
        float prev_d = world.sample_density_trilinear(px, prev_y, pz);

        for (float y = scan_bot + 0.15f; y <= scan_top + 0.05f; y += 0.15f) {
            float d = world.sample_density_trilinear(px, y, pz);
            if (prev_d >= Config::ISO_SURFACE && d < Config::ISO_SURFACE) {
                float lo = prev_y, hi = y;
                for (int i = 0; i < 8; i++) {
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

        // Bloques de construcción
        int bx = (int)std::floor(px + 0.5f);
        int bz = (int)std::floor(pz + 0.5f);
        for (int dy = -1; dy <= 1; dy++) {
            int by = (int)std::floor(ref_y + 0.5f) + dy;
            uint8_t b = world.get_block(bx, by, bz);
            if (b != Config::AIR && !Config::is_fluid_block(b) && Config::BLOCKS.count(b) && Config::BLOCKS.at(b).shape != Config::SHAPE_TERRAIN) {
                float block_top = (float)by + 0.5f;
                if (block_top > ground_y && block_top <= ref_y + 0.8f) {
                    ground_y = block_top;
                }
            }
        }
        return ground_y;
    };

    Vector3 player_collect_pos = { player_pos.x, player_pos.y - 0.8f, player_pos.z };

    // 1. Físicas y movimiento de cada drop
    for (size_t i = 0; i < drops.size();) {
        auto& d = drops[i];

        d.lifetime += dt;
        if (d.lifetime >= 300.0f) {
            drops.erase(drops.begin() + i);
            continue;
        }

        int drop_cx = (int)std::floor(d.position.x / Config::CHUNK_SIZE);
        int drop_cz = (int)std::floor(d.position.z / Config::CHUNK_SIZE);
        if (!world.get_chunk(drop_cx, drop_cz)) {
            // Chunk descargado: congelar físicas para evitar caída al vacío
            ++i;
            continue;
        }

        d.prev_position = d.position;
        d.rot_y += 75.0f * dt;
        if (d.rot_y >= 360.0f) d.rot_y -= 360.0f;
        if (d.pickup_delay > 0.0f) d.pickup_delay -= dt;

        // Gravedad + flotación en agua + sub-stepping para evitar tunneling
        int steps = (int)std::ceil(dt / 0.02f);
        float sub_dt = dt / (float)steps;
        for (int s = 0; s < steps; ++s) {
            int wx = (int)std::floor(d.position.x + 0.5f);
            int wy = (int)std::floor(d.position.y + 0.5f);
            int wz = (int)std::floor(d.position.z + 0.5f);
            uint8_t wl = world.get_water_level(wx, wy, wz);
            if (wl > 0) {
                float surf_y = (world.get_water_level(wx, wy + 1, wz) > 0)
                    ? ((float)wy + 0.5f)
                    : ((float)wy - 0.45f + ((float)wl / 8.0f) * 0.39f);
                if (d.position.y < surf_y - 0.08f) {
                    d.velocity.y += 18.0f * sub_dt;
                    d.velocity.y = std::min(d.velocity.y, 1.6f);
                } else {
                    d.velocity.y -= 4.0f * sub_dt;
                    d.velocity.y *= (1.0f - 4.0f * sub_dt);
                }
                d.velocity.x *= (1.0f - 3.5f * sub_dt);
                d.velocity.z *= (1.0f - 3.5f * sub_dt);
            } else {
                d.velocity.y -= 14.0f * sub_dt;
            }
            d.position.x += d.velocity.x * sub_dt;
            d.position.y += d.velocity.y * sub_dt;
            d.position.z += d.velocity.z * sub_dt;

            // Colisión con el terreno
            float ground = get_ground_y(d.position.x, d.position.z, d.position.y);
            if (ground > -900.0f && d.position.y <= ground + 0.15f) {
                d.position.y = ground + 0.15f;
                d.velocity.y = 0.0f;
                d.velocity.x *= 0.6f;
                d.velocity.z *= 0.6f;
                break;
            }
        }

        // Fricción aérea
        d.velocity.x *= (1.0f - 1.5f * dt);
        d.velocity.z *= (1.0f - 1.5f * dt);

        // Magnetismo hacia el jugador
        float dist_to_player = Vector3Distance(d.position, player_collect_pos);
        if (dist_to_player < 2.5f && d.pickup_delay <= 0.0f) {
            Vector3 dir = Vector3Normalize(Vector3Subtract(player_collect_pos, d.position));
            float pull_speed = std::clamp((3.0f - dist_to_player) * 4.0f, 3.0f, 12.0f);
            d.position = Vector3Add(d.position, Vector3Scale(dir, pull_speed * dt));
        }
        ++i;
    }

    // 2. Fusión y apilado de drops cercanos del mismo tipo (Stacking hasta 64) - excepto herramientas
    for (size_t i = 0; i < drops.size(); ++i) {
        if (drops[i].is_tool || drops[i].count >= 64) continue;
        for (size_t j = i + 1; j < drops.size() && drops[i].count < 64;) {
            if (!drops[j].is_tool && drops[j].count < 64 && drops[i].id == drops[j].id &&
                drops[i].is_item == drops[j].is_item && drops[i].is_mob_egg == drops[j].is_mob_egg) {
                float dist = Vector3Distance(drops[i].position, drops[j].position);
                if (dist < 1.2f) {
                    int space = 64 - drops[i].count;
                    int transfer = std::min(space, drops[j].count);
                    drops[i].count += transfer;
                    drops[j].count -= transfer;
                    if (drops[j].count <= 0) {
                        drops.erase(drops.begin() + j);
                        continue;
                    }
                }
            }
            ++j;
        }
    }

    // 3. Recolección al entrar en contacto con el jugador
    for (size_t i = 0; i < drops.size();) {
        auto& d = drops[i];
        float dist = Vector3Distance(d.position, player_collect_pos);
        if (dist < 0.6f && d.pickup_delay <= 0.0f) {
            if (d.is_tool) {
                ui.add_tool(d.tool_type, d.tool_tier, d.durability);
                ui.push_pickup_toast_tool(d.tool_type, d.tool_tier);
            } else if (d.is_mob_egg) {
                ui.add_mob_spawn(d.id, d.count);
            } else if (d.is_item) {
                for (int c = 0; c < d.count; ++c) ui.add_item(d.id);
                ui.push_pickup_toast_item(d.id, d.count);
            } else {
                for (int c = 0; c < d.count; ++c) ui.add_resource(d.id);
                ui.push_pickup_toast_block(d.id, d.count);
            }
            AudioManager::get().play(SoundType::PICKUP_ITEM, 0.75f, 0.15f);
            drops.erase(drops.begin() + i);
        } else {
            ++i;
        }
    }
}

void ItemDropManager::draw(Texture2D spritesheet_tiles, float light, float alpha) {
    if (drops.empty()) return;

    float tw = 1.0f / (float)Config::TILES_ATLAS_COLS;
    float th = 1.0f / (float)Config::TILES_ATLAS_ROWS;

    auto draw_tex_box = [&](float x0, float y0, float z0, float x1, float y1, float z1,
                             int top_tx, int top_ty, int bot_tx, int bot_ty,
                             int front_tx, int front_ty, int back_tx, int back_ty,
                             int right_tx, int right_ty, int left_tx, int left_ty) {
        rlSetTexture(spritesheet_tiles.id);
        rlBegin(RL_QUADS);
            unsigned char c_t = (unsigned char)(255 * light);
            rlColor4ub(c_t, c_t, c_t, 255);
            auto uvs = Config::get_tile_uv(top_tx, top_ty);
            rlTexCoord2f(uvs[3].x, uvs[3].y); rlVertex3f(x0, y1, z0);
            rlTexCoord2f(uvs[0].x, uvs[0].y); rlVertex3f(x0, y1, z1);
            rlTexCoord2f(uvs[1].x, uvs[1].y); rlVertex3f(x1, y1, z1);
            rlTexCoord2f(uvs[2].x, uvs[2].y); rlVertex3f(x1, y1, z0);

            unsigned char c_b = (unsigned char)(140 * light);
            rlColor4ub(c_b, c_b, c_b, 255);
            uvs = Config::get_tile_uv(bot_tx, bot_ty);
            rlTexCoord2f(uvs[0].x, uvs[0].y); rlVertex3f(x0, y0, z1);
            rlTexCoord2f(uvs[3].x, uvs[3].y); rlVertex3f(x0, y0, z0);
            rlTexCoord2f(uvs[2].x, uvs[2].y); rlVertex3f(x1, y0, z0);
            rlTexCoord2f(uvs[1].x, uvs[1].y); rlVertex3f(x1, y0, z1);

            unsigned char c_f = (unsigned char)(215 * light);
            rlColor4ub(c_f, c_f, c_f, 255);
            uvs = Config::get_tile_uv(front_tx, front_ty);
            rlTexCoord2f(uvs[0].x, uvs[0].y); rlVertex3f(x0, y0, z1);
            rlTexCoord2f(uvs[1].x, uvs[1].y); rlVertex3f(x1, y0, z1);
            rlTexCoord2f(uvs[2].x, uvs[2].y); rlVertex3f(x1, y1, z1);
            rlTexCoord2f(uvs[3].x, uvs[3].y); rlVertex3f(x0, y1, z1);

            unsigned char c_bk = (unsigned char)(190 * light);
            rlColor4ub(c_bk, c_bk, c_bk, 255);
            uvs = Config::get_tile_uv(back_tx, back_ty);
            rlTexCoord2f(uvs[1].x, uvs[1].y); rlVertex3f(x1, y0, z0);
            rlTexCoord2f(uvs[0].x, uvs[0].y); rlVertex3f(x0, y0, z0);
            rlTexCoord2f(uvs[3].x, uvs[3].y); rlVertex3f(x0, y1, z0);
            rlTexCoord2f(uvs[2].x, uvs[2].y); rlVertex3f(x1, y1, z0);

            unsigned char c_r = (unsigned char)(200 * light);
            rlColor4ub(c_r, c_r, c_r, 255);
            uvs = Config::get_tile_uv(right_tx, right_ty);
            rlTexCoord2f(uvs[1].x, uvs[1].y); rlVertex3f(x1, y0, z1);
            rlTexCoord2f(uvs[0].x, uvs[0].y); rlVertex3f(x1, y0, z0);
            rlTexCoord2f(uvs[3].x, uvs[3].y); rlVertex3f(x1, y1, z0);
            rlTexCoord2f(uvs[2].x, uvs[2].y); rlVertex3f(x1, y1, z1);

            unsigned char c_l = (unsigned char)(175 * light);
            rlColor4ub(c_l, c_l, c_l, 255);
            uvs = Config::get_tile_uv(left_tx, left_ty);
            rlTexCoord2f(uvs[0].x, uvs[0].y); rlVertex3f(x0, y0, z0);
            rlTexCoord2f(uvs[1].x, uvs[1].y); rlVertex3f(x0, y0, z1);
            rlTexCoord2f(uvs[2].x, uvs[2].y); rlVertex3f(x0, y1, z1);
            rlTexCoord2f(uvs[3].x, uvs[3].y); rlVertex3f(x0, y1, z0);
        rlEnd();
        rlSetTexture(0);
    };

    for (const auto& d : drops) {
        Vector3 lerped = {
            d.prev_position.x + (d.position.x - d.prev_position.x) * alpha,
            d.prev_position.y + (d.position.y - d.prev_position.y) * alpha,
            d.prev_position.z + (d.position.z - d.prev_position.z) * alpha
        };
        float bob_y = std::sin(d.lifetime * 3.5f) * 0.05f;
        Vector3 render_pos = { lerped.x, lerped.y + bob_y, lerped.z };

        rlPushMatrix();
            rlTranslatef(render_pos.x, render_pos.y, render_pos.z);
            rlRotatef(d.rot_y, 0.0f, 1.0f, 0.0f);

            if (d.is_tool) {
                // === HERRAMIENTA EXTRUIDA 3D FLOTANTE ===
                unsigned char c = (unsigned char)(255 * light);
                Color tint = { c, c, c, 255 };
                ItemModel3D::get().draw_tool(d.tool_type, d.tool_tier, { -0.16f, -0.16f, 0.0f }, { 0.0f, 0.0f, 0.0f }, { 0.32f, 0.32f, 0.32f }, tint);
            } else if (d.is_mob_egg) {
                unsigned char c = (unsigned char)(255 * light);
                Color tint = { c, c, c, 255 };
                ItemModel3D::get().draw_mob_egg(d.id, { 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 0.0f }, { 0.26f, 0.26f, 0.26f }, tint);
            } else if (d.is_item) {
                // === ÍTEM EXTRUIDO 3D FLOTANTE ===
                unsigned char c = (unsigned char)(255 * light);
                Color tint = { c, c, c, 255 };
                bool is_rod = (d.id == Config::ITEM_STICK || d.id == Config::ITEM_BONE || d.id == Config::ITEM_ARROW);
                float s = is_rod ? 0.30f : 0.26f;
                Vector3 pos = is_rod ? Vector3{ -0.15f, -0.15f, 0.0f } : Vector3{ 0.0f, 0.0f, 0.0f };
                ItemModel3D::get().draw_item(d.id, pos, { 0.0f, 0.0f, 0.0f }, { s, s, s }, tint);
            } else {
                // === BLOQUE ===
                if (!Config::BLOCKS.count(d.id)) {
                    rlPopMatrix();
                    continue;
                }
                const auto& bt = Config::BLOCKS.at(d.id);
                int def_tx = bt.tex_x, def_ty = bt.tex_y;
                int top_tx = (bt.tex_top_x >= 0) ? bt.tex_top_x : def_tx;
                int top_ty = (bt.tex_top_y >= 0) ? bt.tex_top_y : def_ty;
                int bot_tx = (bt.tex_bottom_x >= 0) ? bt.tex_bottom_x : def_tx;
                int bot_ty = (bt.tex_bottom_y >= 0) ? bt.tex_bottom_y : def_ty;
                int front_tx = (bt.tex_front_x >= 0) ? bt.tex_front_x : def_tx;
                int front_ty = (bt.tex_front_y >= 0) ? bt.tex_front_y : def_ty;

                if (bt.shape == Config::SHAPE_TORCH) {
                    rlTranslatef(0.0f, -0.10f, 0.0f);
                    unsigned char vc = (unsigned char)std::clamp((int)(255.0f * light), 0, 255);
                    DrawTorchMini3D(spritesheet_tiles, bt, 0.34f, static_cast<float>(GetTime()), Color{ vc, vc, vc, 255 });
                } else if (!bt.elements.empty()) {
                    float unit = 0.20f / 16.0f;
                    for (const auto& elem : bt.elements) {
                        float x0 = (elem.from.x - 8.0f) * unit;
                        float y0 = (elem.from.y - 8.0f) * unit;
                        float z0 = (elem.from.z - 8.0f) * unit;
                        float x1 = (elem.to.x - 8.0f) * unit;
                        float y1 = (elem.to.y - 8.0f) * unit;
                        float z1 = (elem.to.z - 8.0f) * unit;

                        int top_x = elem.faces[Config::FACE_UP].tex_x >= 0 ? elem.faces[Config::FACE_UP].tex_x : def_tx;
                        int top_y = elem.faces[Config::FACE_UP].tex_y >= 0 ? elem.faces[Config::FACE_UP].tex_y : def_ty;
                        int bot_x = elem.faces[Config::FACE_DOWN].tex_x >= 0 ? elem.faces[Config::FACE_DOWN].tex_x : def_tx;
                        int bot_y = elem.faces[Config::FACE_DOWN].tex_y >= 0 ? elem.faces[Config::FACE_DOWN].tex_y : def_ty;
                        int front_x_e = elem.faces[Config::FACE_SOUTH].tex_x >= 0 ? elem.faces[Config::FACE_SOUTH].tex_x : def_tx;
                        int front_y_e = elem.faces[Config::FACE_SOUTH].tex_y >= 0 ? elem.faces[Config::FACE_SOUTH].tex_y : def_ty;
                        int back_x = elem.faces[Config::FACE_NORTH].tex_x >= 0 ? elem.faces[Config::FACE_NORTH].tex_x : def_tx;
                        int back_y = elem.faces[Config::FACE_NORTH].tex_y >= 0 ? elem.faces[Config::FACE_NORTH].tex_y : def_ty;
                        int left_x = elem.faces[Config::FACE_WEST].tex_x >= 0 ? elem.faces[Config::FACE_WEST].tex_x : def_tx;
                        int left_y = elem.faces[Config::FACE_WEST].tex_y >= 0 ? elem.faces[Config::FACE_WEST].tex_y : def_ty;
                        int right_x = elem.faces[Config::FACE_EAST].tex_x >= 0 ? elem.faces[Config::FACE_EAST].tex_x : def_tx;
                        int right_y = elem.faces[Config::FACE_EAST].tex_y >= 0 ? elem.faces[Config::FACE_EAST].tex_y : def_ty;

                        draw_tex_box(x0, y0, z0, x1, y1, z1, top_x, top_y, bot_x, bot_y, front_x_e, front_y_e, back_x, back_y, right_x, right_y, left_x, left_y);
                    }
                } else if (bt.shape == Config::SHAPE_TERRAIN) {
                    // === BLOQUE NATURAL: ROCA FACETADA 8 LADOS ===
                    if (d.id == Config::GRASS) {
                        def_tx = top_tx;
                        def_ty = top_ty;
                    }

                    float n_scale = 1.8f;
                    float r_top = 0.04f * n_scale;
                    float r_mid = 0.06f * n_scale;
                    float r_bot = 0.045f * n_scale;
                    float y_peak = +0.06f * n_scale;
                    float y_top  = +0.035f * n_scale;
                    float y_mid  =  0.00f;
                    float y_bot  = -0.04f * n_scale;

                    auto uvs_top = Config::get_tile_uv(top_tx, top_ty);
                    auto uvs_mid = Config::get_tile_uv(def_tx, def_ty);
                    auto uvs_bot = Config::get_tile_uv(bot_tx, bot_ty);

                    unsigned char c_t = (unsigned char)(255 * light);
                    unsigned char c_s = (unsigned char)(200 * light);
                    unsigned char c_ls = (unsigned char)(160 * light);
                    unsigned char c_b = (unsigned char)(120 * light);

                    Color block_tint = WHITE;
                    if (bt.is_foliage || d.id == Config::LEAVES) {
                        block_tint = Color{ 85, 168, 55, 255 };
                    } else if (bt.is_grass || d.id == Config::GRASS || d.id == Config::TALL_GRASS) {
                        block_tint = Color{ 117, 185, 68, 255 };
                    }

                    auto tint_c = [&](unsigned char light_v, Color t) -> Color {
                        return Color{
                            (unsigned char)((light_v * t.r) / 255),
                            (unsigned char)((light_v * t.g) / 255),
                            (unsigned char)((light_v * t.b) / 255),
                            255
                        };
                    };

                    Color col_t = tint_c(c_t, block_tint);
                    Color col_s = tint_c(c_s, block_tint);
                    Color col_ls = (d.id == Config::GRASS) ? Color{ c_ls, c_ls, c_ls, 255 } : tint_c(c_ls, block_tint);
                    Color col_b = (d.id == Config::GRASS) ? Color{ c_b, c_b, c_b, 255 } : tint_c(c_b, block_tint);

                    rlSetTexture(spritesheet_tiles.id);
                    rlBegin(RL_QUADS);
                        // 1. Tapa Superior
                        for(int k=0; k<8; k++) {
                            int next = (k+1)%8;
                            float a0 = k * (PI / 4.0f);
                            float a1 = next * (PI / 4.0f);
                            float u_cen_top = (uvs_top[0].x + uvs_top[1].x) * 0.5f;
                            float v_cen_top = (uvs_top[0].y + uvs_top[2].y) * 0.5f;
                            float uv_x0 = u_cen_top + std::cos(a0) * (tw * 0.45f);
                            float uv_y0 = v_cen_top - std::sin(a0) * (th * 0.45f);
                            float uv_x1 = u_cen_top + std::cos(a1) * (tw * 0.45f);
                            float uv_y1 = v_cen_top - std::sin(a1) * (th * 0.45f);

                            rlColor4ub(col_t.r, col_t.g, col_t.b, 255);
                            rlTexCoord2f(u_cen_top, v_cen_top); rlVertex3f(0.0f, y_peak, 0.0f);
                            rlTexCoord2f(u_cen_top, v_cen_top); rlVertex3f(0.0f, y_peak, 0.0f);
                            rlTexCoord2f(uv_x1, uv_y1); rlVertex3f(r_top * std::cos(a1), y_top, r_top * std::sin(a1));
                            rlTexCoord2f(uv_x0, uv_y0); rlVertex3f(r_top * std::cos(a0), y_top, r_top * std::sin(a0));
                        }
                        // 2. Laterales Superiores
                        for(int k=0; k<8; k++) {
                            int next = (k+1)%8;
                            float a0 = k * (PI / 4.0f);
                            float a1 = next * (PI / 4.0f);
                            rlColor4ub(col_s.r, col_s.g, col_s.b, 255);
                            rlTexCoord2f(uvs_mid[3].x, uvs_mid[3].y); rlVertex3f(r_top * std::cos(a0), y_top, r_top * std::sin(a0));
                            rlTexCoord2f(uvs_mid[2].x, uvs_mid[2].y); rlVertex3f(r_top * std::cos(a1), y_top, r_top * std::sin(a1));
                            rlTexCoord2f(uvs_mid[1].x, uvs_mid[1].y); rlVertex3f(r_mid * std::cos(a1), y_mid, r_mid * std::sin(a1));
                            rlTexCoord2f(uvs_mid[0].x, uvs_mid[0].y); rlVertex3f(r_mid * std::cos(a0), y_mid, r_mid * std::sin(a0));
                        }
                        // 3. Laterales Inferiores
                        for(int k=0; k<8; k++) {
                            int next = (k+1)%8;
                            float a0 = k * (PI / 4.0f);
                            float a1 = next * (PI / 4.0f);
                            rlColor4ub(col_ls.r, col_ls.g, col_ls.b, 255);
                            rlTexCoord2f(uvs_mid[3].x, uvs_mid[3].y); rlVertex3f(r_mid * std::cos(a0), y_mid, r_mid * std::sin(a0));
                            rlTexCoord2f(uvs_mid[2].x, uvs_mid[2].y); rlVertex3f(r_mid * std::cos(a1), y_mid, r_mid * std::sin(a1));
                            rlTexCoord2f(uvs_mid[1].x, uvs_mid[1].y); rlVertex3f(r_bot * std::cos(a1), y_bot, r_bot * std::sin(a1));
                            rlTexCoord2f(uvs_mid[0].x, uvs_mid[0].y); rlVertex3f(r_bot * std::cos(a0), y_bot, r_bot * std::sin(a0));
                        }
                        // 4. Base Inferior
                        for(int k=0; k<8; k++) {
                            int next = (k+1)%8;
                            float a0 = k * (PI / 4.0f);
                            float a1 = next * (PI / 4.0f);
                            float u_cen_bot = (uvs_bot[0].x + uvs_bot[1].x) * 0.5f;
                            float v_cen_bot = (uvs_bot[0].y + uvs_bot[2].y) * 0.5f;
                            float uv_x0 = u_cen_bot + std::cos(a0) * (tw * 0.45f);
                            float uv_y0 = v_cen_bot - std::sin(a0) * (th * 0.45f);
                            float uv_x1 = u_cen_bot + std::cos(a1) * (tw * 0.45f);
                            float uv_y1 = v_cen_bot - std::sin(a1) * (th * 0.45f);

                            rlColor4ub(col_b.r, col_b.g, col_b.b, 255);
                            rlTexCoord2f(u_cen_bot, v_cen_bot); rlVertex3f(0.0f, y_bot, 0.0f);
                            rlTexCoord2f(u_cen_bot, v_cen_bot); rlVertex3f(0.0f, y_bot, 0.0f);
                            rlTexCoord2f(uv_x0, uv_y0); rlVertex3f(r_bot * std::cos(a0), y_bot, r_bot * std::sin(a0));
                            rlTexCoord2f(uv_x1, uv_y1); rlVertex3f(r_bot * std::cos(a1), y_bot, r_bot * std::sin(a1));
                        }
                    rlEnd();
                    rlSetTexture(0);
                } else if (bt.shape == Config::SHAPE_TORCH) {
                    draw_tex_box(-0.03f, -0.15f, -0.03f, 0.03f, 0.15f, 0.03f, def_tx, def_ty, def_tx, def_ty, def_tx, def_ty, def_tx, def_ty, def_tx, def_ty, def_tx, def_ty);
                } else if (bt.shape == Config::SHAPE_CHEST) {
                    unsigned char vc = (unsigned char)std::clamp((int)(255.0f * light), 0, 255);
                    DrawChestMini3D(spritesheet_tiles, bt, 0.22f, Color{ vc, vc, vc, 255 });
                } else if (bt.shape == Config::SHAPE_DOOR) {
                    unsigned char vc = (unsigned char)std::clamp((int)(255.0f * light), 0, 255);
                    DrawDoorMini3D(spritesheet_tiles, bt, 0.16f, Color{ vc, vc, vc, 255 });
                } else if (bt.shape == Config::SHAPE_STAIRS) {
                    float cs = 0.10f;
                    draw_tex_box(-cs, -cs, -cs, cs, 0.0f, cs, top_tx, top_ty, bot_tx, bot_ty, front_tx, front_ty, def_tx, def_ty, def_tx, def_ty, def_tx, def_ty);
                    draw_tex_box(-cs, 0.0f, 0.0f, cs, cs, cs, top_tx, top_ty, bot_tx, bot_ty, front_tx, front_ty, def_tx, def_ty, def_tx, def_ty, def_tx, def_ty);
                } else if (bt.shape == Config::SHAPE_BED) {
                    unsigned char vc = (unsigned char)std::clamp((int)(255.0f * light), 0, 255);
                    DrawBedMini3D(spritesheet_tiles, bt, 0.080f, Color{ vc, vc, vc, 255 });
                } else if (bt.shape == Config::SHAPE_FENCE) {
                    unsigned char vc = (unsigned char)std::clamp((int)(255.0f * light), 0, 255);
                    DrawFenceMini3D(spritesheet_tiles, bt, 0.22f, Color{ vc, vc, vc, 255 });
                } else if (bt.shape == Config::SHAPE_FENCE_GATE) {
                    unsigned char vc = (unsigned char)std::clamp((int)(255.0f * light), 0, 255);
                    DrawFenceGateMini3D(spritesheet_tiles, bt, 0.22f, Color{ vc, vc, vc, 255 });
                } else {
                    float cs = 0.10f;
                    draw_tex_box(-cs, -cs, -cs, cs, cs, cs, top_tx, top_ty, bot_tx, bot_ty, front_tx, front_ty, def_tx, def_ty, def_tx, def_ty, def_tx, def_ty);
                }
            }

        rlPopMatrix();
    }
}
