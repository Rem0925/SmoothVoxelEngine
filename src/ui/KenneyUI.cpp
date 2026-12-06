#include "ui/KenneyUI.hpp"
#include "core/AudioManager.hpp"
#include <algorithm>
#include <filesystem>

namespace {
struct KenneyTextures {
    Texture2D panel_grey = {};
    Texture2D panel_grey_dark = {};
    Texture2D panel_brown = {};
    Texture2D panel_brown_dark = {};
    Texture2D banner_modern = {};
    Texture2D progress_green = {};
    Texture2D progress_blue = {};
    Texture2D progress_red = {};
    Texture2D progress_transparent = {};
    Texture2D btn_grey = {};
    Texture2D btn_grey_border = {};
    Texture2D btn_blue = {};
    Texture2D btn_green = {};
    Texture2D btn_red_sq = {};
    Texture2D icon_cross = {};
    Texture2D slot_grey = {};
    Texture2D slot_grey_flat = {};
    Texture2D slot_yellow = {};
    Texture2D slot_green = {};
    Texture2D slide_track = {};
    Texture2D slide_fill = {};
    Texture2D slide_handle = {};
    bool initialized = false;
};

static KenneyTextures g_kui;

static Texture2D load_ui_tex(const char* filename) {
    std::string path = std::string("assets/ui/kenney/") + filename;
    if (std::filesystem::exists(path)) {
        Texture2D t = LoadTexture(path.c_str());
        if (t.id != 0) {
            SetTextureFilter(t, TEXTURE_FILTER_BILINEAR);
            return t;
        }
    }
    return {};
}

static void draw_npatch(Texture2D tex, Rectangle dst, int pad_l, int pad_t, int pad_r, int pad_b, Color tint) {
    if (tex.id == 0 || dst.width <= 0.0f || dst.height <= 0.0f) return;
    int max_w = std::max(1, tex.width / 2 - 1);
    int max_h = std::max(1, tex.height / 2 - 1);
    NPatchInfo np = {
        { 0.0f, 0.0f, (float)tex.width, (float)tex.height },
        std::min(pad_l, max_w),
        std::min(pad_t, max_h),
        std::min(pad_r, max_w),
        std::min(pad_b, max_h),
        NPATCH_NINE_PATCH
    };
    DrawTextureNPatch(tex, np, dst, { 0.0f, 0.0f }, 0.0f, tint);
}
} // namespace

namespace KenneyUI {

void init() {
    if (g_kui.initialized) return;
    g_kui.panel_grey           = load_ui_tex("panel_grey.png");
    g_kui.panel_grey_dark      = load_ui_tex("panel_grey_dark.png");
    g_kui.panel_brown          = load_ui_tex("panel_brown.png");
    g_kui.panel_brown_dark     = load_ui_tex("panel_brown_dark.png");
    g_kui.banner_modern        = load_ui_tex("banner_modern.png");
    g_kui.progress_green       = load_ui_tex("progress_green.png");
    g_kui.progress_blue        = load_ui_tex("progress_blue.png");
    g_kui.progress_red         = load_ui_tex("progress_red.png");
    g_kui.progress_transparent = load_ui_tex("progress_transparent.png");
    g_kui.btn_grey             = load_ui_tex("btn_grey.png");
    g_kui.btn_grey_border      = load_ui_tex("btn_grey_border.png");
    g_kui.btn_blue             = load_ui_tex("btn_blue.png");
    g_kui.btn_green            = load_ui_tex("btn_green.png");
    g_kui.btn_red_sq           = load_ui_tex("btn_red_sq.png");
    g_kui.icon_cross           = load_ui_tex("icon_cross.png");
    g_kui.slot_grey            = load_ui_tex("slot_grey.png");
    g_kui.slot_grey_flat       = load_ui_tex("slot_grey_flat.png");
    g_kui.slot_yellow          = load_ui_tex("slot_yellow.png");
    g_kui.slot_green           = load_ui_tex("slot_green.png");
    g_kui.slide_track          = load_ui_tex("slide_track.png");
    g_kui.slide_fill           = load_ui_tex("slide_fill.png");
    g_kui.slide_handle         = load_ui_tex("slide_handle.png");
    g_kui.initialized = true;
}

void cleanup() {
    if (!g_kui.initialized) return;
    auto u = [](Texture2D& t) { if (t.id != 0) { UnloadTexture(t); t = {}; } };
    u(g_kui.panel_grey);
    u(g_kui.panel_grey_dark);
    u(g_kui.panel_brown);
    u(g_kui.panel_brown_dark);
    u(g_kui.banner_modern);
    u(g_kui.progress_green);
    u(g_kui.progress_blue);
    u(g_kui.progress_red);
    u(g_kui.progress_transparent);
    u(g_kui.btn_grey);
    u(g_kui.btn_grey_border);
    u(g_kui.btn_blue);
    u(g_kui.btn_green);
    u(g_kui.btn_red_sq);
    u(g_kui.icon_cross);
    u(g_kui.slot_grey);
    u(g_kui.slot_grey_flat);
    u(g_kui.slot_yellow);
    u(g_kui.slot_green);
    u(g_kui.slide_track);
    u(g_kui.slide_fill);
    u(g_kui.slide_handle);
    g_kui.initialized = false;
}

bool is_ready() {
    return g_kui.initialized && g_kui.panel_grey_dark.id != 0;
}

void draw_panel(Rectangle dst, bool warm_wood, Color tint) {
    Texture2D tex = warm_wood ? g_kui.panel_brown_dark : g_kui.panel_grey_dark;
    if (tex.id != 0) {
        DrawRectangleRounded({ dst.x + 2, dst.y + 5, dst.width, dst.height }, 0.05f, 6, Color{ 8, 12, 18, 125 });
        draw_npatch(tex, dst, 12, 12, 12, 12, tint);
    } else {
        DrawRectangleRounded({ dst.x, dst.y + 4, dst.width, dst.height }, 0.06f, 6, Color{ 20, 24, 32, 165 });
        DrawRectangleRounded(dst, 0.06f, 6, Color{ 37, 44, 56, 240 });
        DrawRectangleRoundedLines(dst, 0.06f, 6, Color{ 84, 104, 128, 255 });
    }
}

void draw_panel_light(Rectangle dst, bool warm_wood, Color tint) {
    Texture2D tex = warm_wood ? g_kui.panel_brown : g_kui.panel_grey;
    if (tex.id != 0) {
        draw_npatch(tex, dst, 12, 12, 12, 12, tint);
    } else {
        DrawRectangleRounded(dst, 0.06f, 6, Color{ 62, 74, 92, 245 });
        DrawRectangleRoundedLines(dst, 0.06f, 6, Color{ 118, 144, 176, 255 });
    }
}

void draw_banner(Rectangle dst, Color tint) {
    if (g_kui.banner_modern.id != 0) {
        draw_npatch(g_kui.banner_modern, dst, 28, 10, 28, 12, tint);
    } else {
        DrawRectangleRounded(dst, 0.25f, 6, Color{ 56, 138, 208, 255 });
        DrawRectangleRoundedLines(dst, 0.25f, 6, Color{ 255, 255, 255, 80 });
    }
}

void draw_button(Rectangle dst, bool hovered, bool green_accent, bool disabled) {
    if (disabled) {
        if (g_kui.btn_grey.id != 0) {
            draw_npatch(g_kui.btn_grey, dst, 12, 10, 12, 16, Color{ 115, 120, 130, 210 });
        } else {
            DrawRectangleRounded(dst, 0.24f, 6, Color{ 52, 58, 68, 220 });
        }
        return;
    }

    Texture2D tex = green_accent
        ? g_kui.btn_green
        : (hovered ? g_kui.btn_blue : g_kui.btn_grey_border);
    if (tex.id != 0) {
        Color tint = green_accent
            ? (hovered ? Color{ 255, 255, 255, 255 } : Color{ 232, 242, 232, 250 })
            : (hovered ? Color{ 255, 255, 255, 255 } : Color{ 170, 184, 204, 248 });
        draw_npatch(tex, dst, 12, 10, 12, 16, tint);
    } else {
        Color bg = green_accent ? Color{ 82, 184, 72, 248 } : (hovered ? Color{ 59, 154, 217, 248 } : Color{ 56, 71, 92, 248 });
        DrawRectangleRounded(dst, 0.24f, 6, bg);
        DrawRectangleRoundedLines(dst, 0.24f, 6, Color{ 138, 206, 248, 255 });
    }
}

void draw_slot(Rectangle dst, bool hovered, bool selected, bool craftable, bool dim) {
    Texture2D tex = selected
        ? g_kui.slot_yellow
        : (craftable ? g_kui.slot_green : (hovered ? g_kui.slot_grey : g_kui.slot_grey_flat));
    if (tex.id != 0) {
        Color tint = dim
            ? Color{ 120, 128, 142, 210 }
            : (selected
                ? Color{ 255, 248, 220, 255 }
                : (craftable
                    ? (hovered ? WHITE : Color{ 225, 245, 228, 255 })
                    : (hovered ? Color{ 215, 228, 245, 250 } : Color{ 158, 172, 192, 242 })));
        draw_npatch(tex, dst, 8, 8, 8, 12, tint);
    } else {
        Color bg = hovered ? Color{ 68, 86, 112, 255 } : Color{ 30, 38, 50, 255 };
        DrawRectangleRounded(dst, 0.18f, 4, bg);
        DrawRectangleRoundedLines(dst, 0.18f, 4, selected ? GOLD : Color{ 78, 96, 122, 255 });
    }
}

bool draw_close_button(Rectangle dst, Vector2 mouse, bool is_l_click) {
    bool hover = CheckCollisionPointRec(mouse, dst);
    if (g_kui.btn_red_sq.id != 0) {
        Color tint = hover ? Color{ 255, 255, 255, 255 } : Color{ 230, 220, 220, 248 };
        draw_npatch(g_kui.btn_red_sq, dst, 10, 10, 10, 14, tint);
    } else {
        DrawRectangleRounded(dst, 0.28f, 4, hover ? Color{ 244, 92, 92, 255 } : Color{ 218, 66, 66, 255 });
    }
    if (g_kui.icon_cross.id != 0) {
        float iw = dst.width * 0.52f;
        float ih = dst.height * 0.52f;
        Rectangle src = { 0.0f, 0.0f, (float)g_kui.icon_cross.width, (float)g_kui.icon_cross.height };
        Rectangle icon_dst = { dst.x + (dst.width - iw) * 0.5f, dst.y + (dst.height - ih) * 0.45f, iw, ih };
        DrawTexturePro(g_kui.icon_cross, src, icon_dst, { 0.0f, 0.0f }, 0.0f, WHITE);
    } else {
        int tx = (int)(dst.x + (dst.width - MeasureText("X", 14)) * 0.5f);
        int ty = (int)(dst.y + (dst.height - 14) * 0.5f);
        DrawText("X", tx, ty, 14, WHITE);
    }
    if (hover && is_l_click) {
        AudioManager::get().play(SoundType::UI_CLICK, 0.45f, 0.05f);
        return true;
    }
    return false;
}

void draw_slider(Rectangle track, float norm_t, bool hovered, bool dragging) {
    float t = std::clamp(norm_t, 0.0f, 1.0f);
    float bar_h = 16.0f;
    float bar_y = track.y + (track.height - bar_h) * 0.5f;

    if (g_kui.progress_transparent.id != 0) {
        draw_npatch(g_kui.progress_transparent, { track.x, bar_y, track.width, bar_h },
                    5, 5, 5, 5, Color{ 165, 180, 200, 245 });
        float hw = 22.0f;
        float hh = 30.0f;
        float hx = track.x + t * (track.width - hw);
        float hy = track.y + (track.height - hh) * 0.5f;
        float fill_w = std::clamp((hx + hw * 0.5f) - track.x, 10.0f, track.width);

        if (g_kui.progress_blue.id != 0) {
            draw_npatch(g_kui.progress_blue, { track.x, bar_y, fill_w, bar_h },
                        5, 5, 5, 5, dragging ? Color{ 165, 240, 175, 255 } : WHITE);
        }
        if (g_kui.slide_handle.id != 0) {
            Rectangle src = { 0.0f, 0.0f, (float)g_kui.slide_handle.width, (float)g_kui.slide_handle.height };
            Color h_tint = (hovered || dragging) ? WHITE : Color{ 225, 236, 250, 255 };
            DrawTexturePro(g_kui.slide_handle, src, { hx, hy, hw, hh }, { 0.0f, 0.0f }, 0.0f, h_tint);
        }
    } else {
        DrawRectangleRounded({ track.x, bar_y, track.width, bar_h }, 0.4f, 6, Color{ 44, 54, 68, 248 });
        float fill_w = std::max(10.0f, t * track.width);
        DrawRectangleRounded({ track.x, bar_y, fill_w, bar_h }, 0.4f, 6, Color{ 59, 154, 217, 248 });
    }
}

void draw_progress_bar(Rectangle dst, float pct, int color_style, float alpha) {
    float p = std::clamp(pct, 0.0f, 1.0f);
    float a = std::clamp(alpha, 0.0f, 1.0f);
    if (a <= 0.005f) return;
    auto with_alpha = [a](Color c) -> Color {
        c.a = static_cast<unsigned char>(std::clamp(static_cast<float>(c.a) * a, 0.0f, 255.0f));
        return c;
    };
    if (g_kui.progress_transparent.id != 0) {
        draw_npatch(g_kui.progress_transparent, dst, 5, 6, 5, 6, with_alpha(Color{ 150, 165, 185, 235 }));
    } else {
        DrawRectangleRounded(dst, 0.4f, 4, with_alpha(Color{ 26, 32, 42, 235 }));
    }
    if (p > 0.02f) {
        Texture2D fill_tex = (color_style == 2) ? g_kui.progress_red
                           : ((color_style == 1) ? g_kui.progress_blue : g_kui.progress_green);
        float fw = std::max(8.0f, dst.width * p);
        if (fill_tex.id != 0) {
            draw_npatch(fill_tex, { dst.x, dst.y, fw, dst.height }, 5, 6, 5, 6, with_alpha(WHITE));
        } else {
            Color c = (color_style == 2) ? Color{ 235, 72, 72, 255 } : ((color_style == 1) ? Color{ 70, 165, 235, 255 } : Color{ 82, 206, 86, 255 });
            DrawRectangleRounded({ dst.x, dst.y, fw, dst.height }, 0.4f, 4, with_alpha(c));
        }
    }
}

} // namespace KenneyUI
