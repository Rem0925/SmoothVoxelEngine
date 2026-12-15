#pragma once
#include <raylib.h>
#include "core/AudioManager.hpp"
#include "ui/KenneyUI.hpp"

namespace MenuTheme {
    // Colores alineados con la paleta de 128 colores Pixel Art 3D
    inline Color col_ink             = { 14, 18, 28, 255 };
    inline Color col_panel           = { 38, 44, 54, 248 };
    inline Color col_panel_line      = { 88, 102, 120, 255 };
    inline Color col_btn             = { 70, 80, 94, 255 };
    inline Color col_btn_hover       = { 76, 124, 166, 255 };
    inline Color col_btn_line        = { 108, 122, 140, 255 };
    inline Color col_btn_active      = { 42, 158, 86, 255 };
    inline Color col_btn_active_line = { 98, 218, 134, 255 };
    inline Color col_btn_danger      = { 196, 66, 66, 255 };
    inline Color col_title           = { 244, 248, 252, 255 };
    inline Color col_desc            = { 184, 198, 216, 255 };
    inline Color col_pack_bg         = { 46, 54, 66, 252 };
    inline Color col_pack_hover      = { 60, 72, 88, 255 };

    inline void draw_button(Rectangle btn, bool hover, Color bg_override = {0,0,0,0}, Color border_override = {0,0,0,0}) {
        (void)border_override;
        bool green_acc  = (bg_override.a != 0 && bg_override.g >= bg_override.r + 20 && bg_override.g >= bg_override.b);
        bool danger_acc = (bg_override.a != 0 && bg_override.r >= bg_override.g + 45 && bg_override.r >= bg_override.b + 30);
        KenneyUI::draw_button(btn, hover, green_acc, false, danger_acc);
        if (hover && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
            AudioManager::get().play(SoundType::UI_CLICK, 0.45f, 0.05f);
        }
    }

    inline void draw_panel(int px, int py, int pw, int ph) {
        KenneyUI::draw_panel({ (float)px, (float)py, (float)pw, (float)ph }, false);
    }

    inline void draw_overlay(int sw, int sh) {
        DrawRectangle(0, 0, sw, sh, Color{ 14, 18, 26, 152 });
    }
}
