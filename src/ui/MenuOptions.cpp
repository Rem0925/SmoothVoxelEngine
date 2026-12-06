#include "ui/MenuOptions.hpp"
#include "ui/MenuManager.hpp"
#include "ui/MenuTheme.hpp"
#include "ui/KenneyUI.hpp"
#include "core/AudioManager.hpp"
#include "core/Config.hpp"
#include "core/json.hpp"
#include <raylib.h>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <string>

namespace {

const char* SETTINGS_FILE = "settings.json";
int active_tab = 0; // 0 = Video, 1 = Audio, 2 = Controles
int dragging_slider_id = -1;
bool dirty_save = false;

void apply_runtime_settings() {
    SetTargetFPS(Config::TARGET_FPS);
    if (Config::VSYNC_ENABLED) {
        if (!IsWindowState(FLAG_VSYNC_HINT)) SetWindowState(FLAG_VSYNC_HINT);
    } else {
        if (IsWindowState(FLAG_VSYNC_HINT)) ClearWindowState(FLAG_VSYNC_HINT);
    }
    bool is_borderless = IsWindowState(FLAG_BORDERLESS_WINDOWED_MODE);
    if (Config::FULLSCREEN_ENABLED != is_borderless) {
        ToggleBorderlessWindowed();
    }
}

bool draw_btn(const char* text, int x, int y, int w, int h, int fs = 16, bool accent = false) {
    Vector2 mouse = GetMousePosition();
    Rectangle rect = { (float)x, (float)y, (float)w, (float)h };
    bool hovered = CheckCollisionPointRec(mouse, rect);

    KenneyUI::draw_button(rect, hovered, accent, false);

    int tw = MeasureText(text, fs);
    int tx = x + (w - tw) / 2;
    int ty = y + (h - fs) / 2 - 1;
    DrawText(text, tx + 1, ty + 2, fs, Fade(BLACK, 0.72f));
    DrawText(text, tx, ty, fs, WHITE);

    if (hovered && IsMouseButtonPressed(MOUSE_LEFT_BUTTON)) {
        AudioManager::get().play(SoundType::UI_CLICK, 0.45f, 0.05f);
        return true;
    }
    return false;
}

bool draw_int_slider_row(int id, int px, int py, int panel_w, const char* label,
                         int& value, int min_v, int max_v, const char* val_text) {
    bool changed = false;
    int pad_x = px + 24;
    int inner_w = panel_w - 48;

    DrawText(label, pad_x, py, 16, WHITE);
    int vw = MeasureText(val_text, 16);
    DrawText(val_text, pad_x + inner_w - vw, py, 16, Color{ 165, 228, 255, 255 });

    int row_y = py + 22;
    int btn_w = 32;
    int gap = 8;
    int sx = pad_x + btn_w + gap;
    int sw = inner_w - (btn_w + gap) * 2;
    int sh = 30;

    if (draw_btn("-", pad_x, row_y, btn_w, sh, 18)) {
        if (value > min_v) { --value; changed = true; }
    }
    if (draw_btn("+", pad_x + inner_w - btn_w, row_y, btn_w, sh, 18)) {
        if (value < max_v) { ++value; changed = true; }
    }

    Vector2 mouse = GetMousePosition();
    Rectangle srect = { (float)sx, (float)row_y, (float)sw, (float)sh };
    bool hover = CheckCollisionPointRec(mouse, srect);

    if (hover && IsMouseButtonPressed(MOUSE_LEFT_BUTTON)) {
        dragging_slider_id = id;
        AudioManager::get().play(SoundType::UI_CLICK, 0.38f, 0.05f);
    }
    if (dragging_slider_id == id) {
        if (IsMouseButtonDown(MOUSE_LEFT_BUTTON)) {
            float t = std::clamp((mouse.x - (float)sx) / (float)sw, 0.0f, 1.0f);
            int nv = min_v + static_cast<int>(std::lround(t * (float)(max_v - min_v)));
            nv = std::clamp(nv, min_v, max_v);
            if (nv != value) {
                value = nv;
                dirty_save = true;
            }
        } else {
            dragging_slider_id = -1;
            if (dirty_save) changed = true;
        }
    } else if (hover) {
        float wheel = GetMouseWheelMove();
        if (wheel != 0.0f) {
            int nv = std::clamp(value + (wheel > 0.0f ? 1 : -1), min_v, max_v);
            if (nv != value) {
                value = nv;
                AudioManager::get().play(SoundType::UI_CLICK, 0.32f, 0.05f);
                changed = true;
            }
        }
    }

    float norm_t = (max_v > min_v) ? (float)(value - min_v) / (float)(max_v - min_v) : 0.0f;
    KenneyUI::draw_slider(srect, norm_t, hover, dragging_slider_id == id);
    return changed;
}

bool draw_float_slider_row(int id, int px, int py, int panel_w, const char* label,
                           float& value, float min_v, float max_v, float step, const char* val_text) {
    bool changed = false;
    int pad_x = px + 24;
    int inner_w = panel_w - 48;

    DrawText(label, pad_x, py, 16, WHITE);
    int vw = MeasureText(val_text, 16);
    DrawText(val_text, pad_x + inner_w - vw, py, 16, Color{ 165, 228, 255, 255 });

    int row_y = py + 22;
    int btn_w = 32;
    int gap = 8;
    int sx = pad_x + btn_w + gap;
    int sw = inner_w - (btn_w + gap) * 2;
    int sh = 30;

    if (draw_btn("-", pad_x, row_y, btn_w, sh, 18)) {
        float nv = std::clamp(value - step, min_v, max_v);
        if (std::abs(nv - value) > 1e-4f) { value = nv; changed = true; }
    }
    if (draw_btn("+", pad_x + inner_w - btn_w, row_y, btn_w, sh, 18)) {
        float nv = std::clamp(value + step, min_v, max_v);
        if (std::abs(nv - value) > 1e-4f) { value = nv; changed = true; }
    }

    Vector2 mouse = GetMousePosition();
    Rectangle srect = { (float)sx, (float)row_y, (float)sw, (float)sh };
    bool hover = CheckCollisionPointRec(mouse, srect);

    if (hover && IsMouseButtonPressed(MOUSE_LEFT_BUTTON)) {
        dragging_slider_id = id;
        AudioManager::get().play(SoundType::UI_CLICK, 0.38f, 0.05f);
    }
    if (dragging_slider_id == id) {
        if (IsMouseButtonDown(MOUSE_LEFT_BUTTON)) {
            float t = std::clamp((mouse.x - (float)sx) / (float)sw, 0.0f, 1.0f);
            float nv = min_v + t * (max_v - min_v);
            nv = std::clamp(std::round(nv / step) * step, min_v, max_v);
            if (std::abs(nv - value) > 1e-4f) {
                value = nv;
                dirty_save = true;
            }
        } else {
            dragging_slider_id = -1;
            if (dirty_save) changed = true;
        }
    } else if (hover) {
        float wheel = GetMouseWheelMove();
        if (wheel != 0.0f) {
            float nv = std::clamp(value + (wheel > 0.0f ? step : -step), min_v, max_v);
            if (std::abs(nv - value) > 1e-4f) {
                value = nv;
                AudioManager::get().play(SoundType::UI_CLICK, 0.32f, 0.05f);
                changed = true;
            }
        }
    }

    float norm_t = (max_v > min_v) ? (value - min_v) / (max_v - min_v) : 0.0f;
    KenneyUI::draw_slider(srect, norm_t, hover, dragging_slider_id == id);
    return changed;
}

bool draw_toggle_tile(int x, int y, int w, int h, const char* label, bool state) {
    std::string txt = std::string(label) + ": " + (state ? "SI" : "NO");
    return draw_btn(txt.c_str(), x, y, w, h, 14, state);
}

} // namespace

void MenuOptions::load_settings() {
    std::ifstream ifs(SETTINGS_FILE);
    if (!ifs.is_open()) return;
    try {
        nlohmann::json j;
        ifs >> j;
        if (j.contains("render_distance") && j["render_distance"].is_number_integer()) {
            Config::set_render_distance(j["render_distance"].get<int>());
        }
        if (j.contains("simulation_distance") && j["simulation_distance"].is_number_integer()) {
            Config::set_simulation_distance(j["simulation_distance"].get<int>());
        }
        if (j.contains("fov") && j["fov"].is_number()) {
            Config::FOV = std::clamp(j["fov"].get<float>(), 60.0f, 110.0f);
        }
        if (j.contains("mouse_sensitivity") && j["mouse_sensitivity"].is_number()) {
            Config::MOUSE_SENSITIVITY = std::clamp(j["mouse_sensitivity"].get<float>(), 0.05f, 0.45f);
        }
        if (j.contains("target_fps") && j["target_fps"].is_number_integer()) {
            int f = j["target_fps"].get<int>();
            if (f == 0 || f == 60 || f == 120 || f == 144 || f == 240) {
                Config::TARGET_FPS = f;
            }
        }
        if (j.contains("vsync") && j["vsync"].is_boolean()) {
            Config::VSYNC_ENABLED = j["vsync"].get<bool>();
        }
        if (j.contains("postprocess") && j["postprocess"].is_boolean()) {
            Config::POSTPROCESS_ENABLED = j["postprocess"].get<bool>();
        }
        if (j.contains("fullscreen") && j["fullscreen"].is_boolean()) {
            Config::FULLSCREEN_ENABLED = j["fullscreen"].get<bool>();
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
        if (j.contains("master_volume") && j["master_volume"].is_number()) {
            AudioManager::get().set_master_volume(j["master_volume"].get<float>());
        }
        if (j.contains("music_volume") && j["music_volume"].is_number()) {
            AudioManager::get().set_music_volume(j["music_volume"].get<float>());
        }
        if (j.contains("sfx_volume") && j["sfx_volume"].is_number()) {
            AudioManager::get().set_sfx_volume(j["sfx_volume"].get<float>());
        }
        if (j.contains("ambient_volume") && j["ambient_volume"].is_number()) {
            AudioManager::get().set_ambient_volume(j["ambient_volume"].get<float>());
        }
        apply_runtime_settings();
    } catch (...) {}
}

void MenuOptions::save_settings() {
    dragging_slider_id = -1;
    dirty_save = false;
    nlohmann::json j;
    {
        std::ifstream ifs(SETTINGS_FILE);
        if (ifs.is_open()) {
            try { ifs >> j; } catch (...) { j = nlohmann::json::object(); }
        }
    }
    if (!j.is_object()) j = nlohmann::json::object();
    j["render_distance"]     = Config::RENDER_DISTANCE;
    j["simulation_distance"] = Config::SIMULATION_DISTANCE;
    j["fov"]                 = Config::FOV;
    j["mouse_sensitivity"]   = Config::MOUSE_SENSITIVITY;
    j["target_fps"]          = Config::TARGET_FPS;
    j["vsync"]               = Config::VSYNC_ENABLED;
    j["fullscreen"]          = Config::FULLSCREEN_ENABLED;
    j["postprocess"]         = Config::POSTPROCESS_ENABLED;
    j["view_bobbing"]        = Config::VIEW_BOBBING;
    j["cozy_particles"]      = Config::COZY_PARTICLES_ENABLED;
    j["dynamic_hand_light"]  = Config::DYNAMIC_HAND_LIGHT;
    j["master_volume"]       = AudioManager::get().get_master_volume();
    j["music_volume"]        = AudioManager::get().get_music_volume();
    j["sfx_volume"]          = AudioManager::get().get_sfx_volume();
    j["ambient_volume"]      = AudioManager::get().get_ambient_volume();

    std::ofstream ofs(SETTINGS_FILE);
    if (ofs.is_open()) {
        ofs << j.dump(2) << std::endl;
    }
}

void MenuOptions::update(MenuManager& manager) {
    (void)manager;
}

void MenuOptions::draw(MenuManager& manager) {
    int sw = GetScreenWidth();
    int sh = GetScreenHeight();

    MenuTheme::draw_overlay(sw, sh);

    int panel_w = 580;
    int panel_h = 534;
    int px = (sw - panel_w) / 2;
    int py = (sh - panel_h) / 2;

    MenuTheme::draw_panel(px, py, panel_w, panel_h);

    const char* title = "Opciones";
    int title_w = MeasureText(title, 26);
    DrawText(title, px + (panel_w - title_w) / 2 + 1, py + 18, 26, Fade(BLACK, 0.65f));
    DrawText(title, px + (panel_w - title_w) / 2, py + 16, 26, MenuTheme::col_title);

    // Pestañas superiores (Video | Audio | Controles)
    int tab_gap = 10;
    int tab_w = (panel_w - 48 - tab_gap * 2) / 3;
    int tab_x0 = px + 24;
    int tab_y = py + 54;
    if (draw_btn("Video y Mundo", tab_x0,                    tab_y, tab_w, 34, 15, active_tab == 0)) active_tab = 0;
    if (draw_btn("Audio",         tab_x0 + tab_w + tab_gap,  tab_y, tab_w, 34, 15, active_tab == 1)) active_tab = 1;
    if (draw_btn("Controles",     tab_x0 + (tab_w + tab_gap) * 2, tab_y, tab_w, 34, 15, active_tab == 2)) active_tab = 2;

    int content_y = py + 102;
    bool need_save = false;

    if (active_tab == 0) {
        int rd_val = Config::RENDER_DISTANCE;
        const char* rd_txt = TextFormat("%d chunks (%d m)", rd_val, rd_val * Config::CHUNK_SIZE);
        if (draw_int_slider_row(0, px, content_y, panel_w, "Distancia de Renderizado", rd_val,
                                Config::MIN_RENDER_DISTANCE, Config::MAX_RENDER_DISTANCE, rd_txt)) {
            need_save = true;
        }
        Config::set_render_distance(rd_val);

        int sim_val = Config::SIMULATION_DISTANCE;
        int eff_sim = Config::get_simulation_distance();
        const char* sim_txt = (eff_sim < sim_val)
            ? TextFormat("%d chunks (efec. %d)", sim_val, eff_sim)
            : TextFormat("%d chunks (%d m)", sim_val, sim_val * Config::CHUNK_SIZE);
        if (draw_int_slider_row(1, px, content_y + 62, panel_w, "Distancia de Simulacion", sim_val,
                                Config::MIN_SIMULATION_DISTANCE, Config::MAX_SIMULATION_DISTANCE, sim_txt)) {
            need_save = true;
        }
        Config::set_simulation_distance(sim_val);

        float fov_val = Config::FOV;
        const char* fov_txt = TextFormat("%.0f deg", fov_val);
        if (draw_float_slider_row(2, px, content_y + 124, panel_w, "Campo de Vision (FOV)", fov_val,
                                  60.0f, 110.0f, 1.0f, fov_txt)) {
            need_save = true;
        }
        Config::FOV = fov_val;

        int col_gap = 12;
        int col_w = (panel_w - 48 - col_gap) / 2;
        int col0_x = px + 24;
        int col1_x = col0_x + col_w + col_gap;
        int ty0 = content_y + 194;
        int ty1 = ty0 + 42;
        int ty2 = ty1 + 42;
        int ty3 = ty2 + 42;

        std::string fps_lbl = (Config::TARGET_FPS <= 0)
            ? "Limite FPS: Ilimitado"
            : TextFormat("Limite FPS: %d", Config::TARGET_FPS);
        if (draw_btn(fps_lbl.c_str(), col0_x, ty0, col_w, 34, 14, Config::TARGET_FPS > 0)) {
            if (Config::TARGET_FPS == 0) Config::TARGET_FPS = 60;
            else if (Config::TARGET_FPS == 60) Config::TARGET_FPS = 120;
            else if (Config::TARGET_FPS == 120) Config::TARGET_FPS = 144;
            else if (Config::TARGET_FPS == 144) Config::TARGET_FPS = 240;
            else Config::TARGET_FPS = 0;
            apply_runtime_settings();
            need_save = true;
        }
        if (draw_toggle_tile(col1_x, ty0, col_w, 34, "VSync", Config::VSYNC_ENABLED)) {
            Config::VSYNC_ENABLED = !Config::VSYNC_ENABLED;
            apply_runtime_settings();
            need_save = true;
        }
        if (draw_toggle_tile(col0_x, ty1, col_w, 34, "Pantalla Completa", Config::FULLSCREEN_ENABLED)) {
            Config::FULLSCREEN_ENABLED = !Config::FULLSCREEN_ENABLED;
            apply_runtime_settings();
            need_save = true;
        }
        if (draw_toggle_tile(col1_x, ty1, col_w, 34, "Particulas Cozy", Config::COZY_PARTICLES_ENABLED)) {
            Config::COZY_PARTICLES_ENABLED = !Config::COZY_PARTICLES_ENABLED;
            need_save = true;
        }
        if (draw_toggle_tile(col0_x, ty2, col_w, 34, "Luz Dinamica Mano", Config::DYNAMIC_HAND_LIGHT)) {
            Config::DYNAMIC_HAND_LIGHT = !Config::DYNAMIC_HAND_LIGHT;
            need_save = true;
        }
        if (draw_toggle_tile(col1_x, ty2, col_w, 34, "Balanceo al Caminar", Config::VIEW_BOBBING)) {
            Config::VIEW_BOBBING = !Config::VIEW_BOBBING;
            need_save = true;
        }
        if (draw_toggle_tile(col0_x, ty3, col_w, 34, "Postprocesado (SSAO/Bloom)", Config::POSTPROCESS_ENABLED)) {
            Config::POSTPROCESS_ENABLED = !Config::POSTPROCESS_ENABLED;
            need_save = true;
        }
    } else if (active_tab == 1) {
        auto draw_vol_row = [&](int id, int y_off, const char* label, float cur_v, auto setter) {
            float v = cur_v * 100.0f;
            const char* txt = TextFormat("%d%%", (int)std::lround(v));
            bool ch = draw_float_slider_row(id, px, content_y + y_off, panel_w, label, v, 0.0f, 100.0f, 2.0f, txt);
            setter(v * 0.01f);
            if (ch) need_save = true;
        };

        draw_vol_row(10, 0,   "Volumen Maestro",      AudioManager::get().get_master_volume(),  [](float v) { AudioManager::get().set_master_volume(v); });
        draw_vol_row(11, 64,  "Musica Ambiental",     AudioManager::get().get_music_volume(),   [](float v) { AudioManager::get().set_music_volume(v); });
        draw_vol_row(12, 128, "Efectos y Pasos (SFX)",AudioManager::get().get_sfx_volume(),     [](float v) { AudioManager::get().set_sfx_volume(v); });
        draw_vol_row(13, 192, "Clima y Lluvia",       AudioManager::get().get_ambient_volume(), [](float v) { AudioManager::get().set_ambient_volume(v); });

        int tracks = AudioManager::get().get_music_track_count();
        std::string m_info = (tracks > 0)
            ? TextFormat("Pistas cargadas en assets/audio/music/: %d", tracks)
            : "Coloca pistas .mp3/.ogg/.wav en assets/audio/music/";
        DrawText(m_info.c_str(), px + 24, content_y + 266, 13, MenuTheme::col_desc);
        if (tracks > 0 && draw_btn("Siguiente Pista", px + 24, content_y + 288, 170, 32, 14, false)) {
            AudioManager::get().skip_music_track();
        }
    } else {
        float sens = Config::MOUSE_SENSITIVITY;
        const char* sens_txt = TextFormat("%d%%", (int)std::lround((sens / 0.15f) * 100.0f));
        if (draw_float_slider_row(20, px, content_y, panel_w, "Sensibilidad del Raton", sens,
                                  0.05f, 0.45f, 0.01f, sens_txt)) {
            need_save = true;
        }
        Config::MOUSE_SENSITIVITY = sens;

        if (draw_toggle_tile(px + 24, content_y + 68, panel_w - 48, 36, "Balanceo de Camara y Mano al Caminar", Config::VIEW_BOBBING)) {
            Config::VIEW_BOBBING = !Config::VIEW_BOBBING;
            need_save = true;
        }

        KenneyUI::draw_panel_light({ (float)(px + 24), (float)(content_y + 118), (float)(panel_w - 48), 196.0f },
                                   false, Color{ 165, 180, 200, 240 });
        int kx = px + 38;
        int ky = content_y + 130;
        DrawText("Controles del Juego", kx, ky, 16, WHITE);
        DrawText("W A S D : Moverse    |   Shift : Correr   |   Ctrl Izq : Agacharse", kx, ky + 26, 13, Color{ 230, 238, 248, 255 });
        DrawText("Espacio : Saltar     |   Q : Soltar item  |   Z : Zoom (OptiFine)", kx, ky + 48, 13, Color{ 230, 238, 248, 255 });
        DrawText("Click Izq : Minar / Colocar / Atacar", kx, ky + 70, 13, Color{ 230, 238, 248, 255 });
        DrawText("Click Der : Usar Cofre, Horno, Mesa, Puerta, Cama, Cubo", kx, ky + 92, 13, Color{ 230, 238, 248, 255 });
        DrawText("R : Cambiar modo Martillo   |   E : Inventario", kx, ky + 114, 13, Color{ 230, 238, 248, 255 });
        DrawText("F5 : Cambiar Camara (1ra / 3ra espalda / 3ra frente)", kx, ky + 136, 13, Color{ 230, 238, 248, 255 });
        DrawText("F3 : Info Debug   |   F3+G / F9 : Limites de Chunks   |   T : Chat", kx, ky + 158, 13, Color{ 230, 238, 248, 255 });
    }

    if (need_save) {
        save_settings();
    }

    int bot_gap = 12;
    int bot_w = (panel_w - 48 - bot_gap) / 2;
    int bot_y = py + panel_h - 54;
    if (draw_btn("Paquetes de Recursos", px + 24, bot_y, bot_w, 38, 16, false)) {
        if (dirty_save) save_settings();
        manager.opened_packs_from_options = true;
        manager.state = MENU_RESOURCE_PACKS;
        return;
    }
    if (draw_btn("Volver", px + 24 + bot_w + bot_gap, bot_y, bot_w, 38, 17, false)) {
        if (dirty_save) save_settings();
        manager.go_back();
        return;
    }
}
