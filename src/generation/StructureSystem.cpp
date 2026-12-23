#include "generation/StructureSystem.hpp"
#include "generation/Noise.hpp"
#include "core/json.hpp"
#include "ui/UI.hpp"
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace {

inline uint32_t hash_u32(uint32_t x) {
    x ^= x >> 16;
    x *= 0x7feb352dU;
    x ^= x >> 15;
    x *= 0x846ca68bU;
    x ^= x >> 16;
    return x;
}

inline uint32_t hash_coords(int a, int b, int c, uint32_t seed) {
    uint32_t h = seed ^ (static_cast<uint32_t>(a) * 374761393U)
                      ^ (static_cast<uint32_t>(b) * 668265263U)
                      ^ (static_cast<uint32_t>(c) * 2246822519U);
    return hash_u32(h);
}

inline float smoothstep01(float e0, float e1, float x) {
    float t = std::clamp((x - e0) / std::max(1e-5f, e1 - e0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

inline int vox_idx(int lx, int ly, int lz) {
    constexpr int stride = Config::CHUNK_SIZE + 1;
    return (ly * stride + lz) * stride + lx;
}

inline int floor_div(int a, int b) {
    int q = a / b;
    int r = a % b;
    if (r != 0 && ((r < 0) != (b < 0))) --q;
    return q;
}

inline void rotate_xz(int x, int z, int sx, int sz, uint8_t rot, int& rx, int& rz) {
    switch (rot & 3u) {
        case 0: rx = x; rz = z; break;
        case 1: rx = sz - 1 - z; rz = x; break;
        case 2: rx = sx - 1 - x; rz = sz - 1 - z; break;
        default: rx = z; rz = sx - 1 - x; break;
    }
}

inline void rotated_size(int sx, int sz, uint8_t rot, int& out_sx, int& out_sz) {
    if ((rot & 1u) != 0u) { out_sx = sz; out_sz = sx; }
    else { out_sx = sx; out_sz = sz; }
}

bool parse_block_name(const std::string& name, uint8_t& out_block, uint8_t& out_flags) {
    out_flags = 0;
    if (name == "air") { out_block = Config::AIR; return true; }
    if (name == "grass") { out_block = Config::GRASS; return true; }
    if (name == "stone") { out_block = Config::STONE; return true; }
    if (name == "dirt") { out_block = Config::DIRT; return true; }
    if (name == "cobblestone") { out_block = Config::COBBLESTONE; return true; }
    if (name == "stone_brick") { out_block = Config::STONE_BRICK; return true; }
    if (name == "mossy_stone_brick" || name == "mossy_stone_bricks") { out_block = Config::MOSSY_STONE_BRICK; return true; }
    if (name == "cracked_stone_brick" || name == "cracked_stone_bricks") { out_block = Config::CRACKED_STONE_BRICK; return true; }
    if (name == "chiseled_stone_brick" || name == "chiseled_stone_bricks") { out_block = Config::CHISELED_STONE_BRICK; return true; }
    if (name == "sandstone") { out_block = Config::SANDSTONE; return true; }
    if (name == "sandstone_brick" || name == "sandstone_bricks") { out_block = Config::SANDSTONE_BRICK; return true; }
    if (name == "carved_sandstone") { out_block = Config::CARVED_SANDSTONE; return true; }
    if (name == "dark_basalt") { out_block = Config::DARK_BASALT; return true; }
    if (name == "oak_planks") { out_block = Config::PLANKS_CUBE; return true; }
    if (name == "birch_planks") { out_block = Config::BIRCH_PLANKS; return true; }
    if (name == "oak_log") { out_block = Config::WOOD; return true; }
    if (name == "birch_log") { out_block = Config::BIRCH_WOOD; return true; }
    if (name == "leaves") { out_block = Config::LEAVES; return true; }
    if (name == "sand") { out_block = Config::SAND; return true; }
    if (name == "gravel") { out_block = Config::GRAVEL; return true; }
    if (name == "red_clay") { out_block = Config::RED_CLAY; return true; }
    if (name == "oak_stairs") { out_block = Config::STAIRS_WOOD; return true; }
    if (name == "stone_stairs") { out_block = Config::STAIRS_STONE; return true; }
    if (name == "sandstone_stairs") { out_block = Config::STAIRS_SANDSTONE; return true; }
    if (name == "birch_stairs") { out_block = Config::STAIRS_BIRCH; return true; }
    if (name == "oak_fence") { out_block = Config::FENCE_WOOD; return true; }
    if (name == "birch_fence") { out_block = Config::FENCE_BIRCH; return true; }
    if (name == "oak_fence_gate") { out_block = Config::FENCE_GATE_WOOD; return true; }
    if (name == "birch_fence_gate") { out_block = Config::FENCE_GATE_BIRCH; return true; }
    if (name == "oak_door_bottom") { out_block = Config::DOOR_WOOD; return true; }
    if (name == "oak_door_top") { out_block = Config::DOOR_WOOD; out_flags = 0x08u; return true; }
    if (name == "birch_door_bottom") { out_block = Config::DOOR_BIRCH; return true; }
    if (name == "birch_door_top") { out_block = Config::DOOR_BIRCH; out_flags = 0x08u; return true; }
    if (name == "chest") { out_block = Config::CHEST; return true; }
    if (name == "furnace") { out_block = Config::FURNACE; return true; }
    if (name == "crafting_table") { out_block = Config::CRAFTING_TABLE; return true; }
    if (name == "glass") { out_block = Config::GLASS; return true; }
    if (name == "torch") { out_block = Config::TORCH; return true; }
    if (name == "bed_foot") { out_block = Config::BED; return true; }
    if (name == "bed_head") { out_block = Config::BED; out_flags = 0x08u; return true; }
    if (name == "water") { out_block = Config::WATER; return true; }
    if (name == "lava") { out_block = Config::LAVA; return true; }
    if (name == "coal_ore") { out_block = Config::COAL_ORE; return true; }
    if (name == "iron_ore") { out_block = Config::IRON_ORE; return true; }
    if (name == "silver_ore") { out_block = Config::SILVER_ORE; return true; }
    if (name == "gold_ore") { out_block = Config::GOLD_ORE; return true; }
    if (name == "diamond_ore") { out_block = Config::DIAMOND_ORE; return true; }
    if (name == "cactus") { out_block = Config::CACTUS; return true; }
    return false;
}

bool parse_item_name(const std::string& name, uint8_t& out_id) {
    if (name == "stick") { out_id = Config::ITEM_STICK; return true; }
    if (name == "coal") { out_id = Config::ITEM_COAL; return true; }
    if (name == "planks") { out_id = Config::ITEM_PLANKS; return true; }
    if (name == "copper_ingot") { out_id = Config::ITEM_COPPER_INGOT; return true; }
    if (name == "iron_ingot") { out_id = Config::ITEM_IRON_INGOT; return true; }
    if (name == "silver_ingot") { out_id = Config::ITEM_SILVER_INGOT; return true; }
    if (name == "gold_ingot") { out_id = Config::ITEM_GOLD_INGOT; return true; }
    if (name == "diamond_ingot" || name == "diamond") { out_id = Config::ITEM_DIAMOND_INGOT; return true; }
    if (name == "apple") { out_id = Config::ITEM_APPLE; return true; }
    if (name == "wheat_seeds") { out_id = Config::ITEM_WHEAT_SEEDS; return true; }
    if (name == "wheat") { out_id = Config::ITEM_WHEAT; return true; }
    if (name == "bread") { out_id = Config::ITEM_BREAD; return true; }
    if (name == "bone_meal") { out_id = Config::ITEM_BONE_MEAL; return true; }
    if (name == "bucket_empty") { out_id = Config::ITEM_BUCKET_EMPTY; return true; }
    if (name == "bucket_water") { out_id = Config::ITEM_BUCKET_WATER; return true; }
    if (name == "bucket_lava") { out_id = Config::ITEM_BUCKET_LAVA; return true; }
    if (name == "raw_meat") { out_id = Config::ITEM_RAW_MEAT; return true; }
    if (name == "cooked_meat") { out_id = Config::ITEM_COOKED_MEAT; return true; }
    if (name == "wool") { out_id = Config::ITEM_WOOL; return true; }
    if (name == "leather") { out_id = Config::ITEM_LEATHER; return true; }
    if (name == "slimeball") { out_id = Config::ITEM_SLIMEBALL; return true; }
    if (name == "bone") { out_id = Config::ITEM_BONE; return true; }
    if (name == "arrow") { out_id = Config::ITEM_ARROW; return true; }
    if (name == "leather_helmet") { out_id = Config::ITEM_LEATHER_HELMET; return true; }
    if (name == "leather_chestplate") { out_id = Config::ITEM_LEATHER_CHESTPLATE; return true; }
    if (name == "leather_leggings") { out_id = Config::ITEM_LEATHER_LEGGINGS; return true; }
    if (name == "leather_boots") { out_id = Config::ITEM_LEATHER_BOOTS; return true; }
    if (name == "iron_helmet") { out_id = Config::ITEM_IRON_HELMET; return true; }
    if (name == "iron_chestplate") { out_id = Config::ITEM_IRON_CHESTPLATE; return true; }
    if (name == "iron_leggings") { out_id = Config::ITEM_IRON_LEGGINGS; return true; }
    if (name == "iron_boots") { out_id = Config::ITEM_IRON_BOOTS; return true; }
    if (name == "silver_helmet") { out_id = Config::ITEM_SILVER_HELMET; return true; }
    if (name == "silver_chestplate") { out_id = Config::ITEM_SILVER_CHESTPLATE; return true; }
    if (name == "silver_leggings") { out_id = Config::ITEM_SILVER_LEGGINGS; return true; }
    if (name == "silver_boots") { out_id = Config::ITEM_SILVER_BOOTS; return true; }
    if (name == "gold_helmet") { out_id = Config::ITEM_GOLD_HELMET; return true; }
    if (name == "gold_chestplate") { out_id = Config::ITEM_GOLD_CHESTPLATE; return true; }
    if (name == "gold_leggings") { out_id = Config::ITEM_GOLD_LEGGINGS; return true; }
    if (name == "gold_boots") { out_id = Config::ITEM_GOLD_BOOTS; return true; }
    if (name == "diamond_helmet") { out_id = Config::ITEM_DIAMOND_HELMET; return true; }
    if (name == "diamond_chestplate") { out_id = Config::ITEM_DIAMOND_CHESTPLATE; return true; }
    if (name == "diamond_leggings") { out_id = Config::ITEM_DIAMOND_LEGGINGS; return true; }
    if (name == "diamond_boots") { out_id = Config::ITEM_DIAMOND_BOOTS; return true; }
    return false;
}

bool parse_tool_type(const std::string& name, Config::ToolType& out_type) {
    if (name == "pickaxe") { out_type = Config::TOOL_PICKAXE; return true; }
    if (name == "axe") { out_type = Config::TOOL_AXE; return true; }
    if (name == "shovel") { out_type = Config::TOOL_SHOVEL; return true; }
    if (name == "hammer") { out_type = Config::TOOL_HAMMER; return true; }
    if (name == "sword") { out_type = Config::TOOL_SWORD; return true; }
    if (name == "bow") { out_type = Config::TOOL_BOW; return true; }
    if (name == "hoe") { out_type = Config::TOOL_HOE; return true; }
    return false;
}

bool parse_tool_tier(const std::string& name, Config::ToolTier& out_tier) {
    if (name == "wood") { out_tier = Config::TIER_WOOD; return true; }
    if (name == "stone") { out_tier = Config::TIER_STONE; return true; }
    if (name == "iron") { out_tier = Config::TIER_IRON; return true; }
    if (name == "silver") { out_tier = Config::TIER_SILVER; return true; }
    if (name == "gold") { out_tier = Config::TIER_GOLD; return true; }
    if (name == "diamond") { out_tier = Config::TIER_DIAMOND; return true; }
    return false;
}

uint32_t parse_biome_mask(const json& arr) {
    if (!arr.is_array() || arr.empty()) return 0xFFu;
    uint32_t mask = 0;
    for (const auto& el : arr) {
        if (!el.is_string()) continue;
        std::string b = el.get<std::string>();
        if (b == "all" || b == "land") {
            mask |= (b == "all") ? 0xFFu : ((1u << BIOME_PLAINS) | (1u << BIOME_FOREST) | (1u << BIOME_MOUNTAINS) |
                                            (1u << BIOME_DESERT) | (1u << BIOME_TAIGA) | (1u << BIOME_JUNGLE));
        } else if (b == "ocean") mask |= (1u << BIOME_OCEAN);
        else if (b == "beach") mask |= (1u << BIOME_BEACH);
        else if (b == "plains") mask |= (1u << BIOME_PLAINS);
        else if (b == "forest") mask |= (1u << BIOME_FOREST);
        else if (b == "mountains") mask |= (1u << BIOME_MOUNTAINS);
        else if (b == "desert") mask |= (1u << BIOME_DESERT);
        else if (b == "taiga") mask |= (1u << BIOME_TAIGA);
        else if (b == "jungle") mask |= (1u << BIOME_JUNGLE);
    }
    return mask != 0 ? mask : 0xFFu;
}

bool is_terrain_block(uint8_t block_id) {
    if (block_id == Config::AIR || Config::is_fluid_block(block_id)) return false;
    auto it = Config::BLOCKS.find(block_id);
    if (it == Config::BLOCKS.end()) return false;
    return it->second.shape == Config::SHAPE_TERRAIN;
}

float dist_to_rect(int px, int pz, int min_x, int max_x, int min_z, int max_z) {
    int dx = 0;
    if (px < min_x) dx = min_x - px;
    else if (px > max_x) dx = px - max_x;
    int dz = 0;
    if (pz < min_z) dz = min_z - pz;
    else if (pz > max_z) dz = pz - max_z;
    return std::sqrt(static_cast<float>(dx * dx + dz * dz));
}

int get_tool_max_dur(Config::ToolType t, Config::ToolTier tier) {
    for (const auto& info : Config::TOOLS) {
        if (info.type == t && info.tier == tier) return info.durability;
    }
    return 100;
}

} // namespace

StructureSystem& StructureSystem::get() {
    static StructureSystem inst;
    return inst;
}

TerrainColumnSample StructureSystem::sample_terrain_column(double wx, double wz, int seed_offset) {
    TerrainColumnSample out;
    out.biome = Biome::get_biome_at(wx, wz, seed_offset);

    double sx = wx + seed_offset;
    double sz = wz + seed_offset;

    double n_base = pnoise3(sx * 0.005, 0.0, sz * 0.005, 4, 0.5);
    double n_detail = pnoise3(sx * 0.02, 0.0, sz * 0.02, 4, 0.5);

    double n_mount_mask = pnoise3(sx * 0.0011, 750.0, sz * 0.0011, 3, 0.5);
    float mount_t = std::clamp(static_cast<float>((n_mount_mask - 0.15) / 0.35), 0.0f, 1.0f);
    float smooth_mount = mount_t * mount_t * (3.0f - 2.0f * mount_t);

    double n_mount_raw = std::abs(pnoise3(sx * 0.007, 0.0, sz * 0.007, 4, 0.5));
    double n_mount_sharp = std::pow(n_mount_raw, 1.3) * 1.7;

    double valley_base = (n_base < 0) ? (n_base * out.biome.valley_neg_scale) : (n_base * out.biome.valley_pos_scale);
    double mountain_elevation = smooth_mount * n_mount_sharp * out.biome.mountain_scale;

    float base_h = static_cast<float>(out.biome.base_height + valley_base + (n_detail * out.biome.detail_scale) + mountain_elevation);

    // Rios conectados
    {
        double n_river = std::abs(pnoise3(sx * 0.0016, 910.0, sz * 0.0016, 2, 0.5));
        float rt = 1.0f - std::clamp(static_cast<float>((n_river - 0.010) / 0.040), 0.0f, 1.0f);
        rt = rt * rt * (3.0f - 2.0f * rt);
        bool river_biome = (out.biome.type != BIOME_OCEAN && out.biome.type != BIOME_MOUNTAINS);
        float lowland = 1.0f - std::clamp((base_h - (Config::WATER_LEVEL + 5.0f)) / 9.0f, 0.0f, 1.0f);
        float river_w = river_biome ? rt * lowland : 0.0f;
        if (river_w > 0.0f) {
            float bed = Config::WATER_LEVEL - 2.6f;
            if (base_h > bed) base_h = base_h + (bed - base_h) * river_w;
        }
        out.river_w = river_w;
    }

    // Lagos alpinos
    {
        double n_alp = pnoise3(sx * 0.0065, 1300.0, sz * 0.0065, 2, 0.5);
        float at = std::clamp(static_cast<float>((n_alp - 0.22) / 0.22), 0.0f, 1.0f);
        at = at * at * (3.0f - 2.0f * at);
        float high = std::clamp((base_h - (ALPINE_LAKE_Y + 2.0f)) / 8.0f, 0.0f, 1.0f);
        float aw = (out.biome.type == BIOME_MOUNTAINS) ? at * high : 0.0f;
        if (aw > 0.0f) {
            base_h = base_h + ((ALPINE_LAKE_Y - 3.0f) - base_h) * aw;
            if (aw > 0.45f) out.is_alpine = true;
        }
    }

    out.base_h = base_h;
    return out;
}

bool StructureSystem::load_all(const std::string& dir) {
    blueprints_.clear();
    loot_tables_.clear();
    loaded_ = false;

    if (!fs::exists(dir) || !fs::is_directory(dir)) {
        std::cerr << "[StructureSystem] Directory not found: " << dir << std::endl;
        return false;
    }

    // 1. Cargar tablas de botin
    fs::path loot_path = fs::path(dir) / "loot_tables.json";
    if (fs::exists(loot_path)) {
        try {
            std::ifstream f(loot_path);
            json j = json::parse(f);
            for (auto& [tname, tval] : j.items()) {
                if (!tval.is_object()) continue;
                LootTable lt;
                lt.min_rolls = std::max(1, tval.value("min_rolls", 4));
                lt.max_rolls = std::max(lt.min_rolls, tval.value("max_rolls", 7));
                if (tval.contains("entries") && tval["entries"].is_array()) {
                    for (const auto& ej : tval["entries"]) {
                        LootEntry e;
                        std::string kind = ej.value("kind", "item");
                        std::string id_str = ej.value("id", "");
                        e.min_count = std::max(1, ej.value("min", 1));
                        e.max_count = std::max(e.min_count, ej.value("max", e.min_count));
                        e.weight = std::max(1, ej.value("weight", 10));

                        if (kind == "block") {
                            e.kind = LootEntry::Kind::Block;
                            uint8_t flags = 0;
                            if (!parse_block_name(id_str, e.id, flags)) {
                                std::cerr << "[StructureSystem] Unknown loot block '" << id_str << "' in " << tname << std::endl;
                                continue;
                            }
                        } else if (kind == "tool") {
                            e.kind = LootEntry::Kind::Tool;
                            if (!parse_tool_type(ej.value("tool_type", ""), e.tool_type) ||
                                !parse_tool_tier(ej.value("tier", ""), e.tool_tier)) {
                                std::cerr << "[StructureSystem] Unknown loot tool in " << tname << std::endl;
                                continue;
                            }
                        } else {
                            e.kind = LootEntry::Kind::Item;
                            if (!parse_item_name(id_str, e.id)) {
                                std::cerr << "[StructureSystem] Unknown loot item '" << id_str << "' in " << tname << std::endl;
                                continue;
                            }
                        }
                        lt.entries.push_back(e);
                    }
                }
                if (!lt.entries.empty()) {
                    loot_tables_[tname] = std::move(lt);
                }
            }
        } catch (const std::exception& ex) {
            std::cerr << "[StructureSystem] Error reading loot_tables.json: " << ex.what() << std::endl;
        }
    }

    // 2. Listar y ordenar los JSON de estructuras para orden determinista
    std::vector<fs::path> files;
    for (const auto& entry : fs::directory_iterator(dir)) {
        if (!entry.is_regular_file()) continue;
        if (entry.path().extension() != ".json") continue;
        if (entry.path().filename() == "loot_tables.json") continue;
        files.push_back(entry.path());
    }
    std::sort(files.begin(), files.end());

    for (const auto& fp : files) {
        try {
            std::ifstream f(fp);
            json j = json::parse(f);
            StructureBlueprint bp;
            bp.id = j.value("id", fp.stem().string());
            bp.name = j.value("name", bp.id);
            std::string pl = j.value("placement", "surface");
            bp.placement = (pl == "underground") ? StructurePlacementType::Underground : StructurePlacementType::Surface;
            if (j.contains("biomes")) bp.biome_mask = parse_biome_mask(j["biomes"]);
            bp.weight = std::max(1, j.value("weight", 10));
            bp.min_y = j.value("min_y", bp.placement == StructurePlacementType::Underground ? 14 : (int)Config::WATER_LEVEL + 2);
            bp.max_y = j.value("max_y", bp.placement == StructurePlacementType::Underground ? 26 : 102);
            bp.max_slope = std::max(0, j.value("max_slope", 5));
            bp.blend_radius = std::clamp(j.value("blend_radius", bp.placement == StructurePlacementType::Underground ? 1 : 4), 0, 8);
            bp.foundation_depth = std::clamp(j.value("foundation_depth", 6), 0, 16);
            bp.y_offset = j.value("y_offset", (bp.placement == StructurePlacementType::Surface) ? -1 : 0);
            bp.allow_rotate = j.value("allow_rotate", true);

            uint8_t fb = Config::COBBLESTONE, fb_flags = 0;
            if (j.contains("foundation_block") && j["foundation_block"].is_string()) {
                if (parse_block_name(j["foundation_block"].get<std::string>(), fb, fb_flags)) {
                    bp.foundation_block = fb;
                }
            }

            // Palette
            std::unordered_map<char, StructureCell> palette;
            StructureCell keep_cell; keep_cell.keep = true;
            palette[' '] = keep_cell;
            StructureCell air_cell; air_cell.keep = false; air_cell.block = Config::AIR; air_cell.density = -1.0f;
            palette['.'] = air_cell;

            if (j.contains("palette") && j["palette"].is_object()) {
                for (auto& [k, v] : j["palette"].items()) {
                    if (k.empty()) continue;
                    char sym = k[0];
                    StructureCell c;
                    if (v.is_string()) {
                        std::string bname = v.get<std::string>();
                        if (bname == "keep") {
                            c.keep = true;
                        } else {
                            c.keep = false;
                            uint8_t flags = 0;
                            if (!parse_block_name(bname, c.block, flags)) {
                                std::cerr << "[StructureSystem] Unknown block '" << bname << "' in " << fp.filename().string() << std::endl;
                                continue;
                            }
                            c.flags = flags;
                            c.density = is_terrain_block(c.block) ? 1.0f : -1.0f;
                        }
                    } else if (v.is_object()) {
                        std::string bname = v.value("block", "air");
                        if (bname == "keep") {
                            c.keep = true;
                        } else {
                            c.keep = false;
                            uint8_t flags = 0;
                            if (!parse_block_name(bname, c.block, flags)) {
                                std::cerr << "[StructureSystem] Unknown block '" << bname << "' in " << fp.filename().string() << std::endl;
                                continue;
                            }
                            c.flags = flags | static_cast<uint8_t>(v.value("flags", 0));
                            c.rot = static_cast<uint8_t>(v.value("rot", 0) & 3);
                            c.density = v.value("density", is_terrain_block(c.block) ? 1.0f : -1.0f);
                            c.chance = std::clamp(v.value("chance", 1.0f), 0.0f, 1.0f);
                            if (v.contains("fallback") && v["fallback"].is_string()) {
                                uint8_t ff = 0;
                                parse_block_name(v["fallback"].get<std::string>(), c.fallback_block, ff);
                            }
                            c.loot_table = v.value("loot", "");
                            if (c.block == Config::CHEST && !c.loot_table.empty()) {
                                c.flags |= Config::ROT_FLAG_UNLOOTED_CHEST;
                            }
                        }
                    }
                    palette[sym] = c;
                }
            }

            if (!j.contains("layers") || !j["layers"].is_array() || j["layers"].empty()) {
                std::cerr << "[StructureSystem] Missing layers in " << fp.filename().string() << std::endl;
                continue;
            }

            const auto& layers = j["layers"];
            bp.size_y = static_cast<int>(layers.size());
            bp.size_z = 0;
            bp.size_x = 0;
            for (const auto& layer : layers) {
                if (!layer.is_array()) continue;
                bp.size_z = std::max(bp.size_z, static_cast<int>(layer.size()));
                for (const auto& row : layer) {
                    if (row.is_string()) {
                        bp.size_x = std::max(bp.size_x, static_cast<int>(row.get<std::string>().size()));
                    }
                }
            }
            if (bp.size_x <= 0 || bp.size_y <= 0 || bp.size_z <= 0) continue;

            bp.clear_above = std::max(bp.size_y, j.value("clear_above", bp.size_y));
            bp.cells.assign(static_cast<size_t>(bp.size_x) * bp.size_y * bp.size_z, keep_cell);

            for (int y = 0; y < bp.size_y; ++y) {
                const auto& layer = layers[y];
                if (!layer.is_array()) continue;
                for (int z = 0; z < static_cast<int>(layer.size()); ++z) {
                    if (!layer[z].is_string()) continue;
                    std::string row = layer[z].get<std::string>();
                    for (int x = 0; x < static_cast<int>(row.size()); ++x) {
                        char sym = row[x];
                        auto pit = palette.find(sym);
                        if (pit != palette.end()) {
                            bp.cells[(static_cast<size_t>(y) * bp.size_z + z) * bp.size_x + x] = pit->second;
                        }
                    }
                }
            }

            blueprints_.push_back(std::move(bp));
        } catch (const std::exception& ex) {
            std::cerr << "[StructureSystem] Error reading " << fp.filename().string() << ": " << ex.what() << std::endl;
        }
    }

    loaded_ = !blueprints_.empty();
    std::cout << "[StructureSystem] Loaded " << blueprints_.size() << " structures and "
              << loot_tables_.size() << " loot tables from " << dir << std::endl;
    return loaded_;
}

const StructureBlueprint* StructureSystem::find_blueprint(const std::string& id) const {
    for (const auto& bp : blueprints_) {
        if (bp.id == id) return &bp;
    }
    return nullptr;
}

bool StructureSystem::evaluate_region(
    int rx, int rz,
    StructurePlacementType layer,
    int world_seed,
    StructurePlacement& out
) const {
    if (blueprints_.empty()) return false;

    const int region_chunks = (layer == StructurePlacementType::Surface) ? SURFACE_REGION_CHUNKS : UNDERGROUND_REGION_CHUNKS;
    const int region_blocks = region_chunks * Config::CHUNK_SIZE;
    const int margin = (layer == StructurePlacementType::Surface) ? 24 : 20;
    const int span = std::max(1, region_blocks - 2 * margin);
    const int seed_offset = static_cast<int>(static_cast<uint32_t>(world_seed) * 1000U);
    const uint32_t layer_salt = (layer == StructurePlacementType::Surface) ? 0x51A7F311U : 0x9B3C2E77U;
    const uint32_t rh = hash_coords(rx, rz, static_cast<int>(layer), static_cast<uint32_t>(world_seed) ^ layer_salt);

    const int cand_x = rx * region_blocks + margin + static_cast<int>(rh % static_cast<uint32_t>(span));
    const int cand_z = rz * region_blocks + margin + static_cast<int>((rh >> 11) % static_cast<uint32_t>(span));

    // No cubrir el punto de spawn inicial (0, 0) con estructuras de superficie
    if (layer == StructurePlacementType::Surface) {
        if (cand_x * cand_x + cand_z * cand_z < 28 * 28) return false;
    }

    const TerrainColumnSample center = sample_terrain_column(cand_x, cand_z, seed_offset);
    const int surf_y = static_cast<int>(std::floor(center.base_h));

    if (layer == StructurePlacementType::Surface) {
        if (center.river_w >= 0.15f || center.is_alpine || surf_y <= static_cast<int>(Config::WATER_LEVEL) + 1) {
            return false;
        }
    } else {
        if (surf_y <= static_cast<int>(Config::WATER_LEVEL) + 2) {
            return false;
        }
    }

    // Filtrar blueprints elegibles para este bioma/capa/altura
    std::vector<const StructureBlueprint*> cands;
    int total_weight = 0;
    for (const auto& bp : blueprints_) {
        if (bp.placement != layer) continue;
        if ((bp.biome_mask & (1u << static_cast<uint32_t>(center.biome.type))) == 0u) continue;
        if (layer == StructurePlacementType::Surface) {
            if (surf_y < bp.min_y || surf_y > bp.max_y) continue;
        } else {
            if (bp.min_y + bp.size_y + 10 >= surf_y) continue;
        }
        cands.push_back(&bp);
        total_weight += bp.weight;
    }
    if (cands.empty() || total_weight <= 0) return false;

    int pick = static_cast<int>(hash_u32(rh ^ 0xA341316CU) % static_cast<uint32_t>(total_weight));
    const StructureBlueprint* chosen = cands.front();
    for (const auto* bp : cands) {
        if (pick < bp->weight) { chosen = bp; break; }
        pick -= bp->weight;
    }

    const uint8_t rot = chosen->allow_rotate ? static_cast<uint8_t>((rh >> 20) & 3u) : 0u;
    int r_sx = 0, r_sz = 0;
    rotated_size(chosen->size_x, chosen->size_z, rot, r_sx, r_sz);

    const int origin_x = cand_x - r_sx / 2;
    const int origin_z = cand_z - r_sz / 2;
    const int max_x = origin_x + r_sx - 1;
    const int max_z = origin_z + r_sz - 1;

    int ground_y = surf_y;
    int origin_y = surf_y + 1;
    if (layer == StructurePlacementType::Surface) {
        // Comprobar agua/rios y pendiente entre centro y 4 esquinas
        const int pts[5][2] = {
            { cand_x, cand_z },
            { origin_x, origin_z },
            { max_x, origin_z },
            { origin_x, max_z },
            { max_x, max_z }
        };
        int h_min = surf_y, h_max = surf_y;
        int h_sum = 0;
        for (int i = 0; i < 5; ++i) {
            TerrainColumnSample s = (i == 0) ? center : sample_terrain_column(pts[i][0], pts[i][1], seed_offset);
            int hy = static_cast<int>(std::floor(s.base_h));
            if (s.river_w >= 0.15f || s.is_alpine || hy <= static_cast<int>(Config::WATER_LEVEL)) {
                return false;
            }
            h_min = std::min(h_min, hy);
            h_max = std::max(h_max, hy);
            h_sum += hy;
        }
        if (h_max - h_min > chosen->max_slope) return false;
        ground_y = std::clamp((h_sum + 2) / 5, std::max(static_cast<int>(Config::WATER_LEVEL) + 2, chosen->min_y), std::min(Config::GRID_Y - 12, chosen->max_y));
        origin_y = ground_y + chosen->y_offset;
        if (origin_y < 6 || origin_y + chosen->size_y > Config::GRID_Y - 3) return false;
    } else {
        int y_span = std::max(1, chosen->max_y - chosen->min_y + 1);
        origin_y = chosen->min_y + static_cast<int>(hash_u32(rh ^ 0xC8013EA4U) % static_cast<uint32_t>(y_span));
        origin_y = std::clamp(origin_y, 6, std::max(6, surf_y - chosen->size_y - 10));
        if (origin_y + chosen->size_y + 10 >= surf_y) return false;
        ground_y = origin_y;
    }

    out.bp = chosen;
    out.origin_x = origin_x;
    out.origin_y = origin_y;
    out.ground_y = ground_y;
    out.origin_z = origin_z;
    out.size_x = r_sx;
    out.size_y = chosen->size_y;
    out.size_z = r_sz;
    out.rot = rot;
    out.seed = rh;
    out.min_x = origin_x;
    out.max_x = max_x;
    out.min_z = origin_z;
    out.max_z = max_z;
    return true;
}

std::vector<StructurePlacement> StructureSystem::query_chunk_placements(int cx, int cz, int world_seed, int pad_blocks) const {
    std::vector<StructurePlacement> out;
    if (blueprints_.empty()) return out;

    const int c_min_x = cx * Config::CHUNK_SIZE - pad_blocks;
    const int c_max_x = cx * Config::CHUNK_SIZE + Config::CHUNK_SIZE + pad_blocks;
    const int c_min_z = cz * Config::CHUNK_SIZE - pad_blocks;
    const int c_max_z = cz * Config::CHUNK_SIZE + Config::CHUNK_SIZE + pad_blocks;

    const StructurePlacementType layers[2] = { StructurePlacementType::Surface, StructurePlacementType::Underground };
    for (StructurePlacementType layer : layers) {
        const int reg_chunks = (layer == StructurePlacementType::Surface) ? SURFACE_REGION_CHUNKS : UNDERGROUND_REGION_CHUNKS;
        const int reg_blocks = reg_chunks * Config::CHUNK_SIZE;
        const int rx0 = floor_div(c_min_x - 16, reg_blocks);
        const int rx1 = floor_div(c_max_x + 16, reg_blocks);
        const int rz0 = floor_div(c_min_z - 16, reg_blocks);
        const int rz1 = floor_div(c_max_z + 16, reg_blocks);

        for (int rx = rx0; rx <= rx1; ++rx) {
            for (int rz = rz0; rz <= rz1; ++rz) {
                StructurePlacement p;
                if (!evaluate_region(rx, rz, layer, world_seed, p)) continue;
                int expand = (layer == StructurePlacementType::Surface) ? std::max(p.bp->blend_radius, 4) : 2;
                if (p.max_x + expand < c_min_x || p.min_x - expand > c_max_x ||
                    p.max_z + expand < c_min_z || p.min_z - expand > c_max_z) {
                    continue;
                }
                out.push_back(p);
            }
        }
    }
    return out;
}

void StructureSystem::terraform_column(
    int wx, int wz,
    const std::vector<StructurePlacement>& placements,
    float* col_densities,
    bool* col_cave_air,
    int& out_top_y,
    bool& out_has_solid,
    bool& out_top_caved
) const {
    if (placements.empty()) return;
    bool touched = false;

    for (const auto& p : placements) {
        if (!p.bp) continue;
        if (p.bp->placement == StructurePlacementType::Surface) {
            float dist = dist_to_rect(wx, wz, p.min_x, p.max_x, p.min_z, p.max_z);
            float br = static_cast<float>(p.bp->blend_radius);
            if (dist <= br) {
                touched = true;
                float w = 1.0f - smoothstep01(0.0f, br + 0.5f, dist);
                int y0 = std::max(2, p.ground_y - std::max(p.bp->foundation_depth, 4));
                int y1 = std::min(Config::GRID_Y - 2, p.ground_y + p.bp->clear_above + 2);
                for (int y = y0; y <= y1; ++y) {
                    float d_target;
                    if (y <= p.ground_y - 1) d_target = 1.0f;
                    else if (y == p.ground_y) d_target = (dist > 0.0f) ? 0.20f : -0.15f;
                    else d_target = -1.0f;
                    float d_old = col_densities[y];
                    float d_new = std::clamp(d_old + (d_target - d_old) * w, -1.0f, 1.0f);
                    col_densities[y] = d_new;
                    if (w > 0.35f && y <= p.ground_y - 1) {
                        col_cave_air[y] = false;
                    }
                }
            }
            // Sotanos/criptas integradas (y_offset <= -2): cascaron solido + aire interior limpio
            if (p.origin_y < p.ground_y - 1 &&
                wx >= p.min_x - 1 && wx <= p.max_x + 1 && wz >= p.min_z - 1 && wz <= p.max_z + 1) {
                touched = true;
                bool in_inner_xz = (wx >= p.min_x && wx <= p.max_x && wz >= p.min_z && wz <= p.max_z);
                int by0 = std::max(2, p.origin_y - 1);
                int by1 = std::min(Config::GRID_Y - 2, p.ground_y - 2);
                for (int y = by0; y <= by1; ++y) {
                    bool in_inner_y = (y >= p.origin_y);
                    if (in_inner_xz && in_inner_y) {
                        col_densities[y] = -1.0f;
                        col_cave_air[y] = true;
                    } else {
                        col_densities[y] = 1.0f;
                        col_cave_air[y] = false;
                    }
                }
            }
        } else {
            // Subsuelo: cascarón sólido de 1 bloque alrededor + aire limpio en el interior
            if (wx < p.min_x - 1 || wx > p.max_x + 1 || wz < p.min_z - 1 || wz > p.max_z + 1) continue;
            touched = true;
            bool in_inner_xz = (wx >= p.min_x && wx <= p.max_x && wz >= p.min_z && wz <= p.max_z);
            int y0 = std::max(2, p.origin_y - 1);
            int y1 = std::min(Config::GRID_Y - 2, p.origin_y + p.size_y);
            for (int y = y0; y <= y1; ++y) {
                bool in_inner_y = (y >= p.origin_y && y < p.origin_y + p.size_y);
                if (in_inner_xz && in_inner_y) {
                    col_densities[y] = -1.0f;
                    col_cave_air[y] = true;
                } else {
                    col_densities[y] = 1.0f;
                    col_cave_air[y] = false;
                }
            }
        }
    }

    if (!touched) return;

    int highest = 0;
    bool found = false;
    for (int y = Config::GRID_Y - 2; y >= 0; --y) {
        if (col_densities[y] >= Config::ISO_SURFACE) {
            highest = y;
            found = true;
            break;
        }
    }
    out_top_y = highest;
    out_has_solid = found;
    out_top_caved = found ? col_cave_air[highest] : false;
}

void StructureSystem::terraform_ext_top(
    int wx, int wz,
    const std::vector<StructurePlacement>& placements,
    float base_h,
    int seed_offset,
    int& io_top_y,
    bool& io_has_solid,
    bool& io_top_caved
) const {
    if (placements.empty()) return;
    bool any_surface = false;
    for (const auto& p : placements) {
        if (!p.bp || p.bp->placement != StructurePlacementType::Surface) continue;
        float dist = dist_to_rect(wx, wz, p.min_x, p.max_x, p.min_z, p.max_z);
        if (dist <= static_cast<float>(p.bp->blend_radius)) {
            any_surface = true;
            break;
        }
    }
    if (!any_surface) return;

    const double sx = wx + seed_offset;
    const double sz = wz + seed_offset;
    int scan_hi = std::min(Config::GRID_Y - 2, std::max(io_top_y, static_cast<int>(std::ceil(base_h)) + 6));
    for (const auto& p : placements) {
        if (!p.bp || p.bp->placement != StructurePlacementType::Surface) continue;
        if (dist_to_rect(wx, wz, p.min_x, p.max_x, p.min_z, p.max_z) <= static_cast<float>(p.bp->blend_radius)) {
            scan_hi = std::min(Config::GRID_Y - 2, std::max(scan_hi, p.ground_y + p.bp->clear_above + 2));
        }
    }

    for (int y = scan_hi; y >= 0; --y) {
        float n3d = pnoise3(sx * 0.05f, y * 0.05f, sz * 0.05f, 2, 0.4f);
        float d = std::clamp((base_h - y) + (n3d * 2.5f), -1.0f, 1.0f);
        if (y == 0) d = 1.0f;
        bool floored = false;
        for (const auto& p : placements) {
            if (!p.bp || p.bp->placement != StructurePlacementType::Surface) continue;
            float dist = dist_to_rect(wx, wz, p.min_x, p.max_x, p.min_z, p.max_z);
            float br = static_cast<float>(p.bp->blend_radius);
            if (dist > br) continue;
            float w = 1.0f - smoothstep01(0.0f, br + 0.5f, dist);
            int y0 = std::max(2, p.ground_y - std::max(p.bp->foundation_depth, 4));
            int y1 = std::min(Config::GRID_Y - 2, p.ground_y + p.bp->clear_above + 2);
            if (y >= y0 && y <= y1) {
                float d_target;
                if (y <= p.ground_y - 1) d_target = 1.0f;
                else if (y == p.ground_y) d_target = (dist > 0.0f) ? 0.20f : -0.15f;
                else d_target = -1.0f;
                d = std::clamp(d + (d_target - d) * w, -1.0f, 1.0f);
                if (w > 0.35f && y <= p.ground_y - 1) floored = true;
            }
        }
        if (d >= Config::ISO_SURFACE) {
            io_top_y = y;
            io_has_solid = true;
            if (floored) io_top_caved = false;
            return;
        }
    }
}

bool StructureSystem::is_tree_or_decor_blocked(int wx, int wz, const std::vector<StructurePlacement>& placements) const {
    for (const auto& p : placements) {
        if (!p.bp || p.bp->placement != StructurePlacementType::Surface) continue;
        // Margen de 4 bloques para que copas de arboles (radio 2-3) no invadan techos ni entradas
        if (wx >= p.min_x - 4 && wx <= p.max_x + 4 && wz >= p.min_z - 4 && wz <= p.max_z + 4) {
            return true;
        }
    }
    return false;
}

void StructureSystem::stamp_chunk(
    int cx, int cz,
    const std::vector<StructurePlacement>& placements,
    std::vector<Config::VoxelData>& voxels
) const {
    if (placements.empty()) return;
    const int base_wx = cx * Config::CHUNK_SIZE;
    const int base_wz = cz * Config::CHUNK_SIZE;

    for (const auto& p : placements) {
        if (!p.bp) continue;
        const auto& bp = *p.bp;

        // Suprimir pasto/setas procedurales dentro de la huella de superficie (ground_y y ground_y-1)
        if (bp.placement == StructurePlacementType::Surface) {
            for (int sy_off = -1; sy_off <= 0; ++sy_off) {
                int sup_y = p.ground_y + sy_off;
                if (sup_y < 1 || sup_y >= Config::GRID_Y - 1) continue;
                for (int wx = p.min_x; wx <= p.max_x; ++wx) {
                    int lx = wx - base_wx;
                    if (lx < 0 || lx > Config::CHUNK_SIZE) continue;
                    for (int wz = p.min_z; wz <= p.max_z; ++wz) {
                        int lz = wz - base_wz;
                        if (lz < 0 || lz > Config::CHUNK_SIZE) continue;
                        voxels[vox_idx(lx, sup_y, lz)].rotation |= 0x80u;
                    }
                }
            }
        }

        const int surf_layer = std::clamp(p.ground_y - p.origin_y, 0, bp.size_y - 1);
        const bool has_basement = (bp.placement == StructurePlacementType::Surface && p.origin_y < p.ground_y - 1);

        for (int y = 0; y < bp.size_y; ++y) {
            int wy = p.origin_y + y;
            if (wy < 1 || wy >= Config::GRID_Y - 1) continue;

            for (int z = 0; z < bp.size_z; ++z) {
                for (int x = 0; x < bp.size_x; ++x) {
                    const StructureCell& cell = bp.at(x, y, z);
                    if (cell.keep) continue;

                    int rx = 0, rz = 0;
                    rotate_xz(x, z, bp.size_x, bp.size_z, p.rot, rx, rz);
                    int wx = p.origin_x + rx;
                    int wz = p.origin_z + rz;
                    int lx = wx - base_wx;
                    int lz = wz - base_wz;
                    if (lx < 0 || lx > Config::CHUNK_SIZE || lz < 0 || lz > Config::CHUNK_SIZE) continue;

                    uint8_t blk = cell.block;
                    if (cell.chance < 1.0f) {
                        uint32_t roll_u = hash_coords(wx, wy, wz, p.seed ^ 0x27D4EB2DU);
                        float roll = static_cast<float>(roll_u & 0xFFFFu) / 65535.0f;
                        if (roll > cell.chance) {
                            blk = cell.fallback_block;
                        }
                    }

                    auto& v = voxels[vox_idx(lx, wy, lz)];
                    if (blk == Config::AIR) {
                        v.block = Config::AIR;
                        v.density = -1.0f;
                        v.rotation = 0;
                        v.water = 0;
                        continue;
                    }

                    const uint8_t final_rot = static_cast<uint8_t>(((cell.rot + p.rot) & 3u) | (cell.flags & ~3u));
                    v.block = blk;
                    v.rotation = final_rot;
                    v.water = Config::is_fluid_block(blk) ? 8 : 0;
                    v.density = is_terrain_block(blk) ? cell.density : -1.0f;

                    // Rellenar cimientos hacia abajo (solo anillo exterior si hay sotano, para no tapar el interior)
                    const bool on_outer = (x == 0 || x == bp.size_x - 1 || z == 0 || z == bp.size_z - 1);
                    const bool fill_from_here = (y == surf_layer && (!has_basement || on_outer)) || (!has_basement && y == 0);
                    if (fill_from_here && bp.placement == StructurePlacementType::Surface && bp.foundation_depth > 0 &&
                        blk != Config::TORCH && blk != Config::CHEST && blk != Config::BED && !Config::is_fluid_block(blk)) {
                        const bool found_is_terr = is_terrain_block(bp.foundation_block);
                        int y_min = std::max(2, wy - bp.foundation_depth);
                        for (int fy = wy - 1; fy >= y_min; --fy) {
                            auto& fv = voxels[vox_idx(lx, fy, lz)];
                            if (fv.density >= Config::ISO_SURFACE || fv.block != Config::AIR) break;
                            fv.block = bp.foundation_block;
                            fv.density = found_is_terr ? 1.0f : -1.0f;
                            fv.rotation = 0;
                            fv.water = 0;
                        }
                    }
                }
            }
        }
    }
}

bool StructureSystem::find_chest_world_pos(const StructurePlacement& p, int& out_wx, int& out_wy, int& out_wz, std::string& out_loot) const {
    if (!p.bp) return false;
    const auto& bp = *p.bp;
    for (int y = 0; y < bp.size_y; ++y) {
        for (int z = 0; z < bp.size_z; ++z) {
            for (int x = 0; x < bp.size_x; ++x) {
                const StructureCell& cell = bp.at(x, y, z);
                if (!cell.keep && cell.block == Config::CHEST) {
                    int rx = 0, rz = 0;
                    rotate_xz(x, z, bp.size_x, bp.size_z, p.rot, rx, rz);
                    out_wx = p.origin_x + rx;
                    out_wy = p.origin_y + y;
                    out_wz = p.origin_z + rz;
                    out_loot = cell.loot_table.empty() ? "camp_basic" : cell.loot_table;
                    return true;
                }
            }
        }
    }
    return false;
}

bool StructureSystem::populate_chest_loot(int wx, int wy, int wz, int world_seed, ChestData& out_chest) const {
    std::string table_name = "camp_basic";

    const int cx = floor_div(wx, Config::CHUNK_SIZE);
    const int cz = floor_div(wz, Config::CHUNK_SIZE);
    auto placements = query_chunk_placements(cx, cz, world_seed, 0);
    for (const auto& p : placements) {
        if (!p.bp) continue;
        if (wx < p.min_x || wx > p.max_x || wz < p.min_z || wz > p.max_z) continue;
        int ly = wy - p.origin_y;
        if (ly < 0 || ly >= p.size_y) continue;
        const auto& bp = *p.bp;
        for (int z = 0; z < bp.size_z; ++z) {
            for (int x = 0; x < bp.size_x; ++x) {
                int rx = 0, rz = 0;
                rotate_xz(x, z, bp.size_x, bp.size_z, p.rot, rx, rz);
                if (p.origin_x + rx == wx && p.origin_z + rz == wz) {
                    const auto& cell = bp.at(x, ly, z);
                    if (!cell.loot_table.empty()) table_name = cell.loot_table;
                    break;
                }
            }
        }
    }

    auto tit = loot_tables_.find(table_name);
    if (tit == loot_tables_.end()) {
        tit = loot_tables_.find("camp_basic");
    }
    if (tit == loot_tables_.end() || tit->second.entries.empty()) return false;

    const LootTable& lt = tit->second;
    int total_weight = 0;
    for (const auto& e : lt.entries) total_weight += e.weight;
    if (total_weight <= 0) return false;

    out_chest = ChestData();
    uint32_t rng = hash_coords(wx, wy, wz, static_cast<uint32_t>(world_seed) ^ 0x6C8E9CF5U);
    auto next_u32 = [&rng]() -> uint32_t {
        rng = hash_u32(rng + 0x9E3779B9U);
        return rng;
    };

    const int roll_span = std::max(1, lt.max_rolls - lt.min_rolls + 1);
    const int rolls = lt.min_rolls + static_cast<int>(next_u32() % static_cast<uint32_t>(roll_span));
    const int slot_count = static_cast<int>(out_chest.slots.size());

    for (int r = 0; r < rolls; ++r) {
        int pick = static_cast<int>(next_u32() % static_cast<uint32_t>(total_weight));
        const LootEntry* chosen = &lt.entries.front();
        for (const auto& e : lt.entries) {
            if (pick < e.weight) { chosen = &e; break; }
            pick -= e.weight;
        }

        // Buscar slot vacío aleatorio
        int slot_idx = static_cast<int>(next_u32() % static_cast<uint32_t>(slot_count));
        bool placed = false;
        for (int s = 0; s < slot_count; ++s) {
            int idx = (slot_idx + s) % slot_count;
            if (!out_chest.slots[idx].is_tool && out_chest.slots[idx].item.count == 0) {
                slot_idx = idx;
                placed = true;
                break;
            }
        }
        if (!placed) break;

        int cnt_span = std::max(1, chosen->max_count - chosen->min_count + 1);
        int cnt = chosen->min_count + static_cast<int>(next_u32() % static_cast<uint32_t>(cnt_span));

        ChestSlot& cs = out_chest.slots[slot_idx];
        if (chosen->kind == LootEntry::Kind::Tool) {
            int max_dur = get_tool_max_dur(chosen->tool_type, chosen->tool_tier);
            int cur_dur = std::max(1, static_cast<int>(max_dur * (0.45f + 0.55f * ((next_u32() & 0xFFu) / 255.0f))));
            cs.is_tool = true;
            cs.tool = { chosen->tool_type, chosen->tool_tier, cur_dur, max_dur, true };
            cs.item = {};
        } else if (chosen->kind == LootEntry::Kind::Item) {
            std::string nm = Config::ITEMS.count(chosen->id) ? Config::ITEMS.at(chosen->id).name : "Item";
            int dur = -1;
            if (const auto* ai = Config::get_armor_info_by_item(chosen->id)) {
                cnt = 1;
                dur = std::max(1, static_cast<int>(ai->durability * (0.50f + 0.50f * ((next_u32() & 0xFFu) / 255.0f))));
            }
            cs.is_tool = false;
            // El inventario y cofres usan id=254 + nombre exacto para items no-bloque
            cs.item = { 254, nm, cnt, dur };
        } else {
            std::string nm = Config::BLOCKS.count(chosen->id) ? Config::BLOCKS.at(chosen->id).name : "Bloque";
            cs.is_tool = false;
            cs.item = { chosen->id, nm, cnt, -1 };
        }
    }
    return true;
}

bool StructureSystem::find_nearest_structure(
    int wx, int wz, int world_seed,
    const std::string& filter_id,
    StructurePlacement& out_placement,
    int max_radius_regions
) const {
    if (blueprints_.empty()) return false;

    const StructurePlacementType layers[2] = { StructurePlacementType::Surface, StructurePlacementType::Underground };
    int64_t best_d2 = -1;
    bool found = false;

    for (StructurePlacementType layer : layers) {
        const int reg_chunks = (layer == StructurePlacementType::Surface) ? SURFACE_REGION_CHUNKS : UNDERGROUND_REGION_CHUNKS;
        const int reg_blocks = reg_chunks * Config::CHUNK_SIZE;
        const int crx = floor_div(wx, reg_blocks);
        const int crz = floor_div(wz, reg_blocks);

        for (int dr = 0; dr <= max_radius_regions; ++dr) {
            for (int rx = crx - dr; rx <= crx + dr; ++rx) {
                for (int rz = crz - dr; rz <= crz + dr; ++rz) {
                    if (dr > 0 && std::max(std::abs(rx - crx), std::abs(rz - crz)) != dr) continue;
                    StructurePlacement p;
                    if (!evaluate_region(rx, rz, layer, world_seed, p)) continue;
                    if (!filter_id.empty() && p.bp->id != filter_id) continue;
                    int cx = (p.min_x + p.max_x) / 2;
                    int cz = (p.min_z + p.max_z) / 2;
                    int64_t dx = cx - wx;
                    int64_t dz = cz - wz;
                    int64_t d2 = dx * dx + dz * dz;
                    if (!found || d2 < best_d2) {
                        found = true;
                        best_d2 = d2;
                        out_placement = p;
                    }
                }
            }
            if (found && dr >= 2) break;
        }
    }
    return found;
}
