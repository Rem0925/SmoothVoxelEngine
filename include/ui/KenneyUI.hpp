#pragma once
#include <raylib.h>

namespace KenneyUI {
    void init();
    void cleanup();
    bool is_ready();

    void draw_panel(Rectangle dst, bool warm_wood = false, Color tint = Color{ 218, 224, 234, 248 });
    void draw_panel_light(Rectangle dst, bool warm_wood = false, Color tint = WHITE);
    void draw_banner(Rectangle dst, Color tint = WHITE);

    void draw_button(Rectangle dst, bool hovered, bool green_accent = false, bool disabled = false);
    void draw_slot(Rectangle dst, bool hovered, bool selected = false, bool craftable = false, bool dim = false);
    bool draw_close_button(Rectangle dst, Vector2 mouse, bool is_l_click);

    void draw_slider(Rectangle track, float norm_t, bool hovered, bool dragging);
    void draw_progress_bar(Rectangle dst, float pct, int color_style = 0, float alpha = 1.0f);
}
