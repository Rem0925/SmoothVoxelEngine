#pragma once
#include <raylib.h>
#include <cstdint>
#include <functional>

// Texel splatting con sondas de rejilla y de ojo.
//
// - Sonda de rejilla: cubemap (color+depth) capturada desde el centro de la
//   celda de 1 bloque que contiene la camara. Ancla los texeles al mundo.
// - Doble buffer + crossfade: al cruzar de celda se captura la sonda nueva
//   mientras se sigue mostrando la vieja; al terminar, ambas se mezclan con un
//   patron Bayer 4x4 escalado al tamano de texel durante `blend_duration`.
// - Sonda de ojo: render de la vista actual a baja resolucion desde la camara.
//   Se dibuja despues de los splats con profundidad sesgada para rellenar
//   desoclusiones, objetos cercanos ocluidos desde la sonda y el cielo,
//   manteniendo profundidad valida para mobs, particulas y postprocesado.
class PixelArtRenderer {
public:
    using DrawProbeFn = std::function<void(const Camera3D&)>;

    bool init(int probe_res);
    void shutdown();
    bool ready() const { return initialized && shader.id != 0 && bg_shader.id != 0; }

    // Fuerza que la sonda actual se recapture en el sitio (ediciones, packs, F7).
    void invalidate();

    // Reinicia el estado de sondas sin destruir FBOs (cambio de mundo / respawn).
    void reset();

    // Avanza la sonda, captura caras pendientes y actualiza la sonda de ojo.
    // Devuelve cuantas caras capturo.
    int update(const Camera3D& camera, uint64_t edit_serial, size_t chunk_count,
               const DrawProbeFn& draw_probe, Color sky_color = BLACK);

    // Proyecta la sonda sobre el framebuffer activo (dentro de BeginMode3D).
    void render(const Camera3D& camera, int screen_w, int screen_h);

    // DEBUG: vuelca las 6 caras actuales a PNG (para diagnosticos).
    void debug_dump_faces(const char* prefix);

    // DEBUG: activa/desactiva la sonda de ojo en caliente (F8).
    bool toggle_eye() {
        eye_enabled = !eye_enabled;
        eye_valid = false;
        eye_stale = true;
        return eye_enabled;
    }
    bool eye_enabled_now() const { return eye_enabled; }

    Vector3 probe_origin_vec() const { return cur_origin; }
    int probe_resolution() const { return res; }
    int last_capture_count() const { return last_captured; }
    size_t last_capture_ms() const { return last_capture_ms_value; }
    size_t last_eye_ms() const { return last_eye_ms_value; }
    float blend_progress() const { return fade_t; }
    int phase_id() const { return static_cast<int>(phase); }
    bool eye_active() const { return eye_enabled && eye_valid; }

private:
    struct FaceTarget {
        unsigned int fbo = 0;
        Texture2D color = { 0 };
        Texture2D depth = { 0 };
    };

    enum Phase {
        PhaseIdle = 0,
        PhaseCapturing = 1,
        PhaseBlending = 2
    };

    static constexpr int kNumFaces = 6;
    static constexpr int kMaxCapturesPerFrame = 2;

    bool create_target(FaceTarget& target, int w, int h);
    void destroy_target(FaceTarget& target);
    void capture_face(FaceTarget& target, int face, Vector3 origin,
                      const DrawProbeFn& draw_probe, Color sky_color);

    Vector3 snap_origin(const Vector3& p) const;
    void update_desired_origin(const Camera3D& camera);
    uint32_t visible_face_mask(Vector3 origin, const Camera3D& camera, float aspect) const;
    void capture_order(const Camera3D& camera, int out_order[6]) const;

    bool update_eye(const Camera3D& camera, const DrawProbeFn& draw_probe,
                    double now, Color sky_color);

    void draw_probe_background(const Camera3D& camera, const Matrix& mvp);
    void draw_eye_background(int screen_w, int screen_h, float far_clip);
    void draw_splat_set(int set, int probe_kind, const Camera3D& camera, float aspect);

    bool initialized = false;
    int res = 0;

    FaceTarget sets[2][kNumFaces] = {};
    Vector3 set_face_origin[2][kNumFaces] = {};
    uint8_t set_ready[2] = { 0, 0 };
    int cur_set = 0;
    int prev_set = 1;
    Vector3 cur_origin = { 0.0f, 0.0f, 0.0f };
    Vector3 prev_origin = { 0.0f, 0.0f, 0.0f };

    Phase phase = PhaseIdle;
    int next_set = 1;
    Vector3 next_origin = { 0.0f, 0.0f, 0.0f };
    uint8_t capture_pending = 0;
    uint8_t refresh_pending = 0;
    float fade_t = 1.0f;
    float smoothed_speed = 0.0f;
    Vector3 last_cam_pos = { 0.0f, 0.0f, 0.0f };
    bool last_cam_valid = false;
    double last_update_time = -1.0;

    // Celda deseada (con histeresis independiente por eje).
    bool cell_valid = false;
    int cell_x = 0;
    int cell_y = 0;
    int cell_z = 0;
    Vector3 desired_origin = { 0.0f, 0.0f, 0.0f };

    // Estado del mundo (ediciones / carga de chunks).
    uint64_t known_edit_serial = 0;
    size_t known_chunk_count = 0;
    bool world_state_valid = false;
    bool captured_once = false;
    double recapture_at = 0.0;

    // Sonda de ojo (vista actual a baja resolucion).
    bool eye_enabled = true;
    bool eye_valid = false;
    bool eye_stale = true;
    float blend_duration = 0.5f;
    bool blend_use_speed = true;
    FaceTarget eye = {};
    int eye_w = 0;
    int eye_h = 0;
    int last_eye_screen_w = 0;
    int last_eye_screen_h = 0;
    Vector3 eye_pos = { 0.0f, 0.0f, 0.0f };
    Vector3 eye_fwd = { 0.0f, 0.0f, 1.0f };
    Vector3 eye_up = { 0.0f, 1.0f, 0.0f };
    float eye_fovy = 90.0f;
    double last_eye_time = -1.0;
    double eye_min_interval = 0.0;
    size_t last_eye_ms_value = 0;

    // Shader de splatting (1 cara por draw call: 2 samplers, cero ramificacion).
    Shader shader = { 0 };
    int loc_mvp = -1;
    int loc_origin = -1;
    int loc_face = -1;
    int loc_near = -1;
    int loc_far = -1;
    int loc_res = -1;
    int loc_expansion = -1;
    int loc_fade = -1;
    int loc_probe_kind = -1;
    int loc_bayer_scale = -1;
    int loc_color = -1;
    int loc_depth = -1;

    // Pase de fondo de respaldo: rayo por pixel -> cara de la sonda.
    Shader bg_shader = { 0 };
    int loc_bg_inv_vp = -1;
    int loc_bg_cam = -1;
    int loc_bg_res = -1;
    int loc_bg_color[kNumFaces] = { -1, -1, -1, -1, -1, -1 };

    // Pase de sonda de ojo: color + depth sesgado -> pantalla.
    Shader eye_shader = { 0 };
    int loc_eye_tex = -1;
    int loc_eye_depth = -1;
    int loc_eye_res = -1;
    int loc_eye_screen = -1;
    int loc_eye_near = -1;
    int loc_eye_far = -1;

    unsigned int vao = 0;

    int last_captured = 0;
    size_t last_capture_ms_value = 0;
};
