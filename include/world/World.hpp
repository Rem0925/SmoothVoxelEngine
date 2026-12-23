#pragma once
#include <unordered_map>
#include <unordered_set>
#include "core/sqlite3.h"
#include <mutex>
#include <atomic>
#include <thread>
#include <memory>
#include "world/Chunk.hpp"
#include "core/ThreadPool.hpp"

extern ThreadPool global_thread_pool;
extern class World* g_world;

struct pair_hash {
    template <class T1, class T2>
    std::size_t operator () (const std::pair<T1,T2> &p) const {
        std::size_t h1 = std::hash<T1>{}(p.first);
        std::size_t h2 = std::hash<T2>{}(p.second);
        return h1 ^ (h2 + 0x9e3779b9 + (h1 << 6) + (h1 >> 2));
    }
};

struct HammerArea {
    int min_dx, max_dx;
    int min_dz, max_dz;
    int max_h;
};

HammerArea get_hammer_area(int tier, Vector3 hit, int bx, int bz);

// Pincel de densidad del martillo (Modo 1). Suaviza (promedio 3x3x3) y rebaja las elevaciones por encima del
// piso de referencia. Opera sobre una rejilla local [y][z][x]; el rango [lx0..lx1]x[ly0..ly1]x[lz0..lz1]
// es la zona editada y ly0 corresponde al piso de referencia (dy = 0). Se usa tanto en la vista previa como en la edicion real.
void hammer_density_brush(const std::vector<float>& before, std::vector<float>& after,
                          int size_x, int size_y, int size_z,
                          int lx0, int lx1, int lz0, int lz1, int ly0, int ly1);

#include "world/FluidSimulation.hpp"

class World {
public:
    std::mutex chunks_mutex;
    Material mat_solid;
    Material mat_plants;
    Material mat_water;
    Material mat_water_depth = { 0 };
    FluidSimulator fluid_sim;
    // Se incrementa con cada edicion explicita del mundo (minar/colocar/esculpir).
    std::atomic<uint64_t> edit_serial{0};
    
    World(Material solid, Material plants, Material water);
    ~World();

    void update(Vector3 player_pos);
    void draw(Camera3D camera, bool cam_underwater = false, bool spectator_mode = false,
              float aspect_override = 0.0f);
    void save_all();
    void stop_simulation();

    uint8_t get_block(int wx, int wy, int wz);
    uint8_t get_water_level(int wx, int wy, int wz);
    uint8_t get_rotation(int wx, int wy, int wz);
    uint8_t get_light(int wx, int wy, int wz);
    float get_density(int wx, int wy, int wz) const;
    float sample_density_trilinear(float x, float y, float z) const;
    void query_water_state(Vector3 eye_pos, float feet_y, bool& out_feet_in_water, bool& out_body_in_water, bool& out_head_underwater);
    void query_lava_state(Vector3 eye_pos, float feet_y, bool& out_in_lava, bool& out_head_in_lava);
    void set_block(int wx, int wy, int wz, uint8_t type, uint8_t rotation = 0);
    void tick_leaf_decay(float dt, Vector3 player_pos, class ItemDropManager& item_drops, std::vector<Vector3>* out_leaf_particles = nullptr);
    bool has_water_near_farmland(int wx, int wy, int wz);
    void register_farm_cell(int wx, int wy, int wz);
    void tick_farming(float dt, Vector3 player_pos, bool is_raining, class ItemDropManager& item_drops);
    int flatten_terrain(int wx, int wy, int wz, const HammerArea& area, int tool_tier, class ItemDropManager* item_drops = nullptr);
    int smooth_terrain_density(int wx, int wy, int wz, const HammerArea& area, int tool_tier, class ItemDropManager* item_drops = nullptr);
    bool set_density(int wx, int wy, int wz, float density, uint8_t new_solid_block);
    float get_hammer_mining_hardness(int wx, int wy, int wz, const HammerArea& area, int tool_tier);
    void invalidate_all_meshes();
    float get_spawn_surface_y(float x, float z);
    
    Chunk* get_chunk(int cx, int cz);
    void insert_chunk_for_test(int cx, int cz, std::shared_ptr<Chunk> ch) {
        std::lock_guard<std::mutex> lock(chunks_mutex);
        chunks[std::make_pair(cx, cz)] = std::move(ch);
    }
    std::shared_ptr<Chunk> get_chunk_shared(int cx, int cz) {
        std::lock_guard<std::mutex> lock(chunks_mutex);
        auto key = std::make_pair(cx, cz);
        if (chunks.find(key) != chunks.end()) {
            return chunks[key];
        }
        return nullptr;
    }
    void get_neighbors_3x3(int cx, int cz, std::shared_ptr<Chunk> out[3][3]);

    const auto& get_chunks() const { return chunks; }
    size_t chunk_count() const { return chunks.size(); }
    void activate(int wx, int wy, int wz) { fluid_sim.activate(wx, wy, wz); }

    int last_visible_chunks = 0;
    int last_draw_calls = 0;
    int last_visible_subchunks = 0;
    int last_culled_subchunks = 0;

private:
    friend class Chunk;
    friend class FluidSimulator;
    std::unordered_map<std::pair<int, int>, std::shared_ptr<Chunk>, pair_hash> chunks;
    int upload_budget = 6;
    int last_pcx_ = 999999;
    int last_pcz_ = 999999;
    int last_load_radius_ = -1;
    double last_discovery_time_ = -10.0;

    struct LeafDecayEntry {
        int x, y, z;
        float timer;
    };
    std::vector<LeafDecayEntry> leaf_decay_queue_;
    std::unordered_set<uint64_t> leaf_decay_set_;

    struct FarmCell {
        int x, y, z;
        float timer;
    };
    std::vector<FarmCell> active_farm_cells_;
    std::unordered_set<uint64_t> active_farm_set_;
    float farm_tick_accum_ = 0.0f;

    struct VisChunk {
        Chunk* c;
        float dist_sq;
        float dx_abs;
        float dz_abs;
        float x0, x1, z0, z1;
        int gx, gz;
        uint8_t sub_mask;
    };
    struct BfsNode {
        int16_t gx, gz;
        uint8_t sy;
        uint8_t entry_face;     // 255 = raiz
        uint8_t horiz_dir_mask; // bit0=-X, bit1=+X, bit2=-Z, bit3=+Z
    };
    struct WaterDrawItem {
        Chunk* c;
        uint8_t sub_mask;
    };

    // Buffers reutilizables para evitar asignaciones heap en cada frame
    std::vector<std::shared_ptr<Chunk>> update_dirty_list_;
    std::vector<std::shared_ptr<Chunk>> update_upload_candidates_;
    std::vector<std::shared_ptr<Chunk>> update_fluid_scan_list_;

    std::vector<std::shared_ptr<Chunk>> draw_snapshot_refs_;
    std::vector<Chunk*> draw_grid_chunks_;
    std::vector<VisChunk> draw_visible_;
    std::vector<uint8_t> draw_vis_sub_mask_;
    std::vector<uint8_t> draw_entered_faces_;
    std::vector<BfsNode> draw_bfs_queue_;
    std::vector<WaterDrawItem> draw_water_chunks_;

    bool has_log_support(int wx, int wy, int wz, int max_dist = 7);
    void schedule_leaf_decay(int wx, int wy, int wz, float min_delay, float max_delay);
    void schedule_leaf_decay_around(int wx, int wy, int wz, int radius);
};
