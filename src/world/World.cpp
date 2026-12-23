#include "world/World.hpp"
#include "world/VoxelLighting.hpp"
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
    if (g_world == this) {
        g_world = nullptr;
    }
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

    update_dirty_list_.clear();
    update_upload_candidates_.clear();
    update_fluid_scan_list_.clear();
    std::vector<std::shared_ptr<Chunk>> unload_to_save;
    struct UpdateBufGuard {
        std::vector<std::shared_ptr<Chunk>>& a;
        std::vector<std::shared_ptr<Chunk>>& b;
        std::vector<std::shared_ptr<Chunk>>& c;
        ~UpdateBufGuard() { a.clear(); b.clear(); c.clear(); }
    } update_guard{ update_dirty_list_, update_upload_candidates_, update_fluid_scan_list_ };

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
                    if (it->second->needs_save.load(std::memory_order_acquire)) {
                        unload_to_save.push_back(it->second);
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
                update_dirty_list_.push_back(ch);
            }
            if (ch->needs_upload.load(std::memory_order_relaxed)) {
                update_upload_candidates_.push_back(ch);
            }

            // Agua siempre simulada cerca del jugador: registrar el agua de los chunks que entran al radio
            int fdx = ch->cx - pcx;
            int fdz = ch->cz - pcz;
            int fd2 = fdx * fdx + fdz * fdz;
            bool scanned = ch->fluid_scanned.load(std::memory_order_relaxed);
            if (!scanned) {
                if (fd2 <= sim_r2 && update_fluid_scan_list_.size() < 8 &&
                    ch->is_ready.load(std::memory_order_relaxed) &&
                    chunk_settled(ch->cx + 1, ch->cz) && chunk_settled(ch->cx - 1, ch->cz) &&
                    chunk_settled(ch->cx, ch->cz + 1) && chunk_settled(ch->cx, ch->cz - 1)) {
                    update_fluid_scan_list_.push_back(ch);
                }
            } else if (fd2 > sim_release_r2) {
                ch->fluid_scanned.store(false, std::memory_order_relaxed);
            }
        }
    }

    for (auto& ch : unload_to_save) {
        ch->save_to_disk();
    }
    unload_to_save.clear();

    for (auto& ch : update_fluid_scan_list_) {
        if (fluid_sim.activate_chunk_water(ch.get())) {
            ch->fluid_scanned.store(true, std::memory_order_relaxed);
        }
    }

    for (auto& ch : update_dirty_list_) {
        if (ch->is_dirty.exchange(false)) {
            ch->rebuild_mesh(ch->water_only_rebuild.exchange(false));
        }
    }

    if (!update_upload_candidates_.empty()) {
        std::sort(update_upload_candidates_.begin(), update_upload_candidates_.end(),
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
        for (auto& ch : update_upload_candidates_) {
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

static Frustum extract_camera_frustum(Camera3D camera, float aspect_override = 0.0f) {
    Matrix view = MatrixLookAt(camera.position, camera.target, camera.up);
    float aspect = (aspect_override > 0.0f)
        ? aspect_override
        : ((float)GetScreenWidth() / (float)std::max(1, GetScreenHeight()));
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

static inline bool vis_graph_allows(uint16_t vis_bits, uint8_t f_in, uint8_t f_out) {
    if (f_in == f_out) return true;
    static constexpr uint8_t PAIR_BIT[6][6] = {
        { 255,   0,   1,   2,   3,   4 },
        {   0, 255,   5,   6,   7,   8 },
        {   1,   5, 255,   9,  10,  11 },
        {   2,   6,   9, 255,  12,  13 },
        {   3,   7,  10,  12, 255,  14 },
        {   4,   8,  11,  13,  14, 255 }
    };
    uint8_t bit = PAIR_BIT[f_in][f_out];
    return (bit < 15) && ((vis_bits & static_cast<uint16_t>(1u << bit)) != 0);
}

static inline void emit_gpu_buf_masked(const GpuChunkBuf& b, uint8_t sub_mask, int& draw_calls) {
    if (b.vao == 0 || sub_mask == 0) return;

    bool vao_bound = false;
    int run_first = 0;
    int run_count = 0;

    auto flush_run = [&]() {
        if (run_count <= 0) return;
        if (!vao_bound) {
            rlEnableVertexArray(b.vao);
            vao_bound = true;
        }
        if (b.index_count > 0) {
            glDrawElements(GL_TRIANGLES, run_count, GL_UNSIGNED_SHORT,
                           reinterpret_cast<const void*>(static_cast<uintptr_t>(run_first) * sizeof(uint16_t)));
        } else {
            rlDrawVertexArray(run_first, run_count);
        }
        ++draw_calls;
        run_count = 0;
    };

    for (int s = 0; s < Config::NUM_SUBCHUNKS; ++s) {
        const SubChunkRange& r = b.sub_ranges[s];
        if (r.count <= 0) continue;
        if ((sub_mask & static_cast<uint8_t>(1u << s)) == 0) {
            flush_run();
            continue;
        }
        if (run_count == 0) {
            run_first = r.first;
            run_count = r.count;
        } else if (r.first == run_first + run_count) {
            run_count += r.count;
        } else {
            flush_run();
            run_first = r.first;
            run_count = r.count;
        }
    }
    flush_run();
}

void World::draw(Camera3D camera, bool cam_underwater, bool spectator_mode, float aspect_override) {
    rlDrawRenderBatchActive();

    Frustum frustum = extract_camera_frustum(camera, aspect_override);
    Matrix matMVP = MatrixMultiply(rlGetMatrixModelview(), rlGetMatrixProjection());
    float max_draw_dist = Config::get_fog_end() + 24.0f;
    float max_draw_dist_sq = max_draw_dist * max_draw_dist;

    const int cam_cx = static_cast<int>(std::floor(camera.position.x / static_cast<float>(Config::CHUNK_SIZE)));
    const int cam_cz = static_cast<int>(std::floor(camera.position.z / static_cast<float>(Config::CHUNK_SIZE)));
    const int cam_sy = static_cast<int>(std::floor(camera.position.y / static_cast<float>(Config::SUBCHUNK_SIZE)));
    const int grid_r = Config::RENDER_DISTANCE + 2;
    const int grid_w = 2 * grid_r + 1;

    draw_snapshot_refs_.clear();
    draw_visible_.clear();
    draw_grid_chunks_.assign(static_cast<size_t>(grid_w * grid_w), nullptr);
    struct DrawRefsGuard {
        std::vector<std::shared_ptr<Chunk>>& refs;
        ~DrawRefsGuard() { refs.clear(); }
    } draw_refs_guard{ draw_snapshot_refs_ };
    {
        std::lock_guard<std::mutex> lock(chunks_mutex);
        draw_snapshot_refs_.reserve(chunks.size());
        draw_visible_.reserve(chunks.size());
        for (auto& [key, chunk] : chunks) {
            if (!chunk || !chunk->is_ready.load(std::memory_order_relaxed)) continue;
            if (!chunk->gpu_solid.vao && !chunk->gpu_plants.vao && !chunk->gpu_trans.vao && !chunk->gpu_water.vao) continue;

            int gx = chunk->cx - cam_cx + grid_r;
            int gz = chunk->cz - cam_cz + grid_r;
            if (gx >= 0 && gx < grid_w && gz >= 0 && gz < grid_w) {
                draw_grid_chunks_[static_cast<size_t>(gz * grid_w + gx)] = chunk.get();
            }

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

            draw_snapshot_refs_.push_back(chunk);
            draw_visible_.push_back({ chunk.get(), dist_sq, std::abs(dx), std::abs(dz), x0, x1, z0, z1, gx, gz, 0xFFu });
        }
    }

    // BFS de oclusion 3D por sub-chunks (solo renderizado: nunca toca iluminacion, fluidos ni colisiones)
    bool noclip_inside_rock = spectator_mode &&
                              (sample_density_trilinear(camera.position.x, camera.position.y, camera.position.z) >= Config::ISO_SURFACE);

    draw_vis_sub_mask_.assign(static_cast<size_t>(grid_w * grid_w), noclip_inside_rock ? 0xFFu : 0x00u);

    if (!noclip_inside_rock) {
        draw_entered_faces_.assign(static_cast<size_t>(grid_w * grid_w * Config::NUM_SUBCHUNKS), 0);
        draw_bfs_queue_.clear();
        draw_bfs_queue_.reserve(draw_visible_.size() * 3 + 32);

        auto cell_idx = [&](int gx, int gz, int sy) -> size_t {
            return static_cast<size_t>((gz * grid_w + gx) * Config::NUM_SUBCHUNKS + sy);
        };

        auto in_near_3x3 = [&](int gx, int gz) -> bool {
            return std::abs(gx - grid_r) <= 1 && std::abs(gz - grid_r) <= 1;
        };

        // Mantener siempre visible la vecindad inmediata 3x3 alrededor del jugador para evitar parpadeos en pendientes
        int sy_lo = std::clamp(cam_sy - 1, 0, Config::NUM_SUBCHUNKS - 1);
        int sy_hi = std::clamp(cam_sy + 1, 0, Config::NUM_SUBCHUNKS - 1);
        for (int gz = std::max(0, grid_r - 1); gz <= std::min(grid_w - 1, grid_r + 1); ++gz) {
            for (int gx = std::max(0, grid_r - 1); gx <= std::min(grid_w - 1, grid_r + 1); ++gx) {
                for (int sy = sy_lo; sy <= sy_hi; ++sy) {
                    draw_vis_sub_mask_[static_cast<size_t>(gz * grid_w + gx)] |= static_cast<uint8_t>(1u << sy);
                }
            }
        }

        if (cam_sy >= 0 && cam_sy < Config::NUM_SUBCHUNKS) {
            draw_bfs_queue_.push_back({ static_cast<int16_t>(grid_r), static_cast<int16_t>(grid_r), static_cast<uint8_t>(cam_sy), 255, 0 });
            draw_entered_faces_[cell_idx(grid_r, grid_r, cam_sy)] = 0x3Fu;
        } else {
            uint8_t seed_sy = (cam_sy >= Config::NUM_SUBCHUNKS) ? static_cast<uint8_t>(Config::NUM_SUBCHUNKS - 1) : 0;
            uint8_t seed_entry = (cam_sy >= Config::NUM_SUBCHUNKS) ? 3 : 2;
            for (const VisChunk& v : draw_visible_) {
                if (v.gx < 0 || v.gx >= grid_w || v.gz < 0 || v.gz >= grid_w) continue;
                size_t ci = cell_idx(v.gx, v.gz, seed_sy);
                if (!(draw_entered_faces_[ci] & (1u << seed_entry))) {
                    draw_entered_faces_[ci] |= static_cast<uint8_t>(1u << seed_entry);
                    draw_bfs_queue_.push_back({ static_cast<int16_t>(v.gx), static_cast<int16_t>(v.gz), seed_sy, seed_entry, 0 });
                }
            }
        }

        static constexpr int DX[6] = { -1,  1,  0,  0,  0,  0 };
        static constexpr int DY[6] = {  0,  0, -1,  1,  0,  0 };
        static constexpr int DZ[6] = {  0,  0,  0,  0, -1,  1 };
        static constexpr uint8_t OPP_HORIZ_BIT[6] = { 2, 1, 0, 0, 8, 4 };
        static constexpr uint8_t ADD_HORIZ_BIT[6] = { 1, 2, 0, 0, 4, 8 };

        size_t head = 0;
        while (head < draw_bfs_queue_.size()) {
            BfsNode cur = draw_bfs_queue_[head++];
            draw_vis_sub_mask_[static_cast<size_t>(cur.gz * grid_w + cur.gx)] |= static_cast<uint8_t>(1u << cur.sy);

            Chunk* ch = draw_grid_chunks_[static_cast<size_t>(cur.gz * grid_w + cur.gx)];
            uint16_t vg = ch ? ch->subchunk_vis_graph[cur.sy].load(std::memory_order_relaxed) : 0xFFFFu;

            for (uint8_t ef = 0; ef < 6; ++ef) {
                if (cur.entry_face != 255) {
                    if (ef == cur.entry_face) continue;
                    if (cur.horiz_dir_mask & OPP_HORIZ_BIT[ef]) continue;
                    if (!vis_graph_allows(vg, cur.entry_face, ef)) continue;
                }

                int ngx = static_cast<int>(cur.gx) + DX[ef];
                int nsy = static_cast<int>(cur.sy) + DY[ef];
                int ngz = static_cast<int>(cur.gz) + DZ[ef];
                if (ngx < 0 || ngx >= grid_w || ngz < 0 || ngz >= grid_w || nsy < 0 || nsy >= Config::NUM_SUBCHUNKS) continue;

                // Podar ramas fuera del frustum (excepto los 3x3 inmediatos a la camara)
                if (!in_near_3x3(ngx, ngz)) {
                    int ncx = cam_cx + (ngx - grid_r);
                    int ncz = cam_cz + (ngz - grid_r);
                    float nx0 = static_cast<float>(ncx * Config::CHUNK_SIZE);
                    float ny0 = static_cast<float>(nsy * Config::SUBCHUNK_SIZE);
                    float nz0 = static_cast<float>(ncz * Config::CHUNK_SIZE);
                    if (!is_aabb_in_frustum(frustum,
                                            nx0 - 1.5f, ny0 - 1.5f, nz0 - 1.5f,
                                            nx0 + Config::CHUNK_SIZE + 1.5f, ny0 + Config::SUBCHUNK_SIZE + 1.5f, nz0 + Config::CHUNK_SIZE + 1.5f)) {
                        continue;
                    }
                }

                uint8_t opp = ef ^ 1u;
                size_t ni = cell_idx(ngx, ngz, nsy);
                if (!(draw_entered_faces_[ni] & (1u << opp))) {
                    draw_entered_faces_[ni] |= static_cast<uint8_t>(1u << opp);
                    uint8_t nhmask = cur.horiz_dir_mask | ADD_HORIZ_BIT[ef];
                    draw_bfs_queue_.push_back({ static_cast<int16_t>(ngx), static_cast<int16_t>(ngz), static_cast<uint8_t>(nsy), opp, nhmask });
                }
            }
        }
    }

    int vis_sub_count = 0;
    int culled_sub_count = 0;
    for (VisChunk& v : draw_visible_) {
        uint8_t mask = (v.gx >= 0 && v.gx < grid_w && v.gz >= 0 && v.gz < grid_w)
            ? draw_vis_sub_mask_[static_cast<size_t>(v.gz * grid_w + v.gx)]
            : 0xFFu;
        uint8_t frustum_sub = 0;
        for (int s = 0; s < Config::NUM_SUBCHUNKS; ++s) {
            float sy0 = static_cast<float>(s * Config::SUBCHUNK_SIZE) - 0.5f;
            float sy1 = static_cast<float>((s + 1) * Config::SUBCHUNK_SIZE) + 0.5f;
            if (is_aabb_in_frustum(frustum, v.x0 - 0.5f, sy0, v.z0 - 0.5f, v.x1 + 0.5f, sy1, v.z1 + 0.5f)) {
                frustum_sub |= static_cast<uint8_t>(1u << s);
                if (v.c->gpu_solid.vao != 0 && v.c->gpu_solid.sub_ranges[s].count > 0) {
                    if (mask & (1u << s)) ++vis_sub_count;
                    else ++culled_sub_count;
                }
            }
        }
        v.sub_mask = mask & frustum_sub;
    }

    // Ordenar de frente hacia atrás para maximizar Early-Z / Hi-Z en la GPU
    std::sort(draw_visible_.begin(), draw_visible_.end(), [](const VisChunk& a, const VisChunk& b) {
        return a.dist_sq < b.dist_sq;
    });

    int draw_calls = 0;

    // Pass 1: Opaque geometry (Solid Terrain + Construction Blocks en 1 VAO por chunk)
    rlDisableColorBlend();
    rlEnableDepthMask();
    rlEnableBackfaceCulling();
    bind_pass_material(mat_solid, matMVP, WHITE);
    for (const VisChunk& v : draw_visible_) {
        const GpuChunkBuf& b = v.c->gpu_solid;
        if (b.vao != 0 && (v.sub_mask & b.occupied_mask) != 0) {
            emit_gpu_buf_masked(b, v.sub_mask, draw_calls);
        }
    }
    rlEnableColorBlend();

    // Pass 2: Plants & Cutout Foliage/Glass (mat_plants enlazado una sola vez)
    bind_pass_material(mat_plants, matMVP, WHITE);
    static unsigned int cached_plants_shader_id = 0;
    static int is_plant_pass_loc = -1;
    if (cached_plants_shader_id != mat_plants.shader.id) {
        cached_plants_shader_id = mat_plants.shader.id;
        is_plant_pass_loc = GetShaderLocation(mat_plants.shader, "isPlantPass");
    }
    int plant_pass_flag = 1;
    if (is_plant_pass_loc >= 0) rlSetUniform(is_plant_pass_loc, &plant_pass_flag, SHADER_UNIFORM_INT, 1);

    float plants_dist = Config::get_plants_draw_distance();
    float near_trans = std::min(32.0f, Config::get_fog_end());
    float near_trans_sq = near_trans * near_trans;

    rlDisableBackfaceCulling();
    for (const VisChunk& v : draw_visible_) {
        const GpuChunkBuf& bp = v.c->gpu_plants;
        if (bp.vao != 0 && v.dx_abs <= plants_dist && v.dz_abs <= plants_dist && (v.sub_mask & bp.occupied_mask) != 0) {
            emit_gpu_buf_masked(bp, v.sub_mask, draw_calls);
        }
    }

    plant_pass_flag = 0;
    if (is_plant_pass_loc >= 0) rlSetUniform(is_plant_pass_loc, &plant_pass_flag, SHADER_UNIFORM_INT, 1);

    size_t first_far_idx = draw_visible_.size();
    for (size_t i = 0; i < draw_visible_.size(); ++i) {
        const VisChunk& v = draw_visible_[i];
        if (v.dist_sq >= near_trans_sq) {
            first_far_idx = i;
            break;
        }
        const GpuChunkBuf& bt = v.c->gpu_trans;
        if (bt.vao != 0 && (v.sub_mask & bt.occupied_mask) != 0) {
            emit_gpu_buf_masked(bt, v.sub_mask, draw_calls);
        }
    }

    rlEnableBackfaceCulling();
    for (size_t i = first_far_idx; i < draw_visible_.size(); ++i) {
        const VisChunk& v = draw_visible_[i];
        const GpuChunkBuf& bt = v.c->gpu_trans;
        if (bt.vao != 0 && (v.sub_mask & bt.occupied_mask) != 0) {
            emit_gpu_buf_masked(bt, v.sub_mask, draw_calls);
        }
    }

    // Pass 3: Blended transparent geometry (Water Depth Pre-pass + Color Pass)
    draw_water_chunks_.clear();
    draw_water_chunks_.reserve(draw_visible_.size() / 2 + 8);
    for (const VisChunk& v : draw_visible_) {
        const GpuChunkBuf& bw = v.c->gpu_water;
        if (bw.vao != 0 && (v.sub_mask & bw.occupied_mask) != 0) {
            draw_water_chunks_.push_back({ v.c, v.sub_mask });
        }
    }

    if (!draw_water_chunks_.empty()) {
        if (cam_underwater) {
            rlDisableBackfaceCulling();
        } else {
            rlEnableBackfaceCulling();
        }

        // Pase 3A: Z-Prepass ligero (water_depth.vs sin varyings + water_depth.fs vacio)
        rlEnableDepthMask();
        glDepthFunc(GL_LESS);
        glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
        Material& water_depth_mat = (mat_water_depth.shader.id != 0) ? mat_water_depth : mat_water;
        bind_pass_material(water_depth_mat, matMVP, WHITE);
        for (const WaterDrawItem& item : draw_water_chunks_) {
            emit_gpu_buf_masked(item.c->gpu_water, item.sub_mask, draw_calls);
        }

        // Pase 3B: Color de agua unicamente en la capa frontal ganadora (GL_LEQUAL)
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        rlDisableDepthMask();
        glDepthFunc(GL_LEQUAL);
        bind_pass_material(mat_water, matMVP, mat_water.maps[MATERIAL_MAP_DIFFUSE].color);
        for (const WaterDrawItem& item : draw_water_chunks_) {
            emit_gpu_buf_masked(item.c->gpu_water, item.sub_mask, draw_calls);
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

    last_visible_chunks = static_cast<int>(draw_visible_.size());
    last_draw_calls = draw_calls;
    last_visible_subchunks = vis_sub_count;
    last_culled_subchunks = culled_sub_count;
}

void World::get_neighbors_3x3(int cx, int cz, std::shared_ptr<Chunk> out[3][3]) {
    std::lock_guard<std::mutex> lock(chunks_mutex);
    for (int dx = -1; dx <= 1; ++dx) {
        for (int dz = -1; dz <= 1; ++dz) {
            if (dx == 0 && dz == 0) {
                out[1][1].reset();
                continue;
            }
            auto it = chunks.find(std::make_pair(cx + dx, cz + dz));
            if (it != chunks.end() && it->second && it->second->is_ready.load(std::memory_order_relaxed) && !it->second->voxels.empty()) {
                out[dx + 1][dz + 1] = it->second;
            } else {
                out[dx + 1][dz + 1].reset();
            }
        }
    }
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
        if (chunk->needs_save.load(std::memory_order_acquire)) {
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
        if (get_block(wx, wy, wz) != Config::WATER) return 0;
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

        if (get_block(wx, wy + 1, wz) == Config::WATER && get_water_level(wx, wy + 1, wz) > 0) {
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

void World::query_lava_state(Vector3 eye_pos, float feet_y, bool& out_in_lava, bool& out_head_in_lava) {
    out_in_lava = false;
    out_head_in_lava = false;

    auto compute_cell_lava_bounds = [&](int wx, int wy, int wz, float& out_floor_y, float& out_surf_y) -> uint8_t {
        if (get_block(wx, wy, wz) != Config::LAVA) return 0;
        uint8_t L = get_water_level(wx, wy, wz);
        if (L == 0) L = 8;

        out_floor_y = (float)wy - 0.5f;
        if (get_block(wx, wy + 1, wz) == Config::LAVA) {
            out_surf_y = (float)wy + 0.5f;
        } else {
            out_surf_y = (L >= 8) ? ((float)wy - 0.06f) : ((float)wy - 0.44f + ((float)L / 8.0f) * 0.38f);
        }
        return L;
    };

    const float offsets[5][2] = {
        {0.0f, 0.0f}, {0.20f, 0.0f}, {-0.20f, 0.0f}, {0.0f, 0.20f}, {0.0f, -0.20f}
    };
    int base_fy = (int)std::floor(feet_y);
    for (int i = 0; i < 5 && !out_in_lava; ++i) {
        int bx = (int)std::floor(eye_pos.x + offsets[i][0] + 0.5f);
        int bz = (int)std::floor(eye_pos.z + offsets[i][1] + 0.5f);
        for (int dy = 0; dy <= 2; ++dy) {
            int by = base_fy + dy;
            float floor_y = 0.0f, surf_y = 0.0f;
            uint8_t L = compute_cell_lava_bounds(bx, by, bz, floor_y, surf_y);
            if (L > 0 && feet_y <= surf_y + 0.14f && (feet_y + 1.6f) >= floor_y) {
                out_in_lava = true;
                break;
            }
        }
    }

    int hx = (int)std::floor(eye_pos.x + 0.5f);
    int hz = (int)std::floor(eye_pos.z + 0.5f);
    int base_hy = (int)std::floor(eye_pos.y);
    for (int dy = 0; dy <= 1; ++dy) {
        int hy = base_hy + dy;
        float floor_y = 0.0f, surf_y = 0.0f;
        uint8_t L = compute_cell_lava_bounds(hx, hy, hz, floor_y, surf_y);
        if (L > 0 && eye_pos.y < surf_y + 0.02f && eye_pos.y >= floor_y - 0.15f) {
            out_head_in_lava = true;
            out_in_lava = true;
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
    edit_serial.fetch_add(1, std::memory_order_relaxed);
    uint8_t prev_block = get_block(wx, wy, wz);
    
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
                c->water_only_rebuild.store(false, std::memory_order_relaxed);
                c->urgent_upload.store(true, std::memory_order_relaxed);
                c->is_dirty = true;
            }
        }
    }

    fluid_sim.activate_neighbors(wx, wy, wz);

    if ((prev_block == Config::WOOD || prev_block == Config::BIRCH_WOOD) &&
        type != Config::WOOD && type != Config::BIRCH_WOOD) {
        schedule_leaf_decay_around(wx, wy, wz, 5);
    } else if (prev_block == Config::LEAVES && type != Config::LEAVES) {
        schedule_leaf_decay_around(wx, wy, wz, 1);
    }

    if (Config::is_farmland(type) || Config::is_wheat_crop(type)) {
        register_farm_cell(wx, wy, wz);
    }
    if (wy + 1 < Config::GRID_Y && Config::is_wheat_crop(get_block(wx, wy + 1, wz))) {
        register_farm_cell(wx, wy + 1, wz);
    }
    if (wy > 0 && Config::is_farmland(get_block(wx, wy - 1, wz))) {
        register_farm_cell(wx, wy - 1, wz);
    }
}

HammerArea get_hammer_area(int tier, Vector3 hit, int bx, int bz) {
    HammerArea area;
    if (tier == TIER_WOOD || tier == TIER_STONE) {
        // 1x1
        area.min_dx = 0; area.max_dx = 0;
        area.min_dz = 0; area.max_dz = 0;
        area.max_h = 2;
    } else if (tier == TIER_IRON || tier == TIER_SILVER || tier == TIER_GOLD) {
        // 2x2 orientado según cuadrante del cursor
        int off_x = (hit.x >= (float)bx) ? 0 : -1;
        int off_z = (hit.z >= (float)bz) ? 0 : -1;
        area.min_dx = off_x; area.max_dx = off_x + 1;
        area.min_dz = off_z; area.max_dz = off_z + 1;
        area.max_h = 2;
    } else {
        // 3x3 para diamante
        area.min_dx = -1; area.max_dx = 1;
        area.min_dz = -1; area.max_dz = 1;
        area.max_h = 3;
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
                    if ((bt.shape == SHAPE_TERRAIN || bt.shape == SHAPE_PLANT) &&
                        bt.require_tier != 255 && bt.require_tier <= tool_tier) {
                        extra_hardness += bt.hardness * 0.75f;
                    }
                }
            }
        }
    }
    return base_hardness + extra_hardness;
}

int World::flatten_terrain(int wx, int wy, int wz, const HammerArea& area, int tool_tier, ItemDropManager* item_drops) {
    // Aplana el terreno tomando Y = wy + 0.50f como plano horizontal exacto de referencia.
    // 1. Rebaja y recolecta elevaciones de terreno/vegetación por encima de wy (sin destruir muebles).
    // 2. Nivela el piso en wy a densidad +1.0f (y rellena hundimientos poco profundos de 1 bloque sobre terreno sólido).
    int broken_count = 0;

    uint8_t anchor_b = get_block(wx, wy, wz);
    uint8_t fill_mat = Config::GRASS;
    if (anchor_b != AIR && anchor_b != WATER && BLOCKS.count(anchor_b) && BLOCKS.at(anchor_b).shape == SHAPE_TERRAIN) {
        fill_mat = anchor_b;
    } else {
        // Buscar material de terreno vecino al nivel wy
        for (int dx = area.min_dx; dx <= area.max_dx; ++dx) {
            for (int dz = area.min_dz; dz <= area.max_dz; ++dz) {
                uint8_t nb = get_block(wx + dx, wy, wz + dz);
                if (nb != AIR && nb != WATER && BLOCKS.count(nb) && BLOCKS.at(nb).shape == SHAPE_TERRAIN) {
                    fill_mat = nb;
                    break;
                }
            }
        }
    }

    for (int dx = area.min_dx; dx <= area.max_dx; dx++) {
        for (int dz = area.min_dz; dz <= area.max_dz; dz++) {
            int bx = wx + dx;
            int bz = wz + dz;
            bool cleared_above = false;

            // 1. Limpiar elevaciones superiores (terreno o vegetación)
            for (int dy = area.max_h; dy >= 1; dy--) {
                int by = wy + dy;
                if (by < 0 || by >= GRID_Y) continue;

                uint8_t b = get_block(bx, by, bz);
                if (b != AIR && b != WATER && BLOCKS.count(b)) {
                    const auto& bt = BLOCKS.at(b);
                    if (bt.shape != SHAPE_TERRAIN && bt.shape != SHAPE_PLANT) {
                        continue; // Proteger construcciones del jugador (vallas, camas, cofres, puertas)
                    }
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
                    cleared_above = true;
                    broken_count++;
                } else if (get_density(bx, by, bz) > -0.99f) {
                    set_block(bx, by, bz, AIR);
                    cleared_above = true;
                }
            }

            // 2. Nivelar exactamente la capa base en wy (plano Y = wy + 0.50f)
            if (wy >= 1 && wy < GRID_Y - 1) {
                uint8_t b = get_block(bx, wy, bz);
                float cur_d = get_density(bx, wy, bz);
                if (b != AIR && b != WATER && BLOCKS.count(b)) {
                    const auto& bt = BLOCKS.at(b);
                    if (bt.shape == SHAPE_TERRAIN && (cur_d < 0.99f || cleared_above)) {
                        set_block(bx, wy, bz, b);
                        if (cur_d < 0.99f) broken_count++;
                    } else if (bt.shape == SHAPE_PLANT) {
                        if (wy > 1) {
                            uint8_t below = get_block(bx, wy - 1, bz);
                            if (below != AIR && BLOCKS.count(below) && BLOCKS.at(below).shape == SHAPE_TERRAIN &&
                                get_density(bx, wy - 1, bz) >= ISO_SURFACE) {
                                if (item_drops && bt.drop_id != 255) {
                                    item_drops->spawn({ (float)bx, (float)wy + 0.2f, (float)bz }, bt.drop_id, bt.drop_is_item, 1,
                                                      { Config::rand_float(-0.6f, 0.6f), 2.0f, Config::rand_float(-0.6f, 0.6f) }, 0.08f);
                                }
                                set_block(bx, wy, bz, fill_mat);
                                broken_count++;
                            }
                        }
                    }
                } else if (b == AIR && wy > 1) {
                    // Rellenar hundimiento de 1 bloque solo si hay terreno sólido debajo (sin crear puentes en el aire)
                    uint8_t below = get_block(bx, wy - 1, bz);
                    if (below != AIR && BLOCKS.count(below) && BLOCKS.at(below).shape == SHAPE_TERRAIN &&
                        get_density(bx, wy - 1, bz) >= ISO_SURFACE) {
                        set_block(bx, wy, bz, fill_mat);
                        broken_count++;
                    }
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
    edit_serial.fetch_add(1, std::memory_order_relaxed);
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
                c->water_only_rebuild.store(false, std::memory_order_relaxed);
                c->urgent_upload.store(true, std::memory_order_relaxed);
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
    int ix = static_cast<int>(std::floor(x + 0.5f));
    int iz = static_cast<int>(std::floor(z + 0.5f));
    // Escanear de arriba hacia abajo ignorando follaje/plantas para hallar suelo real (o detectar vidrio/agua)
    for (int y = Config::GRID_Y - 3; y >= 2; --y) {
        uint8_t b = get_block(ix, y, iz);
        if (b == Config::LEAVES || Config::is_plant_block(b)) {
            continue;
        }
        if (Config::is_fluid_block(b) || get_water_level(ix, y, iz) > 0) {
            return static_cast<float>(y) + 0.5f;
        }
        if (b != Config::AIR && Config::BLOCKS.count(b)) {
            const auto& bt = Config::BLOCKS.at(b);
            if (bt.shape != Config::SHAPE_TERRAIN) {
                return static_cast<float>(y) + 0.5f;
            }
            float d_here = sample_density_trilinear(x, static_cast<float>(y), z);
            if (d_here >= Config::ISO_SURFACE) {
                float lo = static_cast<float>(y);
                float hi = static_cast<float>(y) + 1.0f;
                for (int it = 0; it < 6; ++it) {
                    float mid = (lo + hi) * 0.5f;
                    if (sample_density_trilinear(x, mid, z) >= Config::ISO_SURFACE) lo = mid;
                    else hi = mid;
                }
                return (lo + hi) * 0.5f;
            }
            return static_cast<float>(y) + 0.5f;
        }
        float d = sample_density_trilinear(x, static_cast<float>(y), z);
        if (d >= Config::ISO_SURFACE) {
            uint8_t b_above = get_block(ix, std::min(Config::GRID_Y - 1, y + 1), iz);
            uint8_t b_below = get_block(ix, std::max(0, y - 1), iz);
            if (b_above == Config::LEAVES || b_below == Config::LEAVES) continue;
            return static_cast<float>(y) + 0.5f;
        }
    }
    return 60.0f;
}

namespace {

inline uint64_t pack_leaf_key(int x, int y, int z) {
    uint64_t ux = static_cast<uint64_t>(x) & 0xFFFFFFULL;
    uint64_t uy = static_cast<uint64_t>(y) & 0xFFFULL;
    uint64_t uz = static_cast<uint64_t>(z) & 0xFFFFFFULL;
    return (ux << 36) | (uy << 24) | uz;
}

} // namespace

bool World::has_log_support(int wx, int wy, int wz, int max_dist) {
    const int md = std::clamp(max_dist, 1, 7);
    const int side = md * 2 + 1; // max 15
    uint8_t visited[15 * 15 * 15] = { 0 };
    struct BfsNode {
        int8_t dx, dy, dz;
        uint8_t dist;
    };
    BfsNode q[15 * 15 * 15];
    int head = 0;
    int tail = 0;

    auto mark = [&](int dx, int dy, int dz) -> bool {
        int idx = (dx + md) * side * side + (dy + md) * side + (dz + md);
        if (visited[idx]) return false;
        visited[idx] = 1;
        return true;
    };

    mark(0, 0, 0);
    q[tail++] = { 0, 0, 0, 0 };

    static const int dirs[6][3] = {
        { 1, 0, 0 }, { -1, 0, 0 },
        { 0, 1, 0 }, { 0, -1, 0 },
        { 0, 0, 1 }, { 0, 0, -1 }
    };

    while (head < tail) {
        BfsNode cur = q[head++];
        if (cur.dist >= md) continue;

        for (int k = 0; k < 6; ++k) {
            int ndx = cur.dx + dirs[k][0];
            int ndy = cur.dy + dirs[k][1];
            int ndz = cur.dz + dirs[k][2];
            if (std::abs(ndx) > md || std::abs(ndy) > md || std::abs(ndz) > md) continue;

            int ny = wy + ndy;
            if (ny < 0 || ny >= Config::GRID_Y) continue;
            if (!mark(ndx, ndy, ndz)) continue;

            uint8_t nb = get_block(wx + ndx, ny, wz + ndz);
            if (nb == Config::WOOD || nb == Config::BIRCH_WOOD) {
                return true;
            }
            if (nb == Config::LEAVES && cur.dist + 1 < md) {
                q[tail++] = {
                    static_cast<int8_t>(ndx),
                    static_cast<int8_t>(ndy),
                    static_cast<int8_t>(ndz),
                    static_cast<uint8_t>(cur.dist + 1)
                };
            }
        }
    }
    return false;
}

void World::schedule_leaf_decay(int wx, int wy, int wz, float min_delay, float max_delay) {
    if (wy < 1 || wy >= Config::GRID_Y - 1) return;
    if (leaf_decay_queue_.size() >= 4096) return;
    if (get_block(wx, wy, wz) != Config::LEAVES) return;
    if (get_rotation(wx, wy, wz) & 0x10) return;

    uint64_t key = pack_leaf_key(wx, wy, wz);
    if (leaf_decay_set_.count(key)) return;
    leaf_decay_set_.insert(key);
    leaf_decay_queue_.push_back({ wx, wy, wz, Config::rand_float(min_delay, max_delay) });
}

void World::schedule_leaf_decay_around(int wx, int wy, int wz, int radius) {
    int y0 = std::max(1, wy - radius);
    int y1 = std::min(Config::GRID_Y - 2, wy + radius);
    int r2 = radius * radius + 2;
    for (int y = y0; y <= y1; ++y) {
        for (int dx = -radius; dx <= radius; ++dx) {
            for (int dz = -radius; dz <= radius; ++dz) {
                if (dx == 0 && y == wy && dz == 0) continue;
                if (radius > 1 && (dx * dx + (y - wy) * (y - wy) + dz * dz) > r2) continue;
                schedule_leaf_decay(wx + dx, y, wz + dz, radius > 1 ? 3.5f : 2.8f, radius > 1 ? 34.0f : 18.0f);
            }
        }
    }
}

void World::tick_leaf_decay(float dt, Vector3 player_pos, ItemDropManager& item_drops, std::vector<Vector3>* out_leaf_particles) {
    auto chunks_ready_around = [&](int wx, int wz) -> bool {
        int cmin_x = static_cast<int>(std::floor(static_cast<float>(wx - 7) / static_cast<float>(Config::CHUNK_SIZE)));
        int cmax_x = static_cast<int>(std::floor(static_cast<float>(wx + 7) / static_cast<float>(Config::CHUNK_SIZE)));
        int cmin_z = static_cast<int>(std::floor(static_cast<float>(wz - 7) / static_cast<float>(Config::CHUNK_SIZE)));
        int cmax_z = static_cast<int>(std::floor(static_cast<float>(wz + 7) / static_cast<float>(Config::CHUNK_SIZE)));
        for (int cx = cmin_x; cx <= cmax_x; ++cx) {
            for (int cz = cmin_z; cz <= cmax_z; ++cz) {
                Chunk* c = get_chunk(cx, cz);
                if (!c || !c->is_ready) return false;
            }
        }
        return true;
    };

    // Random ticks ambientales en chunks simulados (limpia copas flotantes remanentes)
    int p_cx = static_cast<int>(std::floor(player_pos.x / static_cast<float>(Config::CHUNK_SIZE)));
    int p_cz = static_cast<int>(std::floor(player_pos.z / static_cast<float>(Config::CHUNK_SIZE)));
    int sim_chunks = Config::get_simulation_distance();
    for (int probe = 0; probe < 6; ++probe) {
        int dcx = std::clamp(static_cast<int>(std::floor(Config::rand_float(static_cast<float>(-sim_chunks), static_cast<float>(sim_chunks) + 0.9999f))), -sim_chunks, sim_chunks);
        int dcz = std::clamp(static_cast<int>(std::floor(Config::rand_float(static_cast<float>(-sim_chunks), static_cast<float>(sim_chunks) + 0.9999f))), -sim_chunks, sim_chunks);
        Chunk* ch = get_chunk(p_cx + dcx, p_cz + dcz);
        if (!ch || !ch->is_ready) continue;

        int rx = (p_cx + dcx) * Config::CHUNK_SIZE + static_cast<int>(Config::rand_float(0.0f, static_cast<float>(Config::CHUNK_SIZE) - 0.01f));
        int rz = (p_cz + dcz) * Config::CHUNK_SIZE + static_cast<int>(Config::rand_float(0.0f, static_cast<float>(Config::CHUNK_SIZE) - 0.01f));
        int ry = static_cast<int>(Config::rand_float(25.0f, 105.0f));
        if (get_block(rx, ry, rz) == Config::LEAVES && (get_rotation(rx, ry, rz) & 0x10) == 0) {
            if (chunks_ready_around(rx, rz) && !has_log_support(rx, ry, rz, 7)) {
                schedule_leaf_decay(rx, ry, rz, 2.0f, 11.0f);
            }
        }
    }

    if (leaf_decay_queue_.empty()) return;

    int decayed_this_tick = 0;
    for (size_t i = 0; i < leaf_decay_queue_.size();) {
        leaf_decay_queue_[i].timer -= dt;
        if (leaf_decay_queue_[i].timer <= 0.0f && decayed_this_tick < 1) {
            LeafDecayEntry e = leaf_decay_queue_[i];
            leaf_decay_queue_[i] = leaf_decay_queue_.back();
            leaf_decay_queue_.pop_back();
            leaf_decay_set_.erase(pack_leaf_key(e.x, e.y, e.z));

            if (get_block(e.x, e.y, e.z) == Config::LEAVES && (get_rotation(e.x, e.y, e.z) & 0x10) == 0) {
                if (chunks_ready_around(e.x, e.z) && !has_log_support(e.x, e.y, e.z, 7)) {
                    set_block(e.x, e.y, e.z, Config::AIR);
                    decayed_this_tick++;

                    Vector3 drop_pos = { static_cast<float>(e.x) + 0.5f, static_cast<float>(e.y) + 0.5f, static_cast<float>(e.z) + 0.5f };
                    Vector3 drop_vel = { Config::rand_float(-0.6f, 0.6f), 1.8f, Config::rand_float(-0.6f, 0.6f) };
                    float dr = Config::rand_float(0.0f, 1.0f);
                    if (dr < 0.05f) {
                        item_drops.spawn(drop_pos, Config::ITEM_APPLE, true, 1, drop_vel, 0.2f);
                    } else if (dr < 0.09f) {
                        item_drops.spawn(drop_pos, Config::ITEM_STICK, true, 1, drop_vel, 0.2f);
                    }

                    if (out_leaf_particles) {
                        out_leaf_particles->push_back(drop_pos);
                    }
                }
            }
        } else {
            ++i;
        }
    }
}

bool World::has_water_near_farmland(int wx, int wy, int wz) {
    for (int dy = -1; dy <= 0; ++dy) {
        int y = wy + dy;
        if (y < 0 || y >= Config::GRID_Y) continue;
        for (int dx = -4; dx <= 4; ++dx) {
            for (int dz = -4; dz <= 4; ++dz) {
                if (get_block(wx + dx, y, wz + dz) == Config::WATER) {
                    return true;
                }
            }
        }
    }
    return false;
}

void World::register_farm_cell(int wx, int wy, int wz) {
    if (wy < 1 || wy >= Config::GRID_Y - 1) return;
    uint64_t key = pack_leaf_key(wx, wy, wz);
    if (active_farm_set_.count(key)) return;
    uint8_t b = get_block(wx, wy, wz);
    if (!Config::is_farmland(b) && !Config::is_wheat_crop(b)) return;
    float init_timer = Config::is_wheat_crop(b) ? 75.0f : 2.0f;
    active_farm_set_.insert(key);
    active_farm_cells_.push_back({ wx, wy, wz, init_timer });
}

void World::tick_farming(float dt, Vector3 player_pos, bool is_raining, ItemDropManager& item_drops) {
    int p_cx = static_cast<int>(std::floor(player_pos.x / static_cast<float>(Config::CHUNK_SIZE)));
    int p_cz = static_cast<int>(std::floor(player_pos.z / static_cast<float>(Config::CHUNK_SIZE)));
    int sim_chunks = Config::get_simulation_distance();

    // Escanear una sola vez los chunks simulados ya cargados para recuperar cultivos guardados
    for (int dcx = -sim_chunks; dcx <= sim_chunks; ++dcx) {
        for (int dcz = -sim_chunks; dcz <= sim_chunks; ++dcz) {
            Chunk* ch = get_chunk(p_cx + dcx, p_cz + dcz);
            if (!ch || !ch->is_ready.load() || ch->farm_scanned.load()) continue;
            ch->farm_scanned.store(true);
            int base_x = (p_cx + dcx) * Config::CHUNK_SIZE;
            int base_z = (p_cz + dcz) * Config::CHUNK_SIZE;
            constexpr int stride = Config::CHUNK_SIZE + 1;
            const auto& vox = ch->voxels;
            if (vox.size() < (size_t)(Config::GRID_Y * stride * stride)) continue;
            for (int ly = 1; ly < Config::GRID_Y - 1; ++ly) {
                int y_off = ly * stride * stride;
                for (int lz = 0; lz < Config::CHUNK_SIZE; ++lz) {
                    int z_off = y_off + lz * stride;
                    for (int lx = 0; lx < Config::CHUNK_SIZE; ++lx) {
                        uint8_t b = vox[z_off + lx].block;
                        if (Config::is_farmland(b) || Config::is_wheat_crop(b)) {
                            register_farm_cell(base_x + lx, ly, base_z + lz);
                        }
                    }
                }
            }
        }
    }

    farm_tick_accum_ += dt;
    constexpr float kFarmStep = 0.25f;
    if (farm_tick_accum_ < kFarmStep) return;
    float step = farm_tick_accum_;
    farm_tick_accum_ = 0.0f;

    for (size_t i = 0; i < active_farm_cells_.size();) {
        FarmCell& fc = active_farm_cells_[i];
        int cx = static_cast<int>(std::floor((float)fc.x / (float)Config::CHUNK_SIZE));
        int cz = static_cast<int>(std::floor((float)fc.z / (float)Config::CHUNK_SIZE));
        Chunk* ch = get_chunk(cx, cz);
        if (!ch || !ch->is_ready.load()) {
            ++i;
            continue;
        }
        uint8_t b = get_block(fc.x, fc.y, fc.z);
        if (!Config::is_farmland(b) && !Config::is_wheat_crop(b)) {
            active_farm_set_.erase(pack_leaf_key(fc.x, fc.y, fc.z));
            active_farm_cells_[i] = active_farm_cells_.back();
            active_farm_cells_.pop_back();
            continue;
        }

        if (Config::is_farmland(b)) {
            bool wet = is_raining || has_water_near_farmland(fc.x, fc.y, fc.z);
            bool is_moist = (b == Config::FARMLAND_MOIST);
            uint8_t above = (fc.y + 1 < Config::GRID_Y) ? get_block(fc.x, fc.y + 1, fc.z) : Config::AIR;
            bool has_crop = Config::is_wheat_crop(above);

            if (wet != is_moist) {
                fc.timer -= step;
                if (fc.timer <= 0.0f) {
                    int fx = fc.x, fy = fc.y, fz = fc.z;
                    uint8_t next_b = wet ? Config::FARMLAND_MOIST : Config::FARMLAND;
                    fc.timer = 45.0f;
                    set_block(fx, fy, fz, next_b);
                }
            } else if (!wet && !has_crop && above == Config::AIR) {
                fc.timer -= step;
                if (fc.timer <= 0.0f) {
                    int fx = fc.x, fy = fc.y, fz = fc.z;
                    active_farm_set_.erase(pack_leaf_key(fx, fy, fz));
                    active_farm_cells_[i] = active_farm_cells_.back();
                    active_farm_cells_.pop_back();
                    set_block(fx, fy, fz, Config::DIRT);
                    continue;
                }
            } else {
                fc.timer = has_crop ? 2.0f : std::min(fc.timer, 45.0f);
            }
        } else {
            // Cultivo de trigo (WHEAT_STAGE_0..3)
            uint8_t below = (fc.y > 0) ? get_block(fc.x, fc.y - 1, fc.z) : Config::AIR;
            if (!Config::is_farmland(below)) {
                int fx = fc.x, fy = fc.y, fz = fc.z;
                active_farm_set_.erase(pack_leaf_key(fx, fy, fz));
                active_farm_cells_[i] = active_farm_cells_.back();
                active_farm_cells_.pop_back();
                set_block(fx, fy, fz, Config::AIR, 0x80);
                Vector3 dpos = { (float)fx + 0.5f, (float)fy + 0.25f, (float)fz + 0.5f };
                if (b == Config::WHEAT_STAGE_3) {
                    item_drops.spawn(dpos, Config::ITEM_WHEAT, true, 1, { 0.0f, 2.2f, 0.0f }, 0.1f);
                    item_drops.spawn(dpos, Config::ITEM_WHEAT_SEEDS, true, 2, { 0.3f, 2.4f, -0.2f }, 0.1f);
                } else {
                    item_drops.spawn(dpos, Config::ITEM_WHEAT_SEEDS, true, 1, { 0.0f, 2.2f, 0.0f }, 0.1f);
                }
                continue;
            }
            if (b < Config::WHEAT_STAGE_3) {
                uint8_t raw_l = get_light(fc.x, fc.y, fc.z);
                uint8_t best_l = std::max(VoxelLighting::get_sunlight(raw_l), VoxelLighting::get_blocklight(raw_l));
                if (best_l >= 8) {
                    bool moist = (below == Config::FARMLAND_MOIST);
                    float rate = (moist ? 2.5f : 1.0f) * (is_raining ? 1.3f : 1.0f);
                    fc.timer -= step * rate;
                    if (fc.timer <= 0.0f) {
                        int fx = fc.x, fy = fc.y, fz = fc.z;
                        uint8_t next_stage = static_cast<uint8_t>(b + 1);
                        fc.timer = 75.0f;
                        set_block(fx, fy, fz, next_stage);
                    }
                }
            }
        }
        ++i;
    }
}
