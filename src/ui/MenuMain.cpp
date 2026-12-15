#include "ui/MenuMain.hpp"
#include "ui/MenuManager.hpp"
#include "ui/MenuWorlds.hpp"
#include "ui/MenuTheme.hpp"
#include "core/Config.hpp"
#include <raylib.h>
#include <rlgl.h>
#include <cmath>
#include <string>

namespace {

// Panorama de fondo 3D (6 caras del cubemap capturado con cámara del juego)
struct PanoramaState {
    Texture2D faces[6] = {};
    bool loaded = false;
    bool attempted = false;
    float yaw = 0.0f;
};

PanoramaState pano;

// Textos rotativos de aventura (estilo juego real, sin jerga de demo técnica)
const char* SPLASH_TEXTS[] = {
    "¡Explora mundos infinitos!",
    "¡Cuidado al caer la noche!",
    "¡Construye tu refugio!",
    "¡Cuevas profundas y minerales!",
    "¡Bosques, playas y montañas!",
    "¡Sobrevive o crea sin límites!"
};
constexpr int SPLASH_COUNT = sizeof(SPLASH_TEXTS) / sizeof(SPLASH_TEXTS[0]);
int active_splash_idx = -1;

void draw_quad_face(const Texture2D& tex,
                    Vector3 v0, Vector3 v1, Vector3 v2, Vector3 v3) {
    const float u0 = 0.001f;
    const float u1 = 0.999f;
    rlSetTexture(tex.id);
    rlBegin(RL_QUADS);
    rlColor4ub(255, 255, 255, 255);
    rlTexCoord2f(u0, u0); rlVertex3f(v0.x, v0.y, v0.z);
    rlTexCoord2f(u0, u1); rlVertex3f(v1.x, v1.y, v1.z);
    rlTexCoord2f(u1, u1); rlVertex3f(v2.x, v2.y, v2.z);
    rlTexCoord2f(u1, u0); rlVertex3f(v3.x, v3.y, v3.z);
    rlEnd();
    rlSetTexture(0);
}

void draw_pixel_logo(const char* text, int cx, int y, float size) {
    int tw = KenneyUI::measure_text(text, size, true);
    int tx = cx - tw / 2;

    // Extrusión 3D pixelada estilo logo de juego indie/voxel
    for (int depth = 6; depth >= 2; depth -= 2) {
        Color extrude = (depth >= 6) ? Color{ 10, 14, 22, 235 } : Color{ 26, 36, 52, 255 };
        KenneyUI::draw_text(text, (float)(tx + depth), (float)(y + depth), size, extrude, true);
    }
    // Contorno negro nítido de 2px alrededor del título
    const Color ink = Color{ 14, 18, 28, 255 };
    KenneyUI::draw_text(text, (float)(tx - 2), (float)y,       size, ink, true);
    KenneyUI::draw_text(text, (float)(tx + 2), (float)y,       size, ink, true);
    KenneyUI::draw_text(text, (float)tx,       (float)(y - 2), size, ink, true);
    KenneyUI::draw_text(text, (float)tx,       (float)(y + 2), size, ink, true);
    // Cuerpo luminoso
    KenneyUI::draw_text(text, (float)tx, (float)y, size, Color{ 246, 250, 255, 255 }, true);
}

bool draw_menu_button(const char* text, int x, int y, int w, int h, bool primary = false) {
    Vector2 mouse = GetMousePosition();
    Rectangle rect = { (float)x, (float)y, (float)w, (float)h };
    bool hover = CheckCollisionPointRec(mouse, rect);

    Color bg = primary ? MenuTheme::col_btn_active : Color{ 0, 0, 0, 0 };
    Color ln = primary ? MenuTheme::col_btn_active_line : Color{ 0, 0, 0, 0 };
    MenuTheme::draw_button(rect, hover, bg, ln);

    float fs = primary ? 22.0f : 19.0f;
    int tw = KenneyUI::measure_text(text, fs, true);
    int tx = x + (w - tw) / 2;
    int ty = y + (h - (int)fs) / 2 - 1;
    KenneyUI::draw_text_shadow(text, (float)tx, (float)ty, fs, WHITE, true, 2);

    return hover && IsMouseButtonPressed(MOUSE_LEFT_BUTTON);
}

} // namespace

void MenuMain::load_panorama() {
    if (pano.attempted) return;
    pano.attempted = true;

    const char* prefixes[] = { "assets/panorama/", "../assets/panorama/" };
    std::string base_dir;
    for (const char* p : prefixes) {
        if (FileExists((std::string(p) + "panorama_0.png").c_str())) {
            base_dir = p;
            break;
        }
    }
    if (base_dir.empty()) {
        pano.loaded = false;
        return;
    }

    bool all_ok = true;
    for (int i = 0; i < 6; ++i) {
        std::string path = base_dir + "panorama_" + std::to_string(i) + ".png";
        Image img = LoadImage(path.c_str());
        if (img.data == nullptr) {
            all_ok = false;
            break;
        }
        pano.faces[i] = LoadTextureFromImage(img);
        UnloadImage(img);
        // Filtro punto para mantener la nitidez Pixel Art 3D en el panorama del menú
        SetTextureFilter(pano.faces[i], TEXTURE_FILTER_POINT);
        SetTextureWrap(pano.faces[i], TEXTURE_WRAP_CLAMP);
    }

    if (!all_ok) {
        unload_panorama();
        return;
    }
    pano.loaded = true;
}

void MenuMain::unload_panorama() {
    for (int i = 0; i < 6; ++i) {
        if (pano.faces[i].id != 0) {
            UnloadTexture(pano.faces[i]);
            pano.faces[i] = {};
        }
    }
    pano.loaded = false;
    pano.attempted = false;
}

void MenuMain::draw_panorama_background() {
    if (!pano.attempted) load_panorama();
    int sw = GetScreenWidth();
    int sh = GetScreenHeight();

    if (!pano.loaded) {
        DrawRectangleGradientV(0, 0, sw, sh, Color{ 28, 42, 68, 255 }, Color{ 16, 22, 34, 255 });
        return;
    }

    float dt = std::min(GetFrameTime(), 0.05f);
    pano.yaw += dt * 0.055f;
    float pitch = -0.10f + 0.03f * std::sin(pano.yaw * 0.5f);

    Camera3D cam = {};
    cam.position = { 0.0f, 0.0f, 0.0f };
    cam.target = {
        std::sin(pano.yaw) * std::cos(pitch),
        std::sin(pitch),
        std::cos(pano.yaw) * std::cos(pitch)
    };
    cam.up = { 0.0f, 1.0f, 0.0f };
    cam.fovy = 74.0f;
    cam.projection = CAMERA_PERSPECTIVE;

    rlSetClipPlanes(0.05, 100.0);
    BeginMode3D(cam);
    rlDisableBackfaceCulling();
    rlDisableDepthMask();
    rlDisableDepthTest();

    const float s = 10.0f;
    // 0: +Z, 1: +X, 2: -Z, 3: -X, 4: +Y, 5: -Y (coincide 1:1 con las 6 cámaras de captura)
    draw_quad_face(pano.faces[0], {  s,  s,  s }, {  s, -s,  s }, { -s, -s,  s }, { -s,  s,  s });
    draw_quad_face(pano.faces[1], {  s,  s, -s }, {  s, -s, -s }, {  s, -s,  s }, {  s,  s,  s });
    draw_quad_face(pano.faces[2], { -s,  s, -s }, { -s, -s, -s }, {  s, -s, -s }, {  s,  s, -s });
    draw_quad_face(pano.faces[3], { -s,  s,  s }, { -s, -s,  s }, { -s, -s, -s }, { -s,  s, -s });
    draw_quad_face(pano.faces[4], { -s,  s,  s }, { -s,  s, -s }, {  s,  s, -s }, {  s,  s,  s });
    draw_quad_face(pano.faces[5], { -s, -s, -s }, { -s, -s,  s }, {  s, -s,  s }, {  s, -s, -s });

    // Vaciar el batch ANTES de reactivar culling/depth para que la cara inferior (-Y) no sea descartada
    rlDrawRenderBatchActive();
    rlEnableDepthTest();
    rlEnableDepthMask();
    rlEnableBackfaceCulling();
    EndMode3D();

    // Tinte atmosférico suave en bordes superior e inferior para legibilidad del logo y botones
    DrawRectangleGradientV(0, 0, sw, sh / 3, Color{ 10, 14, 24, 120 }, Color{ 10, 14, 24, 0 });
    DrawRectangleGradientV(0, sh * 2 / 3, sw, sh - sh * 2 / 3, Color{ 10, 14, 24, 0 }, Color{ 10, 14, 24, 130 });
}

void MenuMain::update(MenuManager& manager) {
    (void)manager;
}

void MenuMain::draw(MenuManager& manager) {
    if (active_splash_idx < 0) {
        active_splash_idx = Config::rand_int(0, SPLASH_COUNT - 1);
    }

    int sw = GetScreenWidth();
    int sh = GetScreenHeight();
    int cx = sw / 2;

    // Título principal estilo juego voxel pixel art
    const char* title = "SMOOTH VOXEL";
    float title_fs = 62.0f;
    int title_y = std::max(54, sh / 6 - 14);
    draw_pixel_logo(title, cx, title_y, title_fs);

    // Línea decorativa pixelada bajo el título
    int bar_w = 240;
    int bar_y = title_y + 70;
    DrawRectangle(cx - bar_w / 2 - 2, bar_y - 2, bar_w + 4, 8, Color{ 14, 18, 28, 220 });
    DrawRectangle(cx - bar_w / 2,     bar_y,     bar_w,     4, Color{ 78, 198, 118, 255 });
    DrawRectangle(cx - bar_w / 2,     bar_y,     bar_w,     2, Color{ 152, 242, 178, 255 });

    // Splash animado en dorado bajo el logo
    const char* splash = SPLASH_TEXTS[active_splash_idx];
    float pulse = 1.0f + 0.055f * std::sin((float)GetTime() * 4.2f);
    float sp_fs = std::round(18.0f * pulse);
    int sp_w = KenneyUI::measure_text(splash, sp_fs, true);
    int sp_x = cx - sp_w / 2;
    int sp_y = bar_y + 16;
    KenneyUI::draw_text_shadow(splash, (float)sp_x, (float)sp_y, sp_fs, Color{ 255, 222, 86, 255 }, true, 2);

    // Botonera central limpia
    int btn_w = 380;
    int btn_h = 52;
    int bx = cx - btn_w / 2;
    int by = sh / 2 + 12;

    if (draw_menu_button("Un Jugador", bx, by, btn_w, btn_h, true)) {
        MenuWorlds::scan_worlds();
        manager.state = MENU_WORLD_SELECT;
        return;
    }

    int half_gap = 12;
    int half_w = (btn_w - half_gap) / 2;
    int row2_y = by + btn_h + 14;

    if (draw_menu_button("Opciones", bx, row2_y, half_w, 46, false)) {
        manager.state = MENU_OPTIONS;
        return;
    }

    if (draw_menu_button("Salir", bx + half_w + half_gap, row2_y, half_w, 46, false)) {
        manager.wants_quit = true;
        return;
    }

    // Versión discreta en la esquina inferior izquierda (sin textos de demo técnica)
    KenneyUI::draw_text_shadow("v1.0", 16.0f, (float)(sh - 28), 16.0f, Color{ 218, 228, 240, 215 }, false, 2);
}
