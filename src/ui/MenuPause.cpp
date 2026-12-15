#include "ui/MenuPause.hpp"
#include "ui/MenuManager.hpp"
#include "ui/MenuTheme.hpp"
#include <raylib.h>

namespace {

bool draw_pause_btn(const char* text, int x, int y, int w, int h, bool primary = false) {
    Vector2 mouse = GetMousePosition();
    Rectangle rect = { (float)x, (float)y, (float)w, (float)h };
    bool hover = CheckCollisionPointRec(mouse, rect);

    Color bg = primary ? MenuTheme::col_btn_active : Color{ 0, 0, 0, 0 };
    Color ln = primary ? MenuTheme::col_btn_active_line : Color{ 0, 0, 0, 0 };
    MenuTheme::draw_button(rect, hover, bg, ln);

    float fs = primary ? 20.0f : 18.0f;
    int tw = KenneyUI::measure_text(text, fs, true);
    KenneyUI::draw_text_shadow(text, (float)(x + (w - tw) / 2), (float)(y + (h - (int)fs) / 2 - 1), fs, WHITE, true, 2);
    return hover && IsMouseButtonPressed(MOUSE_LEFT_BUTTON);
}

} // namespace

void MenuPause::update(MenuManager& manager) {
    (void)manager;
}

void MenuPause::draw(MenuManager& manager) {
    int sw = GetScreenWidth();
    int sh = GetScreenHeight();

    MenuTheme::draw_overlay(sw, sh);

    int panel_w = 390;
    int panel_h = 286;
    int px = (sw - panel_w) / 2;
    int py = (sh - panel_h) / 2;

    MenuTheme::draw_panel(px, py, panel_w, panel_h);
    KenneyUI::draw_banner({ (float)(px + 10), (float)(py + 10), (float)(panel_w - 20), 40.0f }, Color{ 76, 138, 110, 255 });

    const char* title = "PAUSA";
    int tw = KenneyUI::measure_text(title, 24.0f, true);
    KenneyUI::draw_text_shadow(title, (float)(px + (panel_w - tw) / 2), (float)(py + 19), 24.0f, WHITE, true, 2);

    int bw = panel_w - 56;
    int bh = 46;
    int bx = px + 28;
    int by = py + 74;

    if (draw_pause_btn("Reanudar", bx, by, bw, bh, true)) {
        manager.close();
        return;
    }

    if (draw_pause_btn("Opciones", bx, by + 62, bw, bh, false)) {
        manager.state = MENU_OPTIONS;
        return;
    }

    if (draw_pause_btn("Guardar y Salir al Menú", bx, by + 124, bw, bh, false)) {
        manager.wants_return_to_main_menu = true;
        return;
    }

    const char* hint = "Pulsa ESC para volver al juego";
    int hw = KenneyUI::measure_text(hint, 14.0f, false);
    KenneyUI::draw_text(hint, (float)(px + (panel_w - hw) / 2), (float)(py + panel_h - 26), 14.0f, MenuTheme::col_desc, false);
}
