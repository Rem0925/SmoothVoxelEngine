#include "world/FluidSimulation.hpp"
#include "world/World.hpp"
#include "world/Chunk.hpp"
#include "core/Config.hpp"
#include <algorithm>
#include <cmath>
#include <chrono>

static inline uint64_t cell_key(int wx, int wy, int wz) {
    // wx: 20 bits (0-19), wy: 10 bits (20-29, offset 64 cubre 0..959), wz: 20 bits (30-49)
    return (uint64_t)(wx + (1 << 19)) | ((uint64_t)(wy + 64) << 20) | ((uint64_t)(wz + (1 << 19)) << 30);
}

static inline void cell_decode(uint64_t k, int& wx, int& wy, int& wz) {
    wx = (int)(k & 0xFFFFF) - (1 << 19);
    wy = (int)((k >> 20) & 0x3FF) - 64;
    wz = (int)((k >> 30) & 0xFFFFF) - (1 << 19);
}

FluidSimulator::FluidSimulator(World* w) : world(w) {
    if (world) {
        start();
    }
}

FluidSimulator::~FluidSimulator() {
    stop();
}

void FluidSimulator::set_world(World* w) {
    stop();
    world = w;
    if (world) {
        start();
    }
}

void FluidSimulator::start() {
    if (!sim_running) {
        sim_running = true;
        sim_thread = std::thread([this] { sim_loop(); });
    }
}

void FluidSimulator::stop() {
    sim_running = false;
    if (sim_thread.joinable()) {
        sim_thread.join();
    }
}

void FluidSimulator::sim_loop() {
    while (sim_running) {
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        simulate_water_pass();
    }
}

void FluidSimulator::activate(int wx, int wy, int wz) {
    if (wx < -(1 << 19) || wx >= (1 << 19) || wz < -(1 << 19) || wz >= (1 << 19)) return;
    if (wy < 0 || wy >= Config::GRID_Y) return;
    std::lock_guard<std::mutex> lock(active_mutex);
    if (active_cells.size() < 50000) {
        active_cells.push_back(cell_key(wx, wy, wz));
    }
}

void FluidSimulator::activate_neighbors(int wx, int wy, int wz) {
    for (int dy = -1; dy <= 1; ++dy) {
        int ny = wy + dy;
        if (ny < 0 || ny >= Config::GRID_Y) continue;
        for (int dz = -1; dz <= 1; ++dz) {
            for (int dx = -1; dx <= 1; ++dx) {
                activate(wx + dx, ny, wz + dz);
            }
        }
    }
}

void FluidSimulator::step() {
    simulate_water_pass();
}

void FluidSimulator::set_player_chunk(int pcx, int pcz, int radius) {
    sim_pcx.store(pcx, std::memory_order_relaxed);
    sim_pcz.store(pcz, std::memory_order_relaxed);
    sim_radius.store(std::max(radius, 1), std::memory_order_relaxed);
}

bool FluidSimulator::activate_chunk_water(Chunk* c) {
    if (!c || c->voxels.empty()) return false;

    const int S = Config::CHUNK_SIZE;
    std::vector<uint64_t> keys;
    keys.reserve(256);
    {
        std::lock_guard<std::mutex> lock(c->chunk_mutex);
        const auto& vox = c->voxels;
        const int dirs[4][2] = { {1, 0}, {-1, 0}, {0, 1}, {0, -1} };
        for (int y = 1; y < Config::GRID_Y - 1; ++y) {
            for (int z = 0; z < S; ++z) {
                for (int x = 0; x < S; ++x) {
                    const Config::VoxelData& v = vox[c->get_idx(x, y, z)];
                    if (!Config::is_fluid_block(v.block) || v.water == 0) continue;

                    bool unstable = (v.water < 8); // flujo parcial: siempre revisar

                    if (!unstable) {
                        const Config::VoxelData& below = vox[c->get_idx(x, y - 1, z)];
                        if (below.block == Config::AIR ||
                            (Config::is_fluid_block(below.block) && below.block != v.block) ||
                            (below.block == v.block && below.water > 0 && below.water < 7)) {
                            unstable = true; // puede caer o reaccionar con el otro fluido
                        }
                    }
                    if (!unstable) {
                        for (int d = 0; d < 4 && !unstable; ++d) {
                            int nx = x + dirs[d][0];
                            int nz = z + dirs[d][1];
                            if (nx < 0 || nx >= S || nz < 0 || nz >= S) { unstable = true; break; }
                            const Config::VoxelData& n = vox[c->get_idx(nx, y, nz)];
                            uint8_t step_dec = (v.block == Config::LAVA) ? 2 : 1;
                            if (n.block == Config::AIR ||
                                (Config::is_fluid_block(n.block) && n.block != v.block) ||
                                (n.block == v.block && n.water + step_dec < v.water)) {
                                unstable = true;
                            }
                        }
                    }

                    if (unstable) {
                        keys.push_back(cell_key(c->cx * S + x, y, c->cz * S + z));
                    }
                }
            }
        }
    }

    if (keys.empty()) return true;

    std::lock_guard<std::mutex> lock(active_mutex);
    if (active_cells.size() + keys.size() > 45000) return false;
    active_cells.insert(active_cells.end(), keys.begin(), keys.end());
    return true;
}

void FluidSimulator::simulate_water_pass() {
    if (!world) return;

    ++sim_tick_;
    const bool run_lava_this_tick = ((sim_tick_ % 3) == 0);

    std::vector<uint64_t> to_process;
    {
        std::lock_guard<std::mutex> lock(active_mutex);
        if (active_cells.empty()) return;
        to_process.swap(active_cells);
    }

    std::vector<std::pair<std::pair<int,int>, std::shared_ptr<Chunk>>> snap;
    {
        std::lock_guard<std::mutex> lock(world->chunks_mutex);
        snap.reserve(world->chunks.size());
        for (auto& kv : world->chunks) {
            snap.emplace_back(kv.first, kv.second);
        }
    }
    if (snap.empty()) return;

    std::sort(snap.begin(), snap.end(), [](const auto& a, const auto& b) {
        if (a.first.first != b.first.first) return a.first.first < b.first.first;
        return a.first.second < b.first.second;
    });

    auto snap_find = [&](int cx, int cz) -> std::shared_ptr<Chunk>* {
        auto key = std::make_pair(cx, cz);
        auto it = std::lower_bound(snap.begin(), snap.end(), key, [](const auto& a, const auto& b_key) {
            if (a.first.first != b_key.first) return a.first.first < b_key.first;
            return a.first.second < b_key.second;
        });
        if (it != snap.end() && it->first == key && it->second->is_ready) return &it->second;
        return nullptr;
    };

    std::vector<FluidEdit> edits;
    edits.reserve(512);
    std::vector<uint64_t> next_active;
    next_active.reserve(512);

    const int dirs[4][2] = { {1, 0}, {-1, 0}, {0, 1}, {0, -1} };

    const int sim_pcx_v = sim_pcx.load(std::memory_order_relaxed);
    const int sim_pcz_v = sim_pcz.load(std::memory_order_relaxed);
    const long long sim_r = sim_radius.load(std::memory_order_relaxed);
    const long long sim_r2 = sim_r * sim_r;

    auto add_neighborhood = [&](int wx, int wy, int wz) {
        next_active.push_back(cell_key(wx, wy, wz));
        for (int d = 0; d < 4; ++d) {
            next_active.push_back(cell_key(wx + dirs[d][0], wy, wz + dirs[d][1]));
        }
        if (wy > 0) next_active.push_back(cell_key(wx, wy - 1, wz));
        if (wy < Config::GRID_Y - 1) next_active.push_back(cell_key(wx, wy + 1, wz));
    };

    for (uint64_t k : to_process) {
        if (edits.size() >= 4096) { next_active.push_back(k); continue; }
        int wx, wy, wz;
        cell_decode(k, wx, wy, wz);
        if (wy <= 0 || wy >= Config::GRID_Y) continue;

        int ccx = std::floor((float)wx / Config::CHUNK_SIZE);
        int ccz = std::floor((float)wz / Config::CHUNK_SIZE);
        {
            long long ddx = (long long)ccx - sim_pcx_v;
            long long ddz = (long long)ccz - sim_pcz_v;
            if (ddx * ddx + ddz * ddz > sim_r2) continue;
        }
        std::shared_ptr<Chunk>* found = snap_find(ccx, ccz);
        if (!found) {
            next_active.push_back(k);
            continue;
        }
        Chunk* c = found->get();
        int lx = wx - ccx * Config::CHUNK_SIZE;
        int lz = wz - ccz * Config::CHUNK_SIZE;

        uint8_t cell_block = c->get_block(lx, wy, lz);
        if (!Config::is_fluid_block(cell_block)) continue;
        uint8_t L = c->get_water_level(lx, wy, lz);
        if (L == 0) continue;

        const bool is_lava = (cell_block == Config::LAVA);
        if (is_lava && !run_lava_this_tick) {
            next_active.push_back(k);
            continue;
        }
        const FluidType ftype = is_lava ? FluidType::LAVA : FluidType::WATER;
        const uint8_t decay = is_lava ? 2 : 1;

        auto read_block = [&](int wx2, int wy2, int wz2) -> uint8_t {
            if (wy2 < 0 || wy2 >= Config::GRID_Y) return Config::AIR;
            int ncx = static_cast<int>(std::floor(static_cast<float>(wx2) / Config::CHUNK_SIZE));
            int ncz = static_cast<int>(std::floor(static_cast<float>(wz2) / Config::CHUNK_SIZE));
            Chunk* target = c;
            if (ncx != ccx || ncz != ccz) {
                std::shared_ptr<Chunk>* nb = snap_find(ncx, ncz);
                target = nb ? nb->get() : nullptr;
            }
            if (!target) return Config::STONE;
            int tl = wx2 - ncx * Config::CHUNK_SIZE;
            int tlz = wz2 - ncz * Config::CHUNK_SIZE;
            return target->get_block(tl, wy2, tlz);
        };

        auto read_same_level = [&](int wx2, int wy2, int wz2) -> uint8_t {
            if (wy2 < 0 || wy2 >= Config::GRID_Y) return 0;
            int ncx = static_cast<int>(std::floor(static_cast<float>(wx2) / Config::CHUNK_SIZE));
            int ncz = static_cast<int>(std::floor(static_cast<float>(wz2) / Config::CHUNK_SIZE));
            Chunk* target = c;
            if (ncx != ccx || ncz != ccz) {
                std::shared_ptr<Chunk>* nb = snap_find(ncx, ncz);
                target = nb ? nb->get() : nullptr;
            }
            if (!target) return 0;
            int tl = wx2 - ncx * Config::CHUNK_SIZE;
            int tlz = wz2 - ncz * Config::CHUNK_SIZE;
            if (target->get_block(tl, wy2, tlz) != cell_block) return 0;
            return target->get_water_level(tl, wy2, tlz);
        };

        auto read_raw_level = [&](int wx2, int wy2, int wz2) -> uint8_t {
            if (wy2 < 0 || wy2 >= Config::GRID_Y) return 0;
            int ncx = static_cast<int>(std::floor(static_cast<float>(wx2) / Config::CHUNK_SIZE));
            int ncz = static_cast<int>(std::floor(static_cast<float>(wz2) / Config::CHUNK_SIZE));
            Chunk* target = c;
            if (ncx != ccx || ncz != ccz) {
                std::shared_ptr<Chunk>* nb = snap_find(ncx, ncz);
                target = nb ? nb->get() : nullptr;
            }
            if (!target) return 0;
            int tl = wx2 - ncx * Config::CHUNK_SIZE;
            int tlz = wz2 - ncz * Config::CHUNK_SIZE;
            return target->get_water_level(tl, wy2, tlz);
        };

        // Reaccion inmediata agua <-> lava: convierte en Piedra (si lava es fuente) o Adoquin
        const uint8_t other_fluid = is_lava ? Config::WATER : Config::LAVA;
        bool solidified_self = false;
        if (!is_lava) {
            if (wy > 0 && read_block(wx, wy - 1, wz) == Config::LAVA) {
                uint8_t lav_l = read_raw_level(wx, wy - 1, wz);
                edits.push_back({wx, wy - 1, wz, 0, FluidType::NONE, (lav_l >= 8) ? Config::STONE : Config::COBBLESTONE});
                add_neighborhood(wx, wy - 1, wz);
            }
            for (int d = 0; d < 4; ++d) {
                int nwx = wx + dirs[d][0];
                int nwz = wz + dirs[d][1];
                if (read_block(nwx, wy, nwz) == Config::LAVA) {
                    uint8_t lav_l = read_raw_level(nwx, wy, nwz);
                    edits.push_back({nwx, wy, nwz, 0, FluidType::NONE, (lav_l >= 8) ? Config::STONE : Config::COBBLESTONE});
                    add_neighborhood(nwx, wy, nwz);
                }
            }
        } else {
            // Si hay agua encima de lava fuente/flujo -> solidifica esta celda de lava
            if (wy < Config::GRID_Y - 1 && read_block(wx, wy + 1, wz) == Config::WATER) {
                edits.push_back({wx, wy, wz, 0, FluidType::NONE, (L >= 8) ? Config::STONE : Config::COBBLESTONE});
                add_neighborhood(wx, wy, wz);
                solidified_self = true;
            }
        }
        if (solidified_self) continue;

        bool is_source = (L == 8);
        uint8_t expected = 0;

        if (is_source) {
            expected = 8;
        } else {
            // Solo el agua puede regenerar fuentes infinitas (lava no)
            int source_count = 0;
            if (!is_lava) {
                for (int d = 0; d < 4; ++d) {
                    if (read_same_level(wx + dirs[d][0], wy, wz + dirs[d][1]) == 8) source_count++;
                }
            }

            bool has_solid_below = false;
            if (wy > 0) {
                uint8_t below = read_block(wx, wy - 1, wz);
                if (below != Config::AIR && below != cell_block) has_solid_below = true;
            } else {
                has_solid_below = true;
            }

            if (!is_lava && source_count >= 2 && has_solid_below) {
                expected = 8;
            } else {
                uint8_t above = read_same_level(wx, wy + 1, wz);
                if (above > 0) {
                    expected = 7;
                } else {
                    uint8_t max_parent = 0;
                    for (int d = 0; d < 4; ++d) {
                        uint8_t nL = read_same_level(wx + dirs[d][0], wy, wz + dirs[d][1]);
                        if (nL > L || L == 0) {
                            if (nL > max_parent) max_parent = nL;
                        }
                    }
                    if (max_parent == 8) expected = is_lava ? 6 : 7;
                    else if (max_parent > decay) expected = static_cast<uint8_t>(max_parent - decay);
                    else expected = 0;
                }
            }
        }

        if (L != expected) {
            edits.push_back({wx, wy, wz, expected, ftype, Config::AIR});
            add_neighborhood(wx, wy, wz);
        }

        if (expected > 0) {
            uint8_t below_blk = (wy > 0) ? read_block(wx, wy - 1, wz) : Config::STONE;
            if (wy > 0 && (below_blk == Config::AIR || below_blk == cell_block || below_blk == other_fluid)) {
                if (below_blk == other_fluid) {
                    edits.push_back({wx, wy - 1, wz, 0, FluidType::NONE, Config::STONE});
                    add_neighborhood(wx, wy - 1, wz);
                } else {
                    uint8_t below = read_same_level(wx, wy - 1, wz);
                    if (below != 7 && below != 8) {
                        edits.push_back({wx, wy - 1, wz, 7, ftype, Config::AIR});
                        add_neighborhood(wx, wy - 1, wz);
                    }
                }
            } else if (expected > decay || (!is_lava && expected > 1)) {
                uint8_t next_lvl = (expected == 8 && is_lava) ? 6 : static_cast<uint8_t>(expected - decay);
                if (next_lvl > 0) {
                    for (int d = 0; d < 4; ++d) {
                        int nwx = wx + dirs[d][0];
                        int nwz = wz + dirs[d][1];
                        uint8_t nb = read_block(nwx, wy, nwz);
                        if (nb == other_fluid) {
                            if (is_lava) {
                                edits.push_back({nwx, wy, nwz, 0, FluidType::NONE, Config::COBBLESTONE});
                                add_neighborhood(nwx, wy, nwz);
                            } else {
                                uint8_t nl_raw = read_raw_level(nwx, wy, nwz);
                                edits.push_back({nwx, wy, nwz, 0, FluidType::NONE, (nl_raw >= 8) ? Config::STONE : Config::COBBLESTONE});
                                add_neighborhood(nwx, wy, nwz);
                            }
                        } else if (nb == Config::AIR || nb == cell_block) {
                            uint8_t nl = read_same_level(nwx, wy, nwz);
                            if (nl < next_lvl) {
                                edits.push_back({nwx, wy, nwz, next_lvl, ftype, Config::AIR});
                                add_neighborhood(nwx, wy, nwz);
                            }
                        }
                    }
                }
            }
        }
    }

    for (const auto& e : edits) {
        apply_fluid_edit(snap, e);
    }

    {
        std::lock_guard<std::mutex> lock(active_mutex);
        std::sort(next_active.begin(), next_active.end());
        next_active.erase(std::unique(next_active.begin(), next_active.end()), next_active.end());
        for (uint64_t k : next_active) {
            if (active_cells.size() < 50000) active_cells.push_back(k);
        }
    }
}

void FluidSimulator::apply_fluid_edit(const std::vector<std::pair<std::pair<int,int>, std::shared_ptr<Chunk>>>& snap, const FluidEdit& e) {
    if (e.y < 0 || e.y >= Config::GRID_Y) return;
    int cx = std::floor((float)e.x / Config::CHUNK_SIZE);
    int cz = std::floor((float)e.z / Config::CHUNK_SIZE);
    int lx = e.x - cx * Config::CHUNK_SIZE;
    int lz = e.z - cz * Config::CHUNK_SIZE;

    uint8_t fluid_blk = (e.type == FluidType::LAVA) ? Config::LAVA : Config::WATER;

    auto apply = [&](int ccx, int ccz, int llx, int llz) {
        auto key = std::make_pair(ccx, ccz);
        auto it = std::lower_bound(snap.begin(), snap.end(), key, [](const auto& a, const auto& b_key) {
            if (a.first.first != b_key.first) return a.first.first < b_key.first;
            return a.first.second < b_key.second;
        });
        if (it != snap.end() && it->first == key && it->second->is_ready) {
            if (e.solid_block != Config::AIR) {
                it->second->set_block(llx, e.y, llz, e.solid_block);
            } else {
                it->second->set_fluid_node(llx, e.y, llz, e.level, fluid_blk);
            }
        }
    };

    auto mark_neighbor_dirty = [&](int ccx, int ccz) {
        auto key = std::make_pair(ccx, ccz);
        auto it = std::lower_bound(snap.begin(), snap.end(), key, [](const auto& a, const auto& b_key) {
            if (a.first.first != b_key.first) return a.first.first < b_key.first;
            return a.first.second < b_key.second;
        });
        if (it != snap.end() && it->first == key && it->second->is_ready) {
            int sub_y = std::clamp(e.y / Config::SUBCHUNK_SIZE, 0, Config::NUM_SUBCHUNKS - 1);
            uint8_t sub_mask = (1 << sub_y);
            if (sub_y > 0) sub_mask |= (1 << (sub_y - 1));
            if (sub_y < Config::NUM_SUBCHUNKS - 1) sub_mask |= (1 << (sub_y + 1));
            it->second->dirty_subchunks_mask.fetch_or(sub_mask);
            if (e.solid_block != Config::AIR || e.type == FluidType::LAVA) {
                it->second->water_only_rebuild = false;
            } else if (!it->second->is_dirty.load()) {
                it->second->water_only_rebuild = true;
            }
            it->second->is_dirty = true;
        }
    };

    apply(cx, cz, lx, lz);
    if (lx == 0) apply(cx - 1, cz, Config::CHUNK_SIZE, lz);
    if (lz == 0) apply(cx, cz - 1, lx, Config::CHUNK_SIZE);
    if (lx == 0 && lz == 0) apply(cx - 1, cz - 1, Config::CHUNK_SIZE, Config::CHUNK_SIZE);

    if (lx <= 1) mark_neighbor_dirty(cx - 1, cz);
    if (lx >= Config::CHUNK_SIZE - 1) mark_neighbor_dirty(cx + 1, cz);
    if (lz <= 1) mark_neighbor_dirty(cx, cz - 1);
    if (lz >= Config::CHUNK_SIZE - 1) mark_neighbor_dirty(cx, cz + 1);
}
