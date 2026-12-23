#include "ui/UI.hpp"
#include "ui/KenneyUI.hpp"
#include "core/AudioManager.hpp"
#include "data/MobRegistry.hpp"
#include "rendering/Viewmodel.hpp"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <functional>
#include <map>
#include "rlgl.h"

using namespace Config;

namespace {
// Redirige todo el texto del HUD/inventario de este TU a la fuente pixel art Pixelify Sans
static inline void px_draw_text(const char* text, int x, int y, int font_size, Color color) {
    KenneyUI::draw_text(text, (float)x, (float)y, (float)font_size, color, false);
}
static inline int px_measure_text(const char* text, int font_size) {
    return KenneyUI::measure_text(text, (float)font_size, false);
}
#define DrawText    px_draw_text
#define MeasureText px_measure_text

static void draw_kenney_panel(int px, int py, int pw, int ph, const char* title, Color header_col) {
    KenneyUI::draw_panel({ (float)px, (float)py, (float)pw, (float)ph }, false);
    Color b_tint = {
        (unsigned char)std::clamp((int)header_col.r + 30, 80, 255),
        (unsigned char)std::clamp((int)header_col.g + 30, 80, 255),
        (unsigned char)std::clamp((int)header_col.b + 30, 80, 255),
        255
    };
    KenneyUI::draw_banner({ (float)px + 8, (float)py + 6, (float)pw - 16, 32.0f }, b_tint);

    KenneyUI::draw_text_shadow(title, (float)(px + 18), (float)(py + 13), 17.0f, WHITE, true, 2);
}

static bool draw_kenney_close_btn(int bx, int by, int size, Vector2 m, bool is_l_click) {
    return KenneyUI::draw_close_button({ (float)bx, (float)by, (float)size, (float)size }, m, is_l_click);
}

static void draw_kenney_slot(int sx, int sy, int size, bool hovered, bool selected,
                             Color sel_col = Color{ 250, 204, 58, 255 },
                             bool craftable_tint = false, bool dim_tint = false) {
    (void)sel_col;
    KenneyUI::draw_slot({ (float)sx, (float)sy, (float)size, (float)size }, hovered, selected, craftable_tint, dim_tint);
}

static void draw_kenney_btn(int bx, int by, int bw, int bh, const char* label, int font_sz,
                            Color base_col, Color lip_col, Color border_col, bool hovered, bool enabled) {
    (void)lip_col;
    (void)border_col;
    bool green_acc  = (base_col.g >= base_col.r + 20 && base_col.g >= base_col.b);
    bool danger_acc = (base_col.r >= base_col.g + 45 && base_col.r >= base_col.b + 30);
    KenneyUI::draw_button({ (float)bx, (float)by, (float)bw, (float)bh }, hovered, green_acc, !enabled, danger_acc);
    int tw = KenneyUI::measure_text(label, (float)font_sz, true);
    int tx = bx + (bw - tw) / 2;
    int ty = by + (bh - font_sz) / 2 - 2;
    KenneyUI::draw_text_shadow(label, (float)tx, (float)ty, (float)font_sz,
                               enabled ? WHITE : Color{ 165, 174, 188, 255 }, true, 1);
    if (enabled && hovered && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
        AudioManager::get().play(SoundType::UI_CLICK, 0.45f, 0.05f);
    }
}
} // namespace

void UI::draw_block_icon(uint8_t block_id, int x, int y, int size) {
    if (block_id == Config::AIR) return;
    if (Config::BLOCKS.find(block_id) == Config::BLOCKS.end()) return;

    Texture2D pre_tex = { 0 };
    Rectangle pre_src = { 0 };
    if (GetPrebakedBlockIconUV(block_id, pre_tex, pre_src)) {
        Rectangle dst = { (float)x, (float)y, (float)size, (float)size };
        DrawTexturePro(pre_tex, pre_src, dst, {0, 0}, 0.0f, WHITE);
        return;
    }

    const auto& b = Config::BLOCKS.at(block_id);
    int tx = b.tex_x;
    int ty = b.tex_y;
    if (b.tex_icon_x >= 0 && b.tex_icon_y >= 0) {
        tx = b.tex_icon_x;
        ty = b.tex_icon_y;
    } else if (b.tex_front_x >= 0 && b.tex_front_y >= 0) {
        tx = b.tex_front_x;
        ty = b.tex_front_y;
    } else if (b.shape == Config::SHAPE_CRAFTING_TABLE && b.tex_top_x >= 0 && b.tex_top_y >= 0) {
        tx = b.tex_top_x;
        ty = b.tex_top_y;
    }

    float tw = (float)spritesheet.width / (float)Config::TILES_ATLAS_COLS;
    float th = (float)spritesheet.height / (float)Config::TILES_ATLAS_ROWS;
    float correct_y = (float)Config::TILES_ATLAS_ROWS - 1.0f - (float)ty;
    
    Color tint = WHITE;
    if (b.is_foliage || block_id == Config::LEAVES) {
        tint = Color{ 85, 168, 55, 255 };
    } else if (b.is_grass || block_id == Config::GRASS || block_id == Config::TALL_GRASS) {
        tint = Color{ 117, 185, 68, 255 };
    }

    Rectangle src = { (float)tx * tw, correct_y * th, tw, th };
    Rectangle dst = { (float)x, (float)y, (float)size, (float)size };
    DrawTexturePro(spritesheet, src, dst, {0, 0}, 0.0f, tint);
}

void UI::draw_tool_icon(Config::ToolType type, Config::ToolTier tier, int x, int y, int size) {
    for (const auto& t : Config::TOOLS) {
        if (t.type == type && t.tier == tier) {
            float tw = (float)spritesheet_items.width / (float)Config::ITEMS_ATLAS_COLS;
            float th = (float)spritesheet_items.height / (float)Config::ITEMS_ATLAS_ROWS;
            Rectangle src = { (float)t.item_tex_x * tw, (float)t.item_tex_y * th, tw, th };
            Rectangle dst = { (float)x, (float)y, (float)size, (float)size };
            DrawTexturePro(spritesheet_items, src, dst, {0, 0}, 0.0f, WHITE);
            return;
        }
    }
}

void UI::draw_mob_egg_icon(int mob_def_idx, int x, int y, int size) {
    const auto& defs = MobRegistry::all();
    if (mob_def_idx < 0 || mob_def_idx >= (int)defs.size()) return;
    const auto& md = defs[mob_def_idx];
    if (md.egg_tex_x < 0 || md.egg_tex_y < 0) return;

    float tw = (float)spritesheet_items.width / (float)Config::ITEMS_ATLAS_COLS;
    float th = (float)spritesheet_items.height / (float)Config::ITEMS_ATLAS_ROWS;
    Rectangle src = { (float)md.egg_tex_x * tw, (float)md.egg_tex_y * th, tw, th };
    Rectangle dst = { (float)x, (float)y, (float)size, (float)size };
    DrawTexturePro(spritesheet_items, src, dst, {0, 0}, 0.0f, WHITE);
}

void UI::draw_item_icon(uint8_t item_id, int x, int y, int size) {
    if (Config::ITEMS.find(item_id) == Config::ITEMS.end()) return;
    const auto& it = Config::ITEMS.at(item_id);
    
    float tw = (float)spritesheet_items.width / (float)Config::ITEMS_ATLAS_COLS;
    float th = (float)spritesheet_items.height / (float)Config::ITEMS_ATLAS_ROWS;
    Rectangle src = { (float)it.item_tex_x * tw, (float)it.item_tex_y * th, tw, th };
    Rectangle dst = { (float)x, (float)y, (float)size, (float)size };
    DrawTexturePro(spritesheet_items, src, dst, {0, 0}, 0.0f, WHITE);
}

static void draw_beta_heart(int px, int py, int state, bool flash) {
    static const uint8_t heart_map[9][9] = {
        { 0, 1, 1, 0, 0, 0, 1, 1, 0 },
        { 1, 2, 4, 1, 0, 1, 3, 3, 1 },
        { 1, 5, 2, 2, 1, 3, 3, 3, 1 },
        { 1, 2, 2, 2, 2, 3, 3, 3, 1 },
        { 1, 2, 2, 2, 2, 3, 3, 3, 1 },
        { 0, 1, 2, 2, 2, 3, 3, 1, 0 },
        { 0, 0, 1, 2, 2, 3, 1, 0, 0 },
        { 0, 0, 0, 1, 2, 1, 0, 0, 0 },
        { 0, 0, 0, 0, 1, 0, 0, 0, 0 }
    };

    Color border_col = Color{ 32, 39, 51, 245 };
    Color red_col    = flash ? Color{ 255, 255, 255, 255 } : Color{ 232, 69, 69, 255 };
    Color dark_red   = flash ? Color{ 240, 240, 240, 255 } : Color{ 182, 46, 46, 255 };
    Color shine_col  = flash ? Color{ 255, 255, 255, 255 } : Color{ 255, 178, 178, 255 };
    Color empty_col  = Color{ 52, 62, 78, 210 };
    Color empty_dk   = Color{ 37, 44, 56, 210 };

    for (int r = 0; r < 9; ++r) {
        for (int c = 0; c < 9; ++c) {
            uint8_t val = heart_map[r][c];
            if (val == 0) continue;

            Color col = border_col;
            if (val == 1) {
                col = border_col;
            } else if (val == 2) {
                col = (state >= 1) ? red_col : empty_col;
            } else if (val == 3) {
                col = (state == 2) ? red_col : empty_col;
            } else if (val == 4) {
                col = (state >= 1) ? dark_red : empty_dk;
            } else if (val == 5) {
                col = (state >= 1) ? shine_col : empty_col;
            }

            DrawRectangle(px + c * 2, py + r * 2, 2, 2, col);
        }
    }
}

static void draw_beta_heart_heal_overlay(int px, int py, int cur_state, int preview_state, float pulse) {
    if (preview_state <= cur_state) return;
    static const uint8_t heart_map[9][9] = {
        { 0, 1, 1, 0, 0, 0, 1, 1, 0 },
        { 1, 2, 4, 1, 0, 1, 3, 3, 1 },
        { 1, 5, 2, 2, 1, 3, 3, 3, 1 },
        { 1, 2, 2, 2, 2, 3, 3, 3, 1 },
        { 1, 2, 2, 2, 2, 3, 3, 3, 1 },
        { 0, 1, 2, 2, 2, 3, 3, 1, 0 },
        { 0, 0, 1, 2, 2, 3, 1, 0, 0 },
        { 0, 0, 0, 1, 2, 1, 0, 0, 0 },
        { 0, 0, 0, 0, 1, 0, 0, 0, 0 }
    };

    Color fill_col = Color{ 255, 175, 145, static_cast<unsigned char>(std::clamp(pulse * 225.0f, 0.0f, 255.0f)) };
    Color edge_col = Color{ 255, 225, 120, static_cast<unsigned char>(std::clamp(pulse * 140.0f, 0.0f, 255.0f)) };

    for (int r = 0; r < 9; ++r) {
        for (int c = 0; c < 9; ++c) {
            uint8_t val = heart_map[r][c];
            if (val == 0) continue;
            bool draw_fill = false;
            if ((val == 2 || val == 4 || val == 5) && cur_state == 0 && preview_state >= 1) {
                draw_fill = true;
            } else if (val == 3 && cur_state < 2 && preview_state == 2) {
                draw_fill = true;
            }
            if (draw_fill) {
                DrawRectangle(px + c * 2, py + r * 2, 2, 2, fill_col);
            } else if (val == 1) {
                DrawRectangle(px + c * 2, py + r * 2, 2, 2, edge_col);
            }
        }
    }
}

static void draw_armor_shield(int px, int py, int state) {
    static const uint8_t shield_map[9][9] = {
        { 0, 1, 1, 1, 1, 1, 1, 1, 0 },
        { 1, 2, 4, 2, 2, 3, 3, 3, 1 },
        { 1, 5, 2, 2, 2, 3, 3, 3, 1 },
        { 1, 2, 2, 2, 2, 3, 3, 3, 1 },
        { 1, 2, 2, 2, 2, 3, 3, 3, 1 },
        { 0, 1, 2, 2, 2, 3, 3, 1, 0 },
        { 0, 1, 2, 2, 2, 3, 3, 1, 0 },
        { 0, 0, 1, 2, 2, 3, 1, 0, 0 },
        { 0, 0, 0, 1, 1, 1, 0, 0, 0 }
    };

    Color border_col = Color{ 32, 39, 51, 245 };
    Color fill_col   = Color{ 191, 218, 228, 255 }; // palette 0xBFDAE4
    Color dark_col   = Color{ 115, 137, 139, 255 }; // palette 0x73898B
    Color shine_col  = Color{ 235, 242, 242, 255 }; // palette 0xEBF2F2
    Color empty_col  = Color{ 52, 62, 78, 175 };
    Color empty_dk   = Color{ 37, 44, 56, 175 };

    for (int r = 0; r < 9; ++r) {
        for (int c = 0; c < 9; ++c) {
            uint8_t val = shield_map[r][c];
            if (val == 0) continue;

            Color col = border_col;
            if (val == 1) {
                col = border_col;
            } else if (val == 2) {
                col = (state >= 1) ? fill_col : empty_col;
            } else if (val == 3) {
                col = (state == 2) ? fill_col : empty_col;
            } else if (val == 4) {
                col = (state >= 1) ? dark_col : empty_dk;
            } else if (val == 5) {
                col = (state >= 1) ? shine_col : empty_col;
            }
            DrawRectangle(px + c * 2, py + r * 2, 2, 2, col);
        }
    }
}

static void draw_bubble(int px, int py, bool filled) {
    if (filled) {
        DrawCircle(px + 8, py + 8, 7.0f, Color{ 32, 78, 122, 225 });
        DrawCircle(px + 8, py + 8, 5.5f, Color{ 60, 174, 232, 245 });
        DrawCircle(px + 6, py + 6, 2.0f, Color{ 186, 236, 255, 255 });
    } else {
        DrawCircleLines(px + 8, py + 8, 6.0f, Color{ 66, 114, 158, 140 });
    }
}

void UI::draw_survival_hud(int health, int max_health, float air_supply, float max_air, bool in_water, float hurt_flash_timer,
                           float stamina, float max_stamina, bool stamina_exhausted, float stamina_alpha) {
    int sw = GetScreenWidth();
    int sh = GetScreenHeight();
    int slot_size = 50;
    int spacing = 6;
    int total_width = 10 * slot_size + 9 * spacing;
    int start_x = (sw - total_width) / 2;
    int start_y = sh - slot_size - 18;

    float s_alpha = std::clamp(stamina_alpha, 0.0f, 1.0f);
    int hearts_lift = static_cast<int>(std::lround(11.0f * s_alpha));

    // Corazones en el lado DERECHO de la hotbar, elevados suavemente cuando aparece la barra de estamina
    int hearts_total_w = 9 * 20 + 18; // 198 px
    int hearts_x = start_x + total_width - hearts_total_w;
    int hearts_y = start_y - 34 - hearts_lift;

    if (s_alpha > 0.01f && max_stamina > 0.0f) {
        int bar_w = hearts_total_w;
        int bar_h = 8;
        int bar_x = hearts_x;
        int bar_y = start_y - 22;
        float s_pct = std::clamp(stamina / max_stamina, 0.0f, 1.0f);
        int bar_style = (stamina_exhausted || s_pct < 0.22f) ? 2 : 1;
        float bar_alpha = s_alpha;
        if (stamina_exhausted) {
            float pulse = 0.65f + 0.35f * std::sin(static_cast<float>(GetTime()) * 14.0f);
            bar_alpha *= pulse;
        }
        KenneyUI::draw_progress_bar({ (float)bar_x, (float)bar_y, (float)bar_w, (float)bar_h }, s_pct, bar_style, bar_alpha);
    }

    bool flash = (hurt_flash_timer > 0.0f);
    int preview_heal = (selected_slot >= 1 && selected_slot < (int)slots.size() && slots[selected_slot].count > 0)
        ? get_slot_heal_amount(slots[selected_slot])
        : 0;
    bool show_heal_preview = (preview_heal > 0 && health > 0 && health < max_health);
    int preview_hp = show_heal_preview ? std::min(max_health, health + preview_heal) : health;
    float heal_pulse = show_heal_preview ? (0.30f + 0.55f * (0.5f + 0.5f * std::sin(static_cast<float>(GetTime()) * 6.5f))) : 0.0f;

    // 10 corazones (2 HP cada uno = 20 HP máx)
    for (int i = 0; i < 10; ++i) {
        int heart_val = health - (i * 2);
        int state = 0;
        if (heart_val >= 2) state = 2;
        else if (heart_val == 1) state = 1;

        int hx = hearts_x + i * 20;
        int hy = hearts_y;

        // Vibración sutil si vida baja o recibe daño
        if (((health <= 4 && health > 0) || flash) && (Config::rand_int(0, 3) == 0)) {
            hy += Config::rand_int(-1, 1);
        }

        draw_beta_heart(hx, hy, state, flash);
        if (show_heal_preview) {
            int p_val = preview_hp - (i * 2);
            int p_state = (p_val >= 2) ? 2 : ((p_val == 1) ? 1 : 0);
            if (p_state > state) {
                draw_beta_heart_heal_overlay(hx, hy, state, p_state, heal_pulse);
            }
        }
    }

    // Barra de armadura (10 escudos = 20 puntos de defensa) justo encima de los corazones
    int armor_def = get_total_armor_defense();
    int armor_row_lift = 0;
    if (armor_def > 0) {
        int armor_y = hearts_y - 21;
        for (int i = 0; i < 10; ++i) {
            int val = armor_def - (i * 2);
            int st = (val >= 2) ? 2 : ((val == 1) ? 1 : 0);
            draw_armor_shield(hearts_x + i * 20, armor_y, st);
        }
        armor_row_lift = 21;
    }

    // Burbujas de oxígeno apiladas justo ENCIMA de los corazones/armadura en el lado derecho
    if (in_water || air_supply < max_air) {
        int bubbles_x = hearts_x + 4; // Alineado con la fila de corazones
        int bubbles_y = hearts_y - 20 - armor_row_lift; // Encima de los corazones/armadura
        int active_bubbles = (int)std::ceil((air_supply / std::max(max_air, 0.1f)) * 10.0f);
        active_bubbles = std::clamp(active_bubbles, 0, 10);

        for (int i = 0; i < 10; ++i) {
            int bx = bubbles_x + (9 - i) * 19;
            draw_bubble(bx, bubbles_y, i < active_bubbles);
        }
    }
}

void UI::draw_hotbar() {
    int sw = GetScreenWidth();
    int sh = GetScreenHeight();
    
    int slot_size = 50;
    int spacing = 6;
    int total_width = 10 * slot_size + 9 * spacing;
    int start_x = (sw - total_width) / 2;
    int start_y = sh - slot_size - 18;
    
    KenneyUI::draw_panel({ (float)start_x - 10, (float)start_y - 10, (float)total_width + 20, (float)slot_size + 20 }, false, Color{ 208, 216, 228, 240 });
    
    static float sel_anim[10] = {};
    static bool sel_anim_init = false;
    if (!sel_anim_init) {
        for (int i = 0; i < 10; ++i) sel_anim[i] = (i == selected_slot) ? 1.0f : 0.0f;
        sel_anim_init = true;
    }
    float dt = std::clamp(GetFrameTime(), 0.0f, 0.05f);
    float anim_rate = std::min(1.0f, dt * 18.0f);
    for (int i = 0; i < 10; ++i) {
        float target = (i == selected_slot) ? 1.0f : 0.0f;
        sel_anim[i] += (target - sel_anim[i]) * anim_rate;
        if (std::abs(target - sel_anim[i]) < 0.002f) sel_anim[i] = target;
    }

    auto draw_slot_entry = [&](int i) {
        int base_x = start_x + i * (slot_size + spacing);
        bool is_sel = (i == selected_slot);
        float t = sel_anim[i];

        float sx = (float)base_x - 2.0f * t;
        float sy = (float)start_y - 6.0f * t;
        float s_sz = (float)slot_size + 4.0f * t;
        KenneyUI::draw_slot({ sx, sy, s_sz, s_sz }, false, is_sel, false, false);

        int icon_sz = (int)std::lround(40.0f - 4.0f * t);
        int ix = (int)std::lround((float)base_x + 5.0f + 2.0f * t);
        int iy = (int)std::lround((float)start_y + 5.0f - 6.0f * t);

        if (i == 0) {
            ToolSlot* tool = get_active_tool();
            if (tool) {
                draw_tool_icon(tool->type, tool->tier, ix, iy, icon_sz);
                float pct = (float)tool->durability_current / (float)tool->durability_max;
                Color dur_col = pct > 0.5f ? Color{50, 220, 80, 255} : (pct > 0.25f ? Color{240, 190, 40, 255} : Color{235, 50, 50, 255});
                int dur_y = (int)std::lround((float)start_y + 42.0f - 10.0f * t);
                DrawRectangle(ix, dur_y, (int)(icon_sz * pct), 4, dur_col);
                DrawRectangleLines(ix, dur_y, icon_sz, 4, Fade(BLACK, 0.6f));
            } else {
                int mano_y = (int)std::lround((float)start_y + 19.0f - 7.0f * t);
                Color mano_col = is_sel ? Color{ 255, 236, 150, 255 } : Color{ 212, 222, 236, 225 };
                DrawText("Mano", base_x + 9, mano_y + 1, 13, Color{ 10, 14, 22, 210 });
                DrawText("Mano", base_x + 8, mano_y, 13, mano_col);
            }
        } else if (slots[i].count > 0) {
            if (slots[i].id == 254) {
                for (auto& [iid, itype] : Config::ITEMS) {
                    if (itype.name == slots[i].name) {
                        draw_item_icon(iid, ix, iy, icon_sz);
                        break;
                    }
                }
            } else if (slots[i].id == 253) {
                draw_mob_egg_icon(resolve_mob_spawn_id(slots[i]), ix, iy, icon_sz);
            } else {
                draw_block_icon(slots[i].id, ix, iy, icon_sz);
            }
            if (!creative_mode) {
                int cnt_x = (int)std::lround((float)base_x + 28.0f + 1.0f * t);
                int cnt_y = (int)std::lround((float)start_y + 33.0f - 9.0f * t);
                DrawText(TextFormat("%d", slots[i].count), cnt_x + 1, cnt_y + 1, 14, BLACK);
                DrawText(TextFormat("%d", slots[i].count), cnt_x, cnt_y, 14, WHITE);
            }
        }

        int key_num = (i < 9) ? (i + 1) : 0;
        int key_x = (int)std::lround((float)base_x + 4.0f + 2.0f * t);
        int key_y = (int)std::lround((float)start_y + 3.0f - 3.0f * t);
        DrawText(TextFormat("%d", key_num), key_x + 1, key_y + 1, 10, BLACK);
        DrawText(TextFormat("%d", key_num), key_x, key_y, 10, is_sel ? Color{255, 230, 80, 255} : Color{220, 230, 245, 255});
    };

    for (int i = 0; i < 10; i++) {
        if (i != selected_slot) draw_slot_entry(i);
    }
    if (selected_slot >= 0 && selected_slot < 10) {
        draw_slot_entry(selected_slot);
    }
}

void UI::draw_tool_hud() {
    int sw = GetScreenWidth();
    int sh = GetScreenHeight();
    int slot_size = 50;
    int spacing = 6;
    int total_width = 10 * slot_size + 9 * spacing;
    int hotbar_x = (sw - total_width) / 2;
    int hotbar_y = sh - slot_size - 18;
    
    int hud_x = hotbar_x;
    int hud_y = hotbar_y - 56;
    int hud_w = 220;
    int hud_h = 44;

    if (selected_slot == 0) {
        ToolSlot* tool = get_active_tool();
        if (tool) {
            const ToolInfo* info = nullptr;
            for (auto& t : Config::TOOLS) {
                if (t.type == tool->type && t.tier == tool->tier) {
                    info = &t;
                    break;
                }
            }
            if (info) {
                KenneyUI::draw_panel({ (float)hud_x - 6, (float)hud_y - 4, (float)hud_w, (float)hud_h }, false, Color{ 208, 216, 228, 238 });
                
                draw_tool_icon(tool->type, tool->tier, hud_x, hud_y + 1, 34);
                DrawText(info->name.c_str(), hud_x + 40, hud_y + 4, 13, WHITE);
                
                float pct = (float)tool->durability_current / (float)tool->durability_max;
                int bar_w = 95;
                int bar_h = 8;
                int bar_x = hud_x + 40;
                int bar_y = hud_y + 23;
                
                int style = (pct > 0.5f) ? 0 : ((pct > 0.25f) ? 1 : 2);
                KenneyUI::draw_progress_bar({ (float)bar_x, (float)bar_y, (float)bar_w, (float)bar_h }, pct, style);
                
                DrawText(TextFormat("%d/%d", tool->durability_current, tool->durability_max), bar_x + bar_w + 6, bar_y - 1, 10, Color{208, 220, 238, 255});

                if (tool->type == Config::TOOL_HAMMER) {
                    bool dens = (hammer_mode == 1);
                    const char* mode_txt = dens ? "Modo: Densidad / Suavizar  [R / Clic Der]" : "Modo: Aplanar  [R / Clic Der]";
                    Color mode_col = dens ? Color{70, 205, 250, 255} : Color{245, 175, 50, 255};
                    int tw_mode = MeasureText(mode_txt, 12);
                    Rectangle badge = { (float)hud_x - 6, (float)hud_y - 30, (float)tw_mode + 20, 22 };
                    KenneyUI::draw_panel(badge, false, Color{ 195, 205, 220, 236 });
                    DrawCircle(hud_x + 4, hud_y - 19, 4, mode_col);
                    DrawText(mode_txt, hud_x + 14, hud_y - 25, 12, mode_col);
                } else if (tool->type == Config::TOOL_BOW) {
                    int arrows = count_item(Config::ITEM_ARROW);
                    const char* bow_txt = (arrows > 0)
                        ? TextFormat("Flechas: %d  [Mantener Clic Der]", arrows)
                        : "Sin flechas (craftea o vence Esqueletos)";
                    Color bow_col = (arrows > 0) ? Color{ 238, 245, 255, 255 } : Color{ 255, 120, 110, 255 };
                    int tw_bow = MeasureText(bow_txt, 12);
                    Rectangle badge = { (float)hud_x - 6, (float)hud_y - 30, (float)tw_bow + 20, 22 };
                    KenneyUI::draw_panel(badge, false, Color{ 195, 205, 220, 236 });
                    DrawCircle(hud_x + 4, hud_y - 19, 4, (arrows > 0) ? Color{ 120, 235, 140, 255 } : Color{ 240, 85, 80, 255 });
                    DrawText(bow_txt, hud_x + 14, hud_y - 25, 12, bow_col);
                }
            }
        } else {
            KenneyUI::draw_panel({ (float)hud_x - 6, (float)hud_y - 4, (float)hud_w, (float)hud_h }, false, Color{ 208, 216, 228, 230 });
            DrawText("Mano (Sin herramienta)", hud_x + 12, hud_y + 14, 12, Color{200, 214, 232, 255});
        }
    } else {
        const auto& slot = slots[selected_slot];
        if (slot.count > 0) {
            KenneyUI::draw_panel({ (float)hud_x - 6, (float)hud_y - 4, (float)hud_w, (float)hud_h }, false, Color{ 208, 216, 228, 235 });
            
            if (slot.id == 254) {
                for (auto& [iid, itype] : Config::ITEMS) {
                    if (itype.name == slot.name) { draw_item_icon(iid, hud_x, hud_y + 2, 34); break; }
                }
            } else if (slot.id == 253) {
                draw_mob_egg_icon(resolve_mob_spawn_id(slot), hud_x, hud_y + 2, 34);
            } else {
                draw_block_icon(slot.id, hud_x, hud_y + 2, 34);
            }
            DrawText(slot.name.c_str(), hud_x + 42, hud_y + 6, 13, WHITE);
            if (slot.id == 253) {
                DrawText("Clic Izq: Invocar Mob", hud_x + 42, hud_y + 24, 11, Color{ 165, 240, 175, 255 });
            } else if (creative_mode) {
                DrawText("Creativo (Infinito)", hud_x + 42, hud_y + 24, 11, Color{ 140, 230, 180, 255 });
            } else {
                DrawText(TextFormat("Cantidad: %d", slot.count), hud_x + 42, hud_y + 24, 11, Color{255, 230, 100, 255});
            }
        }
    }
}

void UI::draw_trash_slot(int trash_x, int trash_y, int slot_size, int mouse_x, int mouse_y, bool is_l_click) {
    bool hover_trash = (mouse_x >= trash_x && mouse_x <= trash_x + slot_size && mouse_y >= trash_y && mouse_y <= trash_y + slot_size);
    draw_kenney_slot(trash_x, trash_y, slot_size, hover_trash, false);
    DrawRectangle(trash_x + 3, trash_y + 3, slot_size - 6, slot_size - 6, Color{ 198, 62, 58, 58 });

    bool trash_empty = (!trash_slot.is_tool && trash_slot.item.count == 0);
    if (trash_empty) {
        int cx = trash_x + slot_size / 2;
        int cy = trash_y + slot_size / 2 + 1;
        Color lid = Color{ 224, 226, 232, 255 };
        Color body = Color{ 198, 202, 212, 255 };
        Color groove = Color{ 118, 122, 132, 255 };
        DrawRectangle(cx - 9, cy - 12, 18, 3, lid);
        DrawRectangle(cx - 3, cy - 15, 6, 3, lid);
        DrawRectangle(cx - 7, cy - 8, 14, 12, body);
        DrawRectangle(cx - 4, cy - 6, 2, 8, groove);
        DrawRectangle(cx, cy - 6, 2, 8, groove);
        DrawRectangle(cx + 4, cy - 6, 2, 8, groove);
    }

    if (trash_slot.is_tool) {
        draw_tool_icon(trash_slot.tool.type, trash_slot.tool.tier, trash_x + 4, trash_y + 4, slot_size - 8);
    } else if (trash_slot.item.count > 0) {
        if (trash_slot.item.id == 254) {
            for (auto& [iid, itype] : Config::ITEMS) {
                if (itype.name == trash_slot.item.name) { draw_item_icon(iid, trash_x + 4, trash_y + 4, slot_size - 8); break; }
            }
        } else if (trash_slot.item.id == 253) {
            draw_mob_egg_icon(resolve_mob_spawn_id(trash_slot.item), trash_x + 4, trash_y + 4, slot_size - 8);
        } else if (trash_slot.item.id != Config::AIR) {
            draw_block_icon(trash_slot.item.id, trash_x + 4, trash_y + 4, slot_size - 8);
        }
        DrawText(TextFormat("%d", trash_slot.item.count), trash_x + slot_size - 18, trash_y + slot_size - 13, 11, WHITE);
    }

    if (hover_trash) {
        tooltip_text = creative_mode
            ? "Papelera\nSuelta un item aqui para descartarlo.\nDoble clic (vacia): Vaciar todo el inventario."
            : "Papelera\nSuelta un item aqui y se guardara.\nSe borra cuando pongas otro encima.";
        if (is_l_click) {
            if (is_dragging) {
                last_trash_click_time = -10.0;
                if (dragging_tool) {
                    trash_slot.is_tool = true;
                    trash_slot.tool = drag_tool;
                    trash_slot.item = { AIR, "", 0 };
                    is_dragging = false;
                    dragging_tool = false;
                } else {
                    trash_slot.is_tool = false;
                    trash_slot.item = drag_item;
                    is_dragging = false;
                }
            } else if (trash_slot.is_tool) {
                last_trash_click_time = -10.0;
                drag_tool = trash_slot.tool;
                trash_slot.is_tool = false;
                trash_slot.tool = ToolSlot();
                is_dragging = true;
                dragging_tool = true;
                drag_source_type = 7;
                drag_source_idx = 0;
            } else if (trash_slot.item.count > 0) {
                last_trash_click_time = -10.0;
                drag_item = trash_slot.item;
                trash_slot.item = { AIR, "", 0 };
                is_dragging = true;
                dragging_tool = false;
                drag_source_type = 7;
                drag_source_idx = 0;
            } else if (creative_mode) {
                double now_t = GetTime();
                if ((now_t - last_trash_click_time) <= 0.38) {
                    clear_all_items();
                    last_trash_click_time = -10.0;
                    AudioManager::get().play(SoundType::UI_CLICK, 0.45f, 0.05f);
                } else {
                    last_trash_click_time = now_t;
                }
            }
        }
    }
}

void UI::draw_hotbar_row_section(int px, int hb_y, int mouse_x, int mouse_y, bool is_l_click, bool is_r_click, bool is_shift) {
    int slot_size = 40;
    int slot_pad = 4;
    int slot_total = slot_size + slot_pad;

    for (int i = 1; i < 10; i++) {
        int sx = px + (i - 1) * slot_total;
        int sy = hb_y;

        bool hover = (mouse_x >= sx && mouse_x <= sx + slot_size && mouse_y >= sy && mouse_y <= sy + slot_size);
        bool is_sel = (selected_slot == i);
        draw_kenney_slot(is_sel ? sx - 1 : sx, is_sel ? sy - 3 : sy, is_sel ? slot_size + 2 : slot_size, hover, is_sel, Color{ 250, 204, 58, 255 });

        if (slots[i].count > 0) {
            const auto& s = slots[i];
            int ix = is_sel ? (sx + 6) : (sx + 4);
            int iy = is_sel ? (sy + 2) : (sy + 4);
            int isz = is_sel ? (slot_size - 12) : (slot_size - 8);
            if (s.id == 254) {
                for (auto& [iid, itype] : Config::ITEMS) {
                    if (itype.name == s.name) {
                        draw_item_icon(iid, ix, iy, isz);
                        if (const Config::ArmorInfo* ainfo = Config::get_armor_info_by_item(iid)) {
                            if (s.durability >= 0 && ainfo->durability > 0) {
                                float pct = std::clamp((float)s.durability / (float)ainfo->durability, 0.0f, 1.0f);
                                Color dc = (pct > 0.5f) ? GREEN : ((pct > 0.2f) ? ORANGE : RED);
                                DrawRectangle(ix, sy + slot_size - (is_sel ? 11 : 6), (int)(isz * pct), 3, dc);
                            }
                        }
                        break;
                    }
                }
            } else if (s.id == 253) {
                draw_mob_egg_icon(resolve_mob_spawn_id(s), ix, iy, isz);
            } else if (s.id != Config::AIR) {
                draw_block_icon(s.id, ix, iy, isz);
            }
            if (s.count > 1 || s.durability < 0) {
                DrawText(TextFormat("%d", s.count), sx + slot_size - 18, sy + slot_size - (is_sel ? 16 : 13), 11, WHITE);
            }
        }

        if (hover) {
            if (slots[i].count > 0) {
                tooltip_text = build_slot_tooltip(slots[i]);
            }

            if (is_l_click) {
                if (is_shift && slots[i].count > 0) {
                    if (mode == UI_MODE_INVENTORY && slots[i].id == 254 && equip_armor_from_slot(slots[i])) {
                        AudioManager::get().play(SoundType::UI_CLICK, 0.45f, 0.08f);
                    } else if (mode == UI_MODE_CHEST) {
                        auto key = std::make_tuple((int)active_container_pos.x, (int)active_container_pos.y, (int)active_container_pos.z);
                        auto& c = world_chests[key];
                        for (auto& cs : c.slots) {
                            if (!cs.is_tool && cs.item.id == slots[i].id && cs.item.name == slots[i].name && cs.item.count < 64) {
                                int space = 64 - cs.item.count;
                                int add = std::min(space, slots[i].count);
                                cs.item.count += add;
                                slots[i].count -= add;
                                if (slots[i].count <= 0) break;
                            }
                        }
                        if (slots[i].count > 0) {
                            for (auto& cs : c.slots) {
                                if (!cs.is_tool && cs.item.count == 0) {
                                    cs.is_tool = false;
                                    cs.item = slots[i];
                                    slots[i] = { AIR, "", 0 };
                                    break;
                                }
                            }
                        } else {
                            slots[i] = { AIR, "", 0 };
                        }
                    } else if (!(creative_mode && inventory_tab == 2)) {
                        for (size_t k = 0; k < storage.size(); k++) {
                            if (storage[k].id == slots[i].id && storage[k].name == slots[i].name && storage[k].count < 64) {
                                int space = 64 - storage[k].count;
                                int add = std::min(space, slots[i].count);
                                storage[k].count += add;
                                slots[i].count -= add;
                                if (slots[i].count <= 0) break;
                            }
                        }
                        if (slots[i].count > 0) {
                            for (size_t k = 0; k < storage.size(); k++) {
                                if (storage[k].count == 0) {
                                    storage[k] = slots[i];
                                    slots[i] = { AIR, "", 0 };
                                    break;
                                }
                            }
                        } else {
                            slots[i] = { AIR, "", 0 };
                        }
                    } else {
                        // En catalogo creativo Bedrock: Shift+Clic limpia rapidamente ese slot de hotbar
                        slots[i] = { AIR, "", 0 };
                    }
                } else if (is_dragging) {
                    if (!dragging_tool) {
                        if (slots[i].count == 0) {
                            slots[i] = drag_item;
                            is_dragging = false;
                        } else if (slots[i].id == drag_item.id && slots[i].name == drag_item.name) {
                            int space = 64 - slots[i].count;
                            int add = std::min(space, drag_item.count);
                            slots[i].count += add;
                            drag_item.count -= add;
                            if (drag_item.count <= 0) is_dragging = false;
                        } else {
                            InventorySlot temp = slots[i];
                            slots[i] = drag_item;
                            drag_item = temp;
                        }
                    }
                } else {
                    if (slots[i].count > 0) {
                        drag_item = slots[i];
                        slots[i] = { AIR, "", 0 };
                        is_dragging = true;
                        dragging_tool = false;
                        drag_source_type = 0;
                        drag_source_idx = i;
                    }
                }
            } else if (is_r_click && is_dragging && !dragging_tool && drag_item.count > 0) {
                if (slots[i].count == 0) {
                    slots[i] = { drag_item.id, drag_item.name, 1 };
                    drag_item.count--;
                    if (drag_item.count <= 0) is_dragging = false;
                } else if (slots[i].id == drag_item.id && slots[i].name == drag_item.name && slots[i].count < 64) {
                    slots[i].count++;
                    drag_item.count--;
                    if (drag_item.count <= 0) is_dragging = false;
                }
            }
        }
    }
}

void UI::draw_player_inventory_section(int px, int py, int mouse_x, int mouse_y, bool is_l_click, bool is_r_click, bool is_shift, bool show_tools) {
    int slot_size = 40;
    int slot_pad = 4;
    int slot_total = slot_size + slot_pad;
    
    int cur_y = py;
    
    // 1. Herramientas
    if (show_tools) {
        int hx = px + slot_total;
        int hy = cur_y;
        bool hover_mano = (mouse_x >= hx && mouse_x <= hx + slot_size && mouse_y >= hy && mouse_y <= hy + slot_size);
        bool sel_mano = (selected_slot == 0 && selected_tool_idx == -1);
        draw_kenney_slot(sel_mano ? hx - 1 : hx, sel_mano ? hy - 2 : hy, sel_mano ? slot_size + 2 : slot_size, hover_mano, sel_mano, Color{ 250, 204, 58, 255 });
        DrawText("Mano", hx + 5, hy + (sel_mano ? 11 : 14), 11, sel_mano ? Color{ 255, 236, 150, 255 } : WHITE);
        if (hover_mano) {
            tooltip_text = "Mano vacía / Golpe básico";
            if (is_l_click && !is_dragging) {
                selected_slot = 0;
                selected_tool_idx = -1;
            }
        }

        for (int i = 0; i < 6; i++) {
            int tx = hx + (i + 1) * slot_total;
            int ty = hy;
            bool hover = (mouse_x >= tx && mouse_x <= tx + slot_size && mouse_y >= ty && mouse_y <= ty + slot_size);
            bool sel_tool = (selected_slot == 0 && selected_tool_idx == i);
            draw_kenney_slot(sel_tool ? tx - 1 : tx, sel_tool ? ty - 2 : ty, sel_tool ? slot_size + 2 : slot_size, hover, sel_tool, Color{ 250, 204, 58, 255 });
            
            if (i < (int)tool_inventory.size()) {
                const auto& t = tool_inventory[i];
                int ix = sel_tool ? (tx + 6) : (tx + 4);
                int iy = sel_tool ? (ty + 3) : (ty + 4);
                int isz = sel_tool ? (slot_size - 12) : (slot_size - 8);
                draw_tool_icon(t.type, t.tier, ix, iy, isz);
                if (t.durability_max > 0) {
                    float pct = (float)t.durability_current / (float)t.durability_max;
                    Color dur_col = (pct > 0.5f) ? GREEN : ((pct > 0.2f) ? ORANGE : RED);
                    DrawRectangle(ix, ty + slot_size - (sel_tool ? 11 : 6), (int)(isz * pct), 3, dur_col);
                }
            }
            
            if (hover) {
                if (i < (int)tool_inventory.size()) {
                    const auto& t = tool_inventory[i];
                    tooltip_text = build_tool_tooltip(t.type, t.tier, t.durability_current, t.durability_max);
                }

                if (is_l_click) {
                    if (is_shift && mode == UI_MODE_CHEST && i < (int)tool_inventory.size()) {
                        // Shift+Click tool into chest
                        auto key = std::make_tuple((int)active_container_pos.x, (int)active_container_pos.y, (int)active_container_pos.z);
                        auto& c = world_chests[key];
                        for (auto& cs : c.slots) {
                            if (!cs.is_tool && cs.item.count == 0) {
                                cs.is_tool = true;
                                cs.tool = tool_inventory[i];
                                cs.item = { AIR, "", 0 };
                                tool_inventory.erase(tool_inventory.begin() + i);
                                if (selected_tool_idx >= (int)tool_inventory.size()) {
                                    selected_tool_idx = tool_inventory.empty() ? -1 : (int)tool_inventory.size() - 1;
                                }
                                break;
                            }
                        }
                    } else if (is_dragging) {
                        if (dragging_tool) {
                            if (i < (int)tool_inventory.size()) {
                                ToolSlot temp = tool_inventory[i];
                                tool_inventory[i] = drag_tool;
                                drag_tool = temp;
                            } else {
                                tool_inventory.push_back(drag_tool);
                                is_dragging = false;
                                dragging_tool = false;
                            }
                        }
                    } else {
                        if (i < (int)tool_inventory.size()) {
                            selected_slot = 0;
                            selected_tool_idx = i;
                            drag_tool = tool_inventory[i];
                            tool_inventory.erase(tool_inventory.begin() + i);
                            if (selected_tool_idx >= (int)tool_inventory.size()) {
                                selected_tool_idx = tool_inventory.empty() ? -1 : (int)tool_inventory.size() - 1;
                            }
                            is_dragging = true;
                            dragging_tool = true;
                            drag_source_type = 1;
                            drag_source_idx = i;
                        }
                    }
                }
            }
        }

        // Papelera (columna libre a la derecha de la fila de herramientas)
        draw_trash_slot(px + 8 * slot_total, hy, slot_size, mouse_x, mouse_y, is_l_click);
        cur_y += slot_total + 8;
    }

    // 2. Almacenamiento Principal (27 slots: 9x3)
    int st_y = cur_y;
    for (int i = 0; i < 27; i++) {
        int col = i % 9;
        int row = i / 9;
        int sx = px + col * slot_total;
        int sy = st_y + row * slot_total;
        
        bool hover = (mouse_x >= sx && mouse_x <= sx + slot_size && mouse_y >= sy && mouse_y <= sy + slot_size);
        draw_kenney_slot(sx, sy, slot_size, hover, false);
        
        if (i < (int)storage.size() && storage[i].count > 0) {
            const auto& s = storage[i];
            if (s.id == 254) {
                for (auto& [iid, itype] : Config::ITEMS) {
                    if (itype.name == s.name) {
                        draw_item_icon(iid, sx + 4, sy + 4, slot_size - 8);
                        if (const Config::ArmorInfo* ainfo = Config::get_armor_info_by_item(iid)) {
                            if (s.durability >= 0 && ainfo->durability > 0) {
                                float pct = std::clamp((float)s.durability / (float)ainfo->durability, 0.0f, 1.0f);
                                Color dc = (pct > 0.5f) ? GREEN : ((pct > 0.2f) ? ORANGE : RED);
                                DrawRectangle(sx + 4, sy + slot_size - 6, (int)((slot_size - 8) * pct), 3, dc);
                            }
                        }
                        break;
                    }
                }
            } else if (s.id == 253) {
                draw_mob_egg_icon(resolve_mob_spawn_id(s), sx + 4, sy + 4, slot_size - 8);
            } else if (s.id != Config::AIR) {
                draw_block_icon(s.id, sx + 4, sy + 4, slot_size - 8);
            }
            if (s.count > 1 || s.durability < 0) {
                DrawText(TextFormat("%d", s.count), sx + slot_size - 18, sy + slot_size - 13, 11, WHITE);
            }
        }
        
        if (hover) {
            if (i < (int)storage.size() && storage[i].count > 0) {
                tooltip_text = build_slot_tooltip(storage[i]);
            }

            for (int k = 1; k <= 9; k++) {
                if (IsKeyPressed(KEY_ONE + k - 1) && !is_dragging) {
                    std::swap(storage[i], slots[k]);
                }
            }

            if (is_l_click) {
                if (is_shift && storage[i].count > 0) {
                    if (mode == UI_MODE_INVENTORY && storage[i].id == 254 && equip_armor_from_slot(storage[i])) {
                        AudioManager::get().play(SoundType::UI_CLICK, 0.45f, 0.08f);
                    } else if (mode == UI_MODE_CHEST) {
                        auto key = std::make_tuple((int)active_container_pos.x, (int)active_container_pos.y, (int)active_container_pos.z);
                        auto& c = world_chests[key];
                        for (auto& cs : c.slots) {
                            if (!cs.is_tool && cs.item.id == storage[i].id && cs.item.name == storage[i].name && cs.item.count < 64) {
                                int space = 64 - cs.item.count;
                                int add = std::min(space, storage[i].count);
                                cs.item.count += add;
                                storage[i].count -= add;
                                if (storage[i].count <= 0) break;
                            }
                        }
                        if (storage[i].count > 0) {
                            for (auto& cs : c.slots) {
                                if (!cs.is_tool && cs.item.count == 0) {
                                    cs.is_tool = false;
                                    cs.item = storage[i];
                                    storage[i] = { AIR, "", 0 };
                                    break;
                                }
                            }
                        } else {
                            storage[i] = { AIR, "", 0 };
                        }
                    } else {
                        // Move to hotbar
                        for (int k = 1; k <= 9; k++) {
                            if (slots[k].id == storage[i].id && slots[k].name == storage[i].name && slots[k].count < 64) {
                                int space = 64 - slots[k].count;
                                int add = std::min(space, storage[i].count);
                                slots[k].count += add;
                                storage[i].count -= add;
                                if (storage[i].count <= 0) break;
                            }
                        }
                        if (storage[i].count > 0) {
                            for (int k = 1; k <= 9; k++) {
                                if (slots[k].count == 0) {
                                    slots[k] = storage[i];
                                    storage[i] = { AIR, "", 0 };
                                    break;
                                }
                            }
                        } else {
                            storage[i] = { AIR, "", 0 };
                        }
                    }
                } else if (is_dragging) {
                    if (!dragging_tool) {
                        if (storage[i].count == 0) {
                            storage[i] = drag_item;
                            is_dragging = false;
                        } else if (storage[i].id == drag_item.id && storage[i].name == drag_item.name) {
                            int space = 64 - storage[i].count;
                            int add = std::min(space, drag_item.count);
                            storage[i].count += add;
                            drag_item.count -= add;
                            if (drag_item.count <= 0) is_dragging = false;
                        } else {
                            InventorySlot temp = storage[i];
                            storage[i] = drag_item;
                            drag_item = temp;
                        }
                    }
                } else {
                    if (i < (int)storage.size() && storage[i].count > 0) {
                        drag_item = storage[i];
                        storage[i] = { AIR, "", 0 };
                        is_dragging = true;
                        dragging_tool = false;
                        drag_source_type = 2;
                        drag_source_idx = i;
                    }
                }
            } else if (is_r_click && is_dragging && !dragging_tool && drag_item.count > 0) {
                if (storage[i].count == 0) {
                    storage[i] = { drag_item.id, drag_item.name, 1 };
                    drag_item.count--;
                    if (drag_item.count <= 0) is_dragging = false;
                } else if (storage[i].id == drag_item.id && storage[i].name == drag_item.name && storage[i].count < 64) {
                    storage[i].count++;
                    drag_item.count--;
                    if (drag_item.count <= 0) is_dragging = false;
                }
            }
        }
    }

    // 3. Barra Rápida (Hotbar: slots 1..9)
    int hb_y = st_y + 3 * slot_total + 8;
    DrawRectangle(px, hb_y - 5, 9 * slot_total - slot_pad, 2, Color{ 98, 122, 152, 160 });
    draw_hotbar_row_section(px, hb_y, mouse_x, mouse_y, is_l_click, is_r_click, is_shift);
}

void UI::draw_chest_panel() {
    int sw = GetScreenWidth();
    int sh = GetScreenHeight();
    int panel_w = 436;
    int panel_h = 440;
    int px = (sw - panel_w) / 2;
    int py = (sh - panel_h) / 2;
    
    draw_kenney_panel(px, py, panel_w, panel_h, "Cofre", Color{ 208, 140, 46, 255 });
    
    Vector2 m = GetMousePosition();
    bool is_l_click = IsMouseButtonPressed(MOUSE_LEFT_BUTTON);
    bool is_r_click = IsMouseButtonPressed(MOUSE_RIGHT_BUTTON);
    bool is_shift = IsKeyDown(KEY_LEFT_SHIFT) || IsKeyDown(KEY_RIGHT_SHIFT);
    
    if (draw_kenney_close_btn(px + panel_w - 38, py + 9, 26, m, is_l_click)) {
        close_ui();
        return;
    }
    
    auto key = std::make_tuple((int)active_container_pos.x, (int)active_container_pos.y, (int)active_container_pos.z);
    auto& chest = world_chests[key];
    
    int slot_size = 40;
    int slot_pad = 4;
    int slot_total = slot_size + slot_pad;
    int chest_x = px + 20;
    int chest_y = py + 42;
    
    for (int i = 0; i < 27; i++) {
        int col = i % 9;
        int row = i / 9;
        int sx = chest_x + col * slot_total;
        int sy = chest_y + row * slot_total;
        
        bool hover = (m.x >= sx && m.x <= sx + slot_size && m.y >= sy && m.y <= sy + slot_size);
        draw_kenney_slot(sx, sy, slot_size, hover, false);
        
        if (i < (int)chest.slots.size()) {
            auto& cs = chest.slots[i];
            if (cs.is_tool) {
                draw_tool_icon(cs.tool.type, cs.tool.tier, sx + 4, sy + 4, slot_size - 8);
                if (cs.tool.durability_max > 0) {
                    float pct = (float)cs.tool.durability_current / (float)cs.tool.durability_max;
                    Color dur_col = (pct > 0.5f) ? GREEN : ((pct > 0.2f) ? ORANGE : RED);
                    DrawRectangle(sx + 4, sy + slot_size - 6, (int)((slot_size - 8) * pct), 3, dur_col);
                }
            } else if (cs.item.count > 0 && cs.item.id != Config::AIR) {
                if (cs.item.id == 254) {
                    for (auto& [iid, itype] : Config::ITEMS) {
                        if (itype.name == cs.item.name) { draw_item_icon(iid, sx + 4, sy + 4, slot_size - 8); break; }
                    }
                } else if (cs.item.id == 253) {
                    draw_mob_egg_icon(resolve_mob_spawn_id(cs.item), sx + 4, sy + 4, slot_size - 8);
                } else {
                    draw_block_icon(cs.item.id, sx + 4, sy + 4, slot_size - 8);
                }
                DrawText(TextFormat("%d", cs.item.count), sx + slot_size - 18, sy + slot_size - 13, 11, WHITE);
            }
        }
        
        if (hover) {
            if (i < (int)chest.slots.size()) {
                auto& cs = chest.slots[i];
                if (cs.is_tool) {
                    tooltip_text = build_tool_tooltip(cs.tool.type, cs.tool.tier, cs.tool.durability_current, cs.tool.durability_max);
                } else if (cs.item.count > 0 && cs.item.id != Config::AIR) {
                    tooltip_text = build_slot_tooltip(cs.item);
                }
            }

            if (is_l_click) {
                if (is_shift) {
                    // Shift+Click chest item/tool into player inventory
                    if (i < (int)chest.slots.size()) {
                        if (chest.slots[i].is_tool) {
                            tool_inventory.push_back(chest.slots[i].tool);
                            chest.slots[i].is_tool = false;
                            chest.slots[i].tool = ToolSlot();
                        } else if (chest.slots[i].item.count > 0) {
                            if (chest.slots[i].item.id == 254) {
                                for (auto& [iid, itype] : Config::ITEMS) {
                                    if (itype.name == chest.slots[i].item.name) {
                                        add_item(iid, chest.slots[i].item.count);
                                        break;
                                    }
                                }
                            } else if (chest.slots[i].item.id == 253) {
                                int mid = resolve_mob_spawn_id(chest.slots[i].item);
                                if (mid >= 0) add_mob_spawn(mid, chest.slots[i].item.count);
                            } else {
                                add_resource(chest.slots[i].item.id, chest.slots[i].item.count);
                            }
                            chest.slots[i].is_tool = false;
                            chest.slots[i].item = { AIR, "", 0 };
                        }
                    }
                } else if (is_dragging) {
                    if (dragging_tool) {
                        if (chest.slots[i].is_tool) {
                            ToolSlot temp = chest.slots[i].tool;
                            chest.slots[i].tool = drag_tool;
                            drag_tool = temp;
                        } else if (chest.slots[i].item.count == 0) {
                            chest.slots[i].is_tool = true;
                            chest.slots[i].tool = drag_tool;
                            chest.slots[i].item = { AIR, "", 0 };
                            is_dragging = false;
                            dragging_tool = false;
                        }
                    } else {
                        if (!chest.slots[i].is_tool) {
                            if (chest.slots[i].item.count == 0) {
                                chest.slots[i].is_tool = false;
                                chest.slots[i].item = drag_item;
                                is_dragging = false;
                            } else if (chest.slots[i].item.id == drag_item.id && chest.slots[i].item.name == drag_item.name) {
                                int space = 64 - chest.slots[i].item.count;
                                int add = std::min(space, drag_item.count);
                                chest.slots[i].item.count += add;
                                drag_item.count -= add;
                                if (drag_item.count <= 0) is_dragging = false;
                            } else {
                                InventorySlot temp = chest.slots[i].item;
                                chest.slots[i].item = drag_item;
                                drag_item = temp;
                            }
                        }
                    }
                } else {
                    if (i < (int)chest.slots.size()) {
                        if (chest.slots[i].is_tool) {
                            drag_tool = chest.slots[i].tool;
                            chest.slots[i].is_tool = false;
                            chest.slots[i].tool = ToolSlot();
                            is_dragging = true;
                            dragging_tool = true;
                            drag_source_type = 3;
                            drag_source_idx = i;
                        } else if (chest.slots[i].item.count > 0) {
                            drag_item = chest.slots[i].item;
                            chest.slots[i].is_tool = false;
                            chest.slots[i].item = { AIR, "", 0 };
                            is_dragging = true;
                            dragging_tool = false;
                            drag_source_type = 3;
                            drag_source_idx = i;
                        }
                    }
                }
            } else if (is_r_click && is_dragging && !dragging_tool && drag_item.count > 0) {
                if (!chest.slots[i].is_tool) {
                    if (chest.slots[i].item.count == 0) {
                        chest.slots[i].is_tool = false;
                        chest.slots[i].item = { drag_item.id, drag_item.name, 1 };
                        drag_item.count--;
                        if (drag_item.count <= 0) is_dragging = false;
                    } else if (chest.slots[i].item.id == drag_item.id && chest.slots[i].item.name == drag_item.name && chest.slots[i].item.count < 64) {
                        chest.slots[i].item.count++;
                        drag_item.count--;
                        if (drag_item.count <= 0) is_dragging = false;
                    }
                }
            }
        }
    }
    
    DrawLine(px + 20, py + 180, px + panel_w - 20, py + 180, Color{60, 75, 95, 255});
    draw_player_inventory_section(px + 20, py + 190, (int)m.x, (int)m.y, is_l_click, is_r_click, is_shift, true /* show_tools */);
}

void UI::draw_furnace_panel() {
    int sw = GetScreenWidth();
    int sh = GetScreenHeight();
    int panel_w = 436;
    int panel_h = 380;
    int px = (sw - panel_w) / 2;
    int py = (sh - panel_h) / 2;
    
    draw_kenney_panel(px, py, panel_w, panel_h, "Horno", Color{ 216, 114, 46, 255 });
    
    Vector2 m = GetMousePosition();
    bool is_l_click = IsMouseButtonPressed(MOUSE_LEFT_BUTTON);
    bool is_r_click = IsMouseButtonPressed(MOUSE_RIGHT_BUTTON);
    bool is_shift = IsKeyDown(KEY_LEFT_SHIFT) || IsKeyDown(KEY_RIGHT_SHIFT);
    
    if (draw_kenney_close_btn(px + panel_w - 38, py + 9, 26, m, is_l_click)) {
        close_ui();
        return;
    }
    
    auto key = std::make_tuple((int)active_container_pos.x, (int)active_container_pos.y, (int)active_container_pos.z);
    auto& furnace = world_furnaces[key];
    
    int slot_size = 40;
    int in_x = px + 120;
    int in_y = py + 42;
    int fuel_x = in_x;
    int fuel_y = py + 106;
    int out_x = px + 260;
    int out_y = py + 70;
    
    bool hover_in = (m.x >= in_x && m.x <= in_x + slot_size && m.y >= in_y && m.y <= in_y + slot_size);
    draw_kenney_slot(in_x, in_y, slot_size, hover_in, false);
    if (furnace.input.count > 0) {
        if (furnace.input.id == 254) {
            for (auto& [iid, itype] : Config::ITEMS) {
                if (itype.name == furnace.input.name) { draw_item_icon(iid, in_x + 4, in_y + 4, slot_size - 8); break; }
            }
        } else {
            draw_block_icon(furnace.input.id, in_x + 4, in_y + 4, slot_size - 8);
        }
        DrawText(TextFormat("%d", furnace.input.count), in_x + slot_size - 18, in_y + slot_size - 13, 11, WHITE);
    }
    if (hover_in) {
        if (furnace.input.count > 0) tooltip_text = build_slot_tooltip(furnace.input);
        if (is_l_click) {
            if (is_dragging && !dragging_tool) {
                if (furnace.input.count == 0) {
                    furnace.input = drag_item;
                    is_dragging = false;
                } else if (furnace.input.id == drag_item.id && furnace.input.name == drag_item.name) {
                    int space = 64 - furnace.input.count;
                    int add = std::min(space, drag_item.count);
                    furnace.input.count += add;
                    drag_item.count -= add;
                    if (drag_item.count <= 0) is_dragging = false;
                } else {
                    InventorySlot temp = furnace.input;
                    furnace.input = drag_item;
                    drag_item = temp;
                }
            } else if (!is_dragging && furnace.input.count > 0) {
                drag_item = furnace.input;
                furnace.input = { AIR, "", 0 };
                is_dragging = true;
                dragging_tool = false;
            }
        } else if (is_r_click && is_dragging && !dragging_tool && drag_item.count > 0) {
            if (furnace.input.count == 0) {
                furnace.input = { drag_item.id, drag_item.name, 1 };
                drag_item.count--;
                if (drag_item.count <= 0) is_dragging = false;
            } else if (furnace.input.id == drag_item.id && furnace.input.name == drag_item.name && furnace.input.count < 64) {
                furnace.input.count++;
                drag_item.count--;
                if (drag_item.count <= 0) is_dragging = false;
            }
        }
    }
    
    int fire_x = in_x + 12;
    int fire_y = in_y + 43;
    float fire_pct = (furnace.max_burn_ticks > 0) ? ((float)furnace.burn_ticks / (float)furnace.max_burn_ticks) : 0.0f;
    DrawRectangle(fire_x, fire_y, 16, 18, Color{ 22, 26, 34, 255 });
    DrawRectangleLinesEx({ (float)fire_x, (float)fire_y, 16.0f, 18.0f }, 2.0f, Color{ 14, 18, 28, 255 });
    if (fire_pct > 0.0f) {
        int fh = std::max(2, (int)(14.0f * fire_pct));
        DrawRectangle(fire_x + 2, fire_y + 2 + (14 - fh), 12, fh, Color{ 242, 126, 36, 255 });
        if (fh > 4) {
            DrawRectangle(fire_x + 4, fire_y + 2 + (14 - fh) + 2, 8, fh - 2, Color{ 252, 212, 68, 255 });
        }
    }
    
    bool hover_fuel = (m.x >= fuel_x && m.x <= fuel_x + slot_size && m.y >= fuel_y && m.y <= fuel_y + slot_size);
    draw_kenney_slot(fuel_x, fuel_y, slot_size, hover_fuel, false);
    if (furnace.fuel.count > 0) {
        if (furnace.fuel.id == 254) {
            for (auto& [iid, itype] : Config::ITEMS) {
                if (itype.name == furnace.fuel.name) { draw_item_icon(iid, fuel_x + 4, fuel_y + 4, slot_size - 8); break; }
            }
        } else {
            draw_block_icon(furnace.fuel.id, fuel_x + 4, fuel_y + 4, slot_size - 8);
        }
        DrawText(TextFormat("%d", furnace.fuel.count), fuel_x + slot_size - 18, fuel_y + slot_size - 13, 11, WHITE);
    }
    if (hover_fuel) {
        if (furnace.fuel.count > 0) tooltip_text = build_slot_tooltip(furnace.fuel);
        if (is_l_click) {
            if (is_dragging && !dragging_tool) {
                if (furnace.fuel.count == 0) {
                    furnace.fuel = drag_item;
                    is_dragging = false;
                } else if (furnace.fuel.id == drag_item.id && furnace.fuel.name == drag_item.name) {
                    int space = 64 - furnace.fuel.count;
                    int add = std::min(space, drag_item.count);
                    furnace.fuel.count += add;
                    drag_item.count -= add;
                    if (drag_item.count <= 0) is_dragging = false;
                } else {
                    InventorySlot temp = furnace.fuel;
                    furnace.fuel = drag_item;
                    drag_item = temp;
                }
            } else if (!is_dragging && furnace.fuel.count > 0) {
                drag_item = furnace.fuel;
                furnace.fuel = { AIR, "", 0 };
                is_dragging = true;
                dragging_tool = false;
            }
        } else if (is_r_click && is_dragging && !dragging_tool && drag_item.count > 0) {
            if (furnace.fuel.count == 0) {
                furnace.fuel = { drag_item.id, drag_item.name, 1 };
                drag_item.count--;
                if (drag_item.count <= 0) is_dragging = false;
            } else if (furnace.fuel.id == drag_item.id && furnace.fuel.name == drag_item.name && furnace.fuel.count < 64) {
                furnace.fuel.count++;
                drag_item.count--;
                if (drag_item.count <= 0) is_dragging = false;
            }
        }
    }
    
    int arrow_x = in_x + 55;
    int arrow_y = py + 77;
    float cook_pct = (float)furnace.cook_ticks / 200.0f;
    KenneyUI::draw_progress_bar({ (float)arrow_x, (float)arrow_y, 46.0f, 18.0f }, cook_pct, 0);
    DrawText(">>>", arrow_x + 12, arrow_y + 3, 12, WHITE);
    
    bool hover_out = (m.x >= out_x && m.x <= out_x + slot_size + 6 && m.y >= out_y && m.y <= out_y + slot_size + 6);
    draw_kenney_slot(out_x, out_y, slot_size + 6, hover_out, true, Color{ 250, 204, 58, 255 });
    if (furnace.output.count > 0) {
        if (furnace.output.id == 254) {
            for (auto& [iid, itype] : Config::ITEMS) {
                if (itype.name == furnace.output.name) { draw_item_icon(iid, out_x + 5, out_y + 5, slot_size - 4); break; }
            }
        } else {
            draw_block_icon(furnace.output.id, out_x + 5, out_y + 5, slot_size - 4);
        }
        DrawText(TextFormat("%d", furnace.output.count), out_x + slot_size - 12, out_y + slot_size - 9, 12, WHITE);
    }
    if (hover_out) {
        if (furnace.output.count > 0) tooltip_text = build_slot_tooltip(furnace.output);
        if (is_l_click && furnace.output.count > 0) {
            if (is_shift) {
                // Shift+Click furnace output into player inventory
                if (furnace.output.id == 254) {
                    for (auto& [iid, itype] : Config::ITEMS) {
                        if (itype.name == furnace.output.name) {
                            add_item(iid, furnace.output.count);
                            break;
                        }
                    }
                } else {
                    add_resource(furnace.output.id, furnace.output.count);
                }
                furnace.output = { AIR, "", 0 };
            } else if (!is_dragging) {
                drag_item = furnace.output;
                furnace.output = { AIR, "", 0 };
                is_dragging = true;
                dragging_tool = false;
            } else if (!dragging_tool && drag_item.id == furnace.output.id && drag_item.name == furnace.output.name) {
                drag_item.count += furnace.output.count;
                furnace.output = { AIR, "", 0 };
            }
        }
    }
    
    DrawLine(px + 20, py + 155, px + panel_w - 20, py + 155, Color{60, 75, 95, 255});
    draw_player_inventory_section(px + 20, py + 165, (int)m.x, (int)m.y, is_l_click, is_r_click, is_shift, false /* NO tools in furnace */);
}

void UI::draw_armor_column(int ax, int ay, int mouse_x, int mouse_y, bool is_l_click, bool show_def_label) {
    static const char* kSlotNames[4] = { "Casco", "Pechera", "Grebas", "Botas" };
    const int slot_size = 40;
    const int slot_pad = 4;
    const int step = slot_size + slot_pad;

    auto draw_slot_silhouette = [slot_size](int slot_idx, int x, int y) {
        Texture2D sil_tex = GetArmorSlotSilhouettesTex();
        if (sil_tex.id != 0) {
            Rectangle src = { (float)(slot_idx * 128), 0.0f, 128.0f, 128.0f };
            Rectangle dst = { (float)(x + 3), (float)(y + 3), (float)(slot_size - 6), (float)(slot_size - 6) };
            DrawTexturePro(sil_tex, src, dst, { 0.0f, 0.0f }, 0.0f, WHITE);
            return;
        }
        Color sil = Color{ 98, 114, 136, 175 };
        if (slot_idx == 0) { // Casco
            DrawRectangle(x + 11, y + 10, 18, 8, sil);
            DrawRectangle(x + 9,  y + 14, 6, 14, sil);
            DrawRectangle(x + 25, y + 14, 6, 14, sil);
            DrawRectangle(x + 15, y + 12, 10, 5, sil);
        } else if (slot_idx == 1) { // Pechera
            DrawRectangle(x + 7,  y + 9,  8, 10, sil);
            DrawRectangle(x + 25, y + 9,  8, 10, sil);
            DrawRectangle(x + 11, y + 13, 18, 17, sil);
            DrawRectangle(x + 15, y + 9,  10, 5, Color{ 44, 52, 66, 200 });
        } else if (slot_idx == 2) { // Grebas
            DrawRectangle(x + 10, y + 9,  20, 6, sil);
            DrawRectangle(x + 10, y + 15, 8, 16, sil);
            DrawRectangle(x + 22, y + 15, 8, 16, sil);
        } else { // Botas
            DrawRectangle(x + 9,  y + 13, 8, 15, sil);
            DrawRectangle(x + 7,  y + 23, 11, 6, sil);
            DrawRectangle(x + 23, y + 13, 8, 15, sil);
            DrawRectangle(x + 22, y + 23, 11, 6, sil);
        }
    };

    for (int i = 0; i < (int)Config::ARMOR_SLOT_COUNT; ++i) {
        int sy = ay + i * step;
        bool hover = (mouse_x >= ax && mouse_x <= ax + slot_size && mouse_y >= sy && mouse_y <= sy + slot_size);
        const auto& a = armor_slots[i];
        draw_kenney_slot(ax, sy, slot_size, hover, a.equipped && hover, Color{ 120, 200, 255, 255 });

        if (a.equipped) {
            if (const auto* info = Config::get_armor_info(a.slot, a.tier)) {
                draw_item_icon(info->item_id, ax + 3, sy + 3, slot_size - 6);
                if (a.durability_max > 0) {
                    float pct = std::clamp((float)a.durability_current / (float)a.durability_max, 0.0f, 1.0f);
                    Color dc = (pct > 0.5f) ? GREEN : ((pct > 0.2f) ? ORANGE : RED);
                    DrawRectangle(ax + 4, sy + slot_size - 6, (int)((slot_size - 8) * pct), 3, dc);
                }
            }
        } else {
            draw_slot_silhouette(i, ax, sy);
        }

        if (hover) {
            if (a.equipped) {
                if (const auto* info = Config::get_armor_info(a.slot, a.tier)) {
                    std::string nm = Config::ITEMS.count(info->item_id) ? Config::ITEMS.at(info->item_id).name : kSlotNames[i];
                    tooltip_text = nm + TextFormat("\nDefensa: +%d\nDurabilidad: %d / %d\n[Clic: Desequipar]",
                                                   info->defense, a.durability_current, a.durability_max);
                }
            } else {
                tooltip_text = std::string("Ranura: ") + kSlotNames[i] + "\n[Arrastra o Shift+Clic una pieza]";
            }

            if (is_l_click) {
                if (is_dragging && !dragging_tool && drag_item.id == 254 && drag_item.count > 0) {
                    int iid = resolve_item_id(drag_item);
                    const auto* info = (iid >= 0) ? Config::get_armor_info_by_item((uint8_t)iid) : nullptr;
                    if (info && (int)info->slot == i) {
                        if (equip_armor_from_slot(drag_item)) {
                            if (drag_item.count <= 0) {
                                is_dragging = false;
                                drag_source_type = -1;
                                drag_source_idx = -1;
                            }
                            AudioManager::get().play(SoundType::UI_CLICK, 0.45f, 0.08f);
                        }
                    }
                } else if (!is_dragging && a.equipped) {
                    if (!unequip_armor_slot(i)) {
                        if (const auto* info = Config::get_armor_info(a.slot, a.tier)) {
                            std::string nm = Config::ITEMS.count(info->item_id) ? Config::ITEMS.at(info->item_id).name : kSlotNames[i];
                            drag_item = { 254, nm, 1, a.durability_current };
                            is_dragging = true;
                            dragging_tool = false;
                            drag_source_type = 8;
                            drag_source_idx = i;
                            armor_slots[i] = { false, static_cast<Config::ArmorSlotType>(i), Config::ARMOR_LEATHER, 0, 0 };
                        }
                    }
                    AudioManager::get().play(SoundType::UI_CLICK, 0.42f, 0.08f);
                }
            }
        }
    }

    if (show_def_label) {
        int total_def = get_total_armor_defense();
        DrawText(TextFormat("Def:%d", total_def), ax + 2, ay + 4 * step + 4, 10,
                 total_def > 0 ? Color{ 165, 225, 255, 255 } : Color{ 140, 152, 168, 220 });
    }
}

void UI::draw_creative_catalog_panel(int cat_x, int cat_y, int cat_w, int cat_h, int mouse_x, int mouse_y,
                                     bool is_l_click, bool is_r_click, bool is_shift) {
    static const char* TAB_NAMES[] = { "Bloques", "Items", "Equipo", "Mobs" };
    int tab_y = cat_y - 38;
    int tab_w = 104;
    int tab_gap = 6;
    for (int t = 0; t < 4; ++t) {
        int tx = cat_x + t * (tab_w + tab_gap);
        bool active = (creative_tab == t);
        bool hover = (mouse_x >= tx && mouse_x <= tx + tab_w && mouse_y >= tab_y && mouse_y <= tab_y + 30);
        Color t_col = active ? Color{ 56, 168, 118, 255 } : (hover ? Color{ 72, 88, 114, 255 } : Color{ 50, 62, 82, 255 });
        Color t_lip = active ? Color{ 34, 112, 76, 255 } : Color{ 30, 38, 52, 255 };
        Color t_brd = active ? Color{ 165, 245, 200, 255 } : Color{ 96, 118, 148, 255 };
        draw_kenney_btn(tx, tab_y, tab_w, 30, TAB_NAMES[t], 12, t_col, t_lip, t_brd, hover, true);
        if (hover && is_l_click) {
            creative_tab = t;
            creative_scroll_offset = 0;
        }
    }

    KenneyUI::draw_panel({ (float)cat_x, (float)cat_y, (float)cat_w, (float)cat_h }, false, Color{ 152, 164, 182, 250 });

    // Si arrastran un objeto y hacen clic en zona vacia del catalogo creativo, se elimina (estilo Minecraft)
    bool in_cat = (mouse_x >= cat_x && mouse_x <= cat_x + cat_w && mouse_y >= cat_y && mouse_y <= cat_y + cat_h);

    auto handle_stackable_pick = [&](uint8_t item_slot_id, const std::string& label, const std::function<void(int)>& direct_add_fn) {
        if (is_l_click) {
            if (is_shift) {
                direct_add_fn(64);
                AudioManager::get().play(SoundType::UI_CLICK, 0.40f, 0.05f);
            } else if (is_dragging) {
                if (!dragging_tool && drag_item.id == item_slot_id && drag_item.name == label) {
                    drag_item.count = std::min(64, drag_item.count + 1);
                } else {
                    is_dragging = false;
                    dragging_tool = false;
                    drag_item = { AIR, "", 0 };
                }
            } else {
                drag_item = { item_slot_id, label, 1 };
                is_dragging = true;
                dragging_tool = false;
                drag_source_type = -1;
                drag_source_idx = -1;
            }
        } else if (is_r_click && !is_dragging) {
            direct_add_fn(1);
            AudioManager::get().play(SoundType::UI_CLICK, 0.35f, 0.05f);
        }
    };

    if (creative_tab == 3) {
        // Pestaña Mobs: Tarjetas claras con Huevo Generador + nombre + tipo/vida
        const auto& defs = MobRegistry::all();
        int card_w = 198;
        int card_h = 46;
        int gap_x = 8;
        int gap_y = 6;
        int cols = 2;
        int total_rows = ((int)defs.size() + cols - 1) / cols;
        int vis_rows = std::max(1, (cat_h - 14) / (card_h + gap_y));
        int max_scroll = std::max(0, total_rows - vis_rows);

        float wheel = GetMouseWheelMove();
        if (wheel != 0.0f && in_cat) {
            int step = (wheel > 0.0f) ? -1 : 1;
            creative_scroll_offset += step;
        }
        creative_scroll_offset = std::clamp(creative_scroll_offset, 0, max_scroll);

        bool clicked_card = false;
        int start_idx = creative_scroll_offset * cols;
        for (int vi = 0; vi < vis_rows * cols && (start_idx + vi) < (int)defs.size(); ++vi) {
            int mid = start_idx + vi;
            const auto& mdef = defs[mid];
            int r = vi / cols;
            int c = vi % cols;
            int rx = cat_x + 12 + c * (card_w + gap_x);
            int ry = cat_y + 10 + r * (card_h + gap_y);
            bool hover = (mouse_x >= rx && mouse_x <= rx + card_w && mouse_y >= ry && mouse_y <= ry + card_h);

            Color card_bg = hover ? Color{ 62, 76, 94, 255 } : Color{ 48, 56, 68, 252 };
            Color card_hi = hover ? Color{ 104, 134, 168, 255 } : Color{ 78, 90, 106, 255 };
            KenneyUI::draw_pixel_box({ (float)rx, (float)ry, (float)card_w, (float)card_h },
                                     card_bg, Color{ 14, 18, 28, 255 }, card_hi, Color{ 28, 34, 44, 255 }, 2, false);
            draw_kenney_slot(rx + 5, ry + 4, 38, hover, false);
            draw_mob_egg_icon(mid, rx + 8, ry + 7, 32);

            std::string mname = mdef.name.empty() ? mdef.id : mdef.name;
            KenneyUI::draw_text_shadow(mname.c_str(), (float)(rx + 50), (float)(ry + 6), 14.0f, WHITE, true, 1);
            const char* tag = TextFormat("%s  %d HP", mdef.hostile ? "Hostil" : "Pasivo", mdef.health);
            DrawText(tag, rx + 50, ry + 24, 11, mdef.hostile ? Color{ 255, 165, 155, 255 } : Color{ 155, 238, 175, 255 });

            if (hover) {
                std::string ename = "Generar " + mname;
                tooltip_text = ename + TextFormat("\n%s | Vida: %d HP", mdef.hostile ? "Hostil" : "Pasivo", mdef.health) +
                               "\n[Clic: Tomar | Clic Der: +1 | Shift+Clic: +64]";
                if (is_l_click || is_r_click) clicked_card = true;
                handle_stackable_pick(253, ename, [&](int cnt) { add_mob_spawn(mid, cnt); });
            }
        }

        if (max_scroll > 0) {
            int track_x = cat_x + cat_w - 11;
            int track_y = cat_y + 8;
            int track_h = cat_h - 16;
            DrawRectangle(track_x, track_y, 6, track_h, Color{ 20, 24, 34, 220 });
            int thumb_h = std::max(24, (int)(track_h * ((float)vis_rows / (float)total_rows)));
            int thumb_y = track_y + (int)(((float)creative_scroll_offset / (float)max_scroll) * (float)(track_h - thumb_h));
            DrawRectangle(track_x, thumb_y, 6, thumb_h, Color{ 106, 214, 148, 245 });
        }
        if (in_cat && is_l_click && !clicked_card && is_dragging) {
            is_dragging = false;
            dragging_tool = false;
            drag_item = { AIR, "", 0 };
        }
        return;
    }

    // Pestañas Bloques (0), Items (1), Herramientas (2) en grilla de 9 columnas estilo Minecraft
    struct CatalogEntry {
        uint8_t kind = 0; // 0=block, 1=item, 2=tool
        uint8_t id = 0;
        Config::ToolType ttype = Config::TOOL_PICKAXE;
        Config::ToolTier ttier = Config::TIER_WOOD;
        int max_dur = 100;
        std::string name;
    };
    std::vector<CatalogEntry> entries;

    if (creative_tab == 0) {
        std::vector<uint8_t> ids;
        ids.reserve(Config::BLOCKS.size());
        for (const auto& [bid, bt] : Config::BLOCKS) {
            if (bid != Config::AIR && bid != Config::FARMLAND_MOIST && !Config::is_wheat_crop(bid)) {
                ids.push_back(bid);
            }
        }
        std::sort(ids.begin(), ids.end());
        for (uint8_t bid : ids) {
            entries.push_back({ 0, bid, Config::TOOL_PICKAXE, Config::TIER_WOOD, 0, Config::BLOCKS.at(bid).name });
        }
    } else if (creative_tab == 1) {
        std::vector<uint8_t> ids;
        ids.reserve(Config::ITEMS.size());
        for (const auto& [iid, it] : Config::ITEMS) {
            if (!Config::is_armor_item(iid)) ids.push_back(iid);
        }
        std::sort(ids.begin(), ids.end());
        for (uint8_t iid : ids) {
            entries.push_back({ 1, iid, Config::TOOL_PICKAXE, Config::TIER_WOOD, 0, Config::ITEMS.at(iid).name });
        }
    } else {
        std::vector<Config::ToolInfo> sorted_tools = Config::TOOLS;
        std::sort(sorted_tools.begin(), sorted_tools.end(), [](const Config::ToolInfo& a, const Config::ToolInfo& b) {
            if (a.type != b.type) return (int)a.type < (int)b.type;
            return (int)a.tier < (int)b.tier;
        });
        for (const auto& ti : sorted_tools) {
            entries.push_back({ 2, 0, ti.type, ti.tier, ti.durability, ti.name });
        }
        for (const auto& ai : Config::ARMOR_INFOS) {
            if (Config::ITEMS.count(ai.item_id)) {
                entries.push_back({ 1, ai.item_id, Config::TOOL_PICKAXE, Config::TIER_WOOD, ai.durability, Config::ITEMS.at(ai.item_id).name });
            }
        }
    }

    int cols = 9;
    int slot_sz = 40;
    int slot_pad = 5;
    int step = slot_sz + slot_pad;
    int total_rows = ((int)entries.size() + cols - 1) / cols;
    int vis_rows = std::max(1, (cat_h - 16) / step);
    int max_scroll = std::max(0, total_rows - vis_rows);

    float wheel = GetMouseWheelMove();
    if (wheel != 0.0f && in_cat) {
        int dir = (wheel > 0.0f) ? -1 : 1;
        creative_scroll_offset += dir;
    }
    creative_scroll_offset = std::clamp(creative_scroll_offset, 0, max_scroll);

    int start_idx = creative_scroll_offset * cols;
    bool clicked_slot = false;
    for (int vi = 0; vi < vis_rows * cols && (start_idx + vi) < (int)entries.size(); ++vi) {
        const auto& e = entries[start_idx + vi];
        int r = vi / cols;
        int c = vi % cols;
        int sx = cat_x + 10 + c * step;
        int sy = cat_y + 10 + r * step;

        bool hover = (mouse_x >= sx && mouse_x <= sx + slot_sz && mouse_y >= sy && mouse_y <= sy + slot_sz);
        draw_kenney_slot(sx, sy, slot_sz, hover, false);

        if (e.kind == 0) {
            draw_block_icon(e.id, sx + 4, sy + 4, slot_sz - 8);
        } else if (e.kind == 1) {
            draw_item_icon(e.id, sx + 4, sy + 4, slot_sz - 8);
        } else {
            draw_tool_icon(e.ttype, e.ttier, sx + 4, sy + 4, slot_sz - 8);
        }

        if (hover) {
            if (e.kind == 2) {
                tooltip_text = build_tool_tooltip(e.ttype, e.ttier, e.max_dur, e.max_dur) +
                               "\n[Clic: Equipar / Tomar herramienta]";
            } else {
                InventorySlot tmp = { (e.kind == 1) ? (uint8_t)254 : e.id, e.name, 1 };
                tooltip_text = build_slot_tooltip(tmp) + "\n[Clic: Tomar | Clic Der: +1 | Shift+Clic: +64]";
            }

            if (is_l_click || is_r_click) clicked_slot = true;
            if (e.kind == 0) {
                handle_stackable_pick(e.id, e.name, [&](int cnt) { add_resource(e.id, cnt); });
            } else if (e.kind == 1) {
                if (const auto* ainfo = Config::get_armor_info_by_item(e.id)) {
                    if (is_l_click) {
                        if (is_shift) {
                            InventorySlot tmp = { 254, e.name, 1, ainfo->durability };
                            equip_armor_from_slot(tmp);
                            AudioManager::get().play(SoundType::UI_CLICK, 0.45f, 0.08f);
                        } else if (is_dragging) {
                            is_dragging = false;
                            dragging_tool = false;
                            drag_item = { AIR, "", 0, -1 };
                        } else {
                            add_item(e.id, 1, ainfo->durability);
                            AudioManager::get().play(SoundType::UI_CLICK, 0.42f, 0.05f);
                        }
                    } else if (is_r_click && !is_dragging) {
                        add_item(e.id, 1, ainfo->durability);
                        AudioManager::get().play(SoundType::UI_CLICK, 0.38f, 0.05f);
                    }
                } else {
                    handle_stackable_pick(254, e.name, [&](int cnt) { add_item(e.id, cnt); });
                }
            } else {
                if (is_l_click) {
                    if (is_dragging) {
                        is_dragging = false;
                        dragging_tool = false;
                        drag_item = { AIR, "", 0 };
                    } else if (tool_inventory.size() < 6) {
                        add_tool(e.ttype, e.ttier, e.max_dur);
                        selected_slot = 0;
                        selected_tool_idx = (int)tool_inventory.size() - 1;
                        AudioManager::get().play(SoundType::UI_CLICK, 0.42f, 0.05f);
                    } else {
                        drag_tool = { e.ttype, e.ttier, e.max_dur, e.max_dur, false };
                        is_dragging = true;
                        dragging_tool = true;
                        drag_source_type = -1;
                        drag_source_idx = -1;
                    }
                } else if (is_r_click && !is_dragging) {
                    if (tool_inventory.size() < 6) {
                        add_tool(e.ttype, e.ttier, e.max_dur);
                        selected_slot = 0;
                        selected_tool_idx = (int)tool_inventory.size() - 1;
                        AudioManager::get().play(SoundType::UI_CLICK, 0.42f, 0.05f);
                    }
                }
            }
        }
    }

    if (max_scroll > 0) {
        int track_x = cat_x + cat_w - 11;
        int track_y = cat_y + 8;
        int track_h = cat_h - 16;
        DrawRectangle(track_x, track_y, 6, track_h, Color{ 20, 24, 34, 220 });
        int thumb_h = std::max(24, (int)(track_h * ((float)vis_rows / (float)total_rows)));
        int thumb_y = track_y + (int)(((float)creative_scroll_offset / (float)max_scroll) * (float)(track_h - thumb_h));
        DrawRectangle(track_x, thumb_y, 6, thumb_h, Color{ 106, 214, 148, 245 });
    }

    if (in_cat && is_l_click && !clicked_slot && is_dragging) {
        is_dragging = false;
        dragging_tool = false;
        drag_item = { AIR, "", 0 };
    }
}

void UI::draw_inventory_panel() {
    int sw = GetScreenWidth();
    int sh = GetScreenHeight();
    // Todas las pestañas del inventario comparten EXACTAMENTE el mismo tamaño
    const int panel_w = 476;
    const int panel_h = 432;
    const int px = (sw - panel_w) / 2;
    const int py = (sh - panel_h) / 2;

    if (!creative_mode && inventory_tab == 2) {
        inventory_tab = 0;
    }

    Vector2 m = GetMousePosition();
    bool is_l_click = IsMouseButtonPressed(MOUSE_LEFT_BUTTON);
    bool is_r_click = IsMouseButtonPressed(MOUSE_RIGHT_BUTTON);
    bool is_shift = IsKeyDown(KEY_LEFT_SHIFT) || IsKeyDown(KEY_RIGHT_SHIFT);

    // Pestañas laterales izquierdas estilo Minecraft Bedrock
    const int tab_bx = px - 42;
    const int tab_bw = 44;
    const int tab_bh = 46;
    const int tab_gap = 6;
    const int num_tabs = creative_mode ? 3 : 2;

    uint8_t armor_tab_item = Config::ITEM_IRON_CHESTPLATE;
    if (armor_slots[Config::ARMOR_CHESTPLATE].equipped) {
        if (const auto* ci = Config::get_armor_info(Config::ARMOR_CHESTPLATE, armor_slots[Config::ARMOR_CHESTPLATE].tier)) {
            armor_tab_item = ci->item_id;
        }
    }

    for (int t = 0; t < num_tabs; ++t) {
        int ty = py + 44 + t * (tab_bh + tab_gap);
        bool active = (inventory_tab == t);
        bool hover = (m.x >= tab_bx && m.x <= tab_bx + tab_bw && m.y >= ty && m.y <= ty + tab_bh);
        int draw_x = active ? (tab_bx - 2) : tab_bx;
        int draw_w = active ? (tab_bw + 4) : tab_bw;
        Color side_tint;
        if (t == 0) {
            side_tint = active ? Color{ 62, 146, 214, 255 } : (hover ? Color{ 88, 114, 148, 255 } : Color{ 60, 74, 96, 255 });
        } else if (t == 1) {
            side_tint = active ? Color{ 86, 178, 214, 255 } : (hover ? Color{ 88, 114, 148, 255 } : Color{ 60, 74, 96, 255 });
        } else {
            side_tint = active ? Color{ 62, 178, 122, 255 } : (hover ? Color{ 88, 126, 118, 255 } : Color{ 60, 78, 86, 255 });
        }
        KenneyUI::draw_panel({ (float)draw_x, (float)ty, (float)draw_w, (float)tab_bh }, false, side_tint);
        if (t == 0) {
            draw_block_icon(Config::CHEST, draw_x + (draw_w - 28) / 2, ty + 9, 28);
        } else if (t == 1) {
            draw_item_icon(armor_tab_item, draw_x + (draw_w - 28) / 2, ty + 9, 28);
        } else {
            draw_block_icon(Config::GRASS, draw_x + (draw_w - 30) / 2, ty + 8, 30);
        }
        if (hover) {
            if (t == 0) tooltip_text = "Inventario";
            else if (t == 1) tooltip_text = "Armadura y Equipo\n(Vista 3D y Ranuras)";
            else tooltip_text = "Catálogo Creativo\n(Bloques, Items, Equipo y Mobs)";
            if (is_l_click && !is_dragging && inventory_tab != t) {
                inventory_tab = t;
                creative_scroll_offset = 0;
                AudioManager::get().play(SoundType::UI_CLICK, 0.45f, 0.05f);
            }
        }
    }

    // Marco principal unificado (476 x 432)
    if (inventory_tab == 2) {
        draw_kenney_panel(px, py, panel_w, panel_h, "Catálogo Creativo", Color{ 56, 168, 118, 255 });
    } else if (inventory_tab == 1) {
        draw_kenney_panel(px, py, panel_w, panel_h, "Armadura y Equipo", Color{ 74, 152, 206, 255 });
    } else if (creative_mode) {
        draw_kenney_panel(px, py, panel_w, panel_h, "Inventario", Color{ 56, 168, 118, 255 });
    } else {
        draw_kenney_panel(px, py, panel_w, panel_h, "Inventario", Color{ 56, 138, 208, 255 });
    }

    if (draw_kenney_close_btn(px + panel_w - 38, py + 9, 26, m, is_l_click)) {
        close_ui();
        return;
    }

    const int inv_x = px + 42;       // 9 cols * 40 + 8 pads * 4 = 392px, centrado en 476px
    const int storage_y = py + 230;  // 3 rows = 128px -> termina en py + 358
    const int divider_y = py + 365;
    const int hotbar_y  = py + 370;  // Misma Y exacta en TODAS las pestañas (match draw_player_inventory_section)!

    // === TAB 2: CATALOGO CREATIVO ===
    if (inventory_tab == 2) {
        draw_creative_catalog_panel(px + 20, py + 82, 436, 276, (int)m.x, (int)m.y, is_l_click, is_r_click, is_shift);
        DrawRectangle(px + 20, divider_y, 436, 2, Color{ 92, 114, 144, 175 });
        draw_hotbar_row_section(px + 20, hotbar_y, (int)m.x, (int)m.y, is_l_click, is_r_click, is_shift);
        draw_trash_slot(px + 20 + 9 * 44, hotbar_y, 40, (int)m.x, (int)m.y, is_l_click);
        return;
    }

    // === TAB 1: ARMADURA Y EQUIPO (ESTILO MINECRAFT CON MODELO 3D) ===
    if (inventory_tab == 1) {
        // Columna izquierda: 4 ranuras de armadura (172px alto total)
        draw_armor_column(px + 20, py + 44, (int)m.x, (int)m.y, is_l_click, false);

        // Centro: Vista previa 3D interactiva del jugador con armadura esculpida
        Rectangle prev_outer = { (float)(px + 68), (float)(py + 44), 172.0f, 172.0f };
        KenneyUI::draw_pixel_box(prev_outer, Color{ 28, 34, 46, 255 }, Color{ 14, 18, 28, 255 },
                                 Color{ 64, 78, 98, 255 }, Color{ 102, 122, 150, 255 }, 2, false);
        Rectangle prev_inner = { prev_outer.x + 4.0f, prev_outer.y + 4.0f, prev_outer.width - 8.0f, prev_outer.height - 8.0f };
        DrawInventoryPlayerPreview(prev_inner);

        // Derecha: Tarjeta de estadísticas y desglose de armadura
        int sx = px + 248;
        int sy = py + 44;
        int sw_box = 208;
        int sh_box = 172;
        KenneyUI::draw_pixel_box({ (float)sx, (float)sy, (float)sw_box, (float)sh_box },
                                 Color{ 44, 52, 66, 248 }, Color{ 14, 18, 28, 255 },
                                 Color{ 86, 104, 128, 255 }, Color{ 28, 34, 44, 255 }, 2, false);

        int total_def = get_total_armor_defense();
        int red_pct = std::min(20, total_def) * 4;
        KenneyUI::draw_text_shadow(TextFormat("Defensa: %d / 20", total_def), (float)(sx + 10), (float)(sy + 7), 15.0f, Color{ 235, 242, 248, 255 }, true, 1);

        // Barra compacta de 10 escudos
        for (int i = 0; i < 10; ++i) {
            int val = total_def - (i * 2);
            int st = (val >= 2) ? 2 : ((val == 1) ? 1 : 0);
            draw_armor_shield(sx + 10 + i * 19, sy + 28, st);
        }
        px_draw_text(TextFormat("Reducción daño: -%d%%", red_pct), sx + 10, sy + 50, 12,
                     total_def > 0 ? Color{ 152, 232, 182, 255 } : Color{ 165, 178, 195, 255 });
        DrawRectangle(sx + 10, sy + 68, sw_box - 20, 2, Color{ 78, 94, 116, 180 });

        static const char* kPieceLabels[4] = { "Casco:", "Pechera:", "Grebas:", "Botas:" };
        static const char* kTierShort[5] = { "Cuero", "Hierro", "Plata", "Oro", "Diamante" };
        static const Color kTierCols[5] = {
            { 198, 138,  77, 255 },
            {  84, 210, 175, 255 },
            { 218, 234, 240, 255 },
            { 250, 198,  70, 255 },
            { 133, 217, 255, 255 },
        };
        for (int i = 0; i < 4; ++i) {
            int ry = sy + 75 + i * 19;
            px_draw_text(kPieceLabels[i], sx + 10, ry, 12, Color{ 195, 206, 222, 255 });
            const auto& a = armor_slots[i];
            if (a.equipped && a.durability_max > 0) {
                int ti = std::clamp((int)a.tier, 0, 4);
                int pct = std::clamp((int)std::round((float)a.durability_current / (float)a.durability_max * 100.0f), 0, 100);
                px_draw_text(kTierShort[ti], sx + 68, ry, 12, kTierCols[ti]);
                Color pc = (pct > 50) ? Color{ 152, 232, 165, 255 } : ((pct > 20) ? ORANGE : RED);
                px_draw_text(TextFormat("%d%%", pct), sx + sw_box - 38, ry, 12, pc);
            } else {
                px_draw_text("Vacío", sx + 68, ry, 12, Color{ 120, 132, 150, 200 });
            }
        }
        px_draw_text("Shift+Clic equipa rápido", sx + 10, sy + sh_box - 19, 11, Color{ 150, 168, 190, 220 });

        DrawRectangle(px + 20, divider_y - 144, 436, 2, Color{ 92, 114, 144, 175 });
        draw_player_inventory_section(inv_x, storage_y, (int)m.x, (int)m.y, is_l_click, is_r_click, is_shift, false /* sin fila de herramientas en pestaña Armadura */);
        return;
    }

    // === TAB 0: INVENTARIO ===
    int top_x = px + 20;
    int top_y = py + 44;
    int top_w = 436;
    int top_h = 114;
    KenneyUI::draw_pixel_box({ (float)top_x, (float)top_y, (float)top_w, (float)top_h },
                             Color{ 44, 52, 66, 240 }, Color{ 14, 18, 28, 255 },
                             Color{ 86, 104, 128, 255 }, Color{ 28, 34, 44, 255 }, 2, false);

    if (creative_mode) {
        KenneyUI::draw_text_shadow("Modo Creativo", (float)(top_x + 14), (float)(top_y + 12), 16.0f, Color{ 130, 242, 178, 255 }, true, 1);
        DrawText("Doble Espacio: Volar   |   Clic Central: Clonar bloque", top_x + 14, top_y + 42, 12, Color{ 218, 228, 240, 255 });
        DrawText("Doble clic en Papelera vacía: Vaciar todo el inventario", top_x + 14, top_y + 62, 12, Color{ 185, 200, 218, 255 });
        int total_def = get_total_armor_defense();
        DrawText(TextFormat("Armadura activa: %d / 20 (-%d%% daño)", total_def, total_def * 4), top_x + 14, top_y + 88, 11, Color{ 145, 214, 255, 255 });

        int bx = top_x + top_w - 134;
        int by = top_y + 76;
        bool hbtn = (m.x >= bx && m.x <= bx + 120 && m.y >= by && m.y <= by + 26);
        draw_kenney_btn(bx, by, 120, 26, "Ver Catálogo", 12,
                        hbtn ? Color{ 74, 198, 138, 255 } : Color{ 54, 164, 114, 255 },
                        Color{ 32, 106, 74, 255 }, Color{ 165, 245, 200, 255 }, hbtn, true);
        if (hbtn && is_l_click && !is_dragging) {
            inventory_tab = 2;
            creative_scroll_offset = 0;
            AudioManager::get().play(SoundType::UI_CLICK, 0.45f, 0.05f);
        }
    } else {
        // Crafteo Básico (Modo Supervivencia)
        DrawText("Crafteo Básico", top_x + 12, top_y + 7, 12, Color{ 212, 224, 238, 255 });
        int total_def = get_total_armor_defense();
        DrawText(TextFormat("Armadura: %d/20", total_def), top_x + top_w - 108, top_y + 7, 11,
                 total_def > 0 ? Color{ 145, 214, 255, 255 } : Color{ 152, 166, 184, 215 });

        int slot_size = 40;
        int slot_pad = 4;
        int slot_total = slot_size + slot_pad;

        std::vector<int> basic_recipes;
        for (size_t i = 0; i < Config::RECIPES.size(); i++) {
            if (!Config::RECIPES[i].requires_table) {
                basic_recipes.push_back(i);
            }
        }

        int max_cols = 9;
        int row_items = std::min((int)basic_recipes.size(), max_cols);
        int total_craft_w = row_items * slot_total - slot_pad;
        int c_start_x = top_x + (top_w - total_craft_w) / 2;
        int craft_y0 = top_y + 24;

        for (size_t k = 0; k < basic_recipes.size() && k < 18; k++) {
            int r_idx = basic_recipes[k];
            const auto& rec = Config::RECIPES[r_idx];
            int col = (int)k % max_cols;
            int row = (int)k / max_cols;
            int sx = c_start_x + col * slot_total;
            int sy = craft_y0 + row * slot_total;

            bool craftable = can_craft(r_idx);
            bool hover = (m.x >= sx && m.x <= sx + slot_size && m.y >= sy && m.y <= sy + slot_size);

            draw_kenney_slot(sx, sy, slot_size, hover, craftable && hover, Color{ 98, 212, 112, 255 }, craftable, false);

            if (rec.result_is_tool) {
                draw_tool_icon(rec.result_tool_type, rec.result_tool_tier, sx + 4, sy + 4, slot_size - 8);
            } else if (rec.result_is_block) {
                draw_block_icon(rec.result_id, sx + 4, sy + 4, slot_size - 8);
            } else {
                draw_item_icon(rec.result_id, sx + 4, sy + 4, slot_size - 8);
            }

            if (rec.result_count > 1) {
                DrawText(TextFormat("%d", rec.result_count), sx + slot_size - 16, sy + slot_size - 13, 11, WHITE);
            }

            if (hover) {
                std::string ttip;
                if (rec.result_is_tool) {
                    int max_dur = 100;
                    for (const auto& t : Config::TOOLS) {
                        if (t.type == rec.result_tool_type && t.tier == rec.result_tool_tier) {
                            max_dur = t.durability;
                            break;
                        }
                    }
                    ttip = build_tool_tooltip(rec.result_tool_type, rec.result_tool_tier, max_dur, max_dur);
                } else {
                    ttip = rec.result_name;
                    if (rec.result_count > 1) ttip += " (x" + std::to_string(rec.result_count) + ")";
                    InventorySlot tmp = { rec.result_is_block ? rec.result_id : (uint8_t)254, rec.result_name, 1 };
                    if (!rec.result_is_block) {
                        if (const auto* ainfo = Config::get_armor_info_by_item(rec.result_id)) {
                            ttip += TextFormat("\nDefensa: +%d  |  Durabilidad: %d", ainfo->defense, ainfo->durability);
                        }
                    }
                    int heal = get_slot_heal_amount(tmp);
                    if (heal > 0) {
                        ttip += TextFormat("\nRestaura: +%d Vida", heal);
                    }
                }
                ttip += "\nMateriales: ";
                for (size_t j = 0; j < rec.ingredients.size(); j++) {
                    if (j > 0) ttip += ", ";
                    const auto& ing = rec.ingredients[j];
                    std::string iname = ing.is_item
                        ? Config::ITEMS.at(ing.id).name
                        : (ing.any_planks ? std::string("Tablas de Madera/Abedul") : Config::BLOCKS.at(ing.id).name);
                    int player_has = ing.is_item
                        ? count_item(ing.id)
                        : (ing.any_planks ? (count_block(Config::PLANKS_CUBE) + count_block(Config::BIRCH_PLANKS)) : count_block(ing.id));
                    ttip += std::to_string(ing.count) + " " + iname + " (" + std::to_string(player_has) + "/" + std::to_string(ing.count) + ")";
                }
                if (craftable) ttip += "\n[Clic: Craftear x1 | Shift+Clic: Craftear x5]";
                tooltip_text = ttip;

                if (is_l_click && craftable && !is_dragging) {
                    craft(r_idx, is_shift ? 5 : 1);
                }
            }
        }
    }

    // Fila de herramientas + papelera alineada en inv_x = px + 42, y = py + 174 (storage cae en py + 230 -> hotbar en py + 374!)
    draw_player_inventory_section(inv_x, py + 178, (int)m.x, (int)m.y, is_l_click, is_r_click, is_shift, true /* show_tools */);
}

void UI::draw_crafting_table_panel() {
    int sw = GetScreenWidth();
    int sh = GetScreenHeight();
    int panel_w = 920;
    int panel_h = 360;
    int px = (sw - panel_w) / 2;
    int py = (sh - panel_h) / 2;
    
    draw_kenney_panel(px, py, panel_w, panel_h, "Mesa de Crafteo", Color{ 196, 134, 48, 255 });
    
    Vector2 m = GetMousePosition();
    bool is_l_click = IsMouseButtonPressed(MOUSE_LEFT_BUTTON);
    bool is_r_click = IsMouseButtonPressed(MOUSE_RIGHT_BUTTON);
    bool is_shift = IsKeyDown(KEY_LEFT_SHIFT) || IsKeyDown(KEY_RIGHT_SHIFT);
    
    if (draw_kenney_close_btn(px + panel_w - 38, py + 9, 26, m, is_l_click)) {
        close_ui();
        return;
    }
    
    // Left: Player Inventory with tools
    draw_player_inventory_section(px + 20, py + 45, (int)m.x, (int)m.y, is_l_click, is_r_click, is_shift, true /* show_tools */);
    
    // Vertical separator
    DrawRectangle(px + 429, py + 44, 2, panel_h - 62, Color{ 92, 114, 144, 175 });
    
    // Right: Recipe Catalog
    int craft_x = px + 445;
    int craft_y = py + 82;
    int craft_w = panel_w - 465;
    int craft_h = panel_h - 102;
    
    static const char* CAT_NAMES[] = { "Todos", "Equipo", "Bloques", "Listos" };
    for (int t = 0; t < 4; t++) {
        int tx = craft_x + t * 110;
        int ty = py + 45;
        bool active = (craft_category == t);
        bool hover = (m.x >= tx && m.x <= tx + 105 && m.y >= ty && m.y <= ty + 28);
        Color tab_col = active ? Color{ 56, 146, 218, 255 } : (hover ? Color{ 72, 88, 114, 255 } : Color{ 50, 62, 82, 255 });
        Color tab_lip = active ? Color{ 34, 96, 154, 255 } : Color{ 30, 38, 52, 255 };
        Color tab_brd = active ? Color{ 168, 218, 255, 255 } : Color{ 96, 118, 148, 255 };
        draw_kenney_btn(tx, ty, 105, 28, CAT_NAMES[t], 12, tab_col, tab_lip, tab_brd, hover, true);
        if (hover && is_l_click) {
            craft_category = t;
            craft_scroll_offset = 0;
        }
    }
    
    KenneyUI::draw_panel({ (float)craft_x, (float)craft_y, (float)craft_w, (float)craft_h }, false, Color{ 150, 160, 178, 250 });
    
    std::vector<int> visible_recipes;
    for (size_t i = 0; i < Config::RECIPES.size(); i++) {
        const auto& rec = Config::RECIPES[i];
        bool is_equip = rec.result_is_tool || (!rec.result_is_block && Config::is_armor_item(rec.result_id));
        if (craft_category == 1 && !is_equip) continue;
        if (craft_category == 2 && is_equip) continue;
        if (craft_category == 3 && !can_craft(i)) continue;
        visible_recipes.push_back(i);
    }
    
    int card_h = 58;
    int card_pad = 6;
    int max_visible = std::max(1, craft_h / (card_h + card_pad));
    int max_scroll = std::max(0, (int)visible_recipes.size() - max_visible);

    float wheel = GetMouseWheelMove();
    if (wheel != 0 && m.x >= craft_x && m.x <= craft_x + craft_w && m.y >= craft_y && m.y <= craft_y + craft_h) {
        int step = (wheel > 0.0f) ? -1 : 1;
        craft_scroll_offset += step * std::max(1, (int)std::round(std::abs(wheel)));
    }
    craft_scroll_offset = std::clamp(craft_scroll_offset, 0, max_scroll);
    int start_idx = craft_scroll_offset;
    
    for (int vi = 0; vi < max_visible && (start_idx + vi) < (int)visible_recipes.size(); vi++) {
        int r_idx = visible_recipes[start_idx + vi];
        const auto& rec = Config::RECIPES[r_idx];
        int ry = craft_y + 8 + vi * (card_h + card_pad);
        int rx = craft_x + 8;
        int rw = (max_scroll > 0) ? (craft_w - 24) : (craft_w - 16);
        
        bool craftable = can_craft(r_idx);
        bool hover = (m.x >= rx && m.x <= rx + rw && m.y >= ry && m.y <= ry + card_h);
        
        Color card_tint = craftable
            ? (hover ? Color{ 238, 245, 255, 250 } : Color{ 205, 215, 230, 245 })
            : Color{ 150, 158, 170, 215 };
        KenneyUI::draw_panel({ (float)rx, (float)ry, (float)rw, (float)card_h }, false, card_tint);
        draw_kenney_slot(rx + 6, ry + 8, 42, false, false);
        
        if (rec.result_is_tool) {
            draw_tool_icon(rec.result_tool_type, rec.result_tool_tier, rx + 9, ry + 11, 36);
        } else if (rec.result_is_block) {
            draw_block_icon(rec.result_id, rx + 9, ry + 11, 36);
        } else {
            draw_item_icon(rec.result_id, rx + 9, ry + 11, 36);
        }
        
        DrawText(rec.result_name.c_str(), rx + 56, ry + 9, 13, craftable ? WHITE : Color{140, 148, 160, 255});
        
        int ing_x = rx + 56;
        int ing_y = ry + 29;
        for (const auto& ing : rec.ingredients) {
            std::string ing_name = ing.is_item
                ? Config::ITEMS.at(ing.id).name
                : (ing.any_planks ? std::string("Tablas") : Config::BLOCKS.at(ing.id).name);
            int player_has = ing.is_item
                ? count_item(ing.id)
                : (ing.any_planks ? (count_block(Config::PLANKS_CUBE) + count_block(Config::BIRCH_PLANKS)) : count_block(ing.id));
            Color ing_col = (player_has >= ing.count) ? Color{150, 230, 150, 255} : Color{230, 120, 120, 255};
            DrawText(TextFormat("%s x%d", ing_name.c_str(), ing.count), ing_x, ing_y, 10, ing_col);
            ing_x += (int)ing_name.length() * 6 + 32;
        }
        
        int btn_w = 74;
        int btn_h = 32;
        int btn_x = rx + rw - btn_w - 8;
        int btn_y = ry + 12;
        bool hover_btn = (m.x >= btn_x && m.x <= btn_x + btn_w && m.y >= btn_y && m.y <= btn_y + btn_h);
        
        draw_kenney_btn(btn_x, btn_y, btn_w, btn_h, "Crear", 12,
                        hover_btn ? Color{ 94, 204, 88, 255 } : Color{ 72, 178, 68, 255 },
                        Color{ 44, 122, 42, 255 },
                        hover_btn ? Color{ 170, 245, 165, 255 } : Color{ 118, 218, 114, 255 },
                        hover_btn, craftable);
        
        if (hover) {
            std::string ttip;
            if (rec.result_is_tool) {
                int max_dur = 100;
                for (const auto& t : Config::TOOLS) {
                    if (t.type == rec.result_tool_type && t.tier == rec.result_tool_tier) {
                        max_dur = t.durability;
                        break;
                    }
                }
                ttip = build_tool_tooltip(rec.result_tool_type, rec.result_tool_tier, max_dur, max_dur);
            } else {
                ttip = rec.result_name;
                if (rec.result_count > 1) ttip += " (x" + std::to_string(rec.result_count) + ")";
                InventorySlot tmp = { rec.result_is_block ? rec.result_id : (uint8_t)254, rec.result_name, 1 };
                if (!rec.result_is_block) {
                    if (const auto* ainfo = Config::get_armor_info_by_item(rec.result_id)) {
                        ttip += TextFormat("\nDefensa: +%d  |  Durabilidad: %d", ainfo->defense, ainfo->durability);
                    }
                }
                int heal = get_slot_heal_amount(tmp);
                if (heal > 0) {
                    ttip += TextFormat("\nRestaura: +%d Vida", heal);
                }
            }
            ttip += "\nMateriales: ";
            for (size_t j = 0; j < rec.ingredients.size(); j++) {
                if (j > 0) ttip += ", ";
                std::string iname = rec.ingredients[j].is_item ? Config::ITEMS.at(rec.ingredients[j].id).name : Config::BLOCKS.at(rec.ingredients[j].id).name;
                ttip += std::to_string(rec.ingredients[j].count) + " " + iname;
            }
            if (craftable) ttip += "\n[Clic: Craftear x1 | Shift+Clic: Craftear x5]";
            tooltip_text = ttip;
        }

        if (hover_btn && is_l_click && craftable) {
            craft(r_idx, is_shift ? 5 : 1);
        }
    }

    if (max_scroll > 0) {
        int track_x = craft_x + craft_w - 11;
        int track_y = craft_y + 8;
        int track_h = craft_h - 16;
        DrawRectangle(track_x, track_y, 6, track_h, Color{ 20, 24, 34, 220 });
        float thumb_ratio = (float)max_visible / (float)visible_recipes.size();
        int thumb_h = std::max(24, (int)(track_h * thumb_ratio));
        float scroll_t = (float)craft_scroll_offset / (float)max_scroll;
        int thumb_y = track_y + (int)(scroll_t * (float)(track_h - thumb_h));
        DrawRectangle(track_x, thumb_y, 6, thumb_h, Color{ 226, 178, 72, 245 });
    }
}

void UI::draw() {
    tooltip_text = "";

    // 1. Mira en el centro de la pantalla
    if (!is_open && !hide_crosshair) {
        int cx = GetScreenWidth() / 2;
        int cy = GetScreenHeight() / 2;
        DrawRectangle(cx - 1, cy - 6, 2, 12, Fade(WHITE, 0.8f));
        DrawRectangle(cx - 6, cy - 1, 12, 2, Fade(WHITE, 0.8f));
        DrawRectangle(cx - 1, cy - 1, 2, 2, WHITE);
    }
    
    draw_hotbar();
    
    if (!is_open) {
        draw_tool_hud();
    }
    
    if (is_open) {
        if (mode == UI_MODE_CHEST) {
            draw_chest_panel();
        } else if (mode == UI_MODE_FURNACE) {
            draw_furnace_panel();
        } else if (mode == UI_MODE_CRAFTING_TABLE) {
            draw_crafting_table_panel();
        } else {
            draw_inventory_panel();
        }
    }
    
    // Cursor con objeto arrastrado
    if (is_dragging) {
        Vector2 m = GetMousePosition();
        if (dragging_tool) {
            draw_tool_icon(drag_tool.type, drag_tool.tier, (int)m.x - 16, (int)m.y - 16, 32);
        } else if (drag_item.count > 0) {
            if (drag_item.id == 254) {
                for (auto& [iid, itype] : Config::ITEMS) {
                    if (itype.name == drag_item.name) { draw_item_icon(iid, (int)m.x - 16, (int)m.y - 16, 32); break; }
                }
            } else if (drag_item.id == 253) {
                draw_mob_egg_icon(resolve_mob_spawn_id(drag_item), (int)m.x - 16, (int)m.y - 16, 32);
            } else if (drag_item.id != Config::AIR) {
                draw_block_icon(drag_item.id, (int)m.x - 16, (int)m.y - 16, 32);
            }
            DrawText(TextFormat("%d", drag_item.count), (int)m.x + 8, (int)m.y + 4, 12, YELLOW);
        }
    }

    // Tooltip flotante
    if (!tooltip_text.empty() && !is_dragging) {
        Vector2 mpos = GetMousePosition();
        int font_size = 12;
        int line_count = 1;
        int max_line_w = 0;
        std::string cur_line;
        for (char c : tooltip_text) {
            if (c == '\n') {
                max_line_w = std::max(max_line_w, MeasureText(cur_line.c_str(), font_size));
                cur_line.clear();
                line_count++;
            } else {
                cur_line += c;
            }
        }
        max_line_w = std::max(max_line_w, MeasureText(cur_line.c_str(), font_size));
        
        int pad = 8;
        int ttip_w = max_line_w + pad * 2;
        int ttip_h = line_count * 16 + pad * 2;
        
        int tx = (int)mpos.x + 14;
        int ty = (int)mpos.y + 14;
        if (tx + ttip_w > GetScreenWidth() - 10) tx = GetScreenWidth() - ttip_w - 10;
        if (ty + ttip_h > GetScreenHeight() - 10) ty = GetScreenHeight() - ttip_h - 10;
        
        KenneyUI::draw_panel({ (float)tx, (float)ty, (float)ttip_w, (float)ttip_h }, false, Color{ 185, 196, 214, 250 });
        
        int curr_y = ty + pad;
        int line_idx = 0;
        auto pick_line_color = [](const std::string& ln, int idx) -> Color {
            if (idx == 0) return Color{ 255, 232, 135, 255 };
            if (ln.rfind("Daño:", 0) == 0 || ln.rfind("Restaura:", 0) == 0) return Color{ 135, 235, 155, 255 };
            if (ln.rfind("Defensa:", 0) == 0 || ln.rfind("Eficiencia", 0) == 0 || ln.rfind("Luz emitida:", 0) == 0) return Color{ 140, 210, 255, 255 };
            if (ln.rfind("Durabilidad:", 0) == 0) {
                size_t p_open = ln.rfind('(');
                if (p_open != std::string::npos) {
                    int pct = std::atoi(ln.c_str() + p_open + 1);
                    if (pct <= 20) return Color{ 255, 95, 95, 255 };
                    if (pct <= 50) return Color{ 255, 190, 85, 255 };
                }
                return Color{ 140, 230, 175, 255 };
            }
            if (ln.rfind("[Clic:", 0) == 0) return Color{ 170, 200, 240, 255 };
            return Color{ 230, 236, 248, 255 };
        };
        cur_line.clear();
        for (char c : tooltip_text) {
            if (c == '\n') {
                DrawText(cur_line.c_str(), tx + pad, curr_y, font_size, pick_line_color(cur_line, line_idx++));
                cur_line.clear();
                curr_y += 16;
            } else {
                cur_line += c;
            }
        }
        if (!cur_line.empty()) {
            DrawText(cur_line.c_str(), tx + pad, curr_y, font_size, pick_line_color(cur_line, line_idx));
        }
    }
}

void UI::update_and_draw_pickup_toasts(float dt) {
    if (dt > 0.0f) {
        for (size_t i = 0; i < pickup_toasts.size();) {
            pickup_toasts[i].timer -= dt;
            pickup_toasts[i].pop_anim = std::max(0.0f, pickup_toasts[i].pop_anim - dt * 5.0f);
            if (pickup_toasts[i].timer <= 0.0f) {
                pickup_toasts.erase(pickup_toasts.begin() + i);
            } else {
                ++i;
            }
        }
    }
    if (pickup_toasts.empty() || is_open) return;

    int sw = GetScreenWidth();
    int sh = GetScreenHeight();
    int slot_size = 50;
    int spacing = 6;
    int hotbar_w = 10 * slot_size + 9 * spacing;
    int hotbar_right = (sw + hotbar_w) / 2 + 8;

    int toast_h = 26;
    int gap = 6;
    int font_sz = 13;
    int margin_r = 16;

    for (size_t idx = 0; idx < pickup_toasts.size(); ++idx) {
        const auto& t = pickup_toasts[pickup_toasts.size() - 1 - idx];
        float elapsed = t.max_timer - t.timer;
        float slide_u = std::clamp(elapsed / 0.18f, 0.0f, 1.0f);
        float slide_ease = 1.0f - (1.0f - slide_u) * (1.0f - slide_u);
        float fade_u = (t.timer < 0.45f) ? std::clamp(t.timer / 0.45f, 0.0f, 1.0f) : 1.0f;
        float alpha = slide_u * fade_u;

        std::string qty = "+" + std::to_string(t.count) + " ";
        int qty_w = MeasureText(qty.c_str(), font_sz);
        int lbl_w = MeasureText(t.label.c_str(), font_sz);
        int card_w = std::max(132, 34 + qty_w + lbl_w + 14);

        int base_x = sw - margin_r - card_w;
        int slide_off = static_cast<int>((1.0f - slide_ease) * 42.0f);
        int tx = base_x + slide_off;

        int base_y = sh - 22 - toast_h;
        if (base_x < hotbar_right + 12) {
            base_y = (sh - slot_size - 18) - 62 - toast_h;
        }
        int ty = base_y - static_cast<int>(idx) * (toast_h + gap) - static_cast<int>(t.pop_anim * 3.0f);

        KenneyUI::draw_panel({ (float)tx, (float)ty, (float)card_w, (float)toast_h }, false,
                             Color{ 205, 214, 228, static_cast<unsigned char>(242.0f * alpha) });

        if (t.is_tool) {
            draw_tool_icon(t.tool_type, t.tool_tier, tx + 6, ty + 3, 20);
        } else if (t.is_item) {
            draw_item_icon(t.id, tx + 6, ty + 3, 20);
        } else {
            draw_block_icon(t.id, tx + 6, ty + 3, 20);
        }

        Color qty_col = Color{ 255, 220, 95, static_cast<unsigned char>(255.0f * alpha) };
        Color txt_col = Color{ 238, 243, 252, static_cast<unsigned char>(255.0f * alpha) };
        DrawText(qty.c_str(), tx + 32, ty + 6, font_sz, qty_col);
        DrawText(t.label.c_str(), tx + 32 + qty_w, ty + 6, font_sz, txt_col);
    }
}
