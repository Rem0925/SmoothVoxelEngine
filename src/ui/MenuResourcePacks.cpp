#include "ui/MenuResourcePacks.hpp"
#include "ui/MenuManager.hpp"
#include "ui/MenuTheme.hpp"
#include "ui/KenneyUI.hpp"
#include "core/AudioManager.hpp"
#include <raylib.h>
#include <filesystem>
#include <string>
#include <vector>
#include <fstream>
#include <iostream>
#include <algorithm>
#include "core/json.hpp"

namespace fs = std::filesystem;
using json = nlohmann::json;

struct PackInfo {
    std::string dir_name;
    std::string display_name;
    std::string description;
    std::string path;
    Texture2D icon = { 0 };
    bool selected = false;
};

namespace {

const std::string PACKS_DIR = "resourcepacks";
const std::string SELECTED_FILE = "resourcepacks/selected.txt";
std::vector<PackInfo> packs;
int scroll_offset = 0;
bool initialized = false;

std::string strip_minecraft_formatting(const std::string& text) {
    std::string result;
    result.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i) {
        if ((unsigned char)text[i] == 0xC2 && i + 1 < text.size() && (unsigned char)text[i + 1] == 0xA7) {
            i += 2;
            continue;
        }
        result += text[i];
    }
    return result;
}

std::string read_pack_mcmeta(const std::string& pack_path, std::string& description) {
    std::string mcmeta_path = pack_path + "/pack.mcmeta";
    std::ifstream f(mcmeta_path);
    if (!f.is_open()) return "";

    try {
        json j;
        f >> j;
        if (j.contains("pack")) {
            if (j["pack"].contains("description")) {
                auto& desc = j["pack"]["description"];
                if (desc.is_string()) description = desc.get<std::string>();
                else if (desc.is_array() && !desc.empty()) {
                    for (auto& part : desc) {
                        if (part.is_string()) description += part.get<std::string>();
                    }
                }
            }
        }
    } catch (...) {}

    description = strip_minecraft_formatting(description);
    std::string name = fs::path(pack_path).filename().string();
    return name;
}

void load_selected() {
    std::ifstream f(SELECTED_FILE);
    if (!f.is_open()) return;

    std::string selected_name;
    if (std::getline(f, selected_name)) {
        for (auto& p : packs) {
            p.selected = (p.dir_name == selected_name);
        }
    }
}

void save_selected() {
    for (auto& p : packs) {
        if (p.selected) {
            std::ofstream f(SELECTED_FILE);
            if (f.is_open()) f << p.dir_name;
            return;
        }
    }
    fs::remove(SELECTED_FILE);
}

bool draw_button_at(const char* text, int x, int y, int w, int h, bool active = false, int font_size = 16) {
    Vector2 mouse = GetMousePosition();
    Rectangle rect = { (float)x, (float)y, (float)w, (float)h };
    bool hovered = CheckCollisionPointRec(mouse, rect);

    KenneyUI::draw_button(rect, hovered, active, false);

    int tw = MeasureText(text, font_size);
    int tx = x + (w - tw) / 2;
    int ty = y + (h - font_size) / 2 - 1;
    DrawText(text, tx + 1, ty + 2, font_size, Fade(BLACK, 0.72f));
    DrawText(text, tx, ty, font_size, WHITE);

    if (hovered && IsMouseButtonPressed(MOUSE_LEFT_BUTTON)) {
        AudioManager::get().play(SoundType::UI_CLICK, 0.45f, 0.05f);
        return true;
    }
    return false;
}

} // namespace

void MenuResourcePacks::save_selection() {
    save_selected();
}

std::string MenuResourcePacks::get_active_pack_path() {
    for (auto& p : packs) {
        if (p.selected) return p.path;
    }
    return "";
}

void MenuResourcePacks::scan_packs() {
    packs.clear();

    fs::create_directories(PACKS_DIR);

    for (auto& entry : fs::directory_iterator(PACKS_DIR)) {
        if (!entry.is_directory()) continue;

        std::string mcmeta = entry.path().string() + "/pack.mcmeta";
        if (!fs::exists(mcmeta)) continue;

        PackInfo info;
        info.path = entry.path().string();
        info.dir_name = entry.path().filename().string();

        std::string desc;
        info.display_name = read_pack_mcmeta(info.path, desc);
        info.description = desc;

        std::string icon_path = info.path + "/pack.png";
        if (fs::exists(icon_path)) {
            info.icon = LoadTexture(icon_path.c_str());
            SetTextureFilter(info.icon, TEXTURE_FILTER_POINT);
        }

        packs.push_back(info);
    }

    load_selected();
    initialized = true;

    std::cout << "[ResourcePacks] Found " << packs.size() << " pack(s)" << std::endl;
}

void MenuResourcePacks::update() {
}

void MenuResourcePacks::draw(MenuManager& manager) {
    if (!initialized) scan_packs();

    int sw = GetScreenWidth();
    int sh = GetScreenHeight();

    MenuTheme::draw_overlay(sw, sh);

    int panel_w = 520;
    int panel_h = 430;
    int px = (sw - panel_w) / 2;
    int py = (sh - panel_h) / 2;

    MenuTheme::draw_panel(px, py, panel_w, panel_h);

    const char* title = "Paquetes de Recursos";
    int title_w = MeasureText(title, 26);
    DrawText(title, px + (panel_w - title_w) / 2 + 1, py + 20, 26, Fade(BLACK, 0.65f));
    DrawText(title, px + (panel_w - title_w) / 2, py + 18, 26, MenuTheme::col_title);

    if (packs.empty()) {
        int box_x = px + 28;
        int box_y = py + 76;
        int box_w = panel_w - 56;
        int box_h = panel_h - 148;
        KenneyUI::draw_panel_light({ (float)box_x, (float)box_y, (float)box_w, (float)box_h }, false, Color{ 168, 182, 202, 240 });

        const char* empty_msg = "No se encontraron paquetes en 'resourcepacks/'";
        int msg_w = MeasureText(empty_msg, 16);
        DrawText(empty_msg, px + (panel_w - msg_w) / 2, py + 145, 16, WHITE);

        const char* hint = "Coloca una carpeta con pack.mcmeta dentro de resourcepacks/";
        int hint_w = MeasureText(hint, 13);
        DrawText(hint, px + (panel_w - hint_w) / 2, py + 178, 13, MenuTheme::col_desc);
    } else {
        int list_x = px + 18;
        int list_y = py + 60;
        int list_w = panel_w - 36;
        int list_h = panel_h - 122;
        int item_h = 74;
        int icon_size = 48;
        int icon_pad = 12;

        BeginScissorMode(list_x, list_y, list_w, list_h);
        for (int i = 0; i < (int)packs.size(); ++i) {
            int iy = list_y + i * (item_h + 8) - scroll_offset;
            if (iy + item_h < list_y || iy > list_y + list_h) continue;

            auto& p = packs[i];
            Vector2 mouse = GetMousePosition();
            bool hovered = CheckCollisionPointRec(mouse, { (float)list_x, (float)iy, (float)list_w, (float)item_h });
            Color card_tint = p.selected
                ? Color{ 195, 232, 200, 250 }
                : (hovered ? Color{ 198, 214, 236, 250 } : Color{ 160, 174, 194, 244 });
            KenneyUI::draw_panel_light({ (float)list_x, (float)iy, (float)list_w, (float)item_h }, false, card_tint);

            int ix = list_x + icon_pad;
            int iy_icon = iy + (item_h - icon_size) / 2;
            KenneyUI::draw_slot({ (float)(ix - 3), (float)(iy_icon - 3), (float)(icon_size + 6), (float)(icon_size + 6) }, hovered, p.selected, false, false);
            if (p.icon.id != 0) {
                DrawTexturePro(p.icon,
                    { 0, 0, (float)p.icon.width, (float)p.icon.height },
                    { (float)ix, (float)iy_icon, (float)icon_size, (float)icon_size },
                    { 0, 0 }, 0.0f, WHITE);
            } else {
                DrawText("?", ix + icon_size / 2 - 5, iy_icon + icon_size / 2 - 9, 18, MenuTheme::col_desc);
            }

            int btn_w = 92;
            int btn_h = 34;
            int btn_x_pack = list_x + list_w - btn_w - 12;
            int text_x = ix + icon_size + 14;
            int max_text_w = btn_x_pack - text_x - 10;

            DrawText(p.display_name.c_str(), text_x + 1, iy + 14, 17, Fade(BLACK, 0.65f));
            DrawText(p.display_name.c_str(), text_x, iy + 13, 17, WHITE);

            if (!p.description.empty()) {
                std::string desc_fit = p.description;
                while (desc_fit.size() > 3 && MeasureText(desc_fit.c_str(), 12) > max_text_w) {
                    desc_fit.pop_back();
                }
                if (desc_fit.size() < p.description.size() && desc_fit.size() > 3) {
                    desc_fit.replace(desc_fit.size() - 3, 3, "...");
                }
                DrawText(desc_fit.c_str(), text_x, iy + 38, 12, Color{ 230, 238, 248, 235 });
            }

            const char* btn_text = p.selected ? "Activo" : "Activar";
            bool btn_clicked = draw_button_at(btn_text, btn_x_pack, iy + (item_h - btn_h) / 2, btn_w, btn_h, p.selected, 15);
            if (btn_clicked) {
                if (p.selected) {
                    p.selected = false;
                } else {
                    for (auto& pack : packs) pack.selected = false;
                    p.selected = true;
                }
                save_selected();
            }
        }
        EndScissorMode();

        int total_h = (int)packs.size() * (item_h + 8);
        if (list_h < total_h) {
            int bar_h = std::max(24, (int)((float)list_h / total_h * list_h));
            int max_scroll = std::max(1, total_h - list_h);
            int bar_y = list_y + (int)((float)scroll_offset / max_scroll * (list_h - bar_h));
            DrawRectangleRounded({ (float)(px + panel_w - 14), (float)list_y, 6.0f, (float)list_h }, 0.5f, 4, Fade(BLACK, 0.28f));
            DrawRectangleRounded({ (float)(px + panel_w - 14), (float)bar_y, 6.0f, (float)bar_h }, 0.5f, 4, Color{ 165, 190, 222, 220 });
        }
    }

    float wheel = GetMouseWheelMove();
    if (wheel != 0.0f && !packs.empty()) {
        int total_h = (int)packs.size() * 82;
        int list_h = panel_h - 122;
        scroll_offset -= (int)(wheel * 30);
        scroll_offset = std::clamp(scroll_offset, 0, std::max(0, total_h - list_h));
    }

    int btn_x = px + (panel_w - 200) / 2;
    int btn_y = py + panel_h - 52;
    if (draw_button_at("Volver", btn_x, btn_y, 200, 38, false, 18)) {
        save_selected();
        manager.go_back();
    }
}
