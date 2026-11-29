#include "world/World.hpp"
#include "ui/UI.hpp"
#include "gameplay/ItemDrop.hpp"
#include <cmath>

sqlite3* db = nullptr;
ThreadPool global_thread_pool(Config::MAX_WORKER_THREADS);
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
#include <cmath>
#include <raymath.h>
#include <algorithm>
#include <cstdio>
#include <vector>
#include <utility>
#include <thread>
#include <chrono>

using namespace Config;

World::World(Material solid, Material plants, Material water) : mat_solid(solid), mat_plants(plants), mat_water(water), fluid_sim(this) {
}

World::~World() {
    stop_simulation();
}

void World::stop_simulation() {
    fluid_sim.stop();
}

void World::update(Vector3 player_pos) {
    Chunk::flush_gl_delete_queue(16);
    
    int pcx = static_cast<int>(std::floor(player_pos.x / CHUNK_SIZE));
    int pcz = static_cast<int>(std::floor(player_pos.z / CHUNK_SIZE));
    
    int load_radius = Config::RENDER_DISTANCE;
    double now = GetTime();
    
    static std::vector<std::pair<int, int>> chunk_coords;
    static int cached_load_radius = -1;
    if (cached_load_radius != load_radius) {
        chunk_coords.clear();
        int gen_r2 = (load_radius + 1) * (load_radius + 1);
        for (int x = -load_radius - 1; x <= load_radius + 1; ++x) {
            for (int z = -load_radius - 1; z <= load_radius + 1; ++z) {
                if (x * x + z * z <= gen_r2) {
                    chunk_coords.push_back({x, z});
                }
            }
        }
        std::sort(chunk_coords.begin(), chunk_coords.end(), [](const std::pair<int, int>& a, const std::pair<int, int>& b) {
            return (a.first * a.first + a.second * a.second) < (b.first * b.first + b.second * b.second);
        });
        cached_load_radius = load_radius;
    }

    std::vector<std::shared_ptr<Chunk>> dirty_list;
    std::vector<std::shared_ptr<Chunk>> upload_candidates;
    std::vector<std::shared_ptr<Chunk>> fluid_scan_list;

    const int sim_r = Config::get_simulation_distance();
    const int sim_r2 = sim_r * sim_r;
    const int sim_release_r2 = (sim_r + 1) * (sim_r + 1);
    fluid_sim.set_player_chunk(pcx, pcz, sim_r);

    {
        std::lock_guard<std::mutex> map_lock(chunks_mutex);

        bool need_discovery = (pcx != last_pcx_) || (pcz != last_pcz_) ||
                              (load_radius != last_load_radius_) ||
                              ((now - last_discovery_time_) >= 0.05);
        if (need_discovery) {
            last_pcx_ = pcx;
            last_pcz_ = pcz;
            last_load_radius_ = load_radius;
            last_discovery_time_ = now;

            int unload_r2 = (load_radius + 2) * (load_radius + 2);
            int unloaded_this_pass = 0;
            bool more_to_unload = false;
            for (auto it = chunks.begin(); it != chunks.end();) {
                int dx = it->first.first - pcx;
                int dz = it->first.second - pcz;
                if (dx * dx + dz * dz > unload_r2) {
                    if (unloaded_this_pass >= 32) {
                        more_to_unload = true;
                        ++it;
                        continue;
                    }
                    it->second->cancelled.store(true, std::memory_order_relaxed);
                    if (it->second->needs_save) {
                        it->second->save_to_disk();
                    }
                    it = chunks.erase(it);
                    unloaded_this_pass++;
                } else {
                    ++it;
                }
            }

            int created_this_pass = 0;
            bool more_to_create = false;
            for (const auto& coord : chunk_coords) {
                int cx = pcx + coord.first;
                int cz = pcz + coord.second;
                auto key = std::make_pair(cx, cz);
                if (chunks.find(key) == chunks.end()) {
                    if (created_this_pass >= 6) {
                        more_to_create = true;
                        break;
                    }
                    auto ch = std::make_shared<Chunk>(cx, cz);
                    ch->current_lod = 1;
                    chunks[key] = ch;
                    ch->start_generation();
                    created_this_pass++;
                }
            }
            if (more_to_unload) {
                last_discovery_time_ = -10.0;
            } else if (more_to_create) {
                last_discovery_time_ = now - 0.035;
            }
        }

        auto chunk_settled = [this](int nx, int nz) -> bool {
            auto it = chunks.find(std::make_pair(nx, nz));
            return it != chunks.end() && it->second && it->second->is_ready.load(std::memory_order_relaxed);
        };

        for (auto& pair : chunks) {
            const auto& ch = pair.second;
            if (!ch) continue;
            if (ch->is_dirty.load(std::memory_order_relaxed)) {
                dirty_list.push_back(ch);
            }
            if (ch->needs_upload.load(std::memory_order_relaxed)) {
                upload_candidates.push_back(ch);
            }

            // Agua siempre simulada cerca del jugador: registrar el agua de los chunks que entran al radio
            int fdx = ch->cx - pcx;
            int fdz = ch->cz - pcz;
            int fd2 = fdx * fdx + fdz * fdz;
            bool scanned = ch->fluid_scanned.load(std::memory_order_relaxed);
            if (!scanned) {
                if (fd2 <= sim_r2 && fluid_scan_list.size() < 8 &&
                    ch->is_ready.load(std::memory_order_relaxed) &&
                    chunk_settled(ch->cx + 1, ch->cz) && chunk_settled(ch->cx - 1, ch->cz) &&
                    chunk_settled(ch->cx, ch->cz + 1) && chunk_settled(ch->cx, ch->cz - 1)) {
                    fluid_scan_list.push_back(ch);
                }
            } else if (fd2 > sim_release_r2) {
                ch->fluid_scanned.store(false, std::memory_order_relaxed);
            }
        }
    }

    for (auto& ch : fluid_scan_list) {
        if (fluid_sim.activate_chunk_water(ch.get())) {
            ch->fluid_scanned.store(true, std::memory_order_relaxed);
        }
    }

    for (auto& ch : dirty_list) {
        if (ch->is_dirty.exchange(false)) {
            ch->rebuild_mesh(ch->water_only_rebuild.exchange(false));
        }
    }

    if (!upload_candidates.empty()) {
        std::sort(upload_candidates.begin(), upload_candidates.end(),
            [pcx, pcz](const std::shared_ptr<Chunk>& a, const std::shared_ptr<Chunk>& b) {
                bool ua = a->urgent_upload.load(std::memory_order_relaxed);
                bool ub = b->urgent_upload.load(std::memory_order_relaxed);
                if (ua != ub) return ua > ub;
                int da = (a->cx - pcx) * (a->cx - pcx) + (a->cz - pcz) * (a->cz - pcz);
                int db_dist = (b->cx - pcx) * (b->cx - pcx) + (b->cz - pcz) * (b->cz - pcz);
                return da < db_dist;
            });

        int chunk_budget = 4;
        double upload_start = GetTime();
        for (auto& ch : upload_candidates) {
            bool is_urgent = ch->urgent_upload.load(std::memory_order_relaxed);
            if (!is_urgent && (chunk_budget <= 0 || (GetTime() - upload_start) >= 0.00075)) {
                break;
            }
            ch->upload_meshes(chunk_budget);
        }
    }
}

struct FrustumPlane {
    float a, b, c, d;
    void normalize() {
        float mag = std::sqrt(a * a + b * b + c * c);
        if (mag > 0.000001f) {
            a /= mag;
            b /= mag;
            c /= mag;
            d /= mag;
        }
    }
};

struct Frustum {
    FrustumPlane planes[6];
};

static Frustum extract_camera_frustum(Camera3D camera) {
    Matrix view = MatrixLookAt(camera.position, camera.target, camera.up);
    float aspect = (float)GetScreenWidth() / (float)GetScreenHeight();
    if (aspect <= 0.0f) aspect = 16.0f / 9.0f;
    Matrix proj = MatrixPerspective(camera.fovy * DEG2RAD, aspect, 0.05f, Config::get_fog_end() + 24.0f);
    Matrix m = MatrixMultiply(view, proj);

    Frustum f;
    // Left
    f.planes[0] = { m.m3 + m.m0, m.m7 + m.m4, m.m11 + m.m8, m.m15 + m.m12 };
    // Right
    f.planes[1] = { m.m3 - m.m0, m.m7 - m.m4, m.m11 - m.m8, m.m15 - m.m12 };
    // Bottom
    f.planes[2] = { m.m3 + m.m1, m.m7 + m.m5, m.m11 + m.m9, m.m15 + m.m13 };
    // Top
    f.planes[3] = { m.m3 - m.m1, m.m7 - m.m5, m.m11 - m.m9, m.m15 - m.m13 };
    // Near
    f.planes[4] = { m.m3 + m.m2, m.m7 + m.m6, m.m11 + m.m10, m.m15 + m.m14 };
    // Far
    f.planes[5] = { m.m3 - m.m2, m.m7 - m.m6, m.m11 - m.m10, m.m15 - m.m14 };

    for (int i = 0; i < 6; ++i) f.planes[i].normalize();
    return f;
}

static bool is_aabb_in_frustum(const Frustum& f, float min_x, float min_y, float min_z, float max_x, float max_y, float max_z) {
    for (int i = 0; i < 6; ++i) {
        float px = (f.planes[i].a >= 0.0f) ? max_x : min_x;
        float py = (f.planes[i].b >= 0.0f) ? max_y : min_y;
        float pz = (f.planes[i].c >= 0.0f) ? max_z : min_z;
        if (f.planes[i].a * px + f.planes[i].b * py + f.planes[i].c * pz + f.planes[i].d < 0.0f) {
            return false;
        }
    }
    return true;
}

static void bind_pass_material(const Material& mat, const Matrix& mvp, Color diffuse_col) {
    rlEnableShader(mat.shader.id);
    if (mat.shader.locs[SHADER_LOC_MATRIX_MVP] != -1) {
        rlSetUniformMatrix(mat.shader.locs[SHADER_LOC_MATRIX_MVP], mvp);
    }
    if (mat.shader.locs[SHADER_LOC_COLOR_DIFFUSE] != -1) {
        float col[4] = {
            diffuse_col.r / 255.0f,
            diffuse_col.g / 255.0f,
            diffuse_col.b / 255.0f,
            diffuse_col.a / 255.0f
        };
        rlSetUniform(mat.shader.locs[SHADER_LOC_COLOR_DIFFUSE], col, SHADER_UNIFORM_VEC4, 1);
    }
    if (mat.maps[MATERIAL_MAP_DIFFUSE].texture.id > 0) {
        rlActiveTextureSlot(0);
        rlEnableTexture(mat.maps[MATERIAL_MAP_DIFFUSE].texture.id);
        if (mat.shader.locs[SHADER_LOC_MAP_DIFFUSE] != -1) {
            int slot = 0;
            rlSetUniform(mat.shader.locs[SHADER_LOC_MAP_DIFFUSE], &slot, SHADER_UNIFORM_INT, 1);
        }
    }
}

static inline void emit_gpu_buf(const GpuChunkBuf& b, int& draw_calls) {
    rlEnableVertexArray(b.vao);
    if (b.index_count > 0) {
        rlDrawVertexArrayElements(0, b.index_count, nullptr);
    } else {
        rlDrawVertexArray(0, b.vertex_count);
    }
    ++draw_calls;
}

void World::draw(Camera3D camera, bool cam_underwater) {
    rlDrawRenderBatchActive();

    Frustum frustum = extract_camera_frustum(camera);
    Matrix matMVP = MatrixMultiply(rlGetMatrixModelview(), rlGetMatrixProjection());
    float max_draw_dist = Config::get_fog_end() + 24.0f;
    float max_draw_dist_sq = max_draw_dist * max_draw_dist;

    struct VisChunk {
        Chunk* c;
        float dist_sq;
        float dx_abs;
        float dz_abs;
        float x0, x1, z0, z1;
    };

    std::vector<std::shared_ptr<Chunk>> snapshot_refs;
    std::vector<VisChunk> visible;
    {
        std::lock_guard<std::mutex> lock(chunks_mutex);
        snapshot_refs.reserve(chunks.size());
        visible.reserve(chunks.size());
        for (auto& [key, chunk] : chunks) {
            if (!chunk || !chunk->is_ready.load(std::memory_order_relaxed)) continue;
            if (!chunk->gpu_solid.vao && !chunk->gpu_plants.vao && !chunk->gpu_trans.vao && !chunk->gpu_water.vao) continue;

            float x0 = static_cast<float>(chunk->cx * Config::CHUNK_SIZE);
            float z0 = static_cast<float>(chunk->cz * Config::CHUNK_SIZE);
            float x1 = x0 + static_cast<float>(Config::CHUNK_SIZE);
            float z1 = z0 + static_cast<float>(Config::CHUNK_SIZE);
            float dx = (x0 + 0.5f * Config::CHUNK_SIZE) - camera.position.x;
            float dz = (z0 + 0.5f * Config::CHUNK_SIZE) - camera.position.z;
            float dist_sq = dx * dx + dz * dz;
            if (dist_sq > max_draw_dist_sq) continue;

            float min_y = chunk->all_min_y.load(std::memory_order_relaxed);
            float max_y = chunk->all_max_y.load(std::memory_order_relaxed);
            if (max_y <= min_y) continue;
            if (!is_aabb_in_frustum(frustum, x0, min_y, z0, x1, max_y, z1)) continue;

            snapshot_refs.push_back(chunk);
            visible.push_back({ chunk.get(), dist_sq, std::abs(dx), std::abs(dz), x0, x1, z0, z1 });
        }
    }

    // Ordenar de frente hacia atrás para maximizar Early-Z / Hi-Z en la GPU
    std::sort(visible.begin(), visible.end(), [](const VisChunk& a, const VisChunk& b) {
        return a.dist_sq < b.dist_sq;
    });

    int draw_calls = 0;

    // Pass 1: Opaque geometry (Solid Terrain + Construction Blocks en 1 VAO por chunk)
    rlDisableColorBlend();
    rlEnableDepthMask();
    rlEnableBackfaceCulling();
    bind_pass_material(mat_solid, matMVP, WHITE);
    for (const VisChunk& v : visible) {
        const GpuChunkBuf& b = v.c->gpu_solid;
        if (b.vao != 0 && is_aabb_in_frustum(frustum, v.x0, b.min_y, v.z0, v.x1, b.max_y, v.z1)) {
            emit_gpu_buf(b, draw_calls);
        }
    }
    rlEnableColorBlend();

    // Pass 2: Plants & Cutout Foliage/Glass (mat_plants enlazado una sola vez)
    bind_pass_material(mat_plants, matMVP, WHITE);
    float plants_dist = Config::get_plants_draw_distance();
    float near_trans = std::min(32.0f, Config::get_fog_end());
    float near_trans_sq = near_trans * near_trans;

    rlDisableBackfaceCulling();
    for (const VisChunk& v : visible) {
        const GpuChunkBuf& bp = v.c->gpu_plants;
        if (bp.vao != 0 && v.dx_abs <= plants_dist && v.dz_abs <= plants_dist &&
            is_aabb_in_frustum(frustum, v.x0, bp.min_y, v.z0, v.x1, bp.max_y, v.z1)) {
            emit_gpu_buf(bp, draw_calls);
        }
    }

    size_t first_far_idx = visible.size();
    for (size_t i = 0; i < visible.size(); ++i) {
        const VisChunk& v = visible[i];
        if (v.dist_sq >= near_trans_sq) {
            first_far_idx = i;
            break;
        }
        const GpuChunkBuf& bt = v.c->gpu_trans;
        if (bt.vao != 0 && is_aabb_in_frustum(frustum, v.x0, bt.min_y, v.z0, v.x1, bt.max_y, v.z1)) {
            emit_gpu_buf(bt, draw_calls);
        }
    }

    rlEnableBackfaceCulling();
    for (size_t i = first_far_idx; i < visible.size(); ++i) {
        const VisChunk& v = visible[i];
        const GpuChunkBuf& bt = v.c->gpu_trans;
        if (bt.vao != 0 && is_aabb_in_frustum(frustum, v.x0, bt.min_y, v.z0, v.x1, bt.max_y, v.z1)) {
            emit_gpu_buf(bt, draw_calls);
        }
    }

    // Pass 3: Blended transparent geometry (Water Depth Pre-pass + Color Pass)
    std::vector<Chunk*> water_chunks;
    water_chunks.reserve(visible.size() / 2 + 8);
    for (const VisChunk& v : visible) {
        const GpuChunkBuf& bw = v.c->gpu_water;
        if (bw.vao != 0 && is_aabb_in_frustum(frustum, v.x0, bw.min_y, v.z0, v.x1, bw.max_y, v.z1)) {
            water_chunks.push_back(v.c);
        }
    }

    if (!water_chunks.empty()) {
        if (cam_underwater) {
            rlDisableBackfaceCulling();
        } else {
            rlEnableBackfaceCulling();
        }

        // Pase 3A: Z-Prepass ligero (water_depth.vs sin varyings + water_depth.fs vacío)
        rlEnableDepthMask();
        glDepthFunc(GL_LESS);
        glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
        Material& water_depth_mat = (mat_water_depth.shader.id != 0) ? mat_water_depth : mat_water;
        bind_pass_material(water_depth_mat, matMVP, WHITE);
        for (Chunk* c : water_chunks) {
            emit_gpu_buf(c->gpu_water, draw_calls);
        }

        // Pase 3B: Color de agua únicamente en la capa frontal ganadora (GL_LEQUAL)
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        rlDisableDepthMask();
        glDepthFunc(GL_LEQUAL);
        bind_pass_material(mat_water, matMVP, mat_water.maps[MATERIAL_MAP_DIFFUSE].color);
        for (Chunk* c : water_chunks) {
            emit_gpu_buf(c->gpu_water, draw_calls);
        }
    }

    // Restaurar estado OpenGL limpio (desenlazar VAO antes que VBO/EBO)
    rlDisableVertexArray();
    rlDisableVertexBuffer();
    rlDisableVertexBufferElement();
    rlActiveTextureSlot(0);
    rlDisableTexture();
    rlDisableShader();
    glDepthFunc(GL_LEQUAL);
    rlEnableDepthMask();
    rlEnableBackfaceCulling();
    rlSetCullFace(RL_CULL_FACE_BACK);

    last_visible_chunks = static_cast<int>(visible.size());
    last_draw_calls = draw_calls;
}

void World::save_all() {
    std::vector<std::shared_ptr<Chunk>> snapshot;
    {
        std::lock_guard<std::mutex> lock(chunks_mutex);
        for (auto& [key, chunk] : chunks) {
            snapshot.push_back(chunk);
        }
    }
    for (auto& chunk : snapshot) {
        if (chunk->needs_save || chunk->is_dirty) {
            chunk->save_to_disk();
        }
    }
}

void World::invalidate_all_meshes() {
    std::lock_guard<std::mutex> lock(chunks_mutex);
    for (auto& pair : chunks) {
        pair.second->is_dirty = true;
        pair.second->dirty_subchunks_mask = 0xFF;
    }
}

Chunk* World::get_chunk(int cx, int cz) {
    std::lock_guard<std::mutex> lock(chunks_mutex);
    auto key = std::make_pair(cx, cz);
    auto it = chunks.find(key);
    return (it != chunks.end()) ? it->second.get() : nullptr;
}

uint8_t World::get_block(int wx, int wy, int wz) {
    if (wy < 0 || wy >= GRID_Y) return AIR;

    int cx = std::floor((float)wx / CHUNK_SIZE);
    int cz = std::floor((float)wz / CHUNK_SIZE);
    
    Chunk* chunk = get_chunk(cx, cz);
    if (chunk) {
        int lx = wx - cx * CHUNK_SIZE;
        int lz = wz - cz * CHUNK_SIZE;
        return chunk->get_block(lx, wy, lz);
    }
    return AIR;
}

uint8_t World::get_water_level(int wx, int wy, int wz) {
    if (wy < 0 || wy >= GRID_Y) return 0;

    int cx = std::floor((float)wx / CHUNK_SIZE);
    int cz = std::floor((float)wz / CHUNK_SIZE);

    Chunk* chunk = get_chunk(cx, cz);
    if (chunk) {
        int lx = wx - cx * CHUNK_SIZE;
        int lz = wz - cz * CHUNK_SIZE;
        return chunk->get_water_level(lx, wy, lz);
    }
    return 0;
}

void World::query_water_state(Vector3 eye_pos, float feet_y, bool& out_feet_in_water, bool& out_body_in_water, bool& out_head_underwater) {
    out_feet_in_water = false;
    out_body_in_water = false;
    out_head_underwater = false;

    auto compute_cell_water_bounds = [&](int wx, int wy, int wz, float& out_floor_y, float& out_surf_y) -> uint8_t {
        uint8_t L = get_water_level(wx, wy, wz);
        if (L == 0) return 0;

        float d0 = get_density(wx, wy, wz);
        float d1 = get_density(wx, wy - 1, wz);
        if (d1 >= Config::ISO_SURFACE && d0 < Config::ISO_SURFACE) {
            float denom = d1 - d0;
            float t = (denom > 1e-4f) ? (d1 - Config::ISO_SURFACE) / denom : 0.5f;
            out_floor_y = (float)(wy - 1) + std::clamp(t, 0.0f, 1.0f);
        } else {
            out_floor_y = (float)wy - 0.5f;
        }

        if (get_water_level(wx, wy + 1, wz) > 0) {
            out_surf_y = (float)wy + 0.5f;
        } else {
            float h_hydro = (L >= 8)
                ? ((float)wy - 0.08f)
                : ((float)wy - 0.46f + ((float)L / 8.0f) * 0.38f);
            float min_film = 0.10f + ((float)L / 8.0f) * 0.16f;
            out_surf_y = std::min((float)wy + 0.45f, std::max(h_hydro, out_floor_y + min_film));
        }
        return L;
    };

    // 1. Detección precisa de pies y cuerpo en charcos/piscinas de cualquier altura Y
    const float offsets[5][2] = {
        {0.0f, 0.0f}, {0.20f, 0.0f}, {-0.20f, 0.0f}, {0.0f, 0.20f}, {0.0f, -0.20f}
    };
    int base_fy = (int)std::floor(feet_y);
    for (int i = 0; i < 5; ++i) {
        int bx = (int)std::floor(eye_pos.x + offsets[i][0] + 0.5f);
        int bz = (int)std::floor(eye_pos.z + offsets[i][1] + 0.5f);
        for (int dy = 0; dy <= 2; ++dy) {
            int by = base_fy + dy;
            float floor_y = 0.0f, surf_y = 0.0f;
            uint8_t L = compute_cell_water_bounds(bx, by, bz, floor_y, surf_y);
            if (L == 0) continue;

            // Contacto con los pies (incluso charcos pequeños de nivel 1 sobre terreno Marching Cubes)
            if (feet_y <= surf_y + 0.16f && (feet_y + 0.75f) >= floor_y) {
                out_feet_in_water = true;
            }
            // Inmersión de cuerpo para nadar / amortiguar caída
            float immersion = surf_y - feet_y;
            if ((immersion >= 0.26f && (feet_y + 1.25f) >= floor_y) || (dy >= 1 && L >= 4 && feet_y <= surf_y)) {
                out_body_in_water = true;
            }
        }
    }

    // 2. Detección exacta de cabeza/cámara bajo la superficie real 3D del agua
    int hx = (int)std::floor(eye_pos.x + 0.5f);
    int hz = (int)std::floor(eye_pos.z + 0.5f);
    int base_hy = (int)std::floor(eye_pos.y);
    for (int dy = 0; dy <= 1; ++dy) {
        int hy = base_hy + dy;
        float floor_y = 0.0f, surf_y = 0.0f;
        uint8_t L = compute_cell_water_bounds(hx, hy, hz, floor_y, surf_y);
        if (L > 0 && eye_pos.y < surf_y + 0.02f && eye_pos.y >= floor_y - 0.15f) {
            out_head_underwater = true;
            out_body_in_water = true;
            out_feet_in_water = true;
            break;
        }
    }
}

uint8_t World::get_rotation(int wx, int wy, int wz) {
    if (wy < 0 || wy >= GRID_Y) return 0;
    int cx = std::floor((float)wx / CHUNK_SIZE);
    int cz = std::floor((float)wz / CHUNK_SIZE);
    
    Chunk* chunk = get_chunk(cx, cz);
    if (chunk) {
        int lx = wx - cx * CHUNK_SIZE;
        int lz = wz - cz * CHUNK_SIZE;
        return chunk->get_rotation(lx, wy, lz);
    }
    return 0;
}

void World::set_block(int wx, int wy, int wz, uint8_t type, uint8_t rotation) {
    if (wy < 0 || wy >= GRID_Y) return;
    
    int cx = std::floor((float)wx / CHUNK_SIZE);
    int cz = std::floor((float)wz / CHUNK_SIZE);
    
    int lx = wx - cx * CHUNK_SIZE;
    int lz = wz - cz * CHUNK_SIZE;
    
    

    auto update_chunk = [&](int c_x, int c_z, int l_x, int l_z) {
        Chunk* c = get_chunk(c_x, c_z);
        if (c) c->set_block(l_x, wy, l_z, type, rotation);
    };
    
    update_chunk(cx, cz, lx, lz);
    if (lx == 0) update_chunk(cx - 1, cz, CHUNK_SIZE, lz);
    if (lz == 0) update_chunk(cx, cz - 1, lx, CHUNK_SIZE);
    if (lx == 0 && lz == 0) update_chunk(cx - 1, cz - 1, CHUNK_SIZE, CHUNK_SIZE);

    int sub_y = std::clamp(wy / Config::SUBCHUNK_SIZE, 0, Config::NUM_SUBCHUNKS - 1);
    uint8_t sub_mask = (1 << sub_y);
    if (sub_y > 0) sub_mask |= (1 << (sub_y - 1));
    if (sub_y < Config::NUM_SUBCHUNKS - 1) sub_mask |= (1 << (sub_y + 1));

    for (int dx = -1; dx <= 1; dx++) {
        for (int dz = -1; dz <= 1; dz++) {
            if (dx == 0 && dz == 0) continue;
            Chunk* c = get_chunk(cx + dx, cz + dz);
            if (c) {
                c->dirty_subchunks_mask.fetch_or(sub_mask);
                c->is_dirty = true;
            }
        }
    }

    fluid_sim.activate_neighbors(wx, wy, wz);
}

HammerArea get_hammer_area(int tier, Vector3 hit, int bx, int bz) {
    HammerArea area;
    if (tier == TIER_WOOD || tier == TIER_STONE) {
        // 1x1
        area.min_dx = 0; area.max_dx = 0;
        area.min_dz = 0; area.max_dz = 0;
        area.max_h = 1;
    } else if (tier == TIER_IRON || tier == TIER_SILVER || tier == TIER_GOLD) {
        // 2x2 orientado según cuadrante del cursor
        int off_x = (hit.x >= (float)bx + 0.5f) ? 0 : -1;
        int off_z = (hit.z >= (float)bz + 0.5f) ? 0 : -1;
        area.min_dx = off_x; area.max_dx = off_x + 1;
        area.min_dz = off_z; area.max_dz = off_z + 1;
        area.max_h = 2;
    } else {
        // 3x3 para diamante
        area.min_dx = -1; area.max_dx = 1;
        area.min_dz = -1; area.max_dz = 1;
        area.max_h = 2;
    }
    return area;
}

float World::get_hammer_mining_hardness(int wx, int wy, int wz, const HammerArea& area, int tool_tier) {
    uint8_t target_b = get_block(wx, wy, wz);
    float base_hardness = 0.5f;
    if (target_b != AIR && target_b != WATER && BLOCKS.count(target_b)) {
        base_hardness = BLOCKS.at(target_b).hardness;
    }
    
    float extra_hardness = 0.0f;
    for (int dx = area.min_dx; dx <= area.max_dx; dx++) {
        for (int dz = area.min_dz; dz <= area.max_dz; dz++) {
            for (int dy = area.max_h; dy >= 1; dy--) {
                int bx = wx + dx;
                int by = wy + dy;
                int bz = wz + dz;
                if (by < 0 || by >= GRID_Y) continue;
                uint8_t b = get_block(bx, by, bz);
                if (b != AIR && b != WATER && BLOCKS.count(b)) {
                    const auto& bt = BLOCKS.at(b);
                    if (bt.require_tier != 255 && bt.require_tier <= tool_tier) {
                        extra_hardness += bt.hardness * 0.75f;
                    }
                }
            }
        }
    }
    return base_hardness + extra_hardness;
}

int World::flatten_terrain(int wx, int wy, int wz, const HammerArea& area, int tool_tier, ItemDropManager* item_drops) {
    // Aplana el terreno tomando wy como piso plano de referencia.
    // 1. Desbasta y recolecta las elevaciones por encima de wy hasta area.max_h.
    // 2. Nivela la base en wy a una superficie 100% plana con su bloque natural SOLO si ya es sólida.
    int broken_count = 0;
    
    for (int dx = area.min_dx; dx <= area.max_dx; dx++) {
        for (int dz = area.min_dz; dz <= area.max_dz; dz++) {
            int bx = wx + dx;
            int bz = wz + dz;

            // 1. Limpiar elevaciones superiores
            for (int dy = area.max_h; dy >= 1; dy--) {
                int by = wy + dy;
                if (by < 0 || by >= GRID_Y) continue;
                
                uint8_t b = get_block(bx, by, bz);
                if (b != AIR && b != WATER && BLOCKS.count(b)) {
                    const auto& bt = BLOCKS.at(b);
                    if (bt.require_tier != 255 && bt.require_tier > tool_tier) {
                        continue;
                    }
                    
                    if (item_drops && bt.drop_id != 255) {
                        Vector3 drop_pos = { (float)bx + 0.5f, (float)by + 0.5f, (float)bz + 0.5f };
                        Vector3 drop_vel = {
                            Config::rand_float(-1.0f, 1.0f),
                            Config::rand_float(2.5f, 3.0f),
                            Config::rand_float(-1.0f, 1.0f)
                        };
                        item_drops->spawn(drop_pos, bt.drop_id, bt.drop_is_item, 1, drop_vel, 0.1f);
                    }
                    set_block(bx, by, bz, AIR);
                    broken_count++;
                } else {
                    // Asegurar que cualquier residuo de rampa en alturas superiores quede en aire puro (-1.0)
                    set_block(bx, by, bz, AIR);
                }
            }
            
            // 2. Nivelar la base en wy SOLO si ya es sólida (sin inventar material de la nada)
            int by = wy;
            if (by >= 0 && by < GRID_Y) {
                uint8_t b = get_block(bx, by, bz);
                if (b != AIR && b != WATER) {
                    set_block(bx, by, bz, b);
                }
            }
        }
    }
    return broken_count;
}

void hammer_density_brush(const std::vector<float>& before, std::vector<float>& after,
                          int size_x, int size_y, int size_z,
                          int lx0, int lx1, int lz0, int lz1, int ly0, int ly1) {
    auto at = [&](int x, int y, int z) -> float {
        x = std::clamp(x, 0, size_x - 1);
        y = std::clamp(y, 0, size_y - 1);
        z = std::clamp(z, 0, size_z - 1);
        return before[y * (size_x * size_z) + z * size_x + x];
    };
    for (int y = ly0; y <= ly1; ++y) {
        for (int z = lz0; z <= lz1; ++z) {
            for (int x = lx0; x <= lx1; ++x) {
                float sum = 0.0f;
                for (int dy = -1; dy <= 1; ++dy)
                    for (int dz = -1; dz <= 1; ++dz)
                        for (int dx = -1; dx <= 1; ++dx)
                            sum += at(x + dx, y + dy, z + dz);
                float avg = sum / 27.0f;
                float d = at(x, y, z);
                float target = d + 0.65f * (avg - d);
                int layer = y - ly0; // 0 = piso de referencia
                if (layer >= 1) target -= (layer == 1) ? 0.55f : 0.40f;
                after[y * (size_x * size_z) + z * size_x + x] = std::clamp(target, -1.0f, 1.0f);
            }
        }
    }
}

bool World::set_density(int wx, int wy, int wz, float density, uint8_t new_solid_block) {
    if (wy < 0 || wy >= GRID_Y) return false;
    int cx = std::floor((float)wx / CHUNK_SIZE);
    int cz = std::floor((float)wz / CHUNK_SIZE);
    int lx = wx - cx * CHUNK_SIZE;
    int lz = wz - cz * CHUNK_SIZE;
    bool became_air = false;
    auto upd = [&](int c_x, int c_z, int l_x, int l_z, bool primary) {
        Chunk* c = get_chunk(c_x, c_z);
        if (!c) return;
        bool r = c->set_density(l_x, wy, l_z, density, new_solid_block);
        if (primary) became_air = r;
    };
    upd(cx, cz, lx, lz, true);
    if (lx == 0) upd(cx - 1, cz, CHUNK_SIZE, lz, false);
    if (lz == 0) upd(cx, cz - 1, lx, CHUNK_SIZE, false);
    if (lx == 0 && lz == 0) upd(cx - 1, cz - 1, CHUNK_SIZE, CHUNK_SIZE, false);

    int sub_y = std::clamp(wy / Config::SUBCHUNK_SIZE, 0, Config::NUM_SUBCHUNKS - 1);
    uint8_t sub_mask = (1 << sub_y);
    if (sub_y > 0) sub_mask |= (1 << (sub_y - 1));
    if (sub_y < Config::NUM_SUBCHUNKS - 1) sub_mask |= (1 << (sub_y + 1));
    for (int dx = -1; dx <= 1; dx++) {
        for (int dz = -1; dz <= 1; dz++) {
            if (dx == 0 && dz == 0) continue;
            Chunk* c = get_chunk(cx + dx, cz + dz);
            if (c) {
                c->dirty_subchunks_mask.fetch_or(sub_mask);
                c->is_dirty = true;
            }
        }
    }
    fluid_sim.activate_neighbors(wx, wy, wz);
    return became_air;
}

int World::smooth_terrain_density(int wx, int wy, int wz, const HammerArea& area, int tool_tier, ItemDropManager* item_drops) {
    // Modo Densidad: esculpe el campo de densidad de Marching Cubes en vez de cortar bloques enteros.
    int off_min_x = area.min_dx - 1;
    int off_min_z = area.min_dz - 1;
    int size_x = (area.max_dx + 1) - off_min_x + 1;
    int size_z = (area.max_dz + 1) - off_min_z + 1;
    int size_y = area.max_h + 3;

    std::vector<float> before(size_x * size_y * size_z, -1.0f);
    for (int dx = off_min_x; dx <= area.max_dx + 1; dx++)
        for (int dz = off_min_z; dz <= area.max_dz + 1; dz++)
            for (int dy = -1; dy <= size_y - 2; dy++)
                before[(dy + 1) * (size_x * size_z) + (dz - off_min_z) * size_x + (dx - off_min_x)] = get_density(wx + dx, wy + dy, wz + dz);

    std::vector<float> after = before;
    hammer_density_brush(before, after, size_x, size_y, size_z,
                         area.min_dx - off_min_x, area.max_dx - off_min_x,
                         area.min_dz - off_min_z, area.max_dz - off_min_z,
                         1, 1 + area.max_h);

    int broken = 0;
    for (int dx = area.min_dx; dx <= area.max_dx; dx++) {
        for (int dz = area.min_dz; dz <= area.max_dz; dz++) {
            for (int dy = 0; dy <= area.max_h; dy++) {
                int bx = wx + dx, by = wy + dy, bz = wz + dz;
                if (by < 1 || by >= GRID_Y - 1) continue;
                int idx = (dy + 1) * (size_x * size_z) + (dz - off_min_z) * size_x + (dx - off_min_x);
                float old_d = before[idx];
                float new_d = after[idx];
                if (std::abs(new_d - old_d) < 0.002f) continue;

                uint8_t old_b = get_block(bx, by, bz);
                if (old_b != AIR && old_b != WATER && BLOCKS.count(old_b)) {
                    const auto& bt = BLOCKS.at(old_b);
                    if (bt.require_tier != 255 && bt.require_tier > tool_tier) continue;
                    if (bt.shape != SHAPE_TERRAIN) continue;
                }

                uint8_t fill_block = STONE;
                if (new_d >= ISO_SURFACE && old_d < ISO_SURFACE) {
                    // Rellenar valles: heredar el bloque solido de terreno mas cercano (sin crear materia nueva de un tipo ajeno)
                    bool found = false;
                    const int nb[6][3] = {{0,-1,0},{1,0,0},{-1,0,0},{0,0,1},{0,0,-1},{0,1,0}};
                    for (auto& o : nb) {
                        uint8_t nbk = get_block(bx + o[0], by + o[1], bz + o[2]);
                        if (nbk != AIR && nbk != WATER && BLOCKS.count(nbk) && BLOCKS.at(nbk).shape == SHAPE_TERRAIN &&
                            get_density(bx + o[0], by + o[1], bz + o[2]) >= ISO_SURFACE) {
                            fill_block = nbk; found = true; break;
                        }
                    }
                    if (!found) continue;
                }

                bool became_air = set_density(bx, by, bz, new_d, fill_block);
                if (became_air && old_b != AIR) {
                    broken++;
                    if (item_drops && BLOCKS.count(old_b) && BLOCKS.at(old_b).drop_id != 255) {
                        Vector3 drop_pos = { (float)bx + 0.5f, (float)by + 0.5f, (float)bz + 0.5f };
                        Vector3 drop_vel = {
                            Config::rand_float(-1.0f, 1.0f),
                            Config::rand_float(2.5f, 3.0f),
                            Config::rand_float(-1.0f, 1.0f)
                        };
                        item_drops->spawn(drop_pos, BLOCKS.at(old_b).drop_id, BLOCKS.at(old_b).drop_is_item, 1, drop_vel, 0.1f);
                    }
                }
            }
        }
    }
    return broken;
}

float World::get_density(int x, int y, int z) const {
    if (y < 0 || y >= Config::GRID_Y) return -1.0f;
    int cx = std::floor((float)x / Config::CHUNK_SIZE);
    int cz = std::floor((float)z / Config::CHUNK_SIZE);
    int lx = x - cx * Config::CHUNK_SIZE;
    int lz = z - cz * Config::CHUNK_SIZE;
    auto it = chunks.find({cx, cz});
    if (it != chunks.end()) {
        return it->second->get_density(lx, y, lz);
    }
    return -1.0f;
}

uint8_t World::get_light(int wx, int wy, int wz) {
    int cx = std::floor((float)wx / Config::CHUNK_SIZE);
    int cz = std::floor((float)wz / Config::CHUNK_SIZE);
    
    Chunk* chunk = get_chunk(cx, cz);
    if (chunk) {
        int lx = wx - cx * Config::CHUNK_SIZE;
        int lz = wz - cz * Config::CHUNK_SIZE;
        return chunk->get_light(lx, wy, lz);
    }
    return 0;
}

float World::sample_density_trilinear(float x, float y, float z) const {
    int ix = (int)std::floor(x);
    int iy = (int)std::floor(y);
    int iz = (int)std::floor(z);
    float fx = x - ix;
    float fy = y - iy;
    float fz = z - iz;

    float d000 = get_density(ix,   iy,   iz);
    float d100 = get_density(ix+1, iy,   iz);
    float d010 = get_density(ix,   iy+1, iz);
    float d110 = get_density(ix+1, iy+1, iz);
    float d001 = get_density(ix,   iy,   iz+1);
    float d101 = get_density(ix+1, iy,   iz+1);
    float d011 = get_density(ix,   iy+1, iz+1);
    float d111 = get_density(ix+1, iy+1, iz+1);

    float c00 = d000 * (1.0f - fx) + d100 * fx;
    float c10 = d010 * (1.0f - fx) + d110 * fx;
    float c01 = d001 * (1.0f - fx) + d101 * fx;
    float c11 = d011 * (1.0f - fx) + d111 * fx;
    float c0  = c00  * (1.0f - fz) + c01  * fz;
    float c1  = c10  * (1.0f - fz) + c11  * fz;
    return c0 * (1.0f - fy) + c1 * fy;
}

float World::get_spawn_surface_y(float x, float z) {
    int ix = (int)std::floor(x);
    int iz = (int)std::floor(z);
    // Escanear de arriba hacia abajo para encontrar la superficie del suelo
    for (int y = Config::GRID_Y - 3; y >= 2; --y) {
        uint8_t b = get_block(ix, y, iz);
        if (b != Config::AIR && b != Config::WATER) {
            return (float)y + 1.0f;
        }
        float d = sample_density_trilinear(x, (float)y, z);
        if (d >= Config::ISO_SURFACE) {
            return (float)y + 0.5f;
        }
    }
    return 60.0f;
}
