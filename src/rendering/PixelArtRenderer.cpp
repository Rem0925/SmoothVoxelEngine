#include "rendering/PixelArtRenderer.hpp"
#include "core/Config.hpp"

#include <raylib.h>
#include <raymath.h>
#include <rlgl.h>
#if defined(_WIN32)
    #if !defined(APIENTRY)
        #define APIENTRY __stdcall
    #endif
    #if !defined(WINGDIAPI)
        #define WINGDIAPI __declspec(dllimport)
    #endif
#endif
#include <GL/gl.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace {
// Orden de caras GL: +X, -X, +Y, -Y, +Z, -Z
const Vector3 kFaceDir[6] = {
    {  1.0f,  0.0f,  0.0f },
    { -1.0f,  0.0f,  0.0f },
    {  0.0f,  1.0f,  0.0f },
    {  0.0f, -1.0f,  0.0f },
    {  0.0f,  0.0f,  1.0f },
    {  0.0f,  0.0f, -1.0f }
};

const Vector3 kFaceUp[6] = {
    { 0.0f, -1.0f,  0.0f },
    { 0.0f, -1.0f,  0.0f },
    { 0.0f,  0.0f,  1.0f },
    { 0.0f,  0.0f, -1.0f },
    { 0.0f, -1.0f,  0.0f },
    { 0.0f, -1.0f,  0.0f }
};

constexpr float kProbeNear = 0.05f;
constexpr float kProbeFov = 90.0f;
// Expansion de los quads de fondo detras de siluetas (en texeles por lado).
constexpr float kExpansion = 0.5f;
constexpr float kEditSettleDelay = 0.14f;   // respuesta agil tras minar/colocar
constexpr float kChunkSettleDelay = 0.45f;  // esperar a que suban los chunks nuevos

constexpr float kGridStep = 1.0f;
constexpr float kTeleportSnapDist = 4.0f;   // salto brusco -> recaptura directa sin crossfade
constexpr double kEyeIdleRefresh = 0.25;    // refresco lento estando quieto (sol/nubes/agua)
} // namespace

bool PixelArtRenderer::init(int probe_res) {
    if (initialized) return true;
    res = std::max(32, probe_res);
    eye_enabled = true;

    for (int s = 0; s < 2; ++s) {
        for (int i = 0; i < kNumFaces; ++i) {
            if (!create_target(sets[s][i], res, res)) {
                shutdown();
                return false;
            }
        }
    }

    shader = LoadShader("assets/shaders/pixelart_splat.vs", "assets/shaders/pixelart_splat.fs");
    if (shader.id == 0) {
        TraceLog(LOG_WARNING, "PIXELART: no se pudo cargar el shader de splatting");
        shutdown();
        return false;
    }

    bg_shader = LoadShader("assets/shaders/pixelart_bg.vs", "assets/shaders/pixelart_bg.fs");
    if (bg_shader.id == 0) {
        TraceLog(LOG_WARNING, "PIXELART: no se pudo cargar el shader de fondo");
        shutdown();
        return false;
    }

    eye_shader = LoadShader("assets/shaders/pixelart_bg.vs", "assets/shaders/pixelart_eye.fs");
    if (eye_shader.id == 0) {
        TraceLog(LOG_WARNING, "PIXELART: sonda de ojo no disponible; se usara el fondo de la sonda");
        eye_enabled = false;
    }

    loc_mvp = GetShaderLocation(shader, "mvp");
    loc_origin = GetShaderLocation(shader, "faceOrigin");
    loc_face = GetShaderLocation(shader, "drawFace");
    loc_near = GetShaderLocation(shader, "probeNear");
    loc_far = GetShaderLocation(shader, "probeFar");
    loc_res = GetShaderLocation(shader, "probeRes");
    loc_expansion = GetShaderLocation(shader, "expansion");
    loc_fade = GetShaderLocation(shader, "fadeT");
    loc_probe_kind = GetShaderLocation(shader, "probeKind");
    loc_bayer_scale = GetShaderLocation(shader, "bayerScale");
    loc_color = GetShaderLocation(shader, "colorTex");
    loc_depth = GetShaderLocation(shader, "depthTex");

    loc_bg_inv_vp = GetShaderLocation(bg_shader, "invViewProj");
    loc_bg_cam = GetShaderLocation(bg_shader, "cameraPos");
    loc_bg_res = GetShaderLocation(bg_shader, "probeRes");
    for (int i = 0; i < kNumFaces; ++i) {
        char name[32];
        std::snprintf(name, sizeof(name), "colorTex%d", i);
        loc_bg_color[i] = GetShaderLocation(bg_shader, name);
    }

    if (eye_shader.id != 0) {
        loc_eye_tex = GetShaderLocation(eye_shader, "eyeTex");
        loc_eye_depth = GetShaderLocation(eye_shader, "eyeDepthTex");
        loc_eye_res = GetShaderLocation(eye_shader, "eyeRes");
        loc_eye_screen = GetShaderLocation(eye_shader, "screenRes");
        loc_eye_near = GetShaderLocation(eye_shader, "probeNear");
        loc_eye_far = GetShaderLocation(eye_shader, "probeFar");
    }

    const char* eye_env = std::getenv("SVE_PIXELART_EYE");
    if (eye_env && eye_env[0] == '0') eye_enabled = false;
    const char* eye_hz = std::getenv("SVE_PIXELART_EYE_HZ");
    if (eye_hz && eye_hz[0] != '\0') {
        double hz = std::atof(eye_hz);
        if (hz > 1.0) eye_min_interval = 1.0 / hz;
    }
    const char* blend_env = std::getenv("SVE_PIXELART_BLEND");
    if (blend_env && blend_env[0] != '\0') {
        float seconds = static_cast<float>(std::atof(blend_env));
        if (seconds > 0.01f) blend_duration = seconds;
    }
    const char* blend_speed_env = std::getenv("SVE_PIXELART_BLEND_SPEED");
    if (blend_speed_env && blend_speed_env[0] == '0') blend_use_speed = false;

    vao = rlLoadVertexArray();
    if (vao == 0) {
        TraceLog(LOG_WARNING, "PIXELART: no se pudo crear el VAO vacio");
        shutdown();
        return false;
    }
    rlEnableVertexArray(vao);
    rlDisableVertexArray();

    initialized = true;
    reset();
    TraceLog(LOG_INFO, "PIXELART: sondas %dx%d por cara listas (ojo %s)", res, res,
             eye_enabled ? "on" : "off");
    return true;
}

bool PixelArtRenderer::create_target(FaceTarget& target, int w, int h) {
    unsigned int fbo = rlLoadFramebuffer();
    if (fbo == 0) return false;

    rlEnableFramebuffer(fbo);
    unsigned int color_id = rlLoadTexture(nullptr, w, h, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8, 1);
    unsigned int depth_id = rlLoadTextureDepth(w, h, false);
    rlFramebufferAttach(fbo, color_id, RL_ATTACHMENT_COLOR_CHANNEL0, RL_ATTACHMENT_TEXTURE2D, 0);
    rlFramebufferAttach(fbo, depth_id, RL_ATTACHMENT_DEPTH, RL_ATTACHMENT_TEXTURE2D, 0);
    bool ok = rlFramebufferComplete(fbo);
    rlDisableFramebuffer();

    if (!ok || color_id == 0 || depth_id == 0) {
        rlUnloadFramebuffer(fbo);
        if (color_id != 0) rlUnloadTexture(color_id);
        if (depth_id != 0) rlUnloadTexture(depth_id);
        return false;
    }

    target.fbo = fbo;
    target.color.id = color_id;
    target.color.width = w;
    target.color.height = h;
    target.color.mipmaps = 1;
    target.color.format = PIXELFORMAT_UNCOMPRESSED_R8G8B8A8;
    target.depth.id = depth_id;
    target.depth.width = w;
    target.depth.height = h;
    target.depth.mipmaps = 1;
    target.depth.format = 19;

    SetTextureFilter(target.color, TEXTURE_FILTER_POINT);
    SetTextureWrap(target.color, TEXTURE_WRAP_CLAMP);
    SetTextureFilter(target.depth, TEXTURE_FILTER_POINT);
    SetTextureWrap(target.depth, TEXTURE_WRAP_CLAMP);
    return true;
}

void PixelArtRenderer::destroy_target(FaceTarget& target) {
    if (target.fbo != 0) rlUnloadFramebuffer(target.fbo);
    if (target.color.id != 0) rlUnloadTexture(target.color.id);
    if (target.depth.id != 0) rlUnloadTexture(target.depth.id);
    target = {};
}

void PixelArtRenderer::shutdown() {
    if (vao != 0) {
        rlUnloadVertexArray(vao);
        vao = 0;
    }
    if (shader.id != 0) {
        UnloadShader(shader);
        shader = { 0 };
    }
    if (bg_shader.id != 0) {
        UnloadShader(bg_shader);
        bg_shader = { 0 };
    }
    if (eye_shader.id != 0) {
        UnloadShader(eye_shader);
        eye_shader = { 0 };
    }
    for (int s = 0; s < 2; ++s) {
        for (int i = 0; i < kNumFaces; ++i) destroy_target(sets[s][i]);
    }
    destroy_target(eye);
    eye_w = eye_h = 0;
    last_eye_screen_w = last_eye_screen_h = 0;
    initialized = false;
    reset();
}

void PixelArtRenderer::reset() {
    cur_set = 0;
    prev_set = 1;
    set_ready[0] = set_ready[1] = 0;
    phase = PhaseIdle;
    fade_t = 1.0f;
    capture_pending = 0;
    refresh_pending = 0;
    cell_valid = false;
    captured_once = false;
    world_state_valid = false;
    last_cam_valid = false;
    last_update_time = -1.0;
    smoothed_speed = 0.0f;
    recapture_at = 0.0;
    eye_valid = false;
    eye_stale = true;
    last_eye_time = -1.0;
    last_eye_ms_value = 0;
}

void PixelArtRenderer::invalidate() {
    refresh_pending = 0x3F;
    eye_stale = true;
}

Vector3 PixelArtRenderer::snap_origin(const Vector3& p) const {
    return { std::floor(p.x) + 0.5f, std::floor(p.y) + 0.5f, std::floor(p.z) + 0.5f };
}

void PixelArtRenderer::update_desired_origin(const Camera3D& camera) {
    const Vector3 p = camera.position;
    const int cx = static_cast<int>(std::floor(p.x));
    const int cy = static_cast<int>(std::floor(p.y));
    const int cz = static_cast<int>(std::floor(p.z));

    if (!cell_valid) {
        cell_x = cx;
        cell_y = cy;
        cell_z = cz;
        desired_origin = { cx + 0.5f, cy + 0.5f, cz + 0.5f };
        cell_valid = true;
        return;
    }

    // Histeresis independiente por eje relativa a los limites de la celda actual:
    // evita que el view bobbing en Y congele los cambios de celda en X o Z.
    constexpr float kMargin = 0.08f;
    bool changed = false;
    if (p.x < static_cast<float>(cell_x) - kMargin || p.x > static_cast<float>(cell_x) + 1.0f + kMargin) {
        cell_x = cx;
        changed = true;
    }
    if (p.y < static_cast<float>(cell_y) - kMargin || p.y > static_cast<float>(cell_y) + 1.0f + kMargin) {
        cell_y = cy;
        changed = true;
    }
    if (p.z < static_cast<float>(cell_z) - kMargin || p.z > static_cast<float>(cell_z) + 1.0f + kMargin) {
        cell_z = cz;
        changed = true;
    }

    if (changed) {
        desired_origin = { cell_x + 0.5f, cell_y + 0.5f, cell_z + 0.5f };
    }
}

uint32_t PixelArtRenderer::visible_face_mask(Vector3 origin, const Camera3D& camera, float aspect) const {
    const Vector3 fwd = Vector3Normalize(Vector3Subtract(camera.target, camera.position));
    const float tan_half_y = std::tan(camera.fovy * 0.5f * DEG2RAD);
    const float tan_half_x = tan_half_y * std::max(aspect, 0.25f);
    // Semiancho angular del frustum (esquina) + semiancho de cara cubica (54.74 deg + margen)
    const float cam_half_angle = std::atan(std::sqrt(tan_half_x * tan_half_x + tan_half_y * tan_half_y));
    constexpr float kFaceHalfAngle = 56.0f * DEG2RAD;
    const float min_cos = std::cos(std::min(PI, cam_half_angle + kFaceHalfAngle));

    const Vector3 origin_from_cam = Vector3Subtract(origin, camera.position);
    const float origin_in_front = Vector3DotProduct(origin_from_cam, fwd);

    uint32_t mask = 0;
    for (int i = 0; i < kNumFaces; ++i) {
        const bool in_frustum = (Vector3DotProduct(kFaceDir[i], fwd) >= min_cos);
        // Si el origen de la sonda queda por delante de la camara, las caras que
        // apuntan hacia atras pueden contener geometria entre camara y origen.
        const bool between_cam_and_origin =
            (origin_in_front > 0.05f) && (Vector3DotProduct(kFaceDir[i], origin_from_cam) < 0.05f);
        if (in_frustum || between_cam_and_origin) {
            mask |= (1u << i);
        }
    }
    return mask == 0 ? 0x3Fu : mask;
}

void PixelArtRenderer::capture_order(const Camera3D& camera, int out_order[6]) const {
    const Vector3 fwd = Vector3Normalize(Vector3Subtract(camera.target, camera.position));
    for (int i = 0; i < kNumFaces; ++i) out_order[i] = i;
    float score[6];
    for (int i = 0; i < kNumFaces; ++i) score[i] = Vector3DotProduct(kFaceDir[i], fwd);
    for (int i = 1; i < kNumFaces; ++i) {
        int key = out_order[i];
        float key_score = score[key];
        int j = i - 1;
        while (j >= 0 && score[out_order[j]] < key_score) {
            out_order[j + 1] = out_order[j];
            --j;
        }
        out_order[j + 1] = key;
    }
}

int PixelArtRenderer::update(const Camera3D& camera, uint64_t edit_serial, size_t chunk_count,
                             const DrawProbeFn& draw_probe, Color sky_color) {
    last_captured = 0;
    last_capture_ms_value = 0;
    last_eye_ms_value = 0;
    if (!ready() || !draw_probe) return 0;

    const double now = GetTime();
    double dt = 0.0;
    if (last_update_time >= 0.0) dt = std::min(now - last_update_time, 0.1);
    last_update_time = now;

    // Velocidad suavizada: controla la tasa del crossfade.
    const Vector3 cam_pos = camera.position;
    if (last_cam_valid && dt > 1e-5) {
        const float speed = Vector3Distance(cam_pos, last_cam_pos) / static_cast<float>(dt);
        const float alpha = 1.0f - std::exp(-static_cast<float>(dt) / 0.05f);
        smoothed_speed = alpha * speed + (1.0f - alpha) * smoothed_speed;
    }
    last_cam_pos = cam_pos;
    last_cam_valid = true;

    if (!world_state_valid) {
        known_edit_serial = edit_serial;
        known_chunk_count = chunk_count;
        world_state_valid = true;
    } else {
        if (edit_serial != known_edit_serial) {
            known_edit_serial = edit_serial;
            recapture_at = now + kEditSettleDelay;
            eye_stale = true; // refresco inmediato en la sonda de ojo
        }
        if (chunk_count != known_chunk_count) {
            known_chunk_count = chunk_count;
            if (recapture_at <= 0.0) recapture_at = now + kChunkSettleDelay;
        }
        if (recapture_at > 0.0 && now >= recapture_at) {
            recapture_at = 0.0;
            refresh_pending = 0x3F;
            eye_stale = true;
        }
    }

    update_desired_origin(camera);

    const bool snap_now = !captured_once ||
                          (Vector3Distance(desired_origin, cur_origin) > kTeleportSnapDist);

    if (snap_now) {
        cur_set = 0;
        prev_set = 1;
        cur_origin = desired_origin;
        set_ready[cur_set] = 0;

        int order[6];
        capture_order(camera, order);
        const double start = GetTime();
        for (int k = 0; k < kNumFaces; ++k) {
            const int face = order[k];
            capture_face(sets[cur_set][face], face, cur_origin, draw_probe, sky_color);
            set_face_origin[cur_set][face] = cur_origin;
            ++last_captured;
        }
        last_capture_ms_value = static_cast<size_t>((GetTime() - start) * 1000.0);
        set_ready[cur_set] = 0x3F;
        captured_once = true;
        phase = PhaseIdle;
        fade_t = 1.0f;
        capture_pending = 0;
        refresh_pending = 0;
        eye_stale = true;
    } else {
        const double start = GetTime();
        int budget = kMaxCapturesPerFrame;

        if (phase == PhaseIdle && Vector3Distance(desired_origin, cur_origin) > 0.01f) {
            phase = PhaseCapturing;
            next_set = 1 - cur_set;
            next_origin = desired_origin;
            capture_pending = 0x3F;
            set_ready[next_set] = 0;
            if (recapture_at <= 0.0) refresh_pending = 0;
        }

        if (phase == PhaseCapturing) {
            // Si el jugador avanzo muy rapido mientras capturabamos, reiniciar en la celda mas reciente.
            if (Vector3Distance(desired_origin, next_origin) > 2.2f) {
                next_origin = desired_origin;
                capture_pending = 0x3F;
            }
            int order[6];
            capture_order(camera, order);
            for (int k = 0; k < kNumFaces && budget > 0; ++k) {
                const int face = order[k];
                if ((capture_pending & (1u << face)) == 0) continue;
                capture_face(sets[next_set][face], face, next_origin, draw_probe, sky_color);
                set_face_origin[next_set][face] = next_origin;
                capture_pending &= static_cast<uint8_t>(~(1u << face));
                --budget;
                ++last_captured;
            }
            if (capture_pending == 0) {
                prev_set = cur_set;
                prev_origin = cur_origin;
                cur_set = next_set;
                cur_origin = next_origin;
                set_ready[cur_set] = 0x3F;
                phase = PhaseBlending;
                fade_t = 0.0f;
            }
        } else if (budget > 0 && refresh_pending != 0) {
            int order[6];
            capture_order(camera, order);
            for (int k = 0; k < kNumFaces && budget > 0; ++k) {
                const int face = order[k];
                if ((refresh_pending & (1u << face)) == 0) continue;
                capture_face(sets[cur_set][face], face, cur_origin, draw_probe, sky_color);
                set_face_origin[cur_set][face] = cur_origin;
                refresh_pending &= static_cast<uint8_t>(~(1u << face));
                --budget;
                ++last_captured;
            }
        }

        if (phase == PhaseBlending) {
            const float rate = blend_use_speed
                ? std::max(1.0f / blend_duration, smoothed_speed / kGridStep)
                : 1.0f / blend_duration;
            fade_t += rate * static_cast<float>(dt);
            if (fade_t >= 1.0f) {
                fade_t = 1.0f;
                phase = PhaseIdle;
            }
        }

        if (last_captured > 0) {
            last_capture_ms_value = static_cast<size_t>((GetTime() - start) * 1000.0);
        }
    }

    if (eye_enabled) {
        update_eye(camera, draw_probe, now, sky_color);
    }
    return last_captured;
}

void PixelArtRenderer::capture_face(FaceTarget& target, int index, Vector3 origin,
                                    const DrawProbeFn& draw_probe, Color sky_color) {
    RenderTexture2D rt = { 0 };
    rt.id = target.fbo;
    rt.texture = target.color;
    rt.depth = target.depth;

    Camera3D cam = { 0 };
    cam.position = origin;
    cam.target = Vector3Add(origin, kFaceDir[index]);
    cam.up = kFaceUp[index];
    cam.fovy = kProbeFov;
    cam.projection = CAMERA_PERSPECTIVE;

    rlSetClipPlanes(kProbeNear, Config::get_far_clip());

    BeginTextureMode(rt);
    ClearBackground(sky_color);
    BeginMode3D(cam);
    draw_probe(cam);
    EndMode3D();
    EndTextureMode();
}

bool PixelArtRenderer::update_eye(const Camera3D& camera, const DrawProbeFn& draw_probe,
                                  double now, Color sky_color) {
    if (eye_shader.id == 0) return false;

    const int screen_w = std::max(1, GetScreenWidth());
    const int screen_h = std::max(1, GetScreenHeight());

    // Resolucion exacta para igualar 1 texel de la sonda cubica (90 deg -> tan(45) = 1.0)
    // en el centro de la pantalla.
    int target_eye_h = static_cast<int>(std::lround(
        static_cast<float>(res) * std::tan(camera.fovy * 0.5f * DEG2RAD)));
    target_eye_h = std::clamp(target_eye_h, 32, 512);
    int target_eye_w = static_cast<int>(std::lround(
        static_cast<float>(target_eye_h) * static_cast<float>(screen_w) / static_cast<float>(screen_h)));
    target_eye_w = std::clamp(target_eye_w, 32, 1024);

    // Evitar destruir/recrear el FBO en cada frame por variaciones pequenas de FOV (sprint/arco/agua).
    const bool screen_resized = (screen_w != last_eye_screen_w || screen_h != last_eye_screen_h);
    const bool big_fov_step = (this->eye_w == 0 || this->eye_h == 0) ||
                              std::abs(target_eye_h - this->eye_h) >= 10 ||
                              std::abs(target_eye_w - this->eye_w) >= 16;

    if (screen_resized || big_fov_step) {
        destroy_target(eye);
        if (!create_target(eye, target_eye_w, target_eye_h)) {
            TraceLog(LOG_WARNING, "PIXELART: no se pudo crear la sonda de ojo %dx%d",
                     target_eye_w, target_eye_h);
            eye_enabled = false;
            return false;
        }
        this->eye_w = target_eye_w;
        this->eye_h = target_eye_h;
        last_eye_screen_w = screen_w;
        last_eye_screen_h = screen_h;
        eye_valid = false;
    }

    const Vector3 fwd = Vector3Normalize(Vector3Subtract(camera.target, camera.position));
    const Vector3 up_n = Vector3Normalize(camera.up);
    const bool moved = !eye_valid || Vector3Distance(camera.position, eye_pos) > 0.01f;
    const bool rotated = !eye_valid || (1.0f - Vector3DotProduct(fwd, eye_fwd)) > 1.0e-5f;
    const bool rolled = !eye_valid || (1.0f - Vector3DotProduct(up_n, eye_up)) > 1.0e-5f;
    const bool fov_changed = !eye_valid || std::fabs(camera.fovy - eye_fovy) > 0.05f;
    const bool teleported = !eye_valid || Vector3Distance(camera.position, eye_pos) > 2.0f;
    const bool idle_refresh = (last_eye_time < 0.0) || (now - last_eye_time >= kEyeIdleRefresh);

    if (!moved && !rotated && !rolled && !fov_changed && !teleported && !eye_stale && !idle_refresh) {
        return false;
    }
    if (!eye_stale && !teleported && !fov_changed && last_eye_time >= 0.0 &&
        (now - last_eye_time) < eye_min_interval) {
        return false;
    }

    RenderTexture2D rt = { 0 };
    rt.id = eye.fbo;
    rt.texture = eye.color;
    rt.depth = eye.depth;

    const double start = GetTime();
    rlSetClipPlanes(kProbeNear, Config::get_far_clip());
    BeginTextureMode(rt);
    ClearBackground(sky_color);
    BeginMode3D(camera);
    draw_probe(camera);
    EndMode3D();
    EndTextureMode();

    eye_pos = camera.position;
    eye_fwd = fwd;
    eye_up = up_n;
    eye_fovy = camera.fovy;
    eye_valid = true;
    eye_stale = false;
    last_eye_time = GetTime();
    last_eye_ms_value = static_cast<size_t>((last_eye_time - start) * 1000.0);
    return true;
}

void PixelArtRenderer::draw_probe_background(const Camera3D& camera, const Matrix& mvp) {
    const Matrix inv_mvp = MatrixInvert(mvp);
    rlDisableColorBlend();
    rlDisableDepthTest();
    rlDisableDepthMask();
    rlDisableBackfaceCulling();

    rlEnableShader(bg_shader.id);
    if (loc_bg_inv_vp >= 0) rlSetUniformMatrix(loc_bg_inv_vp, inv_mvp);
    if (loc_bg_cam >= 0) rlSetUniform(loc_bg_cam, &camera.position, SHADER_UNIFORM_VEC3, 1);
    if (loc_bg_res >= 0) rlSetUniform(loc_bg_res, &res, SHADER_UNIFORM_INT, 1);

    for (int i = 0; i < kNumFaces; ++i) {
        const int color_unit = i;
        rlActiveTextureSlot(color_unit);
        rlEnableTexture(sets[cur_set][i].color.id);
        if (loc_bg_color[i] >= 0) rlSetUniform(loc_bg_color[i], &color_unit, SHADER_UNIFORM_INT, 1);
    }

    rlEnableVertexArray(vao);
    rlDrawVertexArray(0, 3);
    rlDisableVertexArray();
    rlDisableShader();

    for (int i = 0; i < kNumFaces; ++i) {
        rlActiveTextureSlot(i);
        rlDisableTexture();
    }
    rlActiveTextureSlot(0);
}

void PixelArtRenderer::draw_eye_background(int screen_w, int screen_h, float far_clip) {
    rlDisableColorBlend();
    rlEnableDepthTest();
    rlEnableDepthMask();
    rlDisableBackfaceCulling();
    glDepthFunc(GL_LESS);

    rlEnableShader(eye_shader.id);
    if (loc_eye_res >= 0) {
        float eye_res[2] = { static_cast<float>(eye_w), static_cast<float>(eye_h) };
        rlSetUniform(loc_eye_res, eye_res, SHADER_UNIFORM_VEC2, 1);
    }
    if (loc_eye_screen >= 0) {
        float screen_res[2] = { static_cast<float>(screen_w), static_cast<float>(screen_h) };
        rlSetUniform(loc_eye_screen, screen_res, SHADER_UNIFORM_VEC2, 1);
    }
    if (loc_eye_near >= 0) rlSetUniform(loc_eye_near, &kProbeNear, SHADER_UNIFORM_FLOAT, 1);
    if (loc_eye_far >= 0) rlSetUniform(loc_eye_far, &far_clip, SHADER_UNIFORM_FLOAT, 1);

    const int color_unit = 0;
    const int depth_unit = 1;
    rlActiveTextureSlot(color_unit);
    rlEnableTexture(eye.color.id);
    if (loc_eye_tex >= 0) rlSetUniform(loc_eye_tex, &color_unit, SHADER_UNIFORM_INT, 1);

    rlActiveTextureSlot(depth_unit);
    rlEnableTexture(eye.depth.id);
    if (loc_eye_depth >= 0) rlSetUniform(loc_eye_depth, &depth_unit, SHADER_UNIFORM_INT, 1);

    rlEnableVertexArray(vao);
    rlDrawVertexArray(0, 3);
    rlDisableVertexArray();
    rlDisableShader();

    rlActiveTextureSlot(1);
    rlDisableTexture();
    rlActiveTextureSlot(0);
    rlDisableTexture();
}

void PixelArtRenderer::draw_splat_set(int set, int probe_kind, const Camera3D& camera, float aspect) {
    if (loc_fade >= 0) rlSetUniform(loc_fade, &fade_t, SHADER_UNIFORM_FLOAT, 1);
    if (loc_probe_kind >= 0) rlSetUniform(loc_probe_kind, &probe_kind, SHADER_UNIFORM_INT, 1);

    const Vector3 set_origin = (set == cur_set) ? cur_origin : prev_origin;
    const uint32_t mask = visible_face_mask(set_origin, camera, aspect);
    const int color_unit = 0;
    const int depth_unit = 1;
    if (loc_color >= 0) rlSetUniform(loc_color, &color_unit, SHADER_UNIFORM_INT, 1);
    if (loc_depth >= 0) rlSetUniform(loc_depth, &depth_unit, SHADER_UNIFORM_INT, 1);

    rlEnableVertexArray(vao);
    for (int face = 0; face < kNumFaces; ++face) {
        if ((mask & (1u << face)) == 0) continue;

        if (loc_face >= 0) rlSetUniform(loc_face, &face, SHADER_UNIFORM_INT, 1);
        if (loc_origin >= 0) rlSetUniform(loc_origin, &set_face_origin[set][face], SHADER_UNIFORM_VEC3, 1);

        rlActiveTextureSlot(color_unit);
        rlEnableTexture(sets[set][face].color.id);
        rlActiveTextureSlot(depth_unit);
        rlEnableTexture(sets[set][face].depth.id);

        rlDrawVertexArrayInstanced(0, 6, res * res);
    }
    rlDisableVertexArray();
}

void PixelArtRenderer::render(const Camera3D& camera, int screen_w, int screen_h) {
    if (!ready() || screen_w <= 0 || screen_h <= 0) return;

    rlDrawRenderBatchActive();

    const float aspect = static_cast<float>(screen_w) / static_cast<float>(screen_h);
    const float far_clip = Config::get_far_clip();
    const Matrix view = MatrixLookAt(camera.position, camera.target, camera.up);
    const Matrix proj = MatrixPerspective(camera.fovy * DEG2RAD, aspect, kProbeNear, far_clip);
    const Matrix mvp = MatrixMultiply(view, proj);

    const bool use_eye = (eye_enabled && eye_valid && eye_shader.id != 0);

    // Si la sonda de ojo esta desactivada, usar el fondo cubemap de respaldo antes de los splats.
    if (!use_eye) {
        draw_probe_background(camera, mvp);
    }

    // ---- 1. Pase de splats anclados al mundo ----
    rlDisableColorBlend();
    rlEnableDepthTest();
    rlEnableDepthMask();
    rlDisableBackfaceCulling();
    glDepthFunc(GL_LEQUAL);

    const float eff_texels_y = std::max(1.0f, static_cast<float>(res) * std::tan(camera.fovy * 0.5f * DEG2RAD));
    const int bayer_scale = std::clamp(static_cast<int>(std::lround(static_cast<float>(screen_h) / eff_texels_y)), 1, 12);

    rlEnableShader(shader.id);
    if (loc_mvp >= 0) rlSetUniformMatrix(loc_mvp, mvp);
    if (loc_near >= 0) rlSetUniform(loc_near, &kProbeNear, SHADER_UNIFORM_FLOAT, 1);
    if (loc_far >= 0) rlSetUniform(loc_far, &far_clip, SHADER_UNIFORM_FLOAT, 1);
    if (loc_res >= 0) rlSetUniform(loc_res, &res, SHADER_UNIFORM_INT, 1);
    if (loc_expansion >= 0) rlSetUniform(loc_expansion, &kExpansion, SHADER_UNIFORM_FLOAT, 1);
    if (loc_bayer_scale >= 0) rlSetUniform(loc_bayer_scale, &bayer_scale, SHADER_UNIFORM_INT, 1);

    const bool blending = (phase == PhaseBlending) && (fade_t < 1.0f);
    if (blending) {
        draw_splat_set(prev_set, 0, camera, aspect);
    }
    draw_splat_set(cur_set, 1, camera, aspect);

    rlDisableShader();

    rlActiveTextureSlot(1);
    rlDisableTexture();
    rlActiveTextureSlot(0);
    rlDisableTexture();

    // ---- 2. Pase de sonda de ojo (despues de splats, con depth sesgado) ----
    if (use_eye) {
        draw_eye_background(screen_w, screen_h, far_clip);
    }

    glDepthFunc(GL_LEQUAL);
    rlEnableDepthTest();
    rlEnableDepthMask();
    rlEnableColorBlend();
    rlEnableBackfaceCulling();
}

void PixelArtRenderer::debug_dump_faces(const char* prefix) {
    char path[512];
    for (int i = 0; i < kNumFaces; ++i) {
        Image img = LoadImageFromTexture(sets[cur_set][i].color);
        ImageFlipVertical(&img);
        std::snprintf(path, sizeof(path), "%s_face%d.png", prefix, i);
        ExportImage(img, path);
        UnloadImage(img);
    }
    if (eye_valid && eye.color.id != 0) {
        Image img = LoadImageFromTexture(eye.color);
        ImageFlipVertical(&img);
        std::snprintf(path, sizeof(path), "%s_eye.png", prefix);
        ExportImage(img, path);
        UnloadImage(img);
    }
}
