#include "ui/MenuMain.hpp"
#include "ui/MenuManager.hpp"
#include "ui/MenuWorlds.hpp"
#include "ui/MenuTheme.hpp"
#include <raylib.h>
#include <rlgl.h>
#include <filesystem>
#include <cmath>
#include <algorithm>

namespace {

Texture2D pano_tex[6] = {};
bool pano_loaded = false;

bool draw_mc_button(const char* text, int x, int y, int w, int h, bool accent = false) {
    Vector2 mouse = GetMousePosition();
    bool hovered = CheckCollisionPointRec(mouse, { (float)x, (float)y, (float)w, (float)h });

    Color bg = accent
        ? (hovered ? Color{ 44, 145, 62, 232 } : Color{ 32, 118, 48, 225 })
        : (hovered ? Color{ 62, 76, 100, 230 } : Color{ 34, 41, 54, 218 });
    Color border = accent
        ? (hovered ? Color{ 130, 235, 145, 255 } : Color{ 85, 185, 98, 255 })
        : (hovered ? Color{ 165, 190, 230, 255 } : Color{ 82, 98, 125, 240 });

    DrawRectangleRounded({ (float)x + 2, (float)y + 3, (float)w, (float)h }, 0.16f, 6, Fade(BLACK, 0.45f));
    DrawRectangleRounded({ (float)x, (float)y, (float)w, (float)h }, 0.16f, 6, bg);
    DrawRectangleRoundedLines({ (float)x, (float)y, (float)w, (float)h }, 0.16f, 6, border);

    int fs = 20;
    int tw = MeasureText(text, fs);
    int tx = x + (w - tw) / 2;
    int ty = y + (h - fs) / 2;
    DrawText(text, tx + 1, ty + 2, fs, Fade(BLACK, 0.75f));
    DrawText(text, tx, ty, fs, WHITE);

    return hovered && IsMouseButtonPressed(MOUSE_LEFT_BUTTON);
}

void draw_shadowed_centered(const char* text, int cx, int y, int fs, Color col) {
    int tw = MeasureText(text, fs);
    DrawText(text, cx - tw / 2 + 2, y + 2, fs, Fade(BLACK, 0.7f));
    DrawText(text, cx - tw / 2, y, fs, col);
}

} // namespace

void MenuMain::load_panorama() {
    unload_panorama();
    bool all_ok = true;
    for (int i = 0; i < 6; ++i) {
        std::string path = TextFormat("assets/panorama/panorama_%d.png", i);
        if (!std::filesystem::exists(path)) {
            all_ok = false;
            continue;
        }
        pano_tex[i] = LoadTexture(path.c_str());
        if (pano_tex[i].id == 0) {
            all_ok = false;
        } else {
            SetTextureFilter(pano_tex[i], TEXTURE_FILTER_BILINEAR);
            SetTextureWrap(pano_tex[i], TEXTURE_WRAP_CLAMP);
        }
    }
    pano_loaded = all_ok;
}

void MenuMain::unload_panorama() {
    for (int i = 0; i < 6; ++i) {
        if (pano_tex[i].id != 0) {
            UnloadTexture(pano_tex[i]);
            pano_tex[i] = { 0 };
        }
    }
    pano_loaded = false;
}

void MenuMain::draw_panorama_background() {
    int sw = GetScreenWidth();
    int sh = GetScreenHeight();

    if (pano_loaded) {
        float t = static_cast<float>(GetTime());
        float yaw = t * 0.028f;
        float pitch = -0.14f + 0.032f * std::sin(t * 0.075f);

        Camera3D cam = { 0 };
        cam.position = { 0.0f, 0.0f, 0.0f };
        cam.target = {
            std::cos(pitch) * std::sin(yaw),
            std::sin(pitch),
            std::cos(pitch) * std::cos(yaw)
        };
        cam.up = { 0.0f, 1.0f, 0.0f };
        cam.fovy = 82.0f;
        cam.projection = CAMERA_PERSPECTIVE;

        rlSetClipPlanes(0.05, 100.0);
        BeginMode3D(cam);
        rlDisableDepthMask();
        rlDisableDepthTest();
        rlDisableBackfaceCulling();

        const float s = 10.0f;
        const float u0 = 0.001f;
        const float u1 = 0.999f;

        auto draw_face = [&](int idx, Vector3 tl, Vector3 bl, Vector3 br, Vector3 tr) {
            rlSetTexture(pano_tex[idx].id);
            rlBegin(RL_QUADS);
                rlColor4ub(255, 255, 255, 255);
                rlTexCoord2f(u0, u0); rlVertex3f(tl.x, tl.y, tl.z);
                rlTexCoord2f(u0, u1); rlVertex3f(bl.x, bl.y, bl.z);
                rlTexCoord2f(u1, u1); rlVertex3f(br.x, br.y, br.z);
                rlTexCoord2f(u1, u0); rlVertex3f(tr.x, tr.y, tr.z);
            rlEnd();
        };

        // 0: +Z, 1: +X, 2: -Z, 3: -X, 4: +Y, 5: -Y (coincide 1:1 con las 6 camaras de captura)
        draw_face(0, {  s,  s,  s }, {  s, -s,  s }, { -s, -s,  s }, { -s,  s,  s });
        draw_face(1, {  s,  s, -s }, {  s, -s, -s }, {  s, -s,  s }, {  s,  s,  s });
        draw_face(2, { -s,  s, -s }, { -s, -s, -s }, {  s, -s, -s }, {  s,  s, -s });
        draw_face(3, { -s,  s,  s }, { -s, -s,  s }, { -s, -s, -s }, { -s,  s, -s });
        draw_face(4, { -s,  s,  s }, { -s,  s, -s }, {  s,  s, -s }, {  s,  s,  s });
        draw_face(5, { -s, -s, -s }, { -s, -s,  s }, {  s, -s,  s }, {  s, -s, -s });

        rlSetTexture(0);
        rlEnableBackfaceCulling();
        rlEnableDepthTest();
        rlEnableDepthMask();
        EndMode3D();

        // Suave velo para mantener contraste limpio en texto y botones
        DrawRectangleGradientV(0, 0, sw, sh, Fade(Color{ 10, 14, 22, 255 }, 0.14f), Fade(Color{ 10, 14, 22, 255 }, 0.34f));
    } else {
        DrawRectangleGradientV(0, 0, sw, sh, Color{ 24, 52, 92, 255 }, Color{ 76, 128, 178, 255 });
    }
}

void MenuMain::update(MenuManager& manager) {
    (void)manager;
}

void MenuMain::draw(MenuManager& manager) {
    int sw = GetScreenWidth();
    int sh = GetScreenHeight();
    float t = static_cast<float>(GetTime());

    // Titulo flotante estilo Minecraft (extrusion en piedra oscura + letras luminosas, sin caja detrás)
    const char* title = "SMOOTH VOXEL ENGINE";
    int title_fs = std::clamp(sw / 26, 36, 54);
    int title_w = MeasureText(title, title_fs);
    int title_x = (sw - title_w) / 2;
    int title_y = std::max(54, static_cast<int>(sh * 0.16f));

    for (int d = 5; d >= 1; --d) {
        DrawText(title, title_x + d, title_y + d + 2, title_fs, Color{ 22, 24, 30, 235 });
    }
    DrawText(title, title_x, title_y, title_fs, Color{ 242, 244, 248, 255 });

    // Splash animado en amarillo estilo Minecraft
    static const char* SPLASHES[] = {
        "Terreno suave y cuevas 3D!",
        "Agua cartoon y lava emisiva!",
        "100% C++ y GPU Compute!"
    };
    const char* splash = SPLASHES[static_cast<int>(t / 12.0f) % 3];
    float pulse = 1.0f + 0.055f * std::sin(t * 4.5f);
    int splash_fs = std::max(14, static_cast<int>(18.0f * pulse));
    int splash_x = std::min(sw - MeasureText(splash, splash_fs) - 24, title_x + title_w - MeasureText(splash, splash_fs) / 2);
    int splash_y = title_y + title_fs + 10;
    DrawText(splash, splash_x + 2, splash_y + 2, splash_fs, Color{ 38, 32, 0, 220 });
    DrawText(splash, splash_x, splash_y, splash_fs, Color{ 255, 255, 65, 255 });

    draw_shadowed_centered("Edicion C++  |  Semillas Infinitas", sw / 2, splash_y + 28, 15, Color{ 225, 235, 248, 230 });

    // Disposicion clasica Minecraft: boton ancho arriba ("Un Jugador") y dos botones lado a lado abajo ("Opciones..." | "Salir del Juego")
    int total_w = 400;
    int half_gap = 12;
    int half_w = (total_w - half_gap) / 2;
    int btn_h = 46;
    int bx = (sw - total_w) / 2;
    int by = std::max(splash_y + 68, static_cast<int>(sh * 0.48f));

    if (draw_mc_button("Un Jugador", bx, by, total_w, btn_h, true)) {
        MenuWorlds::scan_worlds();
        manager.state = MENU_WORLD_SELECT;
        return;
    }

    int row2_y = by + btn_h + 14;
    if (draw_mc_button("Opciones...", bx, row2_y, half_w, btn_h)) {
        manager.state = MENU_OPTIONS;
        return;
    }
    if (draw_mc_button("Salir del Juego", bx + half_w + half_gap, row2_y, half_w, btn_h)) {
        manager.wants_quit = true;
        return;
    }

    DrawText("SmoothVoxelEngine 1.0 (C++17 / GPU Compute)", 15, sh - 25, 14, BLACK);
    DrawText("SmoothVoxelEngine 1.0 (C++17 / GPU Compute)", 14, sh - 26, 14, Color{ 230, 236, 245, 235 });

    const char* right_txt = "Mundos en worlds/";
    int rtw = MeasureText(right_txt, 14);
    DrawText(right_txt, sw - rtw - 13, sh - 25, 14, BLACK);
    DrawText(right_txt, sw - rtw - 14, sh - 26, 14, Color{ 230, 236, 245, 235 });
}
