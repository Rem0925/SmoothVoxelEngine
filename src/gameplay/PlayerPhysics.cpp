#include "gameplay/PlayerPhysics.hpp"
#include "world/World.hpp"
#include "core/Config.hpp"
#include <raylib.h>
#include <raymath.h>
#include <cmath>
#include <algorithm>

void UpdatePlayerPhysics(World& world, Camera3D& camera, PlayerPhysicsState& state,
                         Vector3 pre_move_pos, Vector3 post_move_pos,
                         float dt, bool jump_pressed, bool jump_held,
                         bool crouch_held) {
    if (!state.spectator_mode) {
        int cx = std::floor(camera.position.x / Config::CHUNK_SIZE);
        int cz = std::floor(camera.position.z / Config::CHUNK_SIZE);
        Chunk* current_chunk = world.get_chunk(cx, cz);

        if (current_chunk && current_chunk->is_ready) {
            float r = 0.28f;

            auto is_in_closed_door = [&](int bx, int by, int bz, float x, float z) -> bool {
                uint8_t rot = world.get_rotation(bx, by, bz);
                if (rot & 4) return false; // Abierta: transitable
                uint8_t facing = rot & 3;
                const float T = 0.1875f;
                float x0 = (float)bx - 0.5f, x1 = (float)bx + 0.5f;
                float z0 = (float)bz - 0.5f, z1 = (float)bz + 0.5f;
                if (facing == 0) z1 = z0 + T;
                else if (facing == 1) x0 = x1 - T;
                else if (facing == 2) z0 = z1 - T;
                else x1 = x0 + T;
                return (x >= x0 && x <= x1 && z >= z0 && z <= z1);
            };

            auto is_solid = [&](float x, float y, float z) -> bool {
                int bx = (int)std::floor(x + 0.5f);
                int by = (int)std::floor(y + 0.5f);
                int bz = (int)std::floor(z + 0.5f);
                uint8_t b = world.get_block(bx, by, bz);
                if (b != Config::AIR && !Config::is_fluid_block(b) && Config::BLOCKS.count(b)) {
                    const auto& bt = Config::BLOCKS.at(b);
                    if (bt.shape != Config::SHAPE_TERRAIN) {
                        if (bt.shape == Config::SHAPE_TORCH || bt.shape == Config::SHAPE_PLANT || bt.shape == Config::SHAPE_FLUID) {
                            return false;
                        }
                        if (bt.shape == Config::SHAPE_DOOR) {
                            return is_in_closed_door(bx, by, bz, x, z);
                        }
                        if (bt.shape == Config::SHAPE_FENCE_GATE) {
                            uint8_t rot = world.get_rotation(bx, by, bz);
                            if (rot & 4) return false;
                        }
                        if (bt.shape == Config::SHAPE_BED) {
                            return y <= (float)by + 0.04f;
                        }
                        return true;
                    }
                }
                if (by > 0) {
                    uint8_t below = world.get_block(bx, by - 1, bz);
                    if (below != Config::AIR && Config::BLOCKS.count(below)) {
                        const auto& bbt = Config::BLOCKS.at(below);
                        bool fence_barrier = (bbt.shape == Config::SHAPE_FENCE) ||
                                             (bbt.shape == Config::SHAPE_FENCE_GATE && !(world.get_rotation(bx, by - 1, bz) & 4));
                        if (fence_barrier && y <= (float)(by - 1) + 1.0f) {
                            return true;
                        }
                    }
                }
                return world.sample_density_trilinear(x, y, z) >= Config::ISO_SURFACE;
            };

            auto check_wall = [&](float vx, float vz, float y) {
                return is_solid(vx - r, y, vz - r) || is_solid(vx + r, y, vz - r) ||
                       is_solid(vx - r, y, vz + r) || is_solid(vx + r, y, vz + r) ||
                       is_solid(vx - r, y, vz)     || is_solid(vx + r, y, vz)     ||
                       is_solid(vx, y, vz - r)     || is_solid(vx, y, vz + r);
            };

            auto sample_surface_at = [&](float px, float pz, float ref_feet_y) -> float {
                float ground_y = -999.0f;
                float scan_top = ref_feet_y + 0.80f;
                float scan_bot = ref_feet_y - 1.20f;

                float prev_y = scan_bot;
                float prev_d = world.sample_density_trilinear(px, prev_y, pz);

                for (float y = scan_bot + 0.12f; y <= scan_top + 0.05f; y += 0.12f) {
                    float d = world.sample_density_trilinear(px, y, pz);
                    if (prev_d >= Config::ISO_SURFACE && d < Config::ISO_SURFACE) {
                        float lo = prev_y;
                        float hi = y;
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

                if (ground_y < -900.0f) {
                    float d_bot = world.sample_density_trilinear(px, scan_bot, pz);
                    float d_top = world.sample_density_trilinear(px, scan_top, pz);
                    if (d_bot >= Config::ISO_SURFACE && d_top < Config::ISO_SURFACE) {
                        float lo = scan_bot;
                        float hi = scan_top;
                        for (int i = 0; i < 10; i++) {
                            float mid = (lo + hi) * 0.5f;
                            if (world.sample_density_trilinear(px, mid, pz) >= Config::ISO_SURFACE) lo = mid;
                            else hi = mid;
                        }
                        ground_y = (lo + hi) * 0.5f;
                    }
                }

                int bx = (int)std::floor(px + 0.5f);
                int bz = (int)std::floor(pz + 0.5f);
                for (int dy = -1; dy <= 1; dy++) {
                    int by = (int)std::floor(ref_feet_y + 0.5f) + dy;
                    uint8_t b = world.get_block(bx, by, bz);
                    if (b != Config::AIR && !Config::is_fluid_block(b) && Config::BLOCKS.count(b)) {
                        const auto& bt = Config::BLOCKS.at(b);
                        if (bt.shape != Config::SHAPE_TERRAIN && bt.shape != Config::SHAPE_TORCH && bt.shape != Config::SHAPE_PLANT && bt.shape != Config::SHAPE_FLUID) {
                            if (bt.shape == Config::SHAPE_DOOR && !is_in_closed_door(bx, by, bz, px, pz)) continue;
                            if (bt.shape == Config::SHAPE_FENCE_GATE && (world.get_rotation(bx, by, bz) & 4)) continue;
                            float block_top = (bt.shape == Config::SHAPE_BED) ? ((float)by + 0.0625f) : ((float)by + 0.5f);
                            if (block_top > ground_y && block_top <= ref_feet_y + 0.80f) {
                                ground_y = block_top;
                            }
                        }
                    }
                }

                return ground_y;
            };

            auto get_surface_height = [&](float px, float pz, float ref_feet_y) -> float {
                float max_ground = sample_surface_at(px, pz, ref_feet_y);
                float off = 0.18f;
                float g1 = sample_surface_at(px - off, pz - off, ref_feet_y);
                float g2 = sample_surface_at(px + off, pz - off, ref_feet_y);
                float g3 = sample_surface_at(px - off, pz + off, ref_feet_y);
                float g4 = sample_surface_at(px + off, pz + off, ref_feet_y);
                if (g1 > max_ground) max_ground = g1;
                if (g2 > max_ground) max_ground = g2;
                if (g3 > max_ground) max_ground = g3;
                if (g4 > max_ground) max_ground = g4;
                return max_ground;
            };

            float eye_y = camera.position.y;
            float feet_bottom = eye_y - Config::PLAYER_EYE_HEIGHT;

            // Verificar si hay espacio libre arriba para poder ponerse de pie
            float stand_head_y = feet_bottom + Config::PLAYER_HEIGHT - 0.04f;
            bool has_stand_headroom = !check_wall(camera.position.x, camera.position.z, stand_head_y) &&
                                      !check_wall(pre_move_pos.x, pre_move_pos.z, stand_head_y);
            state.is_crouching = crouch_held || (state.is_crouching && !has_stand_headroom);

            float active_height = state.is_crouching ? Config::PLAYER_CROUCH_HEIGHT : Config::PLAYER_HEIGHT;
            float step_height = 0.55f;
            float feet_test_y = feet_bottom + step_height;
            float waist_y = feet_bottom + 0.85f;
            float head_y = feet_bottom + active_height - 0.06f;

            float new_x = camera.position.x;
            float old_x = pre_move_pos.x;
            float new_z = camera.position.z;
            float old_z = pre_move_pos.z;

            auto has_ledge_support = [&](float px, float pz) -> bool {
                float gy = get_surface_height(px, pz, feet_bottom);
                return (gy > -900.0f && (feet_bottom - gy) <= 0.60f);
            };
            bool safe_sneak_ledge = state.is_crouching && state.is_grounded && has_ledge_support(old_x, old_z);

            bool blocked_x = check_wall(new_x, old_z, feet_test_y) || check_wall(new_x, old_z, waist_y) || check_wall(new_x, old_z, head_y);
            if (!blocked_x && safe_sneak_ledge && !has_ledge_support(new_x, old_z)) {
                blocked_x = true;
            }
            if (blocked_x) {
                camera.position.x = old_x;
                new_x = old_x;
            }

            bool blocked_z = check_wall(new_x, new_z, feet_test_y) || check_wall(new_x, new_z, waist_y) || check_wall(new_x, new_z, head_y);
            if (!blocked_z && safe_sneak_ledge && !has_ledge_support(new_x, new_z)) {
                blocked_z = true;
            }
            if (blocked_z) {
                camera.position.z = old_z;
            }

            state.just_landed = false;
            state.landed_fall_distance = 0.0f;

            // Comprobar estado de inmersión 3D exacto (pies en charcos, cuerpo en agua, cabeza sumergida)
            bool feet_in_water = false, body_in_water = false, head_underwater = false;
            world.query_water_state(camera.position, feet_bottom, feet_in_water, body_in_water, head_underwater);
            bool in_lava = false, head_in_lava = false;
            world.query_lava_state(camera.position, feet_bottom, in_lava, head_in_lava);
            state.feet_in_water = feet_in_water;
            state.body_in_water = body_in_water;
            state.head_in_water = head_underwater;
            state.in_lava = in_lava;
            state.head_in_lava = head_in_lava;
            bool in_water = (feet_in_water || body_in_water);
            bool in_fluid = (in_water || in_lava);
            if (in_water) {
                state.fall_distance = 0.0f;
                if (state.player_vel_y < -4.5f) state.player_vel_y = -4.5f;
            } else if (in_lava) {
                state.fall_distance *= 0.5f;
                if (state.player_vel_y < -2.2f) state.player_vel_y = -2.2f;
            }

            bool flying = state.creative_mode && state.is_flying;
            float prev_cam_y = camera.position.y;
            if (flying) {
                state.fall_distance = 0.0f;
                camera.position.y += state.player_vel_y * dt;
            } else {
                state.player_vel_y -= (in_lava ? 10.0f : 30.0f) * dt;
                camera.position.y += state.player_vel_y * dt;

                // Acumular distancia de caida hacia abajo si no esta en fluido
                if (!in_fluid && camera.position.y < prev_cam_y) {
                    state.fall_distance += (prev_cam_y - camera.position.y);
                } else if (state.player_vel_y > 0.0f) {
                    state.fall_distance = 0.0f;
                }
            }

            float head_top = (camera.position.y - Config::PLAYER_EYE_HEIGHT) + active_height;
            if (state.player_vel_y > 0 && check_wall(camera.position.x, camera.position.z, head_top)) {
                camera.position.y = pre_move_pos.y;
                state.player_vel_y = 0.0f;
            }

            state.is_grounded = false;
            feet_bottom = camera.position.y - Config::PLAYER_EYE_HEIGHT;
            float ground_y = get_surface_height(camera.position.x, camera.position.z, feet_bottom);

            if (flying) {
                // En vuelo creativo: aterriza automaticamente al tocar suelo mientras desciende o apoya
                if (ground_y > -900.0f && state.player_vel_y <= 0.0f) {
                    float diff = ground_y - feet_bottom;
                    if (diff >= -0.05f && diff <= 0.50f) {
                        camera.position.y = ground_y + Config::PLAYER_EYE_HEIGHT;
                        state.player_vel_y = 0.0f;
                        state.is_grounded = true;
                        state.is_flying = false;
                    }
                }
            } else {
                if (ground_y > -900.0f && state.player_vel_y <= 0.0f) {
                    float diff = ground_y - feet_bottom;
                    if (diff >= -0.40f && diff <= 0.85f) {
                        float target_cam_y = ground_y + Config::PLAYER_EYE_HEIGHT;
                        float dy = target_cam_y - camera.position.y;

                        camera.position.y = target_cam_y;
                        if (dy > 0.02f) {
                            state.smooth_step_offset -= dy;
                        }
                        state.player_vel_y = 0.0f;
                        state.is_grounded = true;
                        state.just_landed = true;
                        state.landed_fall_distance = state.fall_distance;
                        state.fall_distance = 0.0f;
                    }
                }

                if (state.is_grounded && !body_in_water && !in_lava && jump_pressed) {
                    state.player_vel_y = 10.5f;
                } else if (body_in_water && jump_held) {
                    state.player_vel_y = (!head_underwater) ? 5.6f : 4.2f;
                } else if (in_lava && jump_held) {
                    state.player_vel_y = (!head_in_lava) ? 3.2f : 2.2f;
                }
            }

            if (camera.position.y < -20.0f) {
                camera.position.y = 80.0f;
                state.player_vel_y = 0.0f;
            }
        }

        camera.target.x += (camera.position.x - post_move_pos.x);
        camera.target.y += (camera.position.y - post_move_pos.y);
        camera.target.z += (camera.position.z - post_move_pos.z);
    }
}
