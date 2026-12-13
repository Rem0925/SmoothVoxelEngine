#pragma once
#include <raylib.h>
#include <cstdint>
#include <functional>

// Texel splatting con sondas de rejilla, sonda de ojo, capa dinamica y viewmodel.
//
// - Sonda de rejilla: cubemap (color+depth) capturada desde el centro de la
//   celda de 0.75 bloques que contiene la camara. Ancla los texeles al mundo.
// - Sonda de ojo: vista actual a baja resolucion (desoclusiones + cielo + depth).
// - Capa dinamica (`dyn`): mobs, flechas, items tirados, jugador en 3ra persona,
//   astillas y particulas renderizados a la misma rejilla que la sonda de ojo,
//   con oclusion exacta contra `eye.depth` y composicion alfa premultiplicada.
// - Capa de primera persona (`vm`): mano y objeto sostenido a baja resolucion
//   estable (ligada al FOV base) compuesta antes del HUD.
class PixelArtRenderer {
public:
    using DrawProbeFn = std::function<void(const Camera3D&, float)>;
    using DrawFn = std::function<void()>;
    using SanitizeOriginFn = std::function<Vector3(Vector3, Vector3)>;

    bool init(int probe_res);
    void shutdown();
    bool ready() const { return initialized && shader.id != 0 && bg_shader.id != 0; }
    Texture2D palette_texture() const { return palette_lut; }

    // Fuerza que la sonda actual se recapture en el sitio (ediciones, packs, F7).
    void invalidate();

    // Reinicia el estado de sondas sin destruir FBOs (cambio de mundo / respawn).
    void reset();

    void set_sun_dir(Vector3 dir) { sun_dir_world = dir; }

    // Avanza la sonda, captura caras pendientes y actualiza la sonda de ojo.
    int update(const Camera3D& camera, uint64_t edit_serial, size_t chunk_count,
               uint64_t world_tick, float light_signature,
               const DrawProbeFn& draw_probe, Color sky_color = BLACK,
               const SanitizeOriginFn& sanitize_origin = nullptr);

    // Renderiza entidades dinamicas y particulas en el FBO de baja resolucion
    // (llamar DESPUES de update() y ANTES de abrir scene_rt / BeginDrawing()).
    void render_dynamic(const Camera3D& camera, int screen_w, int screen_h,
                        const DrawFn& draw_dynamic);

    // Renderiza la mano y objeto en 1ra persona en su FBO de baja resolucion
    // (llamar ANTES de abrir scene_rt / BeginDrawing()).
    void render_viewmodel(int screen_w, int screen_h, const DrawFn& draw_vm);
    void clear_viewmodel() { vm_valid = false; }

    // Proyecta mundo + sonda de ojo + capa dinamica dentro de BeginMode3D.
    void render(const Camera3D& camera, int screen_w, int screen_h);

    // Dibuja el viewmodel pixelado sobre la pantalla (dentro de BeginDrawing, antes del HUD).
    void draw_viewmodel_overlay(int screen_w, int screen_h);

    // DEBUG: vuelca las 6 caras actuales a PNG (para diagnosticos).
    void debug_dump_faces(const char* prefix);

    // DEBUG: activa/desactiva la sonda de ojo en caliente (F8).
    bool toggle_eye() {
        eye_enabled = !eye_enabled;
        eye_valid = false;
        eye_stale = true;
        eye_ready_mask = 0;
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
    bool eye_active() const { return eye_enabled && eye_valid && eye_ready_mask != 0; }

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
    static constexpr int kMaxCapturesPerFrame = 1;

    bool create_target(FaceTarget& target, int w, int h);
    void destroy_target(FaceTarget& target);
    bool create_palette_lut();
    int compute_pixel_size(int screen_h, float fov_deg) const;
    void capture_face(FaceTarget& target, int face, Vector3 origin,
                      const DrawProbeFn& draw_probe, Color sky_color);

    Vector3 snap_origin(const Vector3& p) const;
    void update_desired_origin(const Camera3D& camera, const SanitizeOriginFn& sanitize_origin);
    uint32_t visible_face_mask(Vector3 origin, const Camera3D& camera, float aspect) const;
    uint32_t eye_frustum_face_mask(const Camera3D& camera, float aspect) const;
    void capture_order(const Camera3D& camera, int out_order[6]) const;

    bool update_eye(const Camera3D& camera, float aspect, const DrawProbeFn& draw_probe,
                    double now, Color sky_color);

    void seed_dyn_depth_from_eye(const Camera3D& camera, int target_w, int target_h);
    void draw_probe_background(const Camera3D& camera, const Matrix& mvp);
    void draw_dynamic_overlay(const Camera3D& camera, int screen_w, int screen_h);
    void draw_splat_set(int set, int probe_kind, const Camera3D& camera, float aspect);
    void draw_eye_splats(const Camera3D& camera, float aspect);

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
    uint64_t last_tick_seen = 0;
    float last_light_sig = -1.0f;
    int idle_face_cursor = 0;
    int idle_tick_counter = 0;
    int light_burst = 0;
    Vector3 sun_dir_world = { 0.557086f, 0.742781f, -0.371391f };

    // Sonda de ojo (cubemap 6 caras a resolucion de sonda centrada en la camara).
    bool eye_enabled = true;
    bool eye_valid = false;
    bool eye_stale = true;
    float blend_duration = 0.20f;
    bool blend_use_speed = true;
    FaceTarget eye_faces[kNumFaces] = {};
    uint8_t eye_ready_mask = 0;
    Vector3 eye_pos = { 0.0f, 0.0f, 0.0f };
    double last_eye_time = -1.0;
    double eye_min_interval = 0.0;
    size_t last_eye_ms_value = 0;

    // Capa dinamica (mobs, items, particulas, jugador en 3ra persona).
    FaceTarget dyn = {};
    int dyn_w = 0;
    int dyn_h = 0;
    int dyn_active_w = 0;
    int dyn_active_h = 0;
    int dyn_px_size = 3;
    bool dyn_valid = false;
    bool dyn_has_world_depth = false;

    // Capa de primera persona (mano y objeto sostenido).
    FaceTarget vm = {};
    int vm_w = 0;
    int vm_h = 0;
    int vm_px_size = 3;
    int last_vm_screen_w = 0;
    int last_vm_screen_h = 0;
    bool vm_valid = false;

    // LUT 3D empaquetada 64x64x64 (512x512) de paleta pixel art curada en OKLab.
    Texture2D palette_lut = { 0 };

    // Shader de splatting (1 cara por draw call: 2 samplers, cero ramificacion).
    Shader shader = { 0 };
    int loc_mvp = -1;
    int loc_origin = -1;
    int loc_face = -1;
    int loc_near = -1;
    int loc_far = -1;
    int loc_res = -1;
    int loc_fade = -1;
    int loc_probe_kind = -1;
    int loc_bayer_scale = -1;
    int loc_sun_dir = -1;
    int loc_color = -1;
    int loc_depth = -1;
    int loc_splat_palette = -1;

    // Pase de fondo de respaldo: rayo por pixel -> cara de la sonda.
    Shader bg_shader = { 0 };
    int loc_bg_inv_vp = -1;
    int loc_bg_cam = -1;
    int loc_bg_res = -1;
    int loc_bg_color[kNumFaces] = { -1, -1, -1, -1, -1, -1 };
    int loc_bg_palette = -1;

    // Shaders internos en memoria: copia de depth (cubemap -> dyn), composicion dyn y vm.
    Shader depth_seed_shader = { 0 };
    int loc_seed_inv_vp = -1;
    int loc_seed_fwd = -1;
    int loc_seed_near = -1;
    int loc_seed_far = -1;
    int loc_seed_res = -1;
    int loc_seed_depth[kNumFaces] = { -1, -1, -1, -1, -1, -1 };

    Shader dyn_shader = { 0 };
    int loc_dyn_color = -1;
    int loc_dyn_depth = -1;
    int loc_dyn_world_depth[kNumFaces] = { -1, -1, -1, -1, -1, -1 };
    int loc_dyn_inv_vp = -1;
    int loc_dyn_fwd = -1;
    int loc_dyn_near = -1;
    int loc_dyn_far = -1;
    int loc_dyn_probe_res = -1;
    int loc_dyn_res = -1;
    int loc_dyn_screen = -1;
    int loc_dyn_pass = -1;
    int loc_dyn_has_world_depth = -1;
    int loc_dyn_palette = -1;
    int loc_dyn_px_size = -1;

    Shader vm_shader = { 0 };
    int loc_vm_color = -1;
    int loc_vm_depth = -1;
    int loc_vm_res = -1;
    int loc_vm_screen = -1;
    int loc_vm_palette = -1;
    int loc_vm_px_size = -1;

    unsigned int vao = 0;

    int last_captured = 0;
    size_t last_capture_ms_value = 0;
};
