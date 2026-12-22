#pragma once
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>
#include "core/Config.hpp"
#include "generation/Biome.hpp"

struct ChestData;

struct TerrainColumnSample {
    BiomeConfig biome{};
    float base_h = 40.0f;
    float river_w = 0.0f;
    bool is_alpine = false;
};

enum class StructurePlacementType : uint8_t {
    Surface = 0,
    Underground = 1
};

struct StructureCell {
    bool keep = true;
    uint8_t block = Config::AIR;
    uint8_t rot = 0;
    uint8_t flags = 0;
    float density = 1.0f;
    float chance = 1.0f;
    uint8_t fallback_block = Config::AIR;
    std::string loot_table;
};

struct StructureBlueprint {
    std::string id;
    std::string name;
    StructurePlacementType placement = StructurePlacementType::Surface;
    uint32_t biome_mask = 0xFFu;
    int weight = 10;
    int min_y = 40;
    int max_y = 105;
    int max_slope = 5;
    int blend_radius = 4;
    uint8_t foundation_block = Config::COBBLESTONE;
    int foundation_depth = 6;
    int clear_above = 6;
    int y_offset = -1;
    bool allow_rotate = true;
    int size_x = 0;
    int size_y = 0;
    int size_z = 0;
    std::vector<StructureCell> cells;

    const StructureCell& at(int x, int y, int z) const {
        return cells[(static_cast<size_t>(y) * static_cast<size_t>(size_z) + static_cast<size_t>(z)) * static_cast<size_t>(size_x) + static_cast<size_t>(x)];
    }
};

struct LootEntry {
    enum class Kind : uint8_t { Block = 0, Item = 1, Tool = 2 };
    Kind kind = Kind::Block;
    uint8_t id = 0;
    Config::ToolType tool_type = Config::TOOL_PICKAXE;
    Config::ToolTier tool_tier = Config::TIER_WOOD;
    int min_count = 1;
    int max_count = 1;
    int weight = 10;
};

struct LootTable {
    int min_rolls = 4;
    int max_rolls = 7;
    std::vector<LootEntry> entries;
};

struct StructurePlacement {
    const StructureBlueprint* bp = nullptr;
    int origin_x = 0;
    int origin_y = 0;
    int ground_y = 0;
    int origin_z = 0;
    int size_x = 0;
    int size_y = 0;
    int size_z = 0;
    uint8_t rot = 0;
    uint32_t seed = 0;
    int min_x = 0;
    int max_x = 0;
    int min_z = 0;
    int max_z = 0;
};

class StructureSystem {
public:
    static constexpr int ALPINE_LAKE_Y = 70;
    static constexpr int SURFACE_REGION_CHUNKS = 10;
    static constexpr int UNDERGROUND_REGION_CHUNKS = 8;

    static StructureSystem& get();

    // Carga loot_tables.json y todos los blueprints *.json ordenados por nombre.
    bool load_all(const std::string& dir = "assets/data/structures");
    bool is_loaded() const { return loaded_; }

    const std::vector<StructureBlueprint>& blueprints() const { return blueprints_; }
    const std::unordered_map<std::string, LootTable>& loot_tables() const { return loot_tables_; }
    const StructureBlueprint* find_blueprint(const std::string& id) const;

    // Formula de terreno compartida 1:1 con Chunk::generate_thread()
    static TerrainColumnSample sample_terrain_column(double wx, double wz, int seed_offset);

    // Devuelve todas las estructuras cuyo AABB expandido por (blend_radius + pad_blocks) intersecta el chunk (cx, cz).
    std::vector<StructurePlacement> query_chunk_placements(int cx, int cz, int world_seed, int pad_blocks = 0) const;

    // Fase A: terraforming suave de densidades para Marching Cubes (superficie y bóvedas subterráneas).
    void terraform_column(
        int wx, int wz,
        const std::vector<StructurePlacement>& placements,
        float* col_densities,
        bool* col_cave_air,
        int& out_top_y,
        bool& out_has_solid,
        bool& out_top_caved
    ) const;

    // Versión ligera para columnas exteriores (ext_top/ext_has_solid) sin guardar vector completo Y.
    void terraform_ext_top(
        int wx, int wz,
        const std::vector<StructurePlacement>& placements,
        float base_h,
        int seed_offset,
        int& io_top_y,
        bool& io_has_solid,
        bool& io_top_caved
    ) const;

    // Fase B: evita árboles, cactus, rocas y troncos caídos sobre estructuras de superficie.
    bool is_tree_or_decor_blocked(int wx, int wz, const std::vector<StructurePlacement>& placements) const;

    // Fase C: estampa los bloques de cada estructura sobre el chunk (incluyendo fronteras compartidas lx=16 / lz=16).
    void stamp_chunk(
        int cx, int cz,
        const std::vector<StructurePlacement>& placements,
        std::vector<Config::VoxelData>& voxels
    ) const;

    // Llena un cofre con botín determinista lazy la primera vez que el jugador lo abre o lo rompe.
    bool populate_chest_loot(int wx, int wy, int wz, int world_seed, ChestData& out_chest) const;

    // Busca la estructura más cercana (para /locate y verificaciones CLI).
    bool find_nearest_structure(
        int wx, int wz, int world_seed,
        const std::string& filter_id,
        StructurePlacement& out_placement,
        int max_radius_regions = 8
    ) const;

    // Devuelve una ubicación candidata determinista de cofre dentro de una estructura (útil para tests).
    bool find_chest_world_pos(const StructurePlacement& p, int& out_wx, int& out_wy, int& out_wz, std::string& out_loot) const;

private:
    StructureSystem() = default;

    std::vector<StructureBlueprint> blueprints_;
    std::unordered_map<std::string, LootTable> loot_tables_;
    bool loaded_ = false;

    bool evaluate_region(
        int rx, int rz,
        StructurePlacementType layer,
        int world_seed,
        StructurePlacement& out
    ) const;
};
