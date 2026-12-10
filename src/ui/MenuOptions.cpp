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

template <typename StepFn, typename DragFn, typename WheelFn>
bool draw_slider_row_core(int id, int card_x, int py, int card_w, const char* label,
                          const char* val_text, float norm_t,
                          StepFn&& on_step, DragFn&& on_drag, WheelFn&& on_wheel) {
    bool changed = false;
    const int pad_x = card_x + 16;
    const int inner_w = card_w - 32;

    DrawText(label, pad_x + 1, py + 1, 15, Fade(BLACK, 0.55f));
    DrawText(label, pad_x, py, 15, WHITE);
    int vw = MeasureText(val_text, 15);
    DrawText(val_text, pad_x + inner_w - vw, py, 15, Color{ 165, 228, 255, 255 });

    const int row_y = py + 21;
    const int btn_w = 32;
    const int gap = 8;
    const int sx = pad_x + btn_w + gap;
    const int sw = inner_w - (btn_w + gap) * 2;
    const int sh = 28;

    if (draw_btn("-", pad_x, row_y, btn_w, sh, 17)) {
        if (on_step(-1)) changed = true;
    }
    if (draw_btn("+", pad_x + inner_w - btn_w, row_y, btn_w, sh, 17)) {
        if (on_step(1)) changed = true;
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
            if (on_drag(t)) dirty_save = true;
        } else {
            dragging_slider_id = -1;
            if (dirty_save) changed = true;
        }
    } else if (hover) {
        float wheel = GetMouseWheelMove();
        if (wheel != 0.0f && on_wheel(wheel > 0.0f ? 1 : -1)) {
            AudioManager::get().play(SoundType::UI_CLICK, 0.32f, 0.05f);
            changed = true;
        }
    }

    KenneyUI::draw_slider(srect, std::clamp(norm_t, 0.0f, 1.0f), hover, dragging_slider_id == id);
    return changed;
}

bool draw_int_slider_row(int id, int card_x, int py, int card_w, const char* label,
                         int& value, int min_v, int max_v, const char* val_text) {
    float norm_t = (max_v > min_v) ? (float)(value - min_v) / (float)(max_v - min_v) : 0.0f;
    return draw_slider_row_core(
        id, card_x, py, card_w, label, val_text, norm_t,
        [&](int dir) {
            int nv = std::clamp(value + dir, min_v, max_v);
            if (nv != value) { value = nv; return true; }
            return false;
        },
        [&](float t) {
            int nv = std::clamp(min_v + static_cast<int>(std::lround(t * (float)(max_v - min_v))), min_v, max_v);
            if (nv != value) { value = nv; return true; }
            return false;
        },
        [&](int dir) {
            int nv = std::clamp(value + dir, min_v, max_v);
            if (nv != value) { value = nv; return true; }
            return false;
        });
}

bool draw_float_slider_row(int id, int card_x, int py, int card_w, const char* label,
                           float& value, float min_v, float max_v, float step, const char* val_text) {
    float norm_t = (max_v > min_v) ? (value - min_v) / (max_v - min_v) : 0.0f;
    return draw_slider_row_core(
        id, card_x, py, card_w, label, val_text, norm_t,
        [&](int dir) {
            float nv = std::clamp(value + (float)dir * step, min_v, max_v);
            if (std::abs(nv - value) > 1e-4f) { value = nv; return true; }
            return false;
        },
        [&](float t) {
            float nv = min_v + t * (max_v - min_v);
            nv = std::clamp(std::round(nv / step) * step, min_v, max_v);
            if (std::abs(nv - value) > 1e-4f) { value = nv; return true; }
            return false;
        },
        [&](int dir) {
            float nv = std::clamp(value + (float)dir * step, min_v, max_v);
            if (std::abs(nv - value) > 1e-4f) { value = nv; return true; }
            return false;
        });
}

bool draw_toggle_tile(int x, int y, int w, int h, const char* label, bool state) {
    std::string txt = std::string(label) + ": " + (state ? "SI" : "NO");
    return draw_btn(txt.c_str(), x, y, w, h, 14, state);
}

void draw_section_card(int x, int y, int w, int h) {
    KenneyUI::draw_panel_light({ (float)x, (float)y, (float)w, (float)h }, false, Color{ 148, 162, 184, 240 });
}

void draw_keybind_item(int x, int y, const char* key_lbl, const char* desc) {
    int kw = std::max(68, MeasureText(key_lbl, 12) + 14);
    Rectangle badge = { (float)x, (float)(y + 1), (float)kw, 20.0f };
    DrawRectangleRounded(badge, 0.25f, 4, Color{ 32, 42, 58, 225 });
    DrawRectangleRoundedLines(badge, 0.25f, 4, Color{ 126, 152, 186, 200 });
    int ktw = MeasureText(key_lbl, 12);
    DrawText(key_lbl, x + (kw - ktw) / 2, y + 5, 12, Color{ 255, 224, 120, 255 });
    DrawText(desc, x + kw + 10, y + 4, 13, Color{ 238, 244, 252, 255 });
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
        if (j.contains("pixel_art_enabled") && j["pixel_art_enabled"].is_boolean()) {
            Config::PIXEL_ART_ENABLED = j["pixel_art_enabled"].get<bool>();
        }
        if (j.contains("pixel_art_probe_res") && j["pixel_art_probe_res"].is_number_integer()) {
            Config::PIXEL_ART_PROBE_RES = std::clamp(j["pixel_art_probe_res"].get<int>(), 64, 384);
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
    j["pixel_art_enabled"]   = Config::PIXEL_ART_ENABLED;
    j["pixel_art_probe_res"] = Config::PIXEL_ART_PROBE_RES;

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

    int panel_w = std::min(640, sw - 40);
    int panel_h = std::min(560, sh - 32);
    int px = (sw - panel_w) / 2;
    int py = (sh - panel_h) / 2;

    MenuTheme::draw_panel(px, py, panel_w, panel_h);

    // Cabecera moderna centrada
    KenneyUI::draw_banner({ (float)(px + 18), (float)(py + 12), (float)(panel_w - 36), 38.0f }, Color{ 56, 138, 208, 255 });
    const char* title = "Opciones";
    int title_w = MeasureText(title, 24);
    DrawText(title, px + (panel_w - title_w) / 2 + 1, py + 20, 24, Fade(BLACK, 0.65f));
    DrawText(title, px + (panel_w - title_w) / 2, py + 18, 24, MenuTheme::col_title);

    const int pad = 24;
    const int card_x = px + pad;
    const int card_w = panel_w - pad * 2;

    // Pestañas superiores (Video | Audio | Controles)
    int tab_gap = 10;
    int tab_w = (card_w - tab_gap * 2) / 3;
    int tab_y = py + 58;
    auto switch_tab = [&](int idx) {
        if (active_tab != idx) {
            if (dirty_save) save_settings();
            dragging_slider_id = -1;
            active_tab = idx;
        }
    };
    if (draw_btn("Video y Mundo", card_x,                        tab_y, tab_w, 34, 15, active_tab == 0)) switch_tab(0);
    if (draw_btn("Audio",         card_x + tab_w + tab_gap,      tab_y, tab_w, 34, 15, active_tab == 1)) switch_tab(1);
    if (draw_btn("Controles",     card_x + (tab_w + tab_gap) * 2, tab_y, tab_w, 34, 15, active_tab == 2)) switch_tab(2);

    int content_y = py + 104;
    bool need_save = false;

    if (active_tab == 0) {
        draw_section_card(card_x, content_y, card_w, 196);

        int rd_val = Config::RENDER_DISTANCE;
        const char* rd_txt = TextFormat("%d chunks (%d m)", rd_val, rd_val * Config::CHUNK_SIZE);
        if (draw_int_slider_row(0, card_x, content_y + 12, card_w, "Distancia de Renderizado", rd_val,
                                Config::MIN_RENDER_DISTANCE, Config::MAX_RENDER_DISTANCE, rd_txt)) {
            need_save = true;
        }
        Config::set_render_distance(rd_val);

        int sim_val = Config::SIMULATION_DISTANCE;
        int eff_sim = Config::get_simulation_distance();
        const char* sim_txt = (eff_sim < sim_val)
            ? TextFormat("%d chunks (efec. %d)", sim_val, eff_sim)
            : TextFormat("%d chunks (%d m)", sim_val, sim_val * Config::CHUNK_SIZE);
        if (draw_int_slider_row(1, card_x, content_y + 74, card_w, "Distancia de Simulacion", sim_val,
                                Config::MIN_SIMULATION_DISTANCE, Config::MAX_SIMULATION_DISTANCE, sim_txt)) {
            need_save = true;
        }
        Config::set_simulation_distance(sim_val);

        float fov_val = Config::FOV;
        const char* fov_txt = TextFormat("%.0f deg", fov_val);
        if (draw_float_slider_row(2, card_x, content_y + 136, card_w, "Campo de Vision (FOV)", fov_val,
                                  60.0f, 110.0f, 1.0f, fov_txt)) {
            need_save = true;
        }
        Config::FOV = fov_val;

        int grid_card_y = content_y + 204;
        draw_section_card(card_x, grid_card_y, card_w, 184);
        DrawText("Pantalla y Efectos", card_x + 16, grid_card_y + 8, 14, Color{ 226, 236, 248, 255 });

        int col_gap = 12;
        int col_w = (card_w - 32 - col_gap) / 2;
        int col0_x = card_x + 16;
        int col1_x = col0_x + col_w + col_gap;
        int btn_h = 32;
        int row_step = 37;
        int ty0 = grid_card_y + 28;
        int ty1 = ty0 + row_step;
        int ty2 = ty1 + row_step;
        int ty3 = ty2 + row_step;

        std::string fps_lbl = (Config::TARGET_FPS <= 0)
            ? "Limite FPS: Ilimitado"
            : TextFormat("Limite FPS: %d", Config::TARGET_FPS);
        if (draw_btn(fps_lbl.c_str(), col0_x, ty0, col_w, btn_h, 14, Config::TARGET_FPS > 0)) {
            if (Config::TARGET_FPS == 0) Config::TARGET_FPS = 60;
            else if (Config::TARGET_FPS == 60) Config::TARGET_FPS = 120;
            else if (Config::TARGET_FPS == 120) Config::TARGET_FPS = 144;
            else if (Config::TARGET_FPS == 144) Config::TARGET_FPS = 240;
            else Config::TARGET_FPS = 0;
            apply_runtime_settings();
            need_save = true;
        }
        if (draw_toggle_tile(col1_x, ty0, col_w, btn_h, "VSync", Config::VSYNC_ENABLED)) {
            Config::VSYNC_ENABLED = !Config::VSYNC_ENABLED;
            apply_runtime_settings();
            need_save = true;
        }
        if (draw_toggle_tile(col0_x, ty1, col_w, btn_h, "Pantalla Completa", Config::FULLSCREEN_ENABLED)) {
            Config::FULLSCREEN_ENABLED = !Config::FULLSCREEN_ENABLED;
            apply_runtime_settings();
            need_save = true;
        }
        if (draw_toggle_tile(col1_x, ty1, col_w, btn_h, "Postprocesado", Config::POSTPROCESS_ENABLED)) {
            Config::POSTPROCESS_ENABLED = !Config::POSTPROCESS_ENABLED;
            need_save = true;
        }
        if (draw_toggle_tile(col0_x, ty2, col_w, btn_h, "Luz Dinamica Mano", Config::DYNAMIC_HAND_LIGHT)) {
            Config::DYNAMIC_HAND_LIGHT = !Config::DYNAMIC_HAND_LIGHT;
            need_save = true;
        }
        if (draw_toggle_tile(col1_x, ty2, col_w, btn_h, "Particulas Cozy", Config::COZY_PARTICLES_ENABLED)) {
            Config::COZY_PARTICLES_ENABLED = !Config::COZY_PARTICLES_ENABLED;
            need_save = true;
        }
        if (draw_toggle_tile(col0_x, ty3, col_w, btn_h, "Pixel Art 3D (F7)", Config::PIXEL_ART_ENABLED)) {
            Config::PIXEL_ART_ENABLED = !Config::PIXEL_ART_ENABLED;
            need_save = true;
        }
        std::string pa_res_lbl = TextFormat("Res. Pixel Art: %d px", Config::PIXEL_ART_PROBE_RES);
        if (draw_btn(pa_res_lbl.c_str(), col1_x, ty3, col_w, btn_h, 14, Config::PIXEL_ART_ENABLED)) {
            if (Config::PIXEL_ART_PROBE_RES < 144) Config::PIXEL_ART_PROBE_RES = 160;
            else if (Config::PIXEL_ART_PROBE_RES < 176) Config::PIXEL_ART_PROBE_RES = 192;
            else if (Config::PIXEL_ART_PROBE_RES < 224) Config::PIXEL_ART_PROBE_RES = 256;
            else if (Config::PIXEL_ART_PROBE_RES < 288) Config::PIXEL_ART_PROBE_RES = 320;
            else Config::PIXEL_ART_PROBE_RES = 128;
            need_save = true;
        }
    } else if (active_tab == 1) {
        draw_section_card(card_x, content_y, card_w, 264);

        auto draw_vol_row = [&](int id, int y_off, const char* label, float cur_v, auto setter) {
            float v = cur_v * 100.0f;
            const char* txt = TextFormat("%d%%", (int)std::lround(v));
            bool ch = draw_float_slider_row(id, card_x, content_y + 12 + y_off, card_w, label, v, 0.0f, 100.0f, 2.0f, txt);
            setter(v * 0.01f);
            if (ch) need_save = true;
        };

        draw_vol_row(10, 0,   "Volumen Maestro",       AudioManager::get().get_master_volume(),  [](float v) { AudioManager::get().set_master_volume(v); });
        draw_vol_row(11, 62,  "Musica Ambiental",      AudioManager::get().get_music_volume(),   [](float v) { AudioManager::get().set_music_volume(v); });
        draw_vol_row(12, 124, "Efectos y Pasos (SFX)", AudioManager::get().get_sfx_volume(),     [](float v) { AudioManager::get().set_sfx_volume(v); });
        draw_vol_row(13, 186, "Clima y Lluvia",        AudioManager::get().get_ambient_volume(), [](float v) { AudioManager::get().set_ambient_volume(v); });

        int music_card_y = content_y + 276;
        draw_section_card(card_x, music_card_y, card_w, 108);

        int tracks = AudioManager::get().get_music_track_count();
        std::string track_hdr = (tracks > 0)
            ? TextFormat("Musica de Fondo (%d pistas)", tracks)
            : "Musica de Fondo (sin pistas)";
        DrawText(track_hdr.c_str(), card_x + 16, music_card_y + 14, 15, WHITE);

        std::string cur_track = AudioManager::get().get_current_track_name();
        std::string track_sub = (tracks == 0)
            ? "Coloca .ogg/.mp3/.wav en assets/audio/music/"
            : (cur_track.empty() ? "Estado: En espera entre pistas..." : ("Reproduciendo: " + cur_track));
        DrawText(track_sub.c_str(), card_x + 16, music_card_y + 40, 14, Color{ 168, 224, 255, 255 });
        DrawText("Reproduccion aleatoria sin repeticion (comando: /music next)",
                 card_x + 16, music_card_y + 66, 12, Color{ 210, 222, 238, 225 });

        if (tracks > 0) {
            int next_w = 166;
            int next_h = 38;
            if (draw_btn("Siguiente Pista", card_x + card_w - 16 - next_w, music_card_y + (108 - next_h) / 2, next_w, next_h, 15, false)) {
                AudioManager::get().skip_music_track();
            }
        }
    } else {
        draw_section_card(card_x, content_y, card_w, 126);

        float sens = Config::MOUSE_SENSITIVITY;
        const char* sens_txt = TextFormat("%d%%", (int)std::lround((sens / 0.15f) * 100.0f));
        if (draw_float_slider_row(20, card_x, content_y + 12, card_w, "Sensibilidad del Raton", sens,
                                  0.05f, 0.45f, 0.01f, sens_txt)) {
            need_save = true;
        }
        Config::MOUSE_SENSITIVITY = sens;

        if (draw_toggle_tile(card_x + 16, content_y + 76, card_w - 32, 36, "Balanceo de Camara y Mano al Caminar", Config::VIEW_BOBBING)) {
            Config::VIEW_BOBBING = !Config::VIEW_BOBBING;
            need_save = true;
        }

        int keys_card_y = content_y + 138;
        draw_section_card(card_x, keys_card_y, card_w, 246);
        DrawText("Controles del Juego", card_x + 16, keys_card_y + 12, 15, WHITE);

        const int col0 = card_x + 16;
        const int col1 = px + panel_w / 2 + 8;
        const int ky0 = keys_card_y + 42;
        const int step = 27;

        draw_keybind_item(col0, ky0,            "W A S D",  "Moverse");
        draw_keybind_item(col0, ky0 + step,     "Shift",    "Correr (Estamina)");
        draw_keybind_item(col0, ky0 + step * 2, "Ctrl Izq", "Agacharse");
        draw_keybind_item(col0, ky0 + step * 3, "Espacio",  "Saltar");
        draw_keybind_item(col0, ky0 + step * 4, "Clic Izq", "Minar / Colocar / Atacar");
        draw_keybind_item(col0, ky0 + step * 5, "Clic Der", "Usar bloque / objeto");
        draw_keybind_item(col0, ky0 + step * 6, "Q",        "Soltar objeto");

        draw_keybind_item(col1, ky0,            "1 - 0",    "Elegir ranura en hotbar");
        draw_keybind_item(col1, ky0 + step,     "E",        "Abrir Inventario");
        draw_keybind_item(col1, ky0 + step * 2, "Z",        "Zoom (OptiFine)");
        draw_keybind_item(col1, ky0 + step * 3, "R",        "Cambiar modo Martillo");
        draw_keybind_item(col1, ky0 + step * 4, "F5",       "Cambiar vista de camara");
        draw_keybind_item(col1, ky0 + step * 5, "T",        "Abrir Chat / Comandos");
        draw_keybind_item(col1, ky0 + step * 6, "F3 / F9",  "Debug / Bordes chunk");
    }

    if (need_save) {
        save_settings();
    }

    int bot_gap = 12;
    int bot_w = (card_w - bot_gap) / 2;
    int bot_y = py + panel_h - 52;
    if (draw_btn("Paquetes de Recursos", card_x, bot_y, bot_w, 38, 16, false)) {
        if (dirty_save) save_settings();
        manager.opened_packs_from_options = true;
        manager.state = MENU_RESOURCE_PACKS;
        return;
    }
    if (draw_btn("Volver", card_x + bot_w + bot_gap, bot_y, bot_w, 38, 17, false)) {
        if (dirty_save) save_settings();
        manager.go_back();
        return;
    }
}
