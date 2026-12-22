#include "ui/MenuOptions.hpp"
#include "ui/MenuManager.hpp"
#include "ui/MenuTheme.hpp"
#include "core/Config.hpp"
#include "core/AudioManager.hpp"
#include "core/json.hpp"
#include "data/DatabaseIO.hpp"
#include <raylib.h>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <filesystem>

using json = nlohmann::json;
namespace fs = std::filesystem;

namespace {

int active_tab = 0; // 0 = Graficos, 1 = Audio, 2 = Controles
int dragging_slider = -1;
int rebinding_idx = -1;
bool applied_window_state = false;

struct BindingDef {
    const char* json_key;
    const char* label;
    int Config::KeyBindings::*member;
};

constexpr BindingDef kBindings[] = {
    { "move_forward",  "Avanzar",       &Config::KeyBindings::move_forward },
    { "move_back",     "Retroceder",    &Config::KeyBindings::move_back },
    { "move_left",     "Izquierda",     &Config::KeyBindings::move_left },
    { "move_right",    "Derecha",       &Config::KeyBindings::move_right },
    { "jump",          "Saltar / Nadar",&Config::KeyBindings::jump },
    { "sprint",        "Correr",        &Config::KeyBindings::sprint },
    { "crouch",        "Agacharse",     &Config::KeyBindings::crouch },
    { "hammer_mode",   "Modo Martillo", &Config::KeyBindings::hammer_mode },
    { "inventory",     "Inventario",    &Config::KeyBindings::inventory },
    { "drop_item",     "Soltar Objeto", &Config::KeyBindings::drop_item },
    { "zoom",          "Zoom",          &Config::KeyBindings::zoom },
    { "camera_mode",   "Cambiar Cámara",&Config::KeyBindings::camera_mode },
    { "chat",          "Abrir Chat",    &Config::KeyBindings::chat },
    { "debug_overlay", "Info (Debug)",  &Config::KeyBindings::debug_overlay },
    { "chunk_borders", "Bordes Chunks", &Config::KeyBindings::chunk_borders }
};
constexpr int kBindingCount = sizeof(kBindings) / sizeof(kBindings[0]);

int poll_rebind_key() {
    static constexpr int kModKeys[] = {
        KEY_LEFT_SHIFT, KEY_RIGHT_SHIFT,
        KEY_LEFT_CONTROL, KEY_RIGHT_CONTROL,
        KEY_LEFT_ALT, KEY_RIGHT_ALT
    };
    for (int mk : kModKeys) {
        if (IsKeyPressed(mk)) return mk;
    }
    int k = GetKeyPressed();
    if (k > 0 && k != KEY_ESCAPE) return k;
    return 0;
}

const int FPS_PRESETS[] = { 0, 30, 60, 90, 120, 144, 165, 240 };
constexpr int FPS_PRESET_COUNT = sizeof(FPS_PRESETS) / sizeof(FPS_PRESETS[0]);

const std::string SETTINGS_FILE = "settings.json";

void apply_runtime_settings() {
    if (Config::VSYNC_ENABLED) {
        SetWindowState(FLAG_VSYNC_HINT);
    } else {
        ClearWindowState(FLAG_VSYNC_HINT);
    }
    SetTargetFPS(Config::VSYNC_ENABLED ? 0 : Config::TARGET_FPS);

    bool currently_fs = IsWindowFullscreen();
    if (Config::FULLSCREEN_ENABLED != currently_fs) {
        ToggleFullscreen();
    }
    applied_window_state = true;
}

bool draw_small_btn(const char* text, int x, int y, int w, int h, bool active = false, float fs = 16.0f) {
    Vector2 mouse = GetMousePosition();
    Rectangle r = { (float)x, (float)y, (float)w, (float)h };
    bool hover = CheckCollisionPointRec(mouse, r);

    Color bg = active ? MenuTheme::col_btn_active : Color{ 0, 0, 0, 0 };
    Color ln = active ? MenuTheme::col_btn_active_line : Color{ 0, 0, 0, 0 };
    MenuTheme::draw_button(r, hover, bg, ln);

    int tw = KenneyUI::measure_text(text, fs, true);
    KenneyUI::draw_text_shadow(text, (float)(x + (w - tw) / 2), (float)(y + (h - (int)fs) / 2 - 1), fs, WHITE, true, 2);
    return hover && IsMouseButtonPressed(MOUSE_LEFT_BUTTON);
}

void draw_section_card(int x, int y, int w, int h, const char* title) {
    KenneyUI::draw_panel_light({ (float)x, (float)y, (float)w, (float)h }, false);
    KenneyUI::draw_text_shadow(title, (float)(x + 14), (float)(y + 9), 15.0f, Color{ 138, 224, 168, 255 }, true, 1);
    DrawRectangle(x + 12, y + 28, w - 24, 2, Color{ 26, 32, 42, 235 });
    DrawRectangle(x + 12, y + 30, w - 24, 2, Color{ 76, 88, 104, 180 });
}

bool draw_toggle_tile(int x, int y, int w, int h, const char* label, bool value) {
    Vector2 mouse = GetMousePosition();
    Rectangle r = { (float)x, (float)y, (float)w, (float)h };
    bool hover = CheckCollisionPointRec(mouse, r);

    MenuTheme::draw_button(r, hover, {0,0,0,0}, {0,0,0,0});

    KenneyUI::draw_text_shadow(label, (float)(x + 12), (float)(y + (h - 15) / 2 - 1), 15.0f, Color{ 238, 244, 250, 255 }, false, 1);

    // Insignia ON / OFF pixelada a la derecha
    const char* badge = value ? "SI" : "NO";
    int pill_w = 48;
    int pill_h = 24;
    int pill_x = x + w - pill_w - 10;
    int pill_y = y + (h - pill_h) / 2 - 1;
    Color pill_bg = value ? Color{ 38, 152, 82, 255 } : Color{ 44, 52, 64, 255 };
    Color pill_hi = value ? Color{ 98, 218, 134, 255 } : Color{ 72, 82, 98, 255 };
    Color pill_lo = value ? Color{ 22, 98, 52, 255 } : Color{ 24, 29, 38, 255 };
    KenneyUI::draw_pixel_box({ (float)pill_x, (float)pill_y, (float)pill_w, (float)pill_h }, pill_bg, MenuTheme::col_ink, pill_hi, pill_lo, 2, false);

    int bw = KenneyUI::measure_text(badge, 13.0f, true);
    KenneyUI::draw_text_shadow(badge, (float)(pill_x + (pill_w - bw) / 2), (float)(pill_y + 5), 13.0f, value ? WHITE : MenuTheme::col_desc, true, 1);

    return hover && IsMouseButtonPressed(MOUSE_LEFT_BUTTON);
}

bool draw_slider_float(int id, const char* label, const char* value_str,
                       int x, int y, int w, float& val, float min_v, float max_v,
                       const char* hint_left = nullptr, const char* hint_right = nullptr) {
    KenneyUI::draw_text_shadow(label, (float)x, (float)y, 15.0f, Color{ 238, 244, 250, 255 }, false, 1);
    int vw = KenneyUI::measure_text(value_str, 15.0f, true);
    KenneyUI::draw_text_shadow(value_str, (float)(x + w - vw), (float)y, 15.0f, Color{ 148, 232, 168, 255 }, true, 1);

    int bar_y = y + 23;
    int bar_h = 12;
    Rectangle hit = { (float)(x - 6), (float)(bar_y - 7), (float)(w + 12), (float)(bar_h + 14) };
    Vector2 mouse = GetMousePosition();
    bool hover = CheckCollisionPointRec(mouse, hit);

    bool changed = false;
    if (hover && IsMouseButtonPressed(MOUSE_LEFT_BUTTON)) {
        dragging_slider = id;
    }
    if (dragging_slider == id) {
        if (IsMouseButtonDown(MOUSE_LEFT_BUTTON)) {
            float t = std::clamp((mouse.x - (float)x) / (float)w, 0.0f, 1.0f);
            float nv = min_v + t * (max_v - min_v);
            if (std::abs(nv - val) > 1e-4f) {
                val = nv;
                changed = true;
            }
        } else {
            dragging_slider = -1;
        }
    }

    float norm = (max_v > min_v) ? std::clamp((val - min_v) / (max_v - min_v), 0.0f, 1.0f) : 0.0f;
    KenneyUI::draw_slider({ (float)x, (float)bar_y, (float)w, (float)bar_h }, norm, hover, dragging_slider == id);

    if (hint_left) {
        KenneyUI::draw_text(hint_left, (float)x, (float)(bar_y + 15), 12.0f, Color{ 168, 182, 200, 220 }, false);
    }
    if (hint_right) {
        int rw = KenneyUI::measure_text(hint_right, 12.0f, false);
        KenneyUI::draw_text(hint_right, (float)(x + w - rw), (float)(bar_y + 15), 12.0f, Color{ 168, 182, 200, 220 }, false);
    }

    return changed;
}

bool draw_slider_int(int id, const char* label, const char* value_str,
                     int x, int y, int w, int& val, int min_v, int max_v,
                     const char* hint_left = nullptr, const char* hint_right = nullptr) {
    float fv = static_cast<float>(val);
    bool moved = draw_slider_float(id, label, value_str, x, y, w, fv, static_cast<float>(min_v), static_cast<float>(max_v), hint_left, hint_right);
    int nv = static_cast<int>(std::round(fv));
    if (nv != val) {
        val = std::clamp(nv, min_v, max_v);
        return true;
    }
    return moved;
}

bool draw_rebind_row(int x, int y, int w, const char* key_txt, const char* desc_txt, bool listening) {
    int badge_w = 114;
    int badge_h = 26;
    Rectangle r = { (float)x, (float)y, (float)badge_w, (float)badge_h };
    Vector2 mouse = GetMousePosition();
    bool hover = CheckCollisionPointRec(mouse, r);

    Color bg = listening ? Color{ 104, 78, 22, 255 } : (hover ? Color{ 56, 68, 86, 255 } : Color{ 36, 44, 56, 255 });
    Color hi = listening ? Color{ 246, 212, 92, 255 } : (hover ? Color{ 112, 134, 162, 255 } : Color{ 76, 92, 114, 255 });
    Color lo = listening ? Color{ 58, 42, 10, 255 } : Color{ 20, 25, 34, 255 };
    KenneyUI::draw_pixel_box(r, bg, MenuTheme::col_ink, hi, lo, 2, false);

    const char* show_txt = listening ? "Pulsa..." : key_txt;
    int kw = KenneyUI::measure_text(show_txt, 13.0f, true);
    Color txt_col = listening ? Color{ 255, 240, 160, 255 } : Color{ 246, 218, 118, 255 };
    KenneyUI::draw_text_shadow(show_txt, (float)(x + (badge_w - kw) / 2), (float)(y + 6), 13.0f, txt_col, true, 1);
    KenneyUI::draw_text_shadow(desc_txt, (float)(x + badge_w + 10), (float)(y + 6), 15.0f, Color{ 232, 238, 246, 255 }, false, 1);
    (void)w;
    if (hover && IsMouseButtonPressed(MOUSE_LEFT_BUTTON)) {
        AudioManager::get().play(SoundType::UI_CLICK, 0.45f, 0.05f);
        return true;
    }
    return false;
}

} // namespace

void MenuOptions::load_settings() {
    // El estilo Pixel Art 3D es permanente en el juego
    Config::PIXEL_ART_ENABLED = true;

    if (!fs::exists(SETTINGS_FILE)) {
        apply_runtime_settings();
        return;
    }

    try {
        std::ifstream f(SETTINGS_FILE);
        json j;
        f >> j;

        if (j.contains("render_distance") && j["render_distance"].is_number_integer()) {
            Config::set_render_distance(j["render_distance"].get<int>());
        }
        if (j.contains("simulation_distance") && j["simulation_distance"].is_number_integer()) {
            Config::set_simulation_distance(j["simulation_distance"].get<int>());
        }
        if (j.contains("fov") && j["fov"].is_number()) {
            Config::FOV = std::clamp(j["fov"].get<float>(), 60.0f, 110.0f);
        }
        if (j.contains("target_fps") && j["target_fps"].is_number_integer()) {
            Config::TARGET_FPS = std::clamp(j["target_fps"].get<int>(), 0, 240);
        }
        if (j.contains("vsync") && j["vsync"].is_boolean()) {
            Config::VSYNC_ENABLED = j["vsync"].get<bool>();
        }
        if (j.contains("fullscreen") && j["fullscreen"].is_boolean()) {
            Config::FULLSCREEN_ENABLED = j["fullscreen"].get<bool>();
        }
        if (j.contains("mouse_sensitivity") && j["mouse_sensitivity"].is_number()) {
            Config::MOUSE_SENSITIVITY = std::clamp(j["mouse_sensitivity"].get<float>(), 0.04f, 0.45f);
        }
        if (j.contains("view_bobbing") && j["view_bobbing"].is_boolean()) {
            Config::VIEW_BOBBING = j["view_bobbing"].get<bool>();
        }
        if (j.contains("cozy_particles") && j["cozy_particles"].is_boolean()) {
            Config::COZY_PARTICLES_ENABLED = j["cozy_particles"].get<bool>();
        }
        if (j.contains("dynamic_hand_light") && j["dynamic_hand_light"].is_boolean()) {
            Config::DYNAMIC_HAND_LIGHT = j["dynamic_hand_light"].get<bool>();
        }
        if (j.contains("postprocess_enabled") && j["postprocess_enabled"].is_boolean()) {
            Config::POSTPROCESS_ENABLED = j["postprocess_enabled"].get<bool>();
        }
        if (j.contains("master_volume") && j["master_volume"].is_number()) {
            AudioManager::get().set_master_volume(j["master_volume"].get<float>());
        }
        if (j.contains("sfx_volume") && j["sfx_volume"].is_number()) {
            AudioManager::get().set_sfx_volume(j["sfx_volume"].get<float>());
        }
        if (j.contains("music_volume") && j["music_volume"].is_number()) {
            AudioManager::get().set_music_volume(j["music_volume"].get<float>());
        }
        if (j.contains("keys") && j["keys"].is_object()) {
            const auto& kj = j["keys"];
            for (const auto& b : kBindings) {
                if (kj.contains(b.json_key) && kj[b.json_key].is_number_integer()) {
                    int kv = kj[b.json_key].get<int>();
                    if (kv > 0 && kv != KEY_ESCAPE) {
                        Config::KEYS.*(b.member) = kv;
                    }
                }
            }
        }
    } catch (...) {
        // Usar valores por defecto si el JSON estuviese corrupto
    }

    apply_runtime_settings();
}

void MenuOptions::save_settings() {
    json j;
    j["render_distance"]     = Config::RENDER_DISTANCE;
    j["simulation_distance"] = Config::SIMULATION_DISTANCE;
    j["fov"]                 = Config::FOV;
    j["target_fps"]          = Config::TARGET_FPS;
    j["vsync"]               = Config::VSYNC_ENABLED;
    j["fullscreen"]          = Config::FULLSCREEN_ENABLED;
    j["mouse_sensitivity"]   = Config::MOUSE_SENSITIVITY;
    j["view_bobbing"]        = Config::VIEW_BOBBING;
    j["cozy_particles"]      = Config::COZY_PARTICLES_ENABLED;
    j["dynamic_hand_light"]  = Config::DYNAMIC_HAND_LIGHT;
    j["postprocess_enabled"] = Config::POSTPROCESS_ENABLED;
    j["master_volume"]       = AudioManager::get().get_master_volume();
    j["sfx_volume"]          = AudioManager::get().get_sfx_volume();
    j["music_volume"]        = AudioManager::get().get_music_volume();
    json kj = json::object();
    for (const auto& b : kBindings) {
        kj[b.json_key] = Config::KEYS.*(b.member);
    }
    j["keys"] = kj;

    DatabaseIO::atomic_write_file(SETTINGS_FILE, j.dump(2) + "\n");
}

bool MenuOptions::is_rebinding() {
    return rebinding_idx >= 0;
}

void MenuOptions::cancel_rebind() {
    rebinding_idx = -1;
}

void MenuOptions::update(MenuManager& manager) {
    (void)manager;
}

void MenuOptions::draw(MenuManager& manager) {
    if (!applied_window_state) {
        apply_runtime_settings();
    }

    int sw = GetScreenWidth();
    int sh = GetScreenHeight();

    MenuTheme::draw_overlay(sw, sh);

    int panel_w = std::min(820, sw - 56);
    int panel_h = std::min(620, sh - 44);
    int px = (sw - panel_w) / 2;
    int py = (sh - panel_h) / 2;

    MenuTheme::draw_panel(px, py, panel_w, panel_h);
    KenneyUI::draw_banner({ (float)(px + 10), (float)(py + 10), (float)(panel_w - 20), 40.0f }, Color{ 70, 128, 152, 255 });

    const char* title = "OPCIONES";
    int tw = KenneyUI::measure_text(title, 24.0f, true);
    KenneyUI::draw_text_shadow(title, (float)(px + (panel_w - tw) / 2), (float)(py + 19), 24.0f, WHITE, true, 2);

    // Pestañas superiores
    int tab_gap = 12;
    int tab_w = 186;
    int tab_h = 38;
    int tabs_total = tab_w * 3 + tab_gap * 2;
    int tab_x0 = px + (panel_w - tabs_total) / 2;
    int tab_y = py + 62;

    if (draw_small_btn("Gráficos", tab_x0, tab_y, tab_w, tab_h, active_tab == 0, 17.0f)) {
        active_tab = 0;
        dragging_slider = -1;
        rebinding_idx = -1;
    }
    if (draw_small_btn("Audio", tab_x0 + tab_w + tab_gap, tab_y, tab_w, tab_h, active_tab == 1, 17.0f)) {
        active_tab = 1;
        dragging_slider = -1;
        rebinding_idx = -1;
    }
    if (draw_small_btn("Controles", tab_x0 + (tab_w + tab_gap) * 2, tab_y, tab_w, tab_h, active_tab == 2, 17.0f)) {
        active_tab = 2;
        dragging_slider = -1;
        rebinding_idx = -1;
    }

    int cx = px + 26;
    int cw = panel_w - 52;
    int cy = tab_y + tab_h + 14;
    bool changed = false;

    if (active_tab == 0) {
        // ---- Tarjeta 1: Rendimiento y Visión (2 columnas) ----
        int card1_h = 194;
        draw_section_card(cx, cy, cw, card1_h, "RENDIMIENTO Y VISIÓN");

        int col_gap = 26;
        int col_w = (cw - 28 - col_gap) / 2;
        int col0_x = cx + 14;
        int col1_x = col0_x + col_w + col_gap;
        int row0_y = cy + 40;
        int row1_y = row0_y + 72;

        // Columna Izquierda: Distancia de Renderizado + Distancia de Simulación
        int rd = Config::RENDER_DISTANCE;
        if (draw_slider_int(1, "Renderizado",
                            TextFormat("%d chunks", rd),
                            col0_x, row0_y, col_w, rd,
                            Config::MIN_RENDER_DISTANCE, Config::MAX_RENDER_DISTANCE,
                            "Rápido", "Más lejos")) {
            Config::set_render_distance(rd);
            changed = true;
        }

        int sd = Config::SIMULATION_DISTANCE;
        int sd_eff = Config::get_simulation_distance();
        const char* sd_lbl = (sd_eff < sd)
            ? TextFormat("%d (ef. %d)", sd, sd_eff)
            : TextFormat("%d chunks", sd);
        if (draw_slider_int(6, "Simulación",
                            sd_lbl,
                            col0_x, row1_y, col_w, sd,
                            Config::MIN_SIMULATION_DISTANCE, Config::MAX_SIMULATION_DISTANCE,
                            "Fluido", "Más vida")) {
            Config::set_simulation_distance(sd);
            changed = true;
        }

        // Columna Derecha: FOV + Límite de FPS
        if (draw_slider_float(2, "Campo de Visión (FOV)",
                              TextFormat("%d°", (int)std::round(Config::FOV)),
                              col1_x, row0_y, col_w, Config::FOV, 60.0f, 110.0f,
                              "60°", "110°")) {
            Config::FOV = std::round(Config::FOV);
            changed = true;
        }

        int fps_idx = 0;
        int best_diff = 999999;
        for (int i = 0; i < FPS_PRESET_COUNT; ++i) {
            int d = std::abs(FPS_PRESETS[i] - Config::TARGET_FPS);
            if (d < best_diff) { best_diff = d; fps_idx = i; }
        }
        const char* fps_str = (Config::TARGET_FPS <= 0) ? "Sin límite" : TextFormat("%d FPS", Config::TARGET_FPS);
        if (draw_slider_int(3, "Límite de FPS",
                            Config::VSYNC_ENABLED ? "V-Sync" : fps_str,
                            col1_x, row1_y, col_w, fps_idx, 0, FPS_PRESET_COUNT - 1,
                            "Ilimitado", "240 FPS")) {
            Config::TARGET_FPS = FPS_PRESETS[std::clamp(fps_idx, 0, FPS_PRESET_COUNT - 1)];
            if (!Config::VSYNC_ENABLED) SetTargetFPS(Config::TARGET_FPS);
            changed = true;
        }

        // ---- Tarjeta 2: Pantalla y Efectos (rejilla simétrica 3x2) ----
        int card2_y = cy + card1_h + 14;
        int card2_h = 186;
        draw_section_card(cx, card2_y, cw, card2_h, "PANTALLA Y EFECTOS");

        int btn_h = 38;
        int ty0 = card2_y + 42;
        int ty1 = ty0 + btn_h + 10;
        int ty2 = ty1 + btn_h + 10;

        if (draw_toggle_tile(col0_x, ty0, col_w, btn_h, "V-Sync", Config::VSYNC_ENABLED)) {
            Config::VSYNC_ENABLED = !Config::VSYNC_ENABLED;
            apply_runtime_settings();
            changed = true;
        }
        if (draw_toggle_tile(col1_x, ty0, col_w, btn_h, "Pantalla Completa", Config::FULLSCREEN_ENABLED)) {
            Config::FULLSCREEN_ENABLED = !Config::FULLSCREEN_ENABLED;
            apply_runtime_settings();
            changed = true;
        }
        if (draw_toggle_tile(col0_x, ty1, col_w, btn_h, "Balanceo de Cámara", Config::VIEW_BOBBING)) {
            Config::VIEW_BOBBING = !Config::VIEW_BOBBING;
            changed = true;
        }
        if (draw_toggle_tile(col1_x, ty1, col_w, btn_h, "Partículas Ambientales", Config::COZY_PARTICLES_ENABLED)) {
            Config::COZY_PARTICLES_ENABLED = !Config::COZY_PARTICLES_ENABLED;
            changed = true;
        }
        if (draw_toggle_tile(col0_x, ty2, col_w, btn_h, "Luz Dinámica en Mano", Config::DYNAMIC_HAND_LIGHT)) {
            Config::DYNAMIC_HAND_LIGHT = !Config::DYNAMIC_HAND_LIGHT;
            changed = true;
        }
        if (draw_toggle_tile(col1_x, ty2, col_w, btn_h, "Postprocesado Visual", Config::POSTPROCESS_ENABLED)) {
            Config::POSTPROCESS_ENABLED = !Config::POSTPROCESS_ENABLED;
            changed = true;
        }
    } else if (active_tab == 1) {
        // ---- Tarjeta Audio: Mezclador ----
        int card1_h = 228;
        draw_section_card(cx, cy, cw, card1_h, "VOLUMEN Y MEZCLA");
        int sx = cx + 18;
        int sw_in = cw - 36;
        int sy = cy + 44;

        float mv = AudioManager::get().get_master_volume();
        if (draw_slider_float(10, "Volumen Maestro", TextFormat("%d%%", (int)std::round(mv * 100.0f)),
                              sx, sy, sw_in, mv, 0.0f, 1.0f)) {
            AudioManager::get().set_master_volume(mv);
            changed = true;
        }

        float sv = AudioManager::get().get_sfx_volume();
        if (draw_slider_float(11, "Efectos de Sonido", TextFormat("%d%%", (int)std::round(sv * 100.0f)),
                              sx, sy + 60, sw_in, sv, 0.0f, 1.0f)) {
            AudioManager::get().set_sfx_volume(sv);
            changed = true;
        }

        float muv = AudioManager::get().get_music_volume();
        if (draw_slider_float(12, "Música de Fondo", TextFormat("%d%%", (int)std::round(muv * 100.0f)),
                              sx, sy + 120, sw_in, muv, 0.0f, 1.0f)) {
            AudioManager::get().set_music_volume(muv);
            changed = true;
        }

        // ---- Tarjeta Banda Sonora ----
        int card2_y = cy + card1_h + 14;
        int card2_h = 136;
        draw_section_card(cx, card2_y, cw, card2_h, "BANDA SONORA");

        int track_count = AudioManager::get().get_music_track_count();
        std::string cur_track = AudioManager::get().get_current_track_name();
        const char* status_txt = (track_count == 0)
            ? "Sin pistas de música disponibles"
            : TextFormat("Sonando ahora: %s  (%d pistas)", cur_track.empty() ? "—" : cur_track.c_str(), track_count);
        KenneyUI::draw_text_shadow(status_txt, (float)(cx + 16), (float)(card2_y + 44), 15.0f, Color{ 230, 238, 248, 255 }, false, 1);

        if (track_count > 0) {
            if (draw_small_btn("Siguiente Pista", cx + 16, card2_y + 76, 178, 38, false, 15.0f)) {
                AudioManager::get().skip_music_track();
            }
            KenneyUI::draw_text("Reproducción aleatoria de banda sonora", (float)(cx + 210), (float)(card2_y + 88), 14.0f, MenuTheme::col_desc, false);
        }
    } else {
        // ---- Tarjeta Sensibilidad ----
        int card1_h = 98;
        draw_section_card(cx, cy, cw, card1_h, "RATÓN Y CÁMARA");
        float sens_pct = (Config::MOUSE_SENSITIVITY - 0.04f) / (0.45f - 0.04f);
        if (draw_slider_float(20, "Sensibilidad del Ratón",
                              TextFormat("%d%%", (int)std::round(sens_pct * 200.0f)),
                              cx + 18, cy + 37, cw - 36, Config::MOUSE_SENSITIVITY, 0.04f, 0.45f,
                              "Preciso", "Rápido")) {
            changed = true;
        }

        // ---- Tarjeta Asignación de Teclas ----
        int card2_y = cy + card1_h + 12;
        int card2_h = 318;
        draw_section_card(cx, card2_y, cw, card2_h, "TECLAS (CLIC PARA CAMBIAR, ESC CANCELA)");

        if (draw_small_btn("Restablecer", cx + cw - 124, card2_y + 4, 112, 22, false, 12.0f)) {
            Config::KEYS = Config::KeyBindings{};
            rebinding_idx = -1;
            changed = true;
        }

        if (rebinding_idx >= 0 && rebinding_idx < kBindingCount) {
            int new_key = poll_rebind_key();
            if (new_key > 0) {
                int old_key = Config::KEYS.*(kBindings[rebinding_idx].member);
                for (int i = 0; i < kBindingCount; ++i) {
                    if (i != rebinding_idx && Config::KEYS.*(kBindings[i].member) == new_key) {
                        Config::KEYS.*(kBindings[i].member) = old_key;
                        break;
                    }
                }
                Config::KEYS.*(kBindings[rebinding_idx].member) = new_key;
                rebinding_idx = -1;
                changed = true;
            }
        }

        int col_gap = 20;
        int col_w = (cw - 28 - col_gap) / 2;
        int lx = cx + 14;
        int rx = lx + col_w + col_gap;
        int ry = card2_y + 39;
        int row_step = 33;
        int clicked_idx = -1;
        for (int i = 0; i < kBindingCount; ++i) {
            int col = i / 8;
            int row = i % 8;
            int rx_pos = (col == 0) ? lx : rx;
            int ry_pos = ry + row * row_step;
            const char* kname = Config::get_key_name(Config::KEYS.*(kBindings[i].member));
            if (draw_rebind_row(rx_pos, ry_pos, col_w, kname, kBindings[i].label, rebinding_idx == i)) {
                clicked_idx = i;
            }
        }
        if (clicked_idx >= 0) {
            rebinding_idx = (rebinding_idx == clicked_idx) ? -1 : clicked_idx;
            // Descartar pulsaciones pendientes antes de capturar la nueva tecla
            while (GetKeyPressed() > 0) {}
        }
    }

    if (changed) {
        save_settings();
    }

    // Botón inferior Volver
    int back_w = 220;
    int back_h = 44;
    int back_x = px + (panel_w - back_w) / 2;
    int back_y = py + panel_h - 60;
    if (draw_small_btn("Listo", back_x, back_y, back_w, back_h, true, 18.0f)) {
        save_settings();
        dragging_slider = -1;
        rebinding_idx = -1;
        manager.go_back();
    }
}
