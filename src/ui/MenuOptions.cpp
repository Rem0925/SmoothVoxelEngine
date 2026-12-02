#include "ui/MenuOptions.hpp"
#include "ui/MenuManager.hpp"
#include "ui/MenuTheme.hpp"
#include "core/Config.hpp"
#include "core/json.hpp"
#include <raylib.h>
#include <algorithm>
#include <cmath>
#include <fstream>

namespace {

const char* SETTINGS_FILE = "settings.json";
bool slider_dragging = false;
bool dirty_save = false;

struct Button {
    const char* text;
    int x, y, w, h;
    bool hovered;
};

const int BTN_W = 280;
const int BTN_H = 42;
const int BTN_GAP = 12;

bool draw_button(Button& btn) {
    Vector2 mouse = GetMousePosition();
    btn.hovered = CheckCollisionPointRec(mouse, { (float)btn.x, (float)btn.y, (float)btn.w, (float)btn.h });

    MenuTheme::draw_button({ (float)btn.x, (float)btn.y, (float)btn.w, (float)btn.h }, btn.hovered);

    int tw = MeasureText(btn.text, 20);
    int tx = btn.x + (btn.w - tw) / 2;
    int ty = btn.y + (btn.h - 20) / 2;
    DrawText(btn.text, tx, ty, 20, WHITE);

    return btn.hovered && IsMouseButtonPressed(MOUSE_LEFT_BUTTON);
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
    } catch (...) {}
}

void MenuOptions::save_settings() {
    slider_dragging = false;
    dirty_save = false;
    nlohmann::json j;
    {
        std::ifstream ifs(SETTINGS_FILE);
        if (ifs.is_open()) {
            try { ifs >> j; } catch (...) { j = nlohmann::json::object(); }
        }
    }
    if (!j.is_object()) j = nlohmann::json::object();
    j["render_distance"] = Config::RENDER_DISTANCE;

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

    int panel_w = 440;
    int panel_h = 330;
    int px = (sw - panel_w) / 2;
    int py = (sh - panel_h) / 2;

    MenuTheme::draw_panel(px, py, panel_w, panel_h);

    const char* title = "Opciones";
    int title_w = MeasureText(title, 26);
    DrawText(title, px + (panel_w - title_w) / 2, py + 20, 26, MenuTheme::col_title);

    // Control de Distancia de Renderizado
    const char* rd_label = TextFormat("Distancia de Renderizado: %d chunks (%d bloques)",
                                      Config::RENDER_DISTANCE, Config::RENDER_DISTANCE * Config::CHUNK_SIZE);
    int rd_w = MeasureText(rd_label, 18);
    DrawText(rd_label, px + (panel_w - rd_w) / 2, py + 64, 18, WHITE);

    const char* rd_hint = "2-5: Ligero  |  6-10: Medio  |  12-16: Alto  |  18-24: Extremo";
    int hint_w = MeasureText(rd_hint, 12);
    DrawText(rd_hint, px + (panel_w - hint_w) / 2, py + 88, 12, MenuTheme::col_desc);

    int row_w = 380;
    int row_x = px + (panel_w - row_w) / 2;
    int row_y = py + 112;
    int small_btn_w = 36;
    int slider_gap = 8;
    int slider_x = row_x + small_btn_w + slider_gap;
    int slider_w = row_w - (small_btn_w + slider_gap) * 2;
    int slider_h = 36;

    Button btn_minus = { "-", row_x, row_y, small_btn_w, slider_h, false };
    Button btn_plus  = { "+", row_x + row_w - small_btn_w, row_y, small_btn_w, slider_h, false };

    if (draw_button(btn_minus)) {
        Config::set_render_distance(Config::RENDER_DISTANCE - 1);
        save_settings();
    }
    if (draw_button(btn_plus)) {
        Config::set_render_distance(Config::RENDER_DISTANCE + 1);
        save_settings();
    }

    Vector2 mouse = GetMousePosition();
    Rectangle slider_rect = { (float)slider_x, (float)row_y, (float)slider_w, (float)slider_h };
    bool slider_hover = CheckCollisionPointRec(mouse, slider_rect);

    if (slider_hover && IsMouseButtonPressed(MOUSE_LEFT_BUTTON)) {
        slider_dragging = true;
    }
    if (slider_dragging) {
        if (IsMouseButtonDown(MOUSE_LEFT_BUTTON)) {
            float t = std::clamp((mouse.x - (float)slider_x) / (float)slider_w, 0.0f, 1.0f);
            int span = Config::MAX_RENDER_DISTANCE - Config::MIN_RENDER_DISTANCE;
            int new_dist = Config::MIN_RENDER_DISTANCE + static_cast<int>(std::lround(t * (float)span));
            if (new_dist != Config::RENDER_DISTANCE) {
                Config::set_render_distance(new_dist);
                dirty_save = true;
            }
        } else {
            slider_dragging = false;
            if (dirty_save) {
                save_settings();
            }
        }
    } else if (slider_hover) {
        float wheel = GetMouseWheelMove();
        if (wheel != 0.0f) {
            Config::set_render_distance(Config::RENDER_DISTANCE + (wheel > 0.0f ? 1 : -1));
            save_settings();
        }
    }

    float norm_t = (float)(Config::RENDER_DISTANCE - Config::MIN_RENDER_DISTANCE) /
                   (float)(Config::MAX_RENDER_DISTANCE - Config::MIN_RENDER_DISTANCE);
    DrawRectangleRounded(slider_rect, 0.25f, 6, MenuTheme::col_pack_bg);
    float fill_w = std::max(10.0f, norm_t * (float)slider_w);
    DrawRectangleRounded({ (float)slider_x, (float)row_y, fill_w, (float)slider_h }, 0.25f, 6,
                         slider_dragging ? MenuTheme::col_btn_active : MenuTheme::col_btn_hover);
    DrawRectangleRoundedLines(slider_rect, 0.25f, 6,
                              (slider_hover || slider_dragging) ? MenuTheme::col_btn_active_line : MenuTheme::col_btn_line);

    float knob_x = (float)slider_x + norm_t * (float)(slider_w - 14);
    DrawRectangleRounded({ knob_x, (float)row_y + 3.0f, 14.0f, (float)slider_h - 6.0f }, 0.35f, 4, MenuTheme::col_title);

    const char* rd_val = TextFormat("%d chunks", Config::RENDER_DISTANCE);
    int val_tw = MeasureText(rd_val, 15);
    DrawText(rd_val, slider_x + (slider_w - val_tw) / 2, row_y + (slider_h - 15) / 2, 15, WHITE);

    int btn_x = px + (panel_w - BTN_W) / 2;
    int start_y = py + 186;

    Button btn_packs = { "Paquetes de Recursos", btn_x, start_y,                   BTN_W, BTN_H, false };
    Button btn_back  = { "Volver",               btn_x, start_y + BTN_H + BTN_GAP, BTN_W, BTN_H, false };

    if (draw_button(btn_packs)) {
        if (dirty_save) save_settings();
        manager.opened_packs_from_options = true;
        manager.state = MENU_RESOURCE_PACKS;
    }
    if (draw_button(btn_back)) {
        if (dirty_save) save_settings();
        manager.go_back();
        return;
    }
}
