#pragma once
#include <raylib.h>
#include <vector>
#include <array>
#include <atomic>
#include <thread>
#include <mutex>
#include <future>
#include "core/Config.hpp"

struct PackedTerrainVertex {
    float px, py, pz;               // 12B (loc 0: 3x GL_FLOAT)
    uint16_t u1, v1;                //  4B (loc 1: 2x GL_UNSIGNED_SHORT normalized)
    uint8_t ao, sun, blk, flags;    //  4B (loc 2: 4x GL_UNSIGNED_BYTE normalized)
    uint8_t r, g, b, a;             //  4B (loc 3: 4x GL_UNSIGNED_BYTE normalized)
    uint16_t u2, v2;                //  4B (loc 5: 2x GL_UNSIGNED_SHORT normalized)
};
static_assert(sizeof(PackedTerrainVertex) == 28, "PackedTerrainVertex must be 28 bytes");

struct PackedWaterVertex {
    float px, py, pz;               // 12B (loc 0: 3x GL_FLOAT)
    uint16_t u, v;                  //  4B (loc 1: 2x GL_UNSIGNED_SHORT normalized)
    int8_t nx, ny, nz, npad;        //  4B (loc 2: 4x GL_BYTE normalized)
    uint8_t r, g, b, a;             //  4B (loc 3: 4x GL_UNSIGNED_BYTE normalized)
    uint8_t sun, blk, lpad0, lpad1; //  4B (loc 5: 4x GL_UNSIGNED_BYTE normalized)
};
static_assert(sizeof(PackedWaterVertex) == 28, "PackedWaterVertex must be 28 bytes");

struct SubChunkRange {
    int first = 0;
    int count = 0;
};

struct GpuChunkBuf {
    unsigned int vao = 0;
    unsigned int vbo = 0;
    unsigned int ebo = 0;
    int vertex_count = 0;
    int index_count = 0;
    int byte_size = 0;
    float min_y = 0.0f;
    float max_y = 128.0f;
    uint8_t occupied_mask = 0;
    std::array<SubChunkRange, Config::NUM_SUBCHUNKS> sub_ranges{};
};

template <typename VertT>
struct StagedGpuMesh {
    std::vector<VertT> verts;
    std::vector<uint16_t> indices;
    float min_y = 0.0f;
    float max_y = 0.0f;
    std::array<SubChunkRange, Config::NUM_SUBCHUNKS> sub_ranges{};
};

struct PlantHitbox {
    Vector3 base;
    float half_w;
    float height;
    uint8_t plant_id;
    int16_t vx, vy, vz;
    bool is_placed;
};

struct SubChunk {
    // Mallas CPU compactadas (solo vertices + indices) usadas unicamente por Raycast
    Mesh solid_mesh = { 0 };
    Mesh build_mesh = { 0 };
    Mesh trans_mesh = { 0 };

    Mesh next_solid_mesh = { 0 };
    Mesh next_build_mesh = { 0 };
    Mesh next_trans_mesh = { 0 };

    std::vector<PlantHitbox> p_hitboxes;
    std::vector<PlantHitbox> next_plant_hitboxes;
    std::vector<PlantHitbox> plant_hitboxes;

    std::vector<Vector3> s_vertices, s_normals;
    std::vector<Vector2> s_uvs, s_uvs2;
    std::vector<Color> s_colors;

    std::vector<Vector3> b_vertices, b_normals;
    std::vector<Vector2> b_uvs, b_uvs2;
    std::vector<Color> b_colors;

    std::vector<Vector3> w_vertices, w_normals;
    std::vector<Vector2> w_uvs;
    std::vector<Vector4> w_uvs2;
    std::vector<Color> w_colors;
    std::vector<uint8_t> w_fluid_type; // 0 = agua, 1 = lava

    std::vector<Vector3> p_vertices, p_normals;
    std::vector<Vector2> p_uvs;
    std::vector<Color> p_colors;
    
    std::vector<Vector3> t_vertices, t_normals;
    std::vector<Vector2> t_uvs, t_uvs2;
    std::vector<Color> t_colors;

    // Cache empaquetado por sub-chunk (se llena solo en chunks editados)
    std::vector<PackedTerrainVertex> cached_solid;
    std::vector<PackedTerrainVertex> cached_plants;
    std::vector<PackedTerrainVertex> cached_trans;
    std::vector<PackedWaterVertex> cached_water;
};

class Chunk : public std::enable_shared_from_this<Chunk> {
public:
    int cx, cz;
    std::atomic<bool> is_ready{false};
    std::atomic<bool> is_dirty{false};
    std::atomic<bool> needs_save{false};
    std::atomic<bool> needs_upload{false};
    std::atomic<int> current_lod{1};
    std::atomic<int> rebuild_mode{0};
    std::atomic<bool> rebuild_running{false};
    std::atomic<bool> water_only_rebuild{false};
    std::atomic<bool> fluid_scanned{false}; // true cuando su agua ya fue registrada en el simulador de fluidos
    std::atomic<bool> farm_scanned{false};  // true cuando su tierra arada/trigo ya fue registrada en el simulador de granja
    std::atomic<int> pending_upload_mask{0};
    std::atomic<uint8_t> dirty_subchunks_mask{0xFF};
    std::atomic<uint8_t> pending_subchunks_upload_mask{0xFF};
    std::atomic<uint8_t> solid_subchunks_mask{0};
    std::atomic<uint8_t> trans_subchunks_mask{0};
    std::atomic<uint8_t> water_subchunks_mask{0};
    // Grafo de visibilidad entre las 6 caras (0=-X, 1=+X, 2=-Y, 3=+Y, 4=-Z, 5=+Z) por sub-chunk.
    // Bits 0..14 representan pares (f1, f2); 0xFFFF = todo visible (aun sin calcular o totalmente abierto).
    std::array<std::atomic<uint16_t>, Config::NUM_SUBCHUNKS> subchunk_vis_graph;
    std::atomic<bool> generating{false};
    std::atomic<bool> cancelled{false};
    std::atomic<bool> urgent_upload{false};
    
    std::mutex chunk_mutex;
    std::mutex rebuild_mutex;
    std::mutex mesh_mutex;

    std::vector<Config::VoxelData> voxels;
    std::vector<uint8_t> light_grid;

    std::array<SubChunk, Config::NUM_SUBCHUNKS> subchunks;

    GpuChunkBuf gpu_solid;
    GpuChunkBuf gpu_plants;
    GpuChunkBuf gpu_trans;
    GpuChunkBuf gpu_water;

    StagedGpuMesh<PackedTerrainVertex> next_gpu_solid;
    StagedGpuMesh<PackedTerrainVertex> next_gpu_plants;
    StagedGpuMesh<PackedTerrainVertex> next_gpu_trans;
    StagedGpuMesh<PackedWaterVertex> next_gpu_water;

    std::atomic<float> all_min_y{0.0f};
    std::atomic<float> all_max_y{static_cast<float>(Config::GRID_Y)};
    static inline std::atomic<int64_t> total_gpu_mesh_bytes{0};

    Chunk(int x, int z);
    ~Chunk();

    static void flush_gl_delete_queue(int max_meshes = 0);

    void start_generation();
    void update_logic(int& upload_budget);
    bool upload_meshes(int& subchunk_budget);

    inline int get_idx(int x, int y, int z) const {
        return y * (Config::CHUNK_SIZE + 1) * (Config::CHUNK_SIZE + 1) + z * (Config::CHUNK_SIZE + 1) + x;
    }

    inline uint8_t get_block(int x, int y, int z) const {
        if (x < 0 || x > Config::CHUNK_SIZE || y < 0 || y >= Config::GRID_Y || z < 0 || z > Config::CHUNK_SIZE) return Config::AIR;
        return voxels[get_idx(x, y, z)].block;
    }

    inline float get_density(int x, int y, int z) const {
        if (x < 0 || x > Config::CHUNK_SIZE || y < 0 || y >= Config::GRID_Y || z < 0 || z > Config::CHUNK_SIZE) return -1.0f;
        return voxels[get_idx(x, y, z)].density;
    }

    inline uint8_t get_water_level(int x, int y, int z) const {
        if (x < 0 || x > Config::CHUNK_SIZE || y < 0 || y >= Config::GRID_Y || z < 0 || z > Config::CHUNK_SIZE) return 0;
        return voxels[get_idx(x, y, z)].water;
    }

    inline uint8_t get_light(int x, int y, int z) const {
        if (x < 0 || x > Config::CHUNK_SIZE || y < 0 || y >= Config::GRID_Y || z < 0 || z > Config::CHUNK_SIZE) return 0;
        if (light_grid.empty()) return 0;
        int idx = get_idx(x, y, z);
        if (idx < 0 || idx >= (int)light_grid.size()) return 0;
        return light_grid[idx];
    }

    void set_block(int x, int y, int z, uint8_t type, uint8_t rotation = 0);
    // Edita solo la densidad (escultura suave del martillo). Devuelve true si el bloque pasó de solido a aire.
    bool set_density(int x, int y, int z, float density, uint8_t new_solid_block);
    uint8_t get_rotation(int x, int y, int z);
    void set_water_node(int x, int y, int z, uint8_t level, bool mark_save = true);
    void set_fluid_node(int x, int y, int z, uint8_t level, uint8_t fluid_block, bool mark_save = true);
    void rebuild_mesh(bool water_only = false, uint8_t sub_mask = 0);
    void save_to_disk();

    size_t cached_solid_vertex_count() const {
        size_t total = 0;
        for (const auto& sc : subchunks) total += sc.cached_solid.size();
        return total;
    }

private:
    std::future<void> gen_future;
    bool has_terrain_cache = false;
    bool has_water_cache = false;

    struct PendingEdit {
        int x, y, z;
        uint8_t type;
        uint8_t rotation;
    };
    std::vector<PendingEdit> pending_edits;

    static inline std::mutex gl_queue_mutex;
    static inline std::vector<GpuChunkBuf> gl_delete_queue;

    void generate_thread();
    void rebuild_thread();
    void compute_subchunk_visibility(const Config::VoxelData* voxels_ptr, uint8_t sub_mask = 0xFF);
    void build_mesh_data(const Config::VoxelData* voxels_ptr, int lod, uint8_t& sub_mask);
    void build_construction_mesh(const Config::VoxelData* voxels_ptr, const uint8_t* light_grid = nullptr, uint8_t sub_mask = 0xFF,
                                 const Config::VoxelData* north = nullptr, const Config::VoxelData* south = nullptr,
                                 const Config::VoxelData* west = nullptr, const Config::VoxelData* east = nullptr,
                                 const Color* grass_tint_cache = nullptr, const Color* foliage_tint_cache = nullptr);
    void build_water_mesh(const Config::VoxelData* voxels_ptr, int lod = 1, uint8_t sub_mask = 0xFF,
                          const uint8_t* light_grid_ptr = nullptr, const std::shared_ptr<Chunk> (*nb_in)[3] = nullptr);
    void pack_meshes(int mask, uint8_t sub_mask = 0xFF, bool cache_subchunks = false);
};
