#pragma once
#include <raylib.h>
#include <string>
#include <unordered_map>
#include <vector>
#include <array>
#include <cstdint>
#include <thread>
#include <random>
#include <algorithm>

namespace Config {
    inline std::mt19937& rng() {
        thread_local std::mt19937 gen(std::random_device{}());
        return gen;
    }

    inline float rand_float(float min, float max) {
        std::uniform_real_distribution<float> dist(min, max);
        return dist(rng());
    }

    inline int rand_int(int min, int max) {
        std::uniform_int_distribution<int> dist(min, max);
        return dist(rng());
    }
    constexpr int GRID_Y = 128;
    constexpr int GRID_Z = 64;
    constexpr int CHUNK_SIZE = 16;
    constexpr int SUBCHUNK_SIZE = 16;
    constexpr int NUM_SUBCHUNKS = GRID_Y / SUBCHUNK_SIZE; // 8 secciones verticales de 16x16x16
    constexpr float ISO_SURFACE = 0.0f;

    constexpr int DEFAULT_WORLD_SEED = 414432;
    inline int WORLD_SEED = DEFAULT_WORLD_SEED;
    
    constexpr int MIN_RENDER_DISTANCE = 2;
    constexpr int MAX_RENDER_DISTANCE = 24;
    inline int RENDER_DISTANCE = 6;
    constexpr int MIN_SIMULATION_DISTANCE = 1;
    constexpr int MAX_SIMULATION_DISTANCE = 12;
    inline int SIMULATION_DISTANCE = 6;
    inline int TARGET_FPS = 0; // 0 = sin limite
    inline bool VSYNC_ENABLED = false;
    inline bool FULLSCREEN_ENABLED = false;
    inline float FOV = 90.0f;
    inline float MOUSE_SENSITIVITY = 0.15f;
    inline bool VIEW_BOBBING = true;
    inline bool COZY_PARTICLES_ENABLED = true;
    inline bool DYNAMIC_HAND_LIGHT = true;
    inline bool POSTPROCESS_ENABLED = true;

    // Pixel art 3D (texel splatting fijo a 320px, siempre activo). El Toon Shader es fijo.
    inline constexpr int PIXEL_ART_PROBE_RES = 320;
    inline bool PIXEL_ART_ENABLED = true;

    struct KeyBindings {
        int move_forward  = KEY_W;
        int move_back     = KEY_S;
        int move_left     = KEY_A;
        int move_right    = KEY_D;
        int jump          = KEY_SPACE;
        int sprint        = KEY_LEFT_SHIFT;
        int crouch        = KEY_LEFT_CONTROL;
        int inventory     = KEY_E;
        int drop_item     = KEY_Q;
        int zoom          = KEY_Z;
        int camera_mode   = KEY_F5;
        int chat          = KEY_T;
        int debug_overlay = KEY_F3;
        int chunk_borders = KEY_F9;
        int hammer_mode   = KEY_R;
    };
    inline KeyBindings KEYS;

    inline const char* get_key_name(int key) {
        if (key >= KEY_A && key <= KEY_Z) {
            static char buf[26][2] = {};
            int idx = key - KEY_A;
            buf[idx][0] = static_cast<char>('A' + idx);
            buf[idx][1] = '\0';
            return buf[idx];
        }
        if (key >= KEY_ZERO && key <= KEY_NINE) {
            static char buf[10][2] = {};
            int idx = key - KEY_ZERO;
            buf[idx][0] = static_cast<char>('0' + idx);
            buf[idx][1] = '\0';
            return buf[idx];
        }
        if (key >= KEY_F1 && key <= KEY_F12) {
            static char buf[12][4] = {};
            int idx = key - KEY_F1;
            int n = idx + 1;
            buf[idx][0] = 'F';
            if (n < 10) {
                buf[idx][1] = static_cast<char>('0' + n);
                buf[idx][2] = '\0';
            } else {
                buf[idx][1] = '1';
                buf[idx][2] = static_cast<char>('0' + (n - 10));
                buf[idx][3] = '\0';
            }
            return buf[idx];
        }
        switch (key) {
            case KEY_SPACE:         return "ESPACIO";
            case KEY_LEFT_SHIFT:    return "SHIFT";
            case KEY_RIGHT_SHIFT:   return "R-SHIFT";
            case KEY_LEFT_CONTROL:  return "CTRL";
            case KEY_RIGHT_CONTROL: return "R-CTRL";
            case KEY_LEFT_ALT:      return "ALT";
            case KEY_RIGHT_ALT:     return "R-ALT";
            case KEY_TAB:           return "TAB";
            case KEY_CAPS_LOCK:     return "BLOQ MAY";
            case KEY_ENTER:         return "ENTER";
            case KEY_BACKSPACE:     return "BACKSP";
            case KEY_UP:            return "ARRIBA";
            case KEY_DOWN:          return "ABAJO";
            case KEY_LEFT:          return "IZQ";
            case KEY_RIGHT:         return "DER";
            case KEY_COMMA:         return ",";
            case KEY_PERIOD:        return ".";
            case KEY_MINUS:         return "-";
            case KEY_EQUAL:         return "=";
            case KEY_SLASH:         return "/";
            case KEY_SEMICOLON:     return ";";
            case KEY_APOSTROPHE:    return "'";
            case KEY_GRAVE:         return "`";
            case KEY_LEFT_BRACKET:  return "[";
            case KEY_RIGHT_BRACKET: return "]";
            case KEY_BACKSLASH:     return "\\";
            default:                return TextFormat("K%d", key);
        }
    }

    inline float get_fog_end() {
        return static_cast<float>(RENDER_DISTANCE * CHUNK_SIZE);
    }
    inline float get_fog_start() {
        float ratio = (RENDER_DISTANCE <= 4) ? 0.65f : 0.72f;
        return get_fog_end() * ratio;
    }
    inline float get_far_clip() {
        float world_far = get_fog_end() * 2.2f;
        return (world_far > 1200.0f) ? world_far : 1200.0f;
    }
    inline float get_plants_draw_distance() {
        float fe = get_fog_end();
        float d = std::clamp(fe * 0.55f, 28.0f, 96.0f);
        return std::min(d, fe);
    }
    inline void set_render_distance(int chunks_dist) {
        RENDER_DISTANCE = std::clamp(chunks_dist, MIN_RENDER_DISTANCE, MAX_RENDER_DISTANCE);
    }
    inline void set_simulation_distance(int chunks_dist) {
        SIMULATION_DISTANCE = std::clamp(chunks_dist, MIN_SIMULATION_DISTANCE, MAX_SIMULATION_DISTANCE);
    }
    // Radio (en chunks) alrededor del jugador donde se simulan fluidos y entidades.
    // Siempre menor que el radio de carga para que los chunks vecinos existan.
    inline int get_simulation_distance() {
        int max_safe = std::max(1, RENDER_DISTANCE - 1);
        return std::clamp(SIMULATION_DISTANCE, MIN_SIMULATION_DISTANCE, std::min(MAX_SIMULATION_DISTANCE, max_safe));
    }

    inline const int MAX_WORKER_THREADS = []() {
        int hc = static_cast<int>(std::thread::hardware_concurrency());
        return std::clamp(hc - 2, 1, 8);
    }();

    constexpr float WATER_LEVEL = 38.0f;

    // ===================== JUGADOR (Dimensiones estilo Minecraft) =====================
    constexpr float PLAYER_HEIGHT = 1.8f;
    constexpr float PLAYER_EYE_HEIGHT = 1.62f;
    constexpr float PLAYER_HEAD_OFFSET = PLAYER_HEIGHT - PLAYER_EYE_HEIGHT; // 0.18f
    constexpr float PLAYER_CROUCH_HEIGHT = 1.50f;
    constexpr float PLAYER_CROUCH_EYE_HEIGHT = 1.27f;
    constexpr float PLAYER_CROUCH_EYE_DROP = PLAYER_EYE_HEIGHT - PLAYER_CROUCH_EYE_HEIGHT; // 0.35f

    // ===================== ITEMS (no bloque) =====================

    enum ItemID : uint8_t {
        ITEM_STICK = 0,
        ITEM_COAL = 1,
        ITEM_PLANKS = 2,
        ITEM_COPPER_INGOT = 3,
        ITEM_IRON_INGOT = 4,
        ITEM_SILVER_INGOT = 5,
        ITEM_GOLD_INGOT = 6,
        ITEM_DIAMOND_INGOT = 7,
        ITEM_APPLE = 8,
        ITEM_BUCKET_EMPTY = 9,
        ITEM_BUCKET_WATER = 10,
        ITEM_BUCKET_LAVA = 11,
        ITEM_RAW_MEAT = 12,
        ITEM_COOKED_MEAT = 13,
        ITEM_WOOL = 14,
        ITEM_LEATHER = 15,
        ITEM_SLIMEBALL = 16,
        ITEM_BONE = 17,
        ITEM_ARROW = 18,
        // Armaduras (19..38)
        ITEM_LEATHER_HELMET = 19,
        ITEM_LEATHER_CHESTPLATE = 20,
        ITEM_LEATHER_LEGGINGS = 21,
        ITEM_LEATHER_BOOTS = 22,
        ITEM_IRON_HELMET = 23,
        ITEM_IRON_CHESTPLATE = 24,
        ITEM_IRON_LEGGINGS = 25,
        ITEM_IRON_BOOTS = 26,
        ITEM_SILVER_HELMET = 27,
        ITEM_SILVER_CHESTPLATE = 28,
        ITEM_SILVER_LEGGINGS = 29,
        ITEM_SILVER_BOOTS = 30,
        ITEM_GOLD_HELMET = 31,
        ITEM_GOLD_CHESTPLATE = 32,
        ITEM_GOLD_LEGGINGS = 33,
        ITEM_GOLD_BOOTS = 34,
        ITEM_DIAMOND_HELMET = 35,
        ITEM_DIAMOND_CHESTPLATE = 36,
        ITEM_DIAMOND_LEGGINGS = 37,
        ITEM_DIAMOND_BOOTS = 38,
        // Granja / cultivos (39..42)
        ITEM_WHEAT_SEEDS = 39,
        ITEM_WHEAT = 40,
        ITEM_BREAD = 41,
        ITEM_BONE_MEAL = 42,
        ITEM_COUNT
    };

    // ===================== BLOCKS =====================

    enum BlockShape : uint8_t {
        SHAPE_TERRAIN = 0,        // Terreno suave generado con Marching Cubes
        SHAPE_CUBE = 1,           // Cubo solido ortogonal 6 caras
        SHAPE_STAIRS = 2,         // Escalera (peldaños en L con colision fluida)
        SHAPE_FENCE = 3,          // Valla (poste central + travesaños autoconectables)
        SHAPE_TORCH = 4,          // Antorcha 3D
        SHAPE_DOOR = 5,           // Puerta de 2 de altura (interactiva)
        SHAPE_CHEST = 6,          // Cofre (interactivo con almacenamiento)
        SHAPE_FURNACE = 7,        // Horno de piedra con boca frontal
        SHAPE_CRAFTING_TABLE = 8, // Mesa de crafteo con tablero
        SHAPE_GLASS = 9,          // Cubo de cristal
        SHAPE_FLUID = 10,         // Fluidos (agua, lava, etc.)
        SHAPE_PLANT = 11,         // Vegetacion no solida (pasto alto, setas, arbustos)
        SHAPE_BED = 12,           // Cama horizontal de 2 bloques (pies + cabecera)
        SHAPE_FENCE_GATE = 13     // Puerta de valla (abrible en vallas)
    };

    enum BlockID : uint8_t {
        GRASS = 0,
        STONE = 1,
        DIRT = 2,
        TORCH = 3,
        WOOD = 4,
        LEAVES = 5,
        SAND = 6,
        WATER = 7,
        TALL_GRASS = 8,
        RED_MUSHROOM = 9,
        BROWN_MUSHROOM = 10,
        DEAD_BUSH = 11,
        GRAVEL = 12,
        RED_CLAY = 13,
        BIRCH_WOOD = 14,
        CACTUS = 15,
        COAL_ORE = 16,
        IRON_ORE = 17,
        SILVER_ORE = 18,
        GOLD_ORE = 19,
        DIAMOND_ORE = 20,
        COBBLESTONE = 21,
        // Bloques de construccion y mobiliario
        PLANKS_CUBE = 22,
        STONE_BRICK = 23,
        STAIRS_WOOD = 24,
        STAIRS_STONE = 25,
        FENCE_WOOD = 26,
        DOOR_WOOD = 27,
        CHEST = 28,
        FURNACE = 29,
        CRAFTING_TABLE = 30,
        GLASS = 31,
        LAVA = 32,
        FIREFLY_GRASS = 33,
        BED = 34,
        FENCE_GATE_WOOD = 35,
        BIRCH_PLANKS = 36,
        STAIRS_BIRCH = 37,
        FENCE_BIRCH = 38,
        FENCE_GATE_BIRCH = 39,
        DOOR_BIRCH = 40,
        // Bloques de estructuras y variantes arquitectonicas
        MOSSY_STONE_BRICK = 41,
        CRACKED_STONE_BRICK = 42,
        CHISELED_STONE_BRICK = 43,
        SANDSTONE = 44,
        SANDSTONE_BRICK = 45,
        CARVED_SANDSTONE = 46,
        DARK_BASALT = 47,
        STAIRS_SANDSTONE = 48,
        // Granja / cultivos (49..54)
        FARMLAND = 49,
        FARMLAND_MOIST = 50,
        WHEAT_STAGE_0 = 51,
        WHEAT_STAGE_1 = 52,
        WHEAT_STAGE_2 = 53,
        WHEAT_STAGE_3 = 54,
        AIR = 255
    };

    inline bool is_wooden_planks(uint8_t id) {
        return id == PLANKS_CUBE || id == BIRCH_PLANKS;
    }

    inline bool is_wooden_log(uint8_t id) {
        return id == WOOD || id == BIRCH_WOOD;
    }

    inline void bed_head_offset(uint8_t dir, int& dx, int& dz) {
        switch (dir & 3u) {
            case 0: dx =  0; dz = -1; break; // Norte (-Z)
            case 1: dx =  1; dz =  0; break; // Este (+X)
            case 2: dx =  0; dz =  1; break; // Sur (+Z)
            default: dx = -1; dz = 0; break; // Oeste (-X)
        }
    }

    inline bool is_fluid_block(uint8_t b) {
        return b == WATER || b == LAVA;
    }

    inline bool is_farmland(uint8_t b) {
        return b == FARMLAND || b == FARMLAND_MOIST;
    }

    inline bool is_wheat_crop(uint8_t b) {
        return b >= WHEAT_STAGE_0 && b <= WHEAT_STAGE_3;
    }

    inline bool is_plant_block(uint8_t b) {
        return b == TALL_GRASS || b == FIREFLY_GRASS || b == RED_MUSHROOM || b == BROWN_MUSHROOM || b == DEAD_BUSH || is_wheat_crop(b);
    }

    // ===================== HERRAMIENTAS (enums antes de BLOCKS) =====================

    enum ToolType : uint8_t {
        TOOL_PICKAXE = 0,
        TOOL_AXE,
        TOOL_SHOVEL,
        TOOL_HAMMER,
        TOOL_SWORD,
        TOOL_BOW,
        TOOL_HOE,
        TOOL_COUNT
    };

    enum ToolTier : uint8_t {
        TIER_WOOD = 0,
        TIER_STONE,
        TIER_IRON,
        TIER_SILVER,
        TIER_GOLD,
        TIER_DIAMOND,
        TIER_COUNT
    };

    // ===================== ARMADURAS =====================

    enum ArmorSlotType : uint8_t {
        ARMOR_HELMET = 0,
        ARMOR_CHESTPLATE = 1,
        ARMOR_LEGGINGS = 2,
        ARMOR_BOOTS = 3,
        ARMOR_SLOT_COUNT = 4
    };

    enum ArmorTier : uint8_t {
        ARMOR_LEATHER = 0,
        ARMOR_IRON = 1,
        ARMOR_SILVER = 2,
        ARMOR_GOLD = 3,
        ARMOR_DIAMOND = 4,
        ARMOR_TIER_COUNT = 5
    };

    struct ArmorInfo {
        uint8_t item_id;
        ArmorSlotType slot;
        ArmorTier tier;
        int defense;
        int durability;
    };

    inline constexpr std::array<ArmorInfo, 20> ARMOR_INFOS = {{
        { ITEM_LEATHER_HELMET,     ARMOR_HELMET,     ARMOR_LEATHER, 1,  55 },
        { ITEM_LEATHER_CHESTPLATE, ARMOR_CHESTPLATE, ARMOR_LEATHER, 3,  80 },
        { ITEM_LEATHER_LEGGINGS,   ARMOR_LEGGINGS,   ARMOR_LEATHER, 2,  75 },
        { ITEM_LEATHER_BOOTS,      ARMOR_BOOTS,      ARMOR_LEATHER, 1,  65 },

        { ITEM_IRON_HELMET,        ARMOR_HELMET,     ARMOR_IRON,    2, 165 },
        { ITEM_IRON_CHESTPLATE,    ARMOR_CHESTPLATE, ARMOR_IRON,    6, 240 },
        { ITEM_IRON_LEGGINGS,      ARMOR_LEGGINGS,   ARMOR_IRON,    5, 225 },
        { ITEM_IRON_BOOTS,         ARMOR_BOOTS,      ARMOR_IRON,    2, 195 },

        { ITEM_SILVER_HELMET,      ARMOR_HELMET,     ARMOR_SILVER,  2, 190 },
        { ITEM_SILVER_CHESTPLATE,  ARMOR_CHESTPLATE, ARMOR_SILVER,  6, 275 },
        { ITEM_SILVER_LEGGINGS,    ARMOR_LEGGINGS,   ARMOR_SILVER,  5, 255 },
        { ITEM_SILVER_BOOTS,       ARMOR_BOOTS,      ARMOR_SILVER,  3, 220 },

        { ITEM_GOLD_HELMET,        ARMOR_HELMET,     ARMOR_GOLD,    2,  77 },
        { ITEM_GOLD_CHESTPLATE,    ARMOR_CHESTPLATE, ARMOR_GOLD,    5, 112 },
        { ITEM_GOLD_LEGGINGS,      ARMOR_LEGGINGS,   ARMOR_GOLD,    3, 105 },
        { ITEM_GOLD_BOOTS,         ARMOR_BOOTS,      ARMOR_GOLD,    1,  91 },

        { ITEM_DIAMOND_HELMET,     ARMOR_HELMET,     ARMOR_DIAMOND, 3, 363 },
        { ITEM_DIAMOND_CHESTPLATE, ARMOR_CHESTPLATE, ARMOR_DIAMOND, 8, 528 },
        { ITEM_DIAMOND_LEGGINGS,   ARMOR_LEGGINGS,   ARMOR_DIAMOND, 6, 495 },
        { ITEM_DIAMOND_BOOTS,      ARMOR_BOOTS,      ARMOR_DIAMOND, 3, 429 },
    }};

    inline const ArmorInfo* get_armor_info_by_item(uint8_t item_id) {
        for (const auto& info : ARMOR_INFOS) {
            if (info.item_id == item_id) return &info;
        }
        return nullptr;
    }

    inline const ArmorInfo* get_armor_info(ArmorSlotType slot, ArmorTier tier) {
        for (const auto& info : ARMOR_INFOS) {
            if (info.slot == slot && info.tier == tier) return &info;
        }
        return nullptr;
    }

    inline bool is_armor_item(uint8_t item_id) {
        return get_armor_info_by_item(item_id) != nullptr;
    }

    // ===================== ATLAS DE TEXTURAS =====================
    inline int TILES_ATLAS_COLS = 9;
    inline int TILES_ATLAS_ROWS = 10;
    inline int ITEMS_ATLAS_COLS = 7;
    inline int ITEMS_ATLAS_ROWS = 8;
    inline int BOW_PULL_TEX_X[3] = { -1, -1, -1 };
    inline int BOW_PULL_TEX_Y[3] = { -1, -1, -1 };

    inline std::array<Vector2, 4> get_tile_uv(int tx, int ty, float u0_sub = 0.0f, float v0_sub = 0.0f, float u1_sub = 1.0f, float v1_sub = 1.0f) {
        float tw = 1.0f / (float)TILES_ATLAS_COLS;
        float th = 1.0f / (float)TILES_ATLAS_ROWS;
        float cell_u0 = (float)tx * tw;
        float cell_v0 = (float)(TILES_ATLAS_ROWS - 1 - ty) * th;

        float u0 = cell_u0 + u0_sub * tw;
        float u1 = cell_u0 + u1_sub * tw;
        float v0 = cell_v0 + (1.0f - v1_sub) * th;
        float v1 = cell_v0 + (1.0f - v0_sub) * th;

        return { Vector2{ u0, v1 }, Vector2{ u1, v1 }, Vector2{ u1, v0 }, Vector2{ u0, v0 } };
    }

    enum BlockFaceDirection {
        FACE_DOWN = 0,  // -Y
        FACE_UP = 1,    // +Y
        FACE_NORTH = 2, // -Z
        FACE_SOUTH = 3, // +Z
        FACE_WEST = 4,  // -X
        FACE_EAST = 5   // +X
    };

    struct CuboidFace {
        bool enabled = false;
        float uv[4] = {0.0f, 0.0f, 16.0f, 16.0f}; // [u0, v0, u1, v1] en 0..16
        int tex_x = -1;
        int tex_y = -1;
        int tintindex = -1; // -1 = sin tinte, >= 0 = tinte de bioma (grass/foliage)
        int uv_rotation = 0; // 0, 90, 180, 270 grados
        std::string cullface = "";
        std::string texture_name = "";
    };

    struct ElementRotation {
        bool enabled = false;
        Vector3 origin = {8.0f, 8.0f, 8.0f};
        char axis = 'y'; // 'x', 'y', 'z'
        float angle = 0.0f;
        bool rescale = false;
    };

    struct CuboidElement {
        std::string name;
        Vector3 from = {0.0f, 0.0f, 0.0f}; // Coordenadas 0..16
        Vector3 to   = {16.0f, 16.0f, 16.0f};
        ElementRotation rotation;
        CuboidFace faces[6];
    };

    struct BlockType {
        std::string name;
        int tex_x;
        int tex_y;
        std::string texture_mc = "";
        bool transparent;
        bool is_waving;
        bool is_foliage = false; // Usa tinte de follaje del bioma (hojas, etc.)
        bool is_grass = false;   // Usa tinte de pasto del bioma (pasto, césped corto, etc.)
        uint8_t drop_id;        // que bloque/item suelta al minar (255 = ninguno)
        bool drop_is_item;      // true = drop_id es ItemID, false = drop_id es BlockID
        uint8_t ideal_tool;     // ToolType mas eficiente (255 = cualquiera)
        uint8_t require_tool;   // ToolType minimo para romper (255 = no requiere)
        uint8_t require_tier;   // ToolTier minimo (255 = inrompible)
        float hardness;         // tiempo base para romper
        uint8_t light_emission = 0; // Nivel de luz emitida (0 a 15, configurable por JSON)
        uint8_t light_filter = 15;  // Cuanta luz atenua al pasar (0 = transparente como aire/cristal, 1 = hojas, 15 = solido opaco)
        BlockShape shape = SHAPE_TERRAIN;
        // Texturas especificas por cara (si son -1, usan tex_x y tex_y)
        int tex_top_x = -1, tex_top_y = -1;
        std::string texture_top_mc = "";
        int tex_bottom_x = -1, tex_bottom_y = -1;
        std::string texture_bottom_mc = "";
        int tex_front_x = -1, tex_front_y = -1;
        std::string texture_front_mc = "";
        int tex_back_x = -1, tex_back_y = -1;
        std::string texture_back_mc = "";
        int tex_head_top_x = -1, tex_head_top_y = -1;
        std::string texture_head_top_mc = "";
        int tex_side_foot_x = -1, tex_side_foot_y = -1;
        std::string texture_side_foot_mc = "";
        int tex_side_head_x = -1, tex_side_head_y = -1;
        std::string texture_side_head_mc = "";
        int tex_latch_x = -1, tex_latch_y = -1; // Para el pomo/cerrojo del cofre
        std::string texture_latch_mc = "";
        int tex_icon_x = -1, tex_icon_y = -1;   // Portada / Icono de inventario (si es -1, usa fallback)
        std::string texture_icon_mc = "";
        std::vector<CuboidElement> elements;     // Modelos 3D por cuboides/partes
    };

    constexpr uint8_t ROT_FLAG_UNLOOTED_CHEST = 0x40;

    struct VoxelData {
        float density;
        uint8_t block;
        uint8_t water;
        uint8_t rotation = 0;
    };

    inline std::unordered_map<uint8_t, BlockType> BLOCKS;

    struct ItemType {
        std::string name;
        int item_tex_x;   // coordenada en spritesheet_items (columna)
        int item_tex_y;   // coordenada en spritesheet_items (fila)
        std::string texture_mc = "";
    };

    inline std::unordered_map<uint8_t, ItemType> ITEMS;

    // ===================== REGISTRO DE ENTIDADES / ITEMS =====================

    inline const char* TIER_NAMES[] = {
        "Madera", "Piedra", "Hierro", "Plata", "Oro", "Diamante"
    };

    inline const char* TOOL_TYPE_NAMES[] = {
        "Pico", "Hacha", "Pala", "Martillo", "Espada", "Arco"
    };

    struct ToolInfo {
        ToolType type;
        ToolTier tier;
        std::string name;
        int durability;
        float mining_speed;    // multiplicador de velocidad de minado
        int item_tex_x;        // columna en spritesheet_items.png
        int item_tex_y;        // fila en spritesheet_items.png
        std::string texture_mc = "";
    };

    inline std::vector<ToolInfo> TOOLS;

    // ===================== RECETAS DE CRAFTEO =====================

    struct RecipeIngredient {
        uint8_t id;      // BlockID o ItemID (depende de is_item)
        int count;
        bool is_item;    // true = ItemID, false = BlockID
        bool any_planks = false; // true = acepta cualquier tabla de madera (Roble o Abedul)
    };

    struct CraftingRecipe {
        std::string result_name;
        int result_count;
        bool result_is_tool;           // true = crea ToolInfo
        ToolType result_tool_type;     // si result_is_tool
        ToolTier result_tool_tier;     // si result_is_tool
        bool result_is_block;          // true = BlockID, false = ItemID
        uint8_t result_id;             // BlockID o ItemID
        bool requires_table = false;   // true = solo disponible en Mesa de Crafteo 3x3
        std::vector<RecipeIngredient> ingredients;
    };

    inline std::vector<CraftingRecipe> RECIPES;
}
