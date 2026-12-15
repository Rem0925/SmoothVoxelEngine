#include "ui/KenneyUI.hpp"
#include "core/AudioManager.hpp"
#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace KenneyUI {
namespace {
    struct PixelUIState {
        bool initialized = false;
        bool fonts_ready = false;

        // Multi-tamaño pre-horneado para máxima nitidez pixel art sin pérdida de trazos
        Font font_reg_16{};
        Font font_reg_32{};
        Font font_bold_32{};
        Font font_bold_64{};
    };

    PixelUIState g_ui;

    // Colores base coherentes con PixelArtBasePalette (128 colores)
    constexpr Color COL_INK         = { 14, 18, 28, 255 };   // #0E121C contorno principal
    constexpr Color COL_DROP        = { 10, 14, 22, 165 };   // sombra pixelada bajo paneles
    constexpr Color COL_PANEL_BG    = { 40, 46, 56, 248 };   // pizarra oscura
    constexpr Color COL_PANEL_HI    = { 86, 98, 114, 255 };  // bisel superior/izquierdo
    constexpr Color COL_PANEL_LO    = { 24, 29, 37, 255 };   // bisel inferior/derecho
    constexpr Color COL_WOOD_BG     = { 82, 54, 34, 248 };   // madera cálida
    constexpr Color COL_WOOD_HI     = { 136, 92, 56, 255 };
    constexpr Color COL_WOOD_LO     = { 48, 30, 18, 255 };
    constexpr Color COL_CARD_BG     = { 52, 60, 72, 248 };   // tarjeta interior
    constexpr Color COL_CARD_HI     = { 82, 94, 110, 255 };
    constexpr Color COL_CARD_LO     = { 34, 40, 50, 255 };

    static std::string find_font_path(const char* filename) {
        const std::string p1 = std::string("assets/ui/fonts/") + filename;
        if (FileExists(p1.c_str())) return p1;
        const std::string p2 = std::string("../assets/ui/fonts/") + filename;
        if (FileExists(p2.c_str())) return p2;
        return "";
    }

    static Font load_pixel_font(const std::string& path, int base_size, int filter_mode) {
        if (path.empty()) return Font{};
        std::vector<int> codepoints;
        codepoints.reserve(224);
        for (int cp = 32; cp <= 255; ++cp) {
            codepoints.push_back(cp);
        }
        Font f = LoadFontEx(path.c_str(), base_size, codepoints.data(), (int)codepoints.size());
        if (f.texture.id != 0) {
            SetTextureFilter(f.texture, filter_mode);
        }
        return f;
    }

    static const Font& pick_font(float size, bool bold) {
        if (!g_ui.fonts_ready) {
            static Font def = GetFontDefault();
            return def;
        }
        if (bold) {
            if (size >= 38.0f && g_ui.font_bold_64.texture.id != 0) return g_ui.font_bold_64;
            if (g_ui.font_bold_32.texture.id != 0) return g_ui.font_bold_32;
        } else {
            if (g_ui.font_reg_32.texture.id != 0) return g_ui.font_reg_32;
        }
        if (g_ui.font_reg_32.texture.id != 0) return g_ui.font_reg_32;
        static Font def = GetFontDefault();
        return def;
    }

    static Color mul_tint(Color base, Color tint) {
        return Color{
            (unsigned char)((int)base.r * (int)tint.r / 255),
            (unsigned char)((int)base.g * (int)tint.g / 255),
            (unsigned char)((int)base.b * (int)tint.b / 255),
            (unsigned char)((int)base.a * (int)tint.a / 255)
        };
    }

    static Color scale_rgb(Color c, float k, unsigned char alpha_override = 255) {
        return Color{
            (unsigned char)std::clamp((int)std::round((float)c.r * k), 0, 255),
            (unsigned char)std::clamp((int)std::round((float)c.g * k), 0, 255),
            (unsigned char)std::clamp((int)std::round((float)c.b * k), 0, 255),
            alpha_override
        };
    }

    // Caja con esquinas escalonadas en rejilla pixel art (sin antialiasing)
    static void draw_notched_rect(int x, int y, int w, int h, int cut, Color col) {
        if (w <= 0 || h <= 0) return;
        if (cut <= 0 || w <= cut * 2 || h <= cut * 2) {
            DrawRectangle(x, y, w, h, col);
            return;
        }
        DrawRectangle(x + cut, y, w - cut * 2, h, col);
        DrawRectangle(x, y + cut, cut, h - cut * 2, col);
        DrawRectangle(x + w - cut, y + cut, cut, h - cut * 2, col);
    }

    static void draw_notched_outline(int x, int y, int w, int h, int p, Color col) {
        if (w <= p * 2 || h <= p * 2) {
            DrawRectangle(x, y, w, h, col);
            return;
        }
        // Bordes rectos (sin cubrir las 4 esquinas exteriores p x p)
        DrawRectangle(x + p, y, w - p * 2, p, col);               // Arriba
        DrawRectangle(x + p, y + h - p, w - p * 2, p, col);       // Abajo
        DrawRectangle(x, y + p, p, h - p * 2, col);               // Izquierda
        DrawRectangle(x + w - p, y + p, p, h - p * 2, col);       // Derecha
        // Esquinas interiores escalonadas (efecto pixel-corner auténtico)
        DrawRectangle(x + p, y + p, p, p, col);
        DrawRectangle(x + w - p * 2, y + p, p, p, col);
        DrawRectangle(x + p, y + h - p * 2, p, p, col);
        DrawRectangle(x + w - p * 2, y + h - p * 2, p, p, col);
    }
} // namespace

void init() {
    if (g_ui.initialized) return;
    g_ui.initialized = true;

    const std::string reg_path  = find_font_path("PixelifySans-Regular.ttf");
    const std::string bold_path = find_font_path("PixelifySans-Bold.ttf");

    if (!reg_path.empty()) {
        // Regular 400 a 32px con filtro bilineal preserva los huecos de C/e/a/8 a 11-20px sin perder estética pixel
        g_ui.font_reg_32 = load_pixel_font(reg_path, 32, TEXTURE_FILTER_BILINEAR);
    }
    if (!bold_path.empty()) {
        g_ui.font_bold_32 = load_pixel_font(bold_path, 32, TEXTURE_FILTER_BILINEAR);
        g_ui.font_bold_64 = load_pixel_font(bold_path, 64, TEXTURE_FILTER_POINT);
    } else if (!reg_path.empty()) {
        g_ui.font_bold_32 = load_pixel_font(reg_path, 32, TEXTURE_FILTER_BILINEAR);
        g_ui.font_bold_64 = load_pixel_font(reg_path, 64, TEXTURE_FILTER_POINT);
    }

    g_ui.fonts_ready = (g_ui.font_reg_32.texture.id != 0 || g_ui.font_bold_32.texture.id != 0);
}

void cleanup() {
    if (!g_ui.initialized) return;
    if (g_ui.font_reg_16.texture.id != 0)  { UnloadFont(g_ui.font_reg_16);  g_ui.font_reg_16 = {}; }
    if (g_ui.font_reg_32.texture.id != 0)  { UnloadFont(g_ui.font_reg_32);  g_ui.font_reg_32 = {}; }
    if (g_ui.font_bold_32.texture.id != 0) { UnloadFont(g_ui.font_bold_32); g_ui.font_bold_32 = {}; }
    if (g_ui.font_bold_64.texture.id != 0) { UnloadFont(g_ui.font_bold_64); g_ui.font_bold_64 = {}; }
    g_ui.fonts_ready = false;
    g_ui.initialized = false;
}

bool is_ready() {
    return g_ui.initialized;
}

void draw_text(const char* text, float x, float y, float size, Color color, bool bold) {
    if (!text || text[0] == '\0') return;
    if (!g_ui.fonts_ready) {
        DrawText(text, (int)std::round(x), (int)std::round(y), (int)std::round(size), color);
        return;
    }
    const Font& f = pick_font(size, bold);
    float spacing = (size >= 36.0f) ? 2.0f : 1.0f;
    // Pixelify Sans tiene métricas algo más altas; ajustar levemente para centrar igual que DrawText
    Vector2 pos = { std::floor(x), std::floor(y - size * 0.08f) };
    DrawTextEx(f, text, pos, size, spacing, color);
}

void draw_text_shadow(const char* text, float x, float y, float size, Color color, bool bold, int shadow_px) {
    if (!text || text[0] == '\0') return;
    Color sh = Color{ 10, 14, 22, (unsigned char)std::min(220, (int)color.a) };
    draw_text(text, x + (float)shadow_px, y + (float)shadow_px, size, sh, bold);
    draw_text(text, x, y, size, color, bold);
}

int measure_text(const char* text, float size, bool bold) {
    if (!text || text[0] == '\0') return 0;
    if (!g_ui.fonts_ready) {
        return MeasureText(text, (int)std::round(size));
    }
    const Font& f = pick_font(size, bold);
    float spacing = (size >= 36.0f) ? 2.0f : 1.0f;
    Vector2 sz = MeasureTextEx(f, text, size, spacing);
    return (int)std::ceil(sz.x);
}

void draw_pixel_box(Rectangle dst, Color bg, Color border, Color hi, Color lo, int px, bool drop_shadow) {
    int x = (int)std::round(dst.x);
    int y = (int)std::round(dst.y);
    int w = (int)std::round(dst.width);
    int h = (int)std::round(dst.height);
    int p = std::max(1, px);
    if (w < p * 3 || h < p * 3) {
        DrawRectangle(x, y, w, h, bg);
        return;
    }

    if (drop_shadow) {
        draw_notched_rect(x + p * 2, y + p * 2, w, h, p, COL_DROP);
    }

    // Fondo interior
    draw_notched_rect(x + p, y + p, w - p * 2, h - p * 2, p, bg);

    // Bisel superior e izquierdo (luz)
    if (hi.a > 0) {
        DrawRectangle(x + p * 2, y + p, w - p * 4, p, hi);
        DrawRectangle(x + p, y + p * 2, p, h - p * 4, hi);
    }
    // Bisel inferior y derecho (sombra)
    if (lo.a > 0) {
        DrawRectangle(x + p * 2, y + h - p * 2, w - p * 4, p, lo);
        DrawRectangle(x + w - p * 2, y + p * 2, p, h - p * 4, lo);
    }

    // Contorno pixelado exterior
    draw_notched_outline(x, y, w, h, p, border);
}

void draw_pixel_input(Rectangle dst, bool focused) {
    int x = (int)std::round(dst.x);
    int y = (int)std::round(dst.y);
    int w = (int)std::round(dst.width);
    int h = (int)std::round(dst.height);
    const int p = 2;

    Color bg     = Color{ 20, 24, 34, 255 };
    Color border = focused ? Color{ 82, 206, 130, 255 } : COL_INK;
    Color hi_in  = Color{ 12, 15, 22, 255 };          // sombra interior arriba (hundido)
    Color lo_in  = focused ? Color{ 44, 96, 68, 255 } : Color{ 62, 72, 88, 255 };

    DrawRectangle(x + p, y + p, w - p * 2, h - p * 2, bg);
    DrawRectangle(x + p, y + p, w - p * 2, p, hi_in);
    DrawRectangle(x + p, y + p, p, h - p * 2, hi_in);
    DrawRectangle(x + p, y + h - p * 2, w - p * 2, p, lo_in);
    DrawRectangle(x + w - p * 2, y + p, p, h - p * 2, lo_in);
    draw_notched_outline(x, y, w, h, p, border);
}

void draw_panel(Rectangle dst, bool warm_wood, Color tint) {
    Color bg = warm_wood ? COL_WOOD_BG : COL_PANEL_BG;
    Color hi = warm_wood ? COL_WOOD_HI : COL_PANEL_HI;
    Color lo = warm_wood ? COL_WOOD_LO : COL_PANEL_LO;
    if (tint.a < 255) {
        bg.a = tint.a;
    }
    draw_pixel_box(dst, bg, COL_INK, hi, lo, 2, true);

    // Remaches pixelados sutiles en las 4 esquinas internas del panel principal
    int x = (int)std::round(dst.x);
    int y = (int)std::round(dst.y);
    int w = (int)std::round(dst.width);
    int h = (int)std::round(dst.height);
    if (w >= 96 && h >= 72) {
        Color rivet = warm_wood ? Color{ 166, 122, 76, 200 } : Color{ 104, 118, 136, 180 };
        DrawRectangle(x + 6, y + 6, 2, 2, rivet);
        DrawRectangle(x + w - 8, y + 6, 2, 2, rivet);
        DrawRectangle(x + 6, y + h - 8, 2, 2, rivet);
        DrawRectangle(x + w - 8, y + h - 8, 2, 2, rivet);
    }
}

void draw_panel_light(Rectangle dst, bool warm_wood, Color tint) {
    Color bg = warm_wood ? Color{ 98, 68, 44, 248 } : COL_CARD_BG;
    Color hi = warm_wood ? Color{ 148, 106, 68, 255 } : COL_CARD_HI;
    Color lo = warm_wood ? Color{ 58, 38, 24, 255 } : COL_CARD_LO;
    if (tint.a < 255) bg.a = tint.a;
    draw_pixel_box(dst, bg, COL_INK, hi, lo, 2, false);
}

void draw_banner(Rectangle dst, Color tint) {
    int x = (int)std::round(dst.x);
    int y = (int)std::round(dst.y);
    int w = (int)std::round(dst.width);
    int h = (int)std::round(dst.height);
    const int p = 2;

    // Banda superior de título pixel art con brillo superior y borde oscuro
    Color base = mul_tint(Color{ 186, 198, 212, 255 }, tint);
    // Evitar banners demasiado apagados o demasiado chillones
    base.r = (unsigned char)std::clamp((int)base.r, 34, 185);
    base.g = (unsigned char)std::clamp((int)base.g, 44, 185);
    base.b = (unsigned char)std::clamp((int)base.b, 48, 195);
    base.a = 255;

    Color hi = scale_rgb(base, 1.32f, 255);
    Color lo = scale_rgb(base, 0.62f, 255);

    draw_pixel_box(dst, base, COL_INK, hi, lo, p, false);

    // Línea inferior de profundidad sutil
    if (w > 16 && h > 10) {
        DrawRectangle(x + p * 2, y + h - p * 3, w - p * 4, p, scale_rgb(base, 0.78f, 255));
    }
}

void draw_button(Rectangle dst, bool hovered, bool green_accent, bool disabled, bool danger_accent) {
    int x = (int)std::round(dst.x);
    int y = (int)std::round(dst.y);
    int w = (int)std::round(dst.width);
    int h = (int)std::round(dst.height);
    const int p = 2;
    if (w < 8 || h < 8) return;

    Color bg, hi, lo, lip, border = COL_INK;
    if (disabled) {
        bg  = Color{ 46, 52, 62, 230 };
        hi  = Color{ 62, 70, 82, 230 };
        lo  = Color{ 34, 38, 46, 230 };
        lip = Color{ 28, 32, 40, 230 };
    } else if (danger_accent) {
        bg  = hovered ? Color{ 216, 76, 76, 255 } : Color{ 182, 58, 58, 255 };
        hi  = hovered ? Color{ 246, 134, 134, 255 } : Color{ 222, 102, 102, 255 };
        lo  = hovered ? Color{ 156, 40, 40, 255 } : Color{ 130, 32, 32, 255 };
        lip = Color{ 102, 24, 24, 255 };
    } else if (green_accent) {
        bg  = hovered ? Color{ 50, 184, 100, 255 } : Color{ 38, 152, 82, 255 };
        hi  = hovered ? Color{ 116, 236, 158, 255 } : Color{ 82, 206, 126, 255 };
        lo  = hovered ? Color{ 32, 134, 70, 255 } : Color{ 24, 108, 56, 255 };
        lip = Color{ 18, 82, 42, 255 };
    } else {
        bg  = hovered ? Color{ 80, 118, 156, 255 } : Color{ 68, 78, 92, 255 };
        hi  = hovered ? Color{ 130, 174, 214, 255 } : Color{ 104, 118, 136, 255 };
        lo  = hovered ? Color{ 52, 82, 112, 255 } : Color{ 46, 54, 66, 255 };
        lip = hovered ? Color{ 38, 60, 86, 255 } : Color{ 34, 40, 50, 255 };
    }

    // Sombra pixelada exterior debajo del botón
    if (!disabled) {
        draw_notched_rect(x + p, y + p * 2, w, h, p, Color{ 10, 14, 22, 135 });
    }

    // Cuerpo principal
    draw_notched_rect(x + p, y + p, w - p * 2, h - p * 2, p, bg);

    // Labio 3D inferior estilo botón pixel art
    int lip_h = (h >= 28) ? 4 : 2;
    DrawRectangle(x + p * 2, y + h - p - lip_h, w - p * 4, lip_h, lip);
    // Bisel superior e izquierdo
    DrawRectangle(x + p * 2, y + p, w - p * 4, p, hi);
    DrawRectangle(x + p, y + p * 2, p, h - p * 4 - lip_h + p, hi);
    // Bisel derecho
    DrawRectangle(x + w - p * 2, y + p * 2, p, h - p * 4, lo);

    // Destello pixelado en la esquina superior izquierda cuando está en hover
    if (hovered && !disabled) {
        DrawRectangle(x + p * 2, y + p, p * 2, p, Color{ 244, 250, 255, 220 });
    }

    // Contorno exterior
    draw_notched_outline(x, y, w, h, p, border);
}

void draw_slot(Rectangle dst, bool hovered, bool selected, bool craftable, bool dim) {
    int x = (int)std::round(dst.x);
    int y = (int)std::round(dst.y);
    int w = (int)std::round(dst.width);
    int h = (int)std::round(dst.height);
    const int p = 2;

    Color bg = Color{ 52, 60, 72, 245 };
    Color in_shadow = Color{ 26, 32, 42, 255 };
    Color in_light  = Color{ 84, 96, 112, 255 };
    Color border    = COL_INK;

    if (dim) {
        bg = Color{ 38, 44, 54, 200 };
        in_shadow = Color{ 22, 26, 34, 210 };
        in_light  = Color{ 56, 64, 78, 200 };
    } else if (craftable) {
        bg = Color{ 44, 78, 58, 245 };
        in_shadow = Color{ 26, 52, 36, 255 };
        in_light  = Color{ 82, 152, 108, 255 };
    }

    if (hovered && !dim) {
        bg = craftable ? Color{ 56, 102, 74, 255 } : Color{ 72, 86, 106, 255 };
        in_light = Color{ 134, 178, 224, 255 };
    }

    if (selected) {
        // Slot elevado 3D estilo tecla/pedestal dorado (inspirado en el sprite anterior, en pixel art nítido 2px)
        const int lip_h = (h >= 36) ? 6 : 4;
        int sx = x - 2;
        int sy = y - 2;
        int sw = w + 4;
        int sh = h + 4;

        // Sombra proyectada pixelada debajo del slot elevado sobre la barra
        draw_notched_rect(sx + p, sy + p * 2, sw, sh, p, Color{ 10, 14, 22, 180 });

        // Base / pedestal 3D dorado oscuro en la parte inferior
        draw_notched_rect(sx + p, sy + p, sw - p * 2, sh - p * 2, p, Color{ 196, 130, 22, 255 });
        DrawRectangle(sx + p * 2, sy + sh - p - 2, sw - p * 4, 2, Color{ 138, 86, 12, 255 });

        // Cara superior elevada (por encima del labio 3D de lip_h px)
        int face_h = sh - lip_h;
        Color gold_main  = Color{ 246, 194, 48, 255 };
        Color gold_hi    = Color{ 255, 242, 166, 255 };
        Color gold_lo    = Color{ 212, 148, 26, 255 };
        draw_notched_rect(sx + p, sy + p, sw - p * 2, face_h - p, p, gold_main);

        // Bisel brillante arriba/izquierda y sombra suave abajo/derecha en la cara dorada
        DrawRectangle(sx + p * 2, sy + p, sw - p * 4, p, gold_hi);
        DrawRectangle(sx + p, sy + p * 2, p, face_h - p * 3, gold_hi);
        DrawRectangle(sx + p * 2, sy + face_h - p, sw - p * 4, p, gold_lo);
        DrawRectangle(sx + sw - p * 2, sy + p * 2, p, face_h - p * 3, gold_lo);

        // Destello pixelado en la esquina superior izquierda
        DrawRectangle(sx + p * 2, sy + p, p * 2, p, Color{ 255, 252, 224, 245 });

        // Ventana interior elevada donde va el icono (marco dorado de 4px alrededor)
        int ix = sx + 6;
        int iy = sy + 6;
        int iw = sw - 12;
        int ih = face_h - 10;
        if (iw > 6 && ih > 6) {
            Color inner_bg  = Color{ 76, 86, 102, 255 };
            Color inner_sh  = Color{ 50, 58, 72, 255 };
            Color inner_hi  = Color{ 106, 118, 136, 255 };
            // Borde claro fino alrededor del hueco interior (eco del borde blanco del sprite original)
            DrawRectangleLinesEx({ (float)(ix - 2), (float)(iy - 2), (float)(iw + 4), (float)(ih + 4) }, 2.0f, Color{ 255, 238, 164, 255 });
            DrawRectangle(ix, iy, iw, ih, inner_bg);
            DrawRectangle(ix, iy, iw, 2, inner_sh);
            DrawRectangle(ix, iy, 2, ih, inner_sh);
            DrawRectangle(ix, iy + ih - 2, iw, 2, inner_hi);
            DrawRectangle(ix + iw - 2, iy, 2, ih, inner_hi);
        }

        // Contorno exterior pixelado oscuro (#0E121C)
        draw_notched_outline(sx, sy, sw, sh, p, COL_INK);
        return;
    }

    // Interior hundido estilo inventario pixel art
    DrawRectangle(x + p, y + p, w - p * 2, h - p * 2, bg);
    DrawRectangle(x + p, y + p, w - p * 2, p, in_shadow);
    DrawRectangle(x + p, y + p, p, h - p * 2, in_shadow);
    DrawRectangle(x + p, y + h - p * 2, w - p * 2, p, in_light);
    DrawRectangle(x + w - p * 2, y + p, p, h - p * 2, in_light);

    // Contorno exterior
    DrawRectangleLinesEx({ (float)x, (float)y, (float)w, (float)h }, (float)p, border);

    if (hovered && !dim) {
        DrawRectangleLinesEx({ (float)(x + p), (float)(y + p), (float)(w - p * 2), (float)(h - p * 2) }, 2.0f, Color{ 140, 200, 248, 220 });
    }
}

bool draw_close_button(Rectangle dst, Vector2 mouse, bool is_l_click) {
    bool hov = CheckCollisionPointRec(mouse, dst);
    draw_button(dst, hov, false, false, true);

    // Cruz 'X' pixelada nítida de bloques 2x2
    int cx = (int)std::round(dst.x + dst.width * 0.5f);
    int cy = (int)std::round(dst.y + dst.height * 0.5f) - 1;
    int arm = std::max(3, (int)std::round(std::min(dst.width, dst.height) * 0.18f));
    for (int i = -arm; i <= arm; i += 2) {
        DrawRectangle(cx + i - 1, cy + i + 1, 2, 2, Color{ 70, 16, 16, 220 });
        DrawRectangle(cx - i - 1, cy + i + 1, 2, 2, Color{ 70, 16, 16, 220 });
    }
    for (int i = -arm; i <= arm; i += 2) {
        DrawRectangle(cx + i - 1, cy + i - 1, 2, 2, WHITE);
        DrawRectangle(cx - i - 1, cy + i - 1, 2, 2, WHITE);
    }

    if (hov && is_l_click) {
        AudioManager::get().play(SoundType::UI_CLICK, 0.45f, 0.05f);
        return true;
    }
    return false;
}

void draw_slider(Rectangle track, float norm_t, bool hovered, bool dragging) {
    norm_t = std::clamp(norm_t, 0.0f, 1.0f);
    int x = (int)std::round(track.x);
    int y = (int)std::round(track.y);
    int w = (int)std::round(track.width);
    int h = std::max(10, (int)std::round(track.height));
    const int p = 2;

    // Carril hundido
    DrawRectangle(x + p, y + p, w - p * 2, h - p * 2, Color{ 22, 26, 34, 255 });
    DrawRectangle(x + p, y + p, w - p * 2, p, Color{ 12, 15, 22, 255 });
    DrawRectangleLinesEx({ (float)x, (float)y, (float)w, (float)h }, (float)p, COL_INK);

    // Relleno activo verde esmeralda / azul
    int fill_w = (int)std::round((float)(w - p * 2) * norm_t);
    if (fill_w > 0) {
        Color f_main = dragging ? Color{ 58, 196, 112, 255 } : Color{ 44, 166, 92, 255 };
        Color f_hi   = Color{ 118, 236, 158, 255 };
        DrawRectangle(x + p, y + p, fill_w, h - p * 2, f_main);
        if (h - p * 2 >= 4) {
            DrawRectangle(x + p, y + p, fill_w, 2, f_hi);
        }
    }

    // Perilla pixel art cuadrada con bisel
    int kw = 14;
    int kh = std::max(h + 8, 20);
    int kx = x + (int)std::round((float)w * norm_t) - kw / 2;
    int ky = y + h / 2 - kh / 2;
    Color k_bg = dragging ? Color{ 244, 204, 84, 255 } : (hovered ? Color{ 230, 240, 250, 255 } : Color{ 196, 208, 222, 255 });
    Color k_hi = WHITE;
    Color k_lo = dragging ? Color{ 178, 128, 32, 255 } : Color{ 116, 130, 148, 255 };

    draw_pixel_box({ (float)kx, (float)ky, (float)kw, (float)kh }, k_bg, COL_INK, k_hi, k_lo, 2, false);
}

void draw_progress_bar(Rectangle dst, float pct, int color_style, float alpha) {
    pct = std::clamp(pct, 0.0f, 1.0f);
    unsigned char a = (unsigned char)std::clamp((int)std::round(alpha * 255.0f), 0, 255);
    int x = (int)std::round(dst.x);
    int y = (int)std::round(dst.y);
    int w = (int)std::round(dst.width);
    int h = (int)std::round(dst.height);
    const int p = 2;

    DrawRectangle(x + p, y + p, w - p * 2, h - p * 2, Color{ 20, 24, 32, (unsigned char)(a * 220 / 255) });
    DrawRectangleLinesEx({ (float)x, (float)y, (float)w, (float)h }, (float)p, Color{ 14, 18, 28, a });

    int inner_w = w - p * 2;
    int fill_w = (int)std::round((float)inner_w * pct);
    if (fill_w > 0 && h > p * 2) {
        Color main_c, hi_c;
        if (color_style == 2) {
            main_c = Color{ 222, 66, 66, a };
            hi_c   = Color{ 252, 134, 134, a };
        } else if (color_style == 1) {
            main_c = Color{ 236, 178, 48, a };
            hi_c   = Color{ 255, 226, 124, a };
        } else {
            main_c = Color{ 48, 178, 96, a };
            hi_c   = Color{ 120, 236, 158, a };
        }
        DrawRectangle(x + p, y + p, fill_w, h - p * 2, main_c);
        if (h - p * 2 >= 4) {
            DrawRectangle(x + p, y + p, fill_w, 2, hi_c);
        }
    }
}
} // namespace KenneyUI
