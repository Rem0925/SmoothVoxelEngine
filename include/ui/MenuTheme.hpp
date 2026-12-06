#pragma once
#include <raylib.h>
#include "core/AudioManager.hpp"
#include "ui/KenneyUI.hpp"

namespace MenuTheme {
    inline Color col_panel       = { 37, 44, 56, 240 };
    inline Color col_panel_line  = { 84, 104, 128, 255 };
    inline Color col_btn         = { 56, 71, 92, 248 };
    inline Color col_btn_hover   = { 59, 154, 217, 248 };
    inline Color col_btn_line    = { 96, 120, 148, 255 };
    inline Color col_btn_active  = { 82, 184, 72, 248 };
    inline Color col_btn_active_line = { 126, 224, 114, 255 };
    inline Color col_title       = { 244, 248, 252, 255 };
    inline Color col_desc        = { 176, 192, 212, 255 };
    inline Color col_pack_bg     = { 44, 54, 68, 248 };
    inline Color col_pack_hover  = { 58, 72, 92, 252 };

    inline void draw_button(Rectangle btn, bool hover, Color bg_override = {0,0,0,0}, Color border_override = {0,0,0,0}) {
        (void)border_override;
        bool green_acc = (bg_override.a != 0 && bg_override.g >= bg_override.r + 20 && bg_override.g >= bg_override.b);
        KenneyUI::draw_button(btn, hover, green_acc, false);
        if (hover && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
            AudioManager::get().play(SoundType::UI_CLICK, 0.45f, 0.05f);
        }
    }

    inline void draw_panel(int px, int py, int pw, int ph) {
        KenneyUI::draw_panel({ (float)px, (float)py, (float)pw, (float)ph }, false);
    }

    inline void draw_overlay(int sw, int sh) {
        DrawRectangle(0, 0, sw, sh, Color{ 18, 24, 34, 138 });
    }
}
