#pragma once
#include <raylib.h>
#include <array>
#include <vector>
#include <string>
#include <map>
#include <tuple>
#include "core/Config.hpp"

struct InventorySlot {
    uint8_t id = Config::AIR;
    std::string name = "";
    int count = 0;
    int durability = -1; // >= 0 para armaduras no equipadas
};

struct ArmorSlot {
    bool equipped = false;
    Config::ArmorSlotType slot = Config::ARMOR_HELMET;
    Config::ArmorTier tier = Config::ARMOR_LEATHER;
    int durability_current = 0;
    int durability_max = 0;
};

struct ToolSlot {
    Config::ToolType type = Config::TOOL_PICKAXE;
    Config::ToolTier tier = Config::TIER_WOOD;
    int durability_current = 0;
    int durability_max = 0;
    bool active = false;
};

struct ChestSlot {
    bool is_tool = false;
    ToolSlot tool;
    InventorySlot item;
};

struct ChestData {
    std::vector<ChestSlot> slots;
    ChestData() { slots.resize(27); }
};

struct FurnaceData {
    InventorySlot input;
    InventorySlot fuel;
    InventorySlot output;
    int burn_ticks = 0;
    int max_burn_ticks = 0;
    int cook_ticks = 0;
};

enum UIMode {
    UI_MODE_CLOSED,
    UI_MODE_INVENTORY,
    UI_MODE_CRAFTING_TABLE,
    UI_MODE_CHEST,
    UI_MODE_FURNACE
};

class UI {
public:
    // Hotbar: slot 0 = herramienta activa, slots 1-9 = bloques/items
    std::vector<InventorySlot> slots;        // 10 slots: [0]=tool, [1-9]=blocks
    std::vector<InventorySlot> storage;      // 27 slots: almacenamiento extra (9x3)
    std::vector<ToolSlot> tool_inventory;    // herramientas poseídas (prioridad)
    std::array<ArmorSlot, Config::ARMOR_SLOT_COUNT> armor_slots; // casco, pechera, grebas, botas
    int selected_slot = 0;
    int selected_tool_idx = 0;               // indice en tool_inventory para slot 0
    int hammer_mode = 0;                     // Martillo: 0 = Aplanar, 1 = Densidad / Suavizar
    bool creative_mode = false;              // Modo Creativo (estilo Minecraft)
    int inventory_tab = 0;                   // 0=Inventario, 1=Armadura y Equipo, 2=Catalogo Creativo (solo creativo)
    bool is_open = false;
    bool hide_crosshair = false;
    UIMode mode = UI_MODE_CLOSED;
    Vector3 active_container_pos = {0, 0, 0};
    
    // Contenedores del mundo (Persistencia)
    std::map<std::tuple<int, int, int>, ChestData> world_chests;
    std::map<std::tuple<int, int, int>, FurnaceData> world_furnaces;

    Texture2D spritesheet;
    Texture2D spritesheet_items;             // para iconos de herramientas

    // Drag & drop seguro
    bool is_dragging = false;
    InventorySlot drag_item;                 // item/bloque siendo arrastrado
    ToolSlot drag_tool;                      // herramienta siendo arrastrada
    bool dragging_tool = false;              // true si arrastramos herramienta
    int drag_source_type = -1;               // 0=hotbar, 1=tool_inv, 2=storage, 3=chest, 4=furnace_input, 5=furnace_fuel, 6=furnace_output, 7=papelera, 8=armor
    int drag_source_idx = -1;                // indice del slot origen

    // Papelera: guarda el ultimo item descartado; se borra al colocar otro encima
    ChestSlot trash_slot;
    double last_trash_click_time = -10.0;

    // Crafteo, Creativo & Filtros
    int craft_category = 0;                  // 0=Todos, 1=Herramientas, 2=Materiales, 3=Disponibles
    int craft_scroll_offset = 0;             // scroll para panel de crafting
    int creative_tab = 0;                    // 0=Bloques, 1=Items, 2=Herramientas, 3=Mobs
    int creative_scroll_offset = 0;          // scroll para catalogo creativo
    std::string tooltip_text = "";

    struct PickupToast {
        bool is_tool = false;
        bool is_item = false;
        uint8_t id = 0;
        Config::ToolType tool_type = Config::TOOL_PICKAXE;
        Config::ToolTier tool_tier = Config::TIER_WOOD;
        std::string label;
        int count = 0;
        float timer = 0.0f;
        float max_timer = 2.8f;
        float pop_anim = 0.0f;
    };
    std::vector<PickupToast> pickup_toasts;

    UI(Texture2D sheet, Texture2D items_sheet);
    ~UI();

    void update();
    void tick_furnaces();                    // Ejecutado en cada tick de 20 TPS
    void draw();
    void draw_survival_hud(int health, int max_health, float air_supply, float max_air, bool in_water, float hurt_flash_timer,
                           float stamina = 100.0f, float max_stamina = 100.0f, bool stamina_exhausted = false, float stamina_alpha = 0.0f);

    // Helpers de stats, comida y toasts QoL
    int get_slot_heal_amount(const InventorySlot& s) const;
    static int get_tool_melee_damage(Config::ToolType type, Config::ToolTier tier);
    static float get_tool_attack_speed(Config::ToolType type, Config::ToolTier tier);
    float get_tool_mining_speed(Config::ToolType type, Config::ToolTier tier) const;
    std::string build_tool_tooltip(Config::ToolType type, Config::ToolTier tier, int cur_dur, int max_dur) const;
    std::string build_slot_tooltip(const InventorySlot& s) const;
    void push_pickup_toast_block(uint8_t block_id, int count);
    void push_pickup_toast_item(uint8_t item_id, int count);
    void push_pickup_toast_tool(Config::ToolType type, Config::ToolTier tier);
    void update_and_draw_pickup_toasts(float dt);
    
    void toggle_inventory();
    void open_crafting_table(Vector3 pos);
    void open_chest(Vector3 pos);
    void open_furnace(Vector3 pos);
    void close_ui();
    void reset_for_world();
    void select_slot(int index);

    // Herramientas
    void add_tool(Config::ToolType type, Config::ToolTier tier, int durability = -1);
    void remove_active_tool();
    ToolSlot* get_active_tool();
    void cycle_tool(int direction);     // rueda del mouse en slot 0
    void cycle_block(int direction);    // rueda del mouse en slots 1-9

    // Armaduras
    int get_total_armor_defense() const;
    std::vector<std::string> damage_equipped_armor(int raw_damage);
    bool equip_armor_from_slot(InventorySlot& src);
    bool unequip_armor_slot(int slot_idx);
    void clear_armor_slots();

    // Bloques/Items/Huevos de Mobs
    void add_resource(uint8_t block_type, int count = 1);
    void add_item(uint8_t item_id, int count = 1, int durability = -1);
    void add_mob_spawn(int mob_def_idx, int count = 1);
    bool has_item(uint8_t item_id, int count = 1) const;
    int count_item(uint8_t item_id) const;
    int resolve_item_id(const InventorySlot& s) const;
    int resolve_mob_spawn_id(const InventorySlot& s) const;
    void give_or_select_block(uint8_t block_id);
    void give_or_select_mob_egg(int mob_def_idx);
    void clear_all_items();
    bool remove_item(uint8_t item_id, int count = 1);
    int count_block(uint8_t block_id) const;
    bool remove_block(uint8_t block_id, int count = 1);
    void consume_held_item();

    // Crafteo
    bool can_craft(int recipe_index) const;
    void craft(int recipe_index, int times = 1);

    // Cancelar arrastre de forma segura
    void cancel_drag();

    void draw_block_icon(uint8_t block_id, int x, int y, int size);
    void draw_tool_icon(Config::ToolType type, Config::ToolTier tier, int x, int y, int size);
    void draw_item_icon(uint8_t item_id, int x, int y, int size);
    void draw_mob_egg_icon(int mob_def_idx, int x, int y, int size);

private:
    void draw_hotbar();
    void draw_tool_hud();
    void draw_inventory_panel();
    void draw_creative_catalog_panel(int cat_x, int cat_y, int cat_w, int cat_h, int mouse_x, int mouse_y, bool is_l_click, bool is_r_click, bool is_shift);
    void draw_trash_slot(int trash_x, int trash_y, int slot_size, int mouse_x, int mouse_y, bool is_l_click);
    void draw_hotbar_row_section(int px, int hb_y, int mouse_x, int mouse_y, bool is_l_click, bool is_r_click, bool is_shift);
    void draw_armor_column(int ax, int ay, int mouse_x, int mouse_y, bool is_l_click, bool show_def_label = false);
    void draw_crafting_table_panel();
    void draw_chest_panel();
    void draw_furnace_panel();
    void draw_player_inventory_section(int px, int py, int mouse_x, int mouse_y, bool is_l_click, bool is_r_click, bool is_shift, bool show_tools = true);
};
