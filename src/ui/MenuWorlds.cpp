#include "ui/MenuWorlds.hpp"
#include "ui/MenuManager.hpp"
#include "ui/MenuTheme.hpp"
#include "core/Config.hpp"
#include "core/json.hpp"
#include <raylib.h>
#include <filesystem>
#include <fstream>
#include <vector>
#include <algorithm>
#include <chrono>
#include <cctype>

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace {

const std::string WORLDS_ROOT = "worlds";

std::vector<WorldEntry> world_list;
int selected_idx = -1;
int scroll_offset = 0;
bool confirm_delete = false;
double last_click_time = -10.0;
int last_click_idx = -1;

// Estado de creacion de mundo
std::string input_name = "Nuevo Mundo";
std::string input_seed = "";
bool input_creative = false;
int active_field = 0; // 0 = nombre, 1 = semilla
float backspace_hold = 0.0f;

int64_t now_unix_seconds() {
    return static_cast<int64_t>(std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count());
}

std::string trim_copy(const std::string& s) {
    size_t a = 0;
    while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    size_t b = s.size();
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

std::string sanitize_folder_name(const std::string& name) {
    std::string out;
    out.reserve(name.size());
    for (char ch : name) {
        unsigned char uc = static_cast<unsigned char>(ch);
        if (std::isalnum(uc) || ch == '-' || ch == '_') {
            out.push_back(static_cast<char>(std::tolower(uc)));
        } else if (ch == ' ' && !out.empty() && out.back() != '_') {
            out.push_back('_');
        }
    }
    while (!out.empty() && out.back() == '_') out.pop_back();
    if (out.empty()) out = "mundo";
    return out;
}

bool draw_ui_btn(const char* text, int x, int y, int w, int h, float fs = 17.0f,
                 bool enabled = true, Color custom_bg = {0,0,0,0}, Color custom_line = {0,0,0,0}) {
    Vector2 mouse = GetMousePosition();
    bool hovered = enabled && CheckCollisionPointRec(mouse, { (float)x, (float)y, (float)w, (float)h });

    bool green_acc  = enabled && (custom_bg.a != 0 && custom_bg.g >= custom_bg.r + 20 && custom_bg.g >= custom_bg.b);
    bool danger_acc = enabled && (custom_bg.a != 0 && custom_bg.r >= custom_bg.g + 45 && custom_bg.r >= custom_bg.b + 30);
    KenneyUI::draw_button({ (float)x, (float)y, (float)w, (float)h }, hovered, green_acc, !enabled, danger_acc);
    if (hovered && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
        AudioManager::get().play(SoundType::UI_CLICK, 0.45f, 0.05f);
    }

    int tw = KenneyUI::measure_text(text, fs, true);
    KenneyUI::draw_text_shadow(text, (float)(x + (w - tw) / 2), (float)(y + (h - (int)fs) / 2 - 1),
                               fs, enabled ? WHITE : Color{ 148, 158, 174, 210 }, true, 2);
    (void)custom_line;
    return hovered && IsMouseButtonPressed(MOUSE_LEFT_BUTTON);
}

void begin_create_world() {
    int n = static_cast<int>(world_list.size()) + 1;
    input_name = "Mundo " + std::to_string(n);
    input_seed.clear();
    input_creative = false;
    active_field = 0;
    backspace_hold = 0.0f;
    while (GetCharPressed() > 0) {}
}

void append_text_input(std::string& target, size_t max_len, float dt) {
    int key = GetCharPressed();
    while (key > 0) {
        if (key >= 32 && key <= 126 && target.size() < max_len) {
            target.push_back(static_cast<char>(key));
        }
        key = GetCharPressed();
    }

    if (IsKeyPressed(KEY_BACKSPACE) && !target.empty()) {
        target.pop_back();
        backspace_hold = 0.36f;
    } else if (IsKeyDown(KEY_BACKSPACE) && !target.empty()) {
        backspace_hold -= dt;
        if (backspace_hold <= 0.0f) {
            target.pop_back();
            backspace_hold = 0.045f;
        }
    } else {
        backspace_hold = 0.0f;
    }
}

void create_and_launch_world(MenuManager& manager) {
    std::string final_name = trim_copy(input_name);
    if (final_name.empty()) final_name = "Nuevo Mundo";

    int final_seed = MenuWorlds::parse_seed_string(input_seed);

    fs::create_directories(WORLDS_ROOT);
    std::string base_folder = sanitize_folder_name(final_name);
    std::string folder = base_folder;
    int suffix = 2;
    while (fs::exists(WORLDS_ROOT + "/" + folder)) {
        folder = base_folder + "_" + std::to_string(suffix++);
    }

    std::string dir = WORLDS_ROOT + "/" + folder;
    fs::create_directories(dir);
    MenuWorlds::write_world_metadata(dir, final_name, final_seed, now_unix_seconds(), input_creative);
    MenuWorlds::scan_worlds();

    manager.selected_world_dir = dir;
    manager.selected_world_seed = final_seed;
    manager.selected_world_creative = input_creative;
    manager.wants_play_world = true;
}

} // namespace

int MenuWorlds::parse_seed_string(const std::string& text) {
    std::string trimmed = trim_copy(text);
    if (trimmed.empty()) {
        return Config::rand_int(1, 2000000000);
    }

    bool all_digits = true;
    size_t start = (trimmed[0] == '-' || trimmed[0] == '+') ? 1 : 0;
    if (start >= trimmed.size()) all_digits = false;
    for (size_t i = start; i < trimmed.size(); ++i) {
        if (!std::isdigit(static_cast<unsigned char>(trimmed[i]))) {
            all_digits = false;
            break;
        }
    }
    if (all_digits) {
        try {
            long long val = std::stoll(trimmed);
            return static_cast<int>(val);
        } catch (...) {}
    }

    // Hash FNV-1a 32-bit estilo Minecraft para semillas de texto
    uint32_t h = 2166136261U;
    for (unsigned char c : trimmed) {
        h ^= c;
        h *= 16777619U;
    }
    return static_cast<int>(h);
}

bool MenuWorlds::write_world_metadata(const std::string& world_dir, const std::string& display_name, int seed, int64_t last_played, bool default_creative) {
    try {
        fs::create_directories(world_dir);
        json j;
        std::string meta_path = world_dir + "/world.json";
        if (fs::exists(meta_path)) {
            std::ifstream ifs(meta_path);
            if (ifs.is_open()) {
                try { ifs >> j; } catch (...) { j = json::object(); }
            }
        }
        if (!j.is_object()) j = json::object();
        j["name"] = display_name.empty() ? fs::path(world_dir).filename().string() : display_name;
        j["seed"] = seed;
        j["last_played"] = (last_played > 0) ? last_played : now_unix_seconds();
        if (!j.contains("default_creative") || default_creative) {
            j["default_creative"] = default_creative;
        }

        std::ofstream ofs(meta_path);
        if (!ofs.is_open()) return false;
        ofs << j.dump(2) << std::endl;
        return true;
    } catch (...) {
        return false;
    }
}

void MenuWorlds::scan_worlds() {
    world_list.clear();
    selected_idx = -1;
    scroll_offset = 0;
    confirm_delete = false;

    fs::create_directories(WORLDS_ROOT);
    for (const auto& entry : fs::directory_iterator(WORLDS_ROOT)) {
        if (!entry.is_directory()) continue;

        std::string dir = entry.path().string();
        std::string folder = entry.path().filename().string();
        std::string meta_path = dir + "/world.json";
        std::string db_path = dir + "/chunks.db";
        std::string player_path = dir + "/player.json";

        if (!fs::exists(meta_path) && !fs::exists(db_path) && !fs::exists(player_path)) {
            continue;
        }

        WorldEntry we;
        we.folder_name = folder;
        we.dir_path = WORLDS_ROOT + "/" + folder;
        we.display_name = folder;
        we.seed = Config::DEFAULT_WORLD_SEED;
        we.last_played = 0;

        if (fs::exists(meta_path)) {
            std::ifstream ifs(meta_path);
            if (ifs.is_open()) {
                try {
                    json j;
                    ifs >> j;
                    we.display_name = j.value("name", folder);
                    we.seed = j.value("seed", Config::DEFAULT_WORLD_SEED);
                    we.last_played = j.value("last_played", int64_t(0));
                    we.default_creative = j.value("default_creative", false);
                    we.has_metadata = true;
                } catch (...) {}
            }
        } else {
            // Mundo existente anterior al selector (ej. world1)
            try {
                if (fs::exists(db_path)) {
                    auto ft = fs::last_write_time(db_path);
                    we.last_played = static_cast<int64_t>(ft.time_since_epoch().count());
                }
            } catch (...) {}
        }

        world_list.push_back(std::move(we));
    }

    std::sort(world_list.begin(), world_list.end(), [](const WorldEntry& a, const WorldEntry& b) {
        if (a.last_played != b.last_played) return a.last_played > b.last_played;
        return a.folder_name < b.folder_name;
    });

    if (!world_list.empty()) {
        selected_idx = 0;
    }
}

void MenuWorlds::update_select(MenuManager& manager) {
    (void)manager;
}

void MenuWorlds::draw_select(MenuManager& manager) {
    int sw = GetScreenWidth();
    int sh = GetScreenHeight();

    MenuTheme::draw_overlay(sw, sh);

    int panel_w = 640;
    int panel_h = 490;
    int px = (sw - panel_w) / 2;
    int py = (sh - panel_h) / 2;
    MenuTheme::draw_panel(px, py, panel_w, panel_h);
    KenneyUI::draw_banner({ (float)(px + 10), (float)(py + 10), (float)(panel_w - 20), 40.0f }, Color{ 70, 134, 102, 255 });

    const char* title = "SELECCIONAR MUNDO";
    int tw = KenneyUI::measure_text(title, 24.0f, true);
    KenneyUI::draw_text_shadow(title, (float)(px + (panel_w - tw) / 2), (float)(py + 19), 24.0f, WHITE, true, 2);

    int list_x = px + 20;
    int list_y = py + 62;
    int list_w = panel_w - 40;
    int list_h = panel_h - 150;
    int item_h = 68;
    int item_gap = 8;

    KenneyUI::draw_pixel_box(
        { (float)list_x, (float)list_y, (float)list_w, (float)list_h },
        Color{ 22, 26, 35, 248 }, MenuTheme::col_ink,
        Color{ 14, 18, 26, 255 }, Color{ 62, 72, 88, 255 }, 2, false
    );

    if (world_list.empty()) {
        const char* msg = "No hay mundos guardados todavía";
        int mw = KenneyUI::measure_text(msg, 18.0f, true);
        KenneyUI::draw_text_shadow(msg, (float)(list_x + (list_w - mw) / 2), (float)(list_y + list_h / 2 - 22), 18.0f, MenuTheme::col_desc, true, 1);
        const char* hint = "Pulsa 'Nuevo Mundo' para comenzar tu aventura";
        int hw = KenneyUI::measure_text(hint, 14.0f, false);
        KenneyUI::draw_text(hint, (float)(list_x + (list_w - hw) / 2), (float)(list_y + list_h / 2 + 8), 14.0f, Fade(MenuTheme::col_desc, 0.78f), false);
    } else {
        Vector2 mouse = GetMousePosition();
        BeginScissorMode(list_x + 4, list_y + 4, list_w - 8, list_h - 8);
        for (int i = 0; i < (int)world_list.size(); ++i) {
            int iy = list_y + 8 + i * (item_h + item_gap) - scroll_offset;
            if (iy + item_h < list_y || iy > list_y + list_h) continue;

            const auto& w = world_list[i];
            Rectangle row = { (float)(list_x + 10), (float)iy, (float)(list_w - 24), (float)item_h };
            bool is_sel = (i == selected_idx);
            bool hovered = CheckCollisionPointRec(mouse, row) && CheckCollisionPointRec(mouse, { (float)list_x, (float)list_y, (float)list_w, (float)list_h });

            Color bg     = is_sel ? Color{ 44, 76, 104, 255 } : (hovered ? MenuTheme::col_pack_hover : MenuTheme::col_pack_bg);
            Color border = is_sel ? Color{ 98, 218, 134, 255 } : MenuTheme::col_ink;
            Color hi     = is_sel ? Color{ 82, 134, 174, 255 } : Color{ 78, 90, 108, 255 };
            Color lo     = is_sel ? Color{ 26, 46, 66, 255 }   : Color{ 30, 36, 46, 255 };
            KenneyUI::draw_pixel_box(row, bg, border, hi, lo, 2, false);

            KenneyUI::draw_text_shadow(w.display_name.c_str(), (float)((int)row.x + 14), (float)(iy + 11), 20.0f, WHITE, true, 2);

            const char* mode_txt = w.default_creative ? "Creativo" : "Supervivencia";
            Color mode_bg = w.default_creative ? Color{ 38, 132, 76, 255 } : Color{ 148, 96, 42, 255 };
            Color mode_hi = w.default_creative ? Color{ 88, 198, 128, 255 } : Color{ 204, 146, 76, 255 };
            Color mode_lo = w.default_creative ? Color{ 22, 82, 46, 255 } : Color{ 96, 58, 24, 255 };
            int badge_w = KenneyUI::measure_text(mode_txt, 13.0f, true) + 16;
            int badge_x = (int)row.x + (int)row.width - badge_w - 14;
            KenneyUI::draw_pixel_box({ (float)badge_x, (float)(iy + 11), (float)badge_w, 22.0f }, mode_bg, MenuTheme::col_ink, mode_hi, mode_lo, 2, false);
            KenneyUI::draw_text_shadow(mode_txt, (float)(badge_x + 8), (float)(iy + 15), 13.0f, WHITE, true, 1);

            const char* sub = TextFormat("Semilla: %d", w.seed);
            KenneyUI::draw_text(sub, (float)((int)row.x + 14), (float)(iy + 40), 14.0f, MenuTheme::col_desc, false);

            if (hovered && IsMouseButtonPressed(MOUSE_LEFT_BUTTON)) {
                double now_t = GetTime();
                if (last_click_idx == i && (now_t - last_click_time) < 0.35) {
                    manager.selected_world_dir = w.dir_path;
                    manager.selected_world_seed = w.seed;
                    manager.selected_world_creative = w.default_creative;
                    manager.wants_play_world = true;
                    EndScissorMode();
                    return;
                }
                selected_idx = i;
                confirm_delete = false;
                last_click_idx = i;
                last_click_time = now_t;
            }
        }
        EndScissorMode();

        int total_h = 16 + (int)world_list.size() * (item_h + item_gap);
        if (total_h > list_h) {
            float wheel = GetMouseWheelMove();
            if (wheel != 0.0f) {
                scroll_offset -= static_cast<int>(wheel * 34.0f);
                scroll_offset = std::clamp(scroll_offset, 0, total_h - list_h);
            }
            int bar_h = std::max(24, (int)((float)list_h / total_h * list_h));
            int bar_y = list_y + (int)((float)scroll_offset / total_h * list_h);
            DrawRectangle(list_x + list_w - 10, list_y + 4, 6, list_h - 8, Color{ 14, 18, 26, 200 });
            DrawRectangle(list_x + list_w - 10, bar_y, 6, bar_h, Color{ 138, 158, 184, 230 });
        }
    }

    bool has_sel = (selected_idx >= 0 && selected_idx < (int)world_list.size());
    int row_y = py + panel_h - 68;
    int bw = 140;
    int bh = 44;
    int gap = 12;
    int start_x = px + (panel_w - (bw * 4 + gap * 3)) / 2;

    if (draw_ui_btn("Jugar Mundo", start_x, row_y, bw, bh, 16.0f, has_sel,
                    has_sel ? MenuTheme::col_btn_active : Color{0,0,0,0},
                    has_sel ? MenuTheme::col_btn_active_line : Color{0,0,0,0})) {
        const auto& w = world_list[selected_idx];
        manager.selected_world_dir = w.dir_path;
        manager.selected_world_seed = w.seed;
        manager.selected_world_creative = w.default_creative;
        manager.wants_play_world = true;
        return;
    }

    if (draw_ui_btn("Nuevo Mundo", start_x + (bw + gap), row_y, bw, bh, 16.0f, true)) {
        begin_create_world();
        manager.state = MENU_WORLD_CREATE;
        return;
    }

    const char* del_txt = confirm_delete ? "Confirmar" : "Eliminar";
    Color del_bg = confirm_delete ? Color{ 196, 56, 56, 255 } : Color{ 0, 0, 0, 0 };
    Color del_line = confirm_delete ? Color{ 240, 110, 110, 255 } : Color{ 0, 0, 0, 0 };
    if (draw_ui_btn(del_txt, start_x + (bw + gap) * 2, row_y, bw, bh, 16.0f, has_sel, del_bg, del_line)) {
        if (!confirm_delete) {
            confirm_delete = true;
        } else if (has_sel) {
            std::error_code ec;
            fs::remove_all(world_list[selected_idx].dir_path, ec);
            MenuWorlds::scan_worlds();
        }
    }

    if (draw_ui_btn("Volver", start_x + (bw + gap) * 3, row_y, bw, bh, 16.0f, true)) {
        confirm_delete = false;
        manager.go_back();
        return;
    }
}

void MenuWorlds::update_create(MenuManager& manager) {
    float dt = std::min(GetFrameTime(), 0.1f);
    if (IsKeyPressed(KEY_TAB)) {
        active_field ^= 1;
        while (GetCharPressed() > 0) {}
    }

    if (active_field == 0) {
        append_text_input(input_name, 28, dt);
    } else {
        append_text_input(input_seed, 24, dt);
    }

    if (IsKeyPressed(KEY_ENTER)) {
        create_and_launch_world(manager);
    }
}

void MenuWorlds::draw_create(MenuManager& manager) {
    int sw = GetScreenWidth();
    int sh = GetScreenHeight();

    MenuTheme::draw_overlay(sw, sh);

    int panel_w = 530;
    int panel_h = 432;
    int px = (sw - panel_w) / 2;
    int py = (sh - panel_h) / 2;
    MenuTheme::draw_panel(px, py, panel_w, panel_h);
    KenneyUI::draw_banner({ (float)(px + 10), (float)(py + 10), (float)(panel_w - 20), 40.0f }, Color{ 70, 134, 102, 255 });

    const char* title = "CREAR NUEVO MUNDO";
    int tw = KenneyUI::measure_text(title, 24.0f, true);
    KenneyUI::draw_text_shadow(title, (float)(px + (panel_w - tw) / 2), (float)(py + 19), 24.0f, WHITE, true, 2);

    int fx = px + 34;
    int fw = panel_w - 68;
    int fh = 40;
    Vector2 mouse = GetMousePosition();
    bool blink = (std::fmod(GetTime(), 1.0) < 0.55);

    // Campo 1: Nombre del Mundo
    KenneyUI::draw_text_shadow("Nombre del Mundo", (float)fx, (float)(py + 72), 16.0f, WHITE, false, 1);
    Rectangle name_box = { (float)fx, (float)(py + 96), (float)fw, (float)fh };
    KenneyUI::draw_pixel_input(name_box, active_field == 0);
    std::string shown_name = input_name + ((active_field == 0 && blink) ? "_" : "");
    KenneyUI::draw_text(shown_name.c_str(), (float)(fx + 12), (float)(py + 107), 18.0f, WHITE, false);
    if (CheckCollisionPointRec(mouse, name_box) && IsMouseButtonPressed(MOUSE_LEFT_BUTTON)) {
        active_field = 0;
        while (GetCharPressed() > 0) {}
    }

    // Campo 2: Semilla + Botón Aleatoria
    KenneyUI::draw_text_shadow("Semilla (número o texto, vacío = aleatoria)", (float)fx, (float)(py + 154), 16.0f, WHITE, false, 1);
    int seed_btn_w = 114;
    int seed_w = fw - seed_btn_w - 10;
    Rectangle seed_box = { (float)fx, (float)(py + 178), (float)seed_w, (float)fh };
    KenneyUI::draw_pixel_input(seed_box, active_field == 1);

    if (input_seed.empty() && active_field != 1) {
        KenneyUI::draw_text("Aleatoria", (float)(fx + 12), (float)(py + 189), 18.0f, Fade(MenuTheme::col_desc, 0.55f), false);
    } else {
        std::string shown_seed = input_seed + ((active_field == 1 && blink) ? "_" : "");
        KenneyUI::draw_text(shown_seed.c_str(), (float)(fx + 12), (float)(py + 189), 18.0f, WHITE, false);
    }
    if (CheckCollisionPointRec(mouse, seed_box) && IsMouseButtonPressed(MOUSE_LEFT_BUTTON)) {
        active_field = 1;
        while (GetCharPressed() > 0) {}
    }

    if (draw_ui_btn("Aleatoria", fx + seed_w + 10, py + 178, seed_btn_w, fh, 15.0f, true)) {
        input_seed = std::to_string(Config::rand_int(1, 2000000000));
        active_field = 1;
    }

    if (trim_copy(input_seed).empty()) {
        KenneyUI::draw_text("Semilla: se generará al azar al crear", (float)fx, (float)(py + 228), 14.0f, MenuTheme::col_desc, false);
    } else {
        int preview_seed = MenuWorlds::parse_seed_string(input_seed);
        KenneyUI::draw_text(TextFormat("Semilla efectiva: %d", preview_seed), (float)fx, (float)(py + 228), 14.0f, Color{ 140, 225, 160, 255 }, false);
    }

    const char* gm_lbl = input_creative ? "Modo de Juego: Creativo" : "Modo de Juego: Supervivencia";
    Color gm_bg = input_creative ? MenuTheme::col_btn_active : Color{ 0, 0, 0, 0 };
    Color gm_ln = input_creative ? MenuTheme::col_btn_active_line : Color{ 0, 0, 0, 0 };
    if (draw_ui_btn(gm_lbl, fx, py + 266, fw, 42, 16.0f, true, gm_bg, gm_ln)) {
        input_creative = !input_creative;
    }

    int bw = 196;
    int bh = 46;
    int gap = 24;
    int bx0 = px + (panel_w - (bw * 2 + gap)) / 2;
    int by = py + panel_h - 70;

    if (draw_ui_btn("Crear y Jugar", bx0, by, bw, bh, 18.0f, true, MenuTheme::col_btn_active, MenuTheme::col_btn_active_line)) {
        create_and_launch_world(manager);
        return;
    }
    if (draw_ui_btn("Cancelar", bx0 + bw + gap, by, bw, bh, 18.0f, true)) {
        manager.go_back();
        return;
    }
}
