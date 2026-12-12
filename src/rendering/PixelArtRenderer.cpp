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
constexpr float kEditSettleDelay = 0.14f;
constexpr float kChunkSettleDelay = 0.45f;

constexpr float kGridStep = 0.75f;
constexpr float kTeleportSnapDist = 4.0f;
constexpr double kEyeIdleRefresh = 0.50;

const char* kFullscreenTriVs = R"GLSL(
#version 330
void main() {
    vec2 p;
    if (gl_VertexID == 0)      p = vec2(-1.0, -1.0);
    else if (gl_VertexID == 1) p = vec2( 3.0, -1.0);
    else                       p = vec2(-1.0,  3.0);
    gl_Position = vec4(p, 0.0, 1.0);
}
)GLSL";

const char* kDepthSeedFs = R"GLSL(
#version 330
uniform sampler2D depthTex;
out vec4 finalColor;
void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    gl_FragDepth = texelFetch(depthTex, p, 0).r;
    finalColor = vec4(0.0);
}
)GLSL";

const char* kDynCompositeFs = R"GLSL(
#version 330
uniform sampler2D dynColorTex;
uniform sampler2D dynDepthTex;
uniform sampler2D worldDepthTex;
uniform vec2 dynRes;
uniform vec2 screenRes;
uniform int passKind;       // 0 = opaco (escribe depth), 1 = translucido / aditivo
uniform int hasWorldDepth;  // 1 = comparar contra worldDepthTex, 0 = comparar contra 0.99999
out vec4 finalColor;

void main() {
    vec2 fc = gl_FragCoord.xy;
    int x = clamp(int(fc.x * dynRes.x / max(screenRes.x, 1.0)), 0, int(dynRes.x) - 1);
    int y = clamp(int(fc.y * dynRes.y / max(screenRes.y, 1.0)), 0, int(dynRes.y) - 1);
    ivec2 p = ivec2(x, y);

    vec4 col = texelFetch(dynColorTex, p, 0);
    float d = texelFetch(dynDepthTex, p, 0).r;
    float wd = (hasWorldDepth != 0) ? texelFetch(worldDepthTex, p, 0).r : 0.99999;

    const float DEPTH_EPS = 1.0e-5;
    bool wroteDepth = (d + DEPTH_EPS < wd);
    bool isOpaque = wroteDepth && (col.a >= 0.98);

    if (passKind == 0) {
        if (!isOpaque) discard;
        gl_FragDepth = d;
        finalColor = vec4(col.rgb, 1.0);
    } else {
        if (isOpaque) discard;
        float maxRgb = max(col.r, max(col.g, col.b));
        if (col.a <= 0.001 && maxRgb <= 0.001) discard;
        finalColor = col;
    }
}
)GLSL";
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

    depth_seed_shader = LoadShaderFromMemory(kFullscreenTriVs, kDepthSeedFs);
    dyn_shader = LoadShaderFromMemory(kFullscreenTriVs, kDynCompositeFs);

    loc_mvp = GetShaderLocation(shader, "mvp");
    loc_origin = GetShaderLocation(shader, "faceOrigin");
    loc_face = GetShaderLocation(shader, "drawFace");
    loc_near = GetShaderLocation(shader, "probeNear");
    loc_far = GetShaderLocation(shader, "probeFar");
    loc_res = GetShaderLocation(shader, "probeRes");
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

    if (depth_seed_shader.id != 0) {
        loc_seed_depth = GetShaderLocation(depth_seed_shader, "depthTex");
    }
    if (dyn_shader.id != 0) {
        loc_dyn_color = GetShaderLocation(dyn_shader, "dynColorTex");
        loc_dyn_depth = GetShaderLocation(dyn_shader, "dynDepthTex");
        loc_dyn_world_depth = GetShaderLocation(dyn_shader, "worldDepthTex");
        loc_dyn_res = GetShaderLocation(dyn_shader, "dynRes");
        loc_dyn_screen = GetShaderLocation(dyn_shader, "screenRes");
        loc_dyn_pass = GetShaderLocation(dyn_shader, "passKind");
        loc_dyn_has_world_depth = GetShaderLocation(dyn_shader, "hasWorldDepth");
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
    if (depth_seed_shader.id != 0) {
        UnloadShader(depth_seed_shader);
        depth_seed_shader = { 0 };
    }
    if (dyn_shader.id != 0) {
        UnloadShader(dyn_shader);
        dyn_shader = { 0 };
    }
    for (int s = 0; s < 2; ++s) {
        for (int i = 0; i < kNumFaces; ++i) destroy_target(sets[s][i]);
    }
    destroy_target(eye);
    destroy_target(dyn);
    destroy_target(vm);
    eye_w = eye_h = eye_active_w = eye_active_h = 0;
    last_eye_screen_w = last_eye_screen_h = 0;
    dyn_w = dyn_h = dyn_active_w = dyn_active_h = 0;
    vm_w = vm_h = 0;
    last_vm_screen_w = last_vm_screen_h = 0;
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
    last_tick_seen = 0;
    last_light_sig = -1.0f;
    idle_face_cursor = 0;
    idle_tick_counter = 0;
    light_burst = 0;
    eye_valid = false;
    eye_stale = true;
    last_eye_time = -1.0;
    last_eye_ms_value = 0;
    eye_active_w = eye_active_h = 0;
    dyn_valid = false;
    dyn_has_world_depth = false;
    dyn_active_w = dyn_active_h = 0;
    vm_valid = false;
}

void PixelArtRenderer::invalidate() {
    refresh_pending = 0x3F;
    eye_stale = true;
}

Vector3 PixelArtRenderer::snap_origin(const Vector3& p) const {
    return {
        (std::floor(p.x / kGridStep) + 0.5f) * kGridStep,
        (std::floor(p.y / kGridStep) + 0.5f) * kGridStep,
        (std::floor(p.z / kGridStep) + 0.5f) * kGridStep
    };
}

void PixelArtRenderer::update_desired_origin(const Camera3D& camera) {
    const Vector3 p = camera.position;
    const int cx = static_cast<int>(std::floor(p.x / kGridStep));
    const int cy = static_cast<int>(std::floor(p.y / kGridStep));
    const int cz = static_cast<int>(std::floor(p.z / kGridStep));

    if (!cell_valid) {
        cell_x = cx;
        cell_y = cy;
        cell_z = cz;
        desired_origin = {
            (static_cast<float>(cx) + 0.5f) * kGridStep,
            (static_cast<float>(cy) + 0.5f) * kGridStep,
            (static_cast<float>(cz) + 0.5f) * kGridStep
        };
        cell_valid = true;
        return;
    }

    constexpr float kMargin = 0.06f;
    bool changed = false;
    if (p.x < static_cast<float>(cell_x) * kGridStep - kMargin ||
        p.x > static_cast<float>(cell_x + 1) * kGridStep + kMargin) {
        cell_x = cx;
        changed = true;
    }
    if (p.y < static_cast<float>(cell_y) * kGridStep - kMargin ||
        p.y > static_cast<float>(cell_y + 1) * kGridStep + kMargin) {
        cell_y = cy;
        changed = true;
    }
    if (p.z < static_cast<float>(cell_z) * kGridStep - kMargin ||
        p.z > static_cast<float>(cell_z + 1) * kGridStep + kMargin) {
        cell_z = cz;
        changed = true;
    }

    if (changed) {
        desired_origin = {
            (static_cast<float>(cell_x) + 0.5f) * kGridStep,
            (static_cast<float>(cell_y) + 0.5f) * kGridStep,
            (static_cast<float>(cell_z) + 0.5f) * kGridStep
        };
    }
}

uint32_t PixelArtRenderer::visible_face_mask(Vector3 origin, const Camera3D& camera, float aspect) const {
    const Vector3 fwd = Vector3Normalize(Vector3Subtract(camera.target, camera.position));
    const float tan_half_y = std::tan(camera.fovy * 0.5f * DEG2RAD);
    const float tan_half_x = tan_half_y * std::max(aspect, 0.25f);
    const float cam_half_angle = std::atan(std::sqrt(tan_half_x * tan_half_x + tan_half_y * tan_half_y));
    constexpr float kFaceHalfAngle = 56.0f * DEG2RAD;
    const float min_cos = std::cos(std::min(PI, cam_half_angle + kFaceHalfAngle));

    const Vector3 origin_from_cam = Vector3Subtract(origin, camera.position);
    const float origin_in_front = Vector3DotProduct(origin_from_cam, fwd);

    uint32_t mask = 0;
    for (int i = 0; i < kNumFaces; ++i) {
        const bool in_frustum = (Vector3DotProduct(kFaceDir[i], fwd) >= min_cos);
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
                             uint64_t world_tick, float light_signature,
                             const DrawProbeFn& draw_probe, Color sky_color) {
    last_captured = 0;
    last_capture_ms_value = 0;
    last_eye_ms_value = 0;
    if (!ready() || !draw_probe) return 0;

    const double now = GetTime();
    double dt = 0.0;
    if (last_update_time >= 0.0) dt = std::min(now - last_update_time, 0.1);
    last_update_time = now;

    const bool new_tick = (world_tick != last_tick_seen);
    last_tick_seen = world_tick;

    // Durante el zoom (Z) o cualquier FOV muy alejado del base no se refresca
    // ociosamente: evita que el fondo lejano vibre mientras se mantiene el zoom.
    const bool zooming_now = (camera.fovy < Config::FOV * 0.78f);

    // Umbral significativo para no recapturar en cada tick durante amanecer/atardecer
    const bool light_changed = (last_light_sig < 0.0f) ||
                               (std::fabs(light_signature - last_light_sig) > 0.03f);
    if (light_changed) {
        last_light_sig = light_signature;
        eye_stale = true;
        light_burst = kNumFaces;
    }

    const int sw = std::max(1, GetScreenWidth());
    const int sh = std::max(1, GetScreenHeight());
    const float aspect = static_cast<float>(sw) / static_cast<float>(sh);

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
            eye_stale = true;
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
        light_burst = 0;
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
            if (Vector3Distance(desired_origin, next_origin) > 1.6f) {
                next_origin = desired_origin;
                capture_pending = 0x3F;
                set_ready[next_set] = 0;
            }
            int order[6];
            capture_order(camera, order);
            for (int k = 0; k < kNumFaces && budget > 0; ++k) {
                const int face = order[k];
                if ((capture_pending & (1u << face)) == 0) continue;
                capture_face(sets[next_set][face], face, next_origin, draw_probe, sky_color);
                set_face_origin[next_set][face] = next_origin;
                set_ready[next_set] |= static_cast<uint8_t>(1u << face);
                capture_pending &= static_cast<uint8_t>(~(1u << face));
                --budget;
                ++last_captured;
            }
            // La sonda de ojo puede tapar las caras que aun no se capturaron.
            // Sin ojo hay que esperar las 6 para no mostrar fondo vacio.
            const uint8_t vis_next = static_cast<uint8_t>(visible_face_mask(next_origin, camera, aspect));
            const uint8_t needed_next = (eye_enabled && eye_valid) ? vis_next : 0x3F;
            if ((set_ready[next_set] & needed_next) == needed_next) {
                prev_set = cur_set;
                prev_origin = cur_origin;
                cur_set = next_set;
                cur_origin = next_origin;
                capture_pending = 0;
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
                set_ready[cur_set] |= static_cast<uint8_t>(1u << face);
                refresh_pending &= static_cast<uint8_t>(~(1u << face));
                --budget;
                ++last_captured;
            }
        } else if (new_tick && phase == PhaseIdle && budget > 0) {
            // Tras un cambio real de iluminacion se refresca 1 cara visible por tick
            // hasta cubrir las 6. En reposo, 1 cara cada 8 ticks; durante el zoom no
            // se refresca nada para que los bloques lejanos queden completamente quietos.
            bool do_idle_cap = false;
            if (light_burst > 0) {
                do_idle_cap = true;
                --light_burst;
            } else if (!zooming_now) {
                ++idle_tick_counter;
                if (idle_tick_counter >= 8) {
                    idle_tick_counter = 0;
                    do_idle_cap = true;
                }
            }

            if (do_idle_cap) {
                const uint32_t vis = visible_face_mask(cur_origin, camera, aspect);
                for (int tries = 0; tries < kNumFaces; ++tries) {
                    idle_face_cursor = (idle_face_cursor + 1) % kNumFaces;
                    if (vis & (1u << idle_face_cursor)) {
                        capture_face(sets[cur_set][idle_face_cursor], idle_face_cursor,
                                     cur_origin, draw_probe, sky_color);
                        set_face_origin[cur_set][idle_face_cursor] = cur_origin;
                        set_ready[cur_set] |= static_cast<uint8_t>(1u << idle_face_cursor);
                        ++last_captured;
                        break;
                    }
                }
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

    // Sin sonda de ojo no hay quien tape las caras que falten: recuperarlas.
    if (!eye_enabled) {
        refresh_pending |= static_cast<uint8_t>((~set_ready[cur_set]) & 0x3F);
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
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    rlEnableDepthMask();
    ClearBackground(sky_color);
    BeginMode3D(cam);
    draw_probe(cam, 1.0f);
    EndMode3D();
    EndTextureMode();
}

bool PixelArtRenderer::update_eye(const Camera3D& camera, const DrawProbeFn& draw_probe,
                                  double now, Color sky_color) {
    if (eye_shader.id == 0) return false;

    const int screen_w = std::max(1, GetScreenWidth());
    const int screen_h = std::max(1, GetScreenHeight());

    // Resolucion fija segun Config::FOV (NO camera.fovy): evita destruir/recrear
    // el FBO al hacer zoom (Z), correr, nadar o tensar el arco.
    int target_eye_h = static_cast<int>(std::lround(
        static_cast<float>(res) * std::tan(Config::FOV * 0.5f * DEG2RAD)));
    target_eye_h = std::clamp(target_eye_h, 64, 512);
    int target_eye_w = static_cast<int>(std::lround(
        static_cast<float>(target_eye_h) * static_cast<float>(screen_w) / static_cast<float>(screen_h)));
    target_eye_w = std::clamp(target_eye_w, 64, 1024);

    if (target_eye_w != this->eye_w || target_eye_h != this->eye_h ||
        screen_w != last_eye_screen_w || screen_h != last_eye_screen_h) {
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

    // Sub-viewport activo igualado al tamano de texel de la cubemap para el FOV actual
    // (reduce la resolucion en zoom sin destruir ni realojar el FBO en VRAM).
    int new_active_h = static_cast<int>(std::lround(
        static_cast<float>(res) * std::tan(camera.fovy * 0.5f * DEG2RAD)));
    new_active_h = std::clamp(new_active_h, 32, this->eye_h);
    int new_active_w = static_cast<int>(std::lround(
        static_cast<float>(new_active_h) * static_cast<float>(screen_w) / static_cast<float>(screen_h)));
    new_active_w = std::clamp(new_active_w, 32, this->eye_w);

    const bool zooming_now = (camera.fovy < Config::FOV * 0.78f);
    const Vector3 fwd = Vector3Normalize(Vector3Subtract(camera.target, camera.position));
    const Vector3 up_n = Vector3Normalize(camera.up);
    const bool moved = !eye_valid || Vector3Distance(camera.position, eye_pos) > 0.002f;
    const bool rotated = !eye_valid || (1.0f - Vector3DotProduct(fwd, eye_fwd)) > 1.0e-6f;
    const bool rolled = !eye_valid || (1.0f - Vector3DotProduct(up_n, eye_up)) > 1.0e-5f;
    const bool fov_changed = !eye_valid || std::fabs(camera.fovy - eye_fovy) > 0.05f;
    const bool active_res_changed = !eye_valid || (new_active_w != eye_active_w) || (new_active_h != eye_active_h);
    const bool teleported = !eye_valid || Vector3Distance(camera.position, eye_pos) > 2.0f;
    const bool idle_refresh = !zooming_now &&
                              ((last_eye_time < 0.0) || (now - last_eye_time >= kEyeIdleRefresh));

    if (!moved && !rotated && !rolled && !fov_changed && !active_res_changed &&
        !teleported && !eye_stale && !idle_refresh) {
        return false;
    }
    if (!eye_stale && !teleported && !fov_changed && !active_res_changed && last_eye_time >= 0.0 &&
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
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    rlEnableDepthMask();
    ClearBackground(sky_color);
    rlDrawRenderBatchActive();
    rlViewport(0, 0, new_active_w, new_active_h);
    BeginMode3D(camera);
    draw_probe(camera, static_cast<float>(screen_w) / static_cast<float>(screen_h));
    EndMode3D();
    rlDrawRenderBatchActive();
    EndTextureMode();

    eye_active_w = new_active_w;
    eye_active_h = new_active_h;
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

void PixelArtRenderer::seed_dyn_depth_from_eye() {
    if (depth_seed_shader.id == 0 || eye.depth.id == 0) return;

    rlDrawRenderBatchActive();
    glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
    rlDisableColorBlend();
    rlEnableDepthTest();
    rlEnableDepthMask();
    rlDisableBackfaceCulling();
    glDepthFunc(GL_ALWAYS);

    rlEnableShader(depth_seed_shader.id);
    const int unit = 0;
    rlActiveTextureSlot(unit);
    rlEnableTexture(eye.depth.id);
    if (loc_seed_depth >= 0) rlSetUniform(loc_seed_depth, &unit, SHADER_UNIFORM_INT, 1);

    rlEnableVertexArray(vao);
    rlDrawVertexArray(0, 3);
    rlDisableVertexArray();
    rlDisableShader();

    rlActiveTextureSlot(0);
    rlDisableTexture();

    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glDepthFunc(GL_LEQUAL);
    rlEnableColorBlend();
    rlEnableBackfaceCulling();
}

void PixelArtRenderer::render_dynamic(const Camera3D& camera, int screen_w, int screen_h,
                                      const DrawFn& draw_dynamic) {
    dyn_valid = false;
    dyn_has_world_depth = false;
    if (!ready() || !draw_dynamic || dyn_shader.id == 0 || screen_w <= 0 || screen_h <= 0) return;

    const bool use_eye_depth = (eye_enabled && eye_valid && eye_w > 0 && eye_h > 0 &&
                                eye_active_w > 0 && eye_active_h > 0 &&
                                eye.depth.id != 0 && depth_seed_shader.id != 0);
    int target_w = 0;
    int target_h = 0;
    if (use_eye_depth) {
        target_w = eye_w;
        target_h = eye_h;
    } else {
        target_h = static_cast<int>(std::lround(
            static_cast<float>(res) * std::tan(Config::FOV * 0.5f * DEG2RAD)));
        target_h = std::clamp(target_h, 64, 512);
        target_w = static_cast<int>(std::lround(
            static_cast<float>(target_h) * static_cast<float>(screen_w) / static_cast<float>(screen_h)));
        target_w = std::clamp(target_w, 64, 1024);
    }

    if (target_w != dyn_w || target_h != dyn_h || dyn.fbo == 0) {
        destroy_target(dyn);
        if (!create_target(dyn, target_w, target_h)) {
            TraceLog(LOG_WARNING, "PIXELART: no se pudo crear FBO dinamico %dx%d", target_w, target_h);
            return;
        }
        dyn_w = target_w;
        dyn_h = target_h;
    }

    int target_active_w = use_eye_depth ? eye_active_w : dyn_w;
    int target_active_h = use_eye_depth ? eye_active_h : dyn_h;
    if (!use_eye_depth) {
        target_active_h = static_cast<int>(std::lround(
            static_cast<float>(res) * std::tan(camera.fovy * 0.5f * DEG2RAD)));
        target_active_h = std::clamp(target_active_h, 32, dyn_h);
        target_active_w = static_cast<int>(std::lround(
            static_cast<float>(target_active_h) * static_cast<float>(screen_w) / static_cast<float>(screen_h)));
        target_active_w = std::clamp(target_active_w, 32, dyn_w);
    }

    RenderTexture2D rt = { 0 };
    rt.id = dyn.fbo;
    rt.texture = dyn.color;
    rt.depth = dyn.depth;

    rlSetClipPlanes(kProbeNear, Config::get_far_clip());
    BeginTextureMode(rt);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    rlEnableDepthMask();
    ClearBackground(BLANK);
    rlDrawRenderBatchActive();
    rlViewport(0, 0, target_active_w, target_active_h);

    if (use_eye_depth) {
        seed_dyn_depth_from_eye();
        dyn_has_world_depth = true;
    }

    BeginMode3D(camera);
    rlEnableDepthTest();
    rlEnableDepthMask();
    glDepthFunc(GL_LESS);
    rlEnableColorBlend();
    rlSetBlendFactorsSeparate(RL_SRC_ALPHA, RL_ONE_MINUS_SRC_ALPHA,
                              RL_ONE, RL_ONE_MINUS_SRC_ALPHA,
                              RL_FUNC_ADD, RL_FUNC_ADD);
    rlSetBlendMode(RL_BLEND_CUSTOM_SEPARATE);

    draw_dynamic();

    rlDrawRenderBatchActive();
    rlSetBlendMode(RL_BLEND_ALPHA);
    glDepthFunc(GL_LEQUAL);
    rlEnableDepthMask();
    rlEnableBackfaceCulling();
    EndMode3D();
    rlDrawRenderBatchActive();
    EndTextureMode();

    dyn_active_w = target_active_w;
    dyn_active_h = target_active_h;
    dyn_valid = true;
}

void PixelArtRenderer::render_viewmodel(int screen_w, int screen_h, const DrawFn& draw_vm) {
    vm_valid = false;
    if (!ready() || !draw_vm || screen_w <= 0 || screen_h <= 0) return;

    // Resolucion fija segun el FOV base del usuario (no cambia al hacer zoom Z o correr).
    int target_h = static_cast<int>(std::lround(
        static_cast<float>(res) * std::tan(Config::FOV * 0.5f * DEG2RAD)));
    target_h = std::clamp(target_h, 64, 512);
    int target_w = static_cast<int>(std::lround(
        static_cast<float>(target_h) * static_cast<float>(screen_w) / static_cast<float>(screen_h)));
    target_w = std::clamp(target_w, 64, 1024);

    if (target_w != vm_w || target_h != vm_h || screen_w != last_vm_screen_w ||
        screen_h != last_vm_screen_h || vm.fbo == 0) {
        destroy_target(vm);
        if (!create_target(vm, target_w, target_h)) {
            TraceLog(LOG_WARNING, "PIXELART: no se pudo crear FBO de viewmodel %dx%d", target_w, target_h);
            return;
        }
        vm_w = target_w;
        vm_h = target_h;
        last_vm_screen_w = screen_w;
        last_vm_screen_h = screen_h;
    }

    RenderTexture2D rt = { 0 };
    rt.id = vm.fbo;
    rt.texture = vm.color;
    rt.depth = vm.depth;

    rlSetClipPlanes(0.01, 1000.0);
    BeginTextureMode(rt);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    rlEnableDepthMask();
    ClearBackground(BLANK);
    rlEnableColorBlend();
    rlSetBlendFactorsSeparate(RL_SRC_ALPHA, RL_ONE_MINUS_SRC_ALPHA,
                              RL_ONE, RL_ONE_MINUS_SRC_ALPHA,
                              RL_FUNC_ADD, RL_FUNC_ADD);
    rlSetBlendMode(RL_BLEND_CUSTOM_SEPARATE);

    draw_vm();

    rlDrawRenderBatchActive();
    rlSetBlendMode(RL_BLEND_ALPHA);
    EndTextureMode();

    vm_valid = true;
}

void PixelArtRenderer::draw_viewmodel_overlay(int screen_w, int screen_h) {
    if (!ready() || !vm_valid || vm.color.id == 0 || screen_w <= 0 || screen_h <= 0) return;

    rlDrawRenderBatchActive();
    rlSetBlendFactors(RL_ONE, RL_ONE_MINUS_SRC_ALPHA, RL_FUNC_ADD);
    rlSetBlendMode(RL_BLEND_CUSTOM);

    DrawTexturePro(
        vm.color,
        Rectangle{ 0.0f, 0.0f, static_cast<float>(vm.color.width), -static_cast<float>(vm.color.height) },
        Rectangle{ 0.0f, 0.0f, static_cast<float>(screen_w), static_cast<float>(screen_h) },
        Vector2{ 0.0f, 0.0f },
        0.0f,
        WHITE
    );

    rlDrawRenderBatchActive();
    rlSetBlendMode(RL_BLEND_ALPHA);
}

void PixelArtRenderer::draw_probe_background(const Camera3D& camera, const Matrix& mvp) {
    (void)camera;
    const Matrix inv_mvp = MatrixInvert(mvp);
    // El MVP es relativo a la camara, asi que el origen del rayo tambien es (0,0,0).
    const Vector3 zero_cam = { 0.0f, 0.0f, 0.0f };
    rlDisableColorBlend();
    rlDisableDepthTest();
    rlDisableDepthMask();
    rlDisableBackfaceCulling();

    rlEnableShader(bg_shader.id);
    if (loc_bg_inv_vp >= 0) rlSetUniformMatrix(loc_bg_inv_vp, inv_mvp);
    if (loc_bg_cam >= 0) rlSetUniform(loc_bg_cam, &zero_cam, SHADER_UNIFORM_VEC3, 1);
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
        int aw = (eye_active_w > 0) ? eye_active_w : eye_w;
        int ah = (eye_active_h > 0) ? eye_active_h : eye_h;
        float eye_res[2] = { static_cast<float>(aw), static_cast<float>(ah) };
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

void PixelArtRenderer::draw_dynamic_overlay(int screen_w, int screen_h) {
    if (!dyn_valid || dyn_shader.id == 0 || dyn.color.id == 0 || dyn.depth.id == 0) return;

    const int has_wd = (dyn_has_world_depth && eye.depth.id != 0) ? 1 : 0;
    const int col_unit = 0;
    const int dep_unit = 1;
    const int wdep_unit = 2;

    // Configurar el blend premultiplicado ANTES de enlazar shader y VAO
    rlSetBlendFactors(RL_ONE, RL_ONE_MINUS_SRC_ALPHA, RL_FUNC_ADD);
    rlSetBlendMode(RL_BLEND_CUSTOM);

    rlEnableShader(dyn_shader.id);
    if (loc_dyn_res >= 0) {
        int aw = (dyn_active_w > 0) ? dyn_active_w : dyn_w;
        int ah = (dyn_active_h > 0) ? dyn_active_h : dyn_h;
        float r[2] = { static_cast<float>(aw), static_cast<float>(ah) };
        rlSetUniform(loc_dyn_res, r, SHADER_UNIFORM_VEC2, 1);
    }
    if (loc_dyn_screen >= 0) {
        float s[2] = { static_cast<float>(screen_w), static_cast<float>(screen_h) };
        rlSetUniform(loc_dyn_screen, s, SHADER_UNIFORM_VEC2, 1);
    }
    if (loc_dyn_has_world_depth >= 0) rlSetUniform(loc_dyn_has_world_depth, &has_wd, SHADER_UNIFORM_INT, 1);

    rlActiveTextureSlot(col_unit);
    rlEnableTexture(dyn.color.id);
    if (loc_dyn_color >= 0) rlSetUniform(loc_dyn_color, &col_unit, SHADER_UNIFORM_INT, 1);

    rlActiveTextureSlot(dep_unit);
    rlEnableTexture(dyn.depth.id);
    if (loc_dyn_depth >= 0) rlSetUniform(loc_dyn_depth, &dep_unit, SHADER_UNIFORM_INT, 1);

    rlActiveTextureSlot(wdep_unit);
    rlEnableTexture(has_wd ? eye.depth.id : dyn.depth.id);
    if (loc_dyn_world_depth >= 0) rlSetUniform(loc_dyn_world_depth, &wdep_unit, SHADER_UNIFORM_INT, 1);

    rlDisableBackfaceCulling();
    rlEnableVertexArray(vao);

    // Pase A: geometria dinamica opaca (escribe depth en scene_rt)
    int pass0 = 0;
    if (loc_dyn_pass >= 0) rlSetUniform(loc_dyn_pass, &pass0, SHADER_UNIFORM_INT, 1);
    rlDisableColorBlend();
    rlEnableDepthTest();
    rlEnableDepthMask();
    glDepthFunc(has_wd ? GL_ALWAYS : GL_LEQUAL);
    rlDrawVertexArray(0, 3);

    // Pase B: particulas, fuego, capa externa del Slime y astillas semitransparentes
    int pass1 = 1;
    if (loc_dyn_pass >= 0) rlSetUniform(loc_dyn_pass, &pass1, SHADER_UNIFORM_INT, 1);
    rlDisableDepthTest();
    rlDisableDepthMask();
    rlEnableColorBlend();
    rlDrawVertexArray(0, 3);

    rlDisableVertexArray();
    rlDisableShader();

    rlActiveTextureSlot(2);
    rlDisableTexture();
    rlActiveTextureSlot(1);
    rlDisableTexture();
    rlActiveTextureSlot(0);
    rlDisableTexture();

    rlSetBlendMode(RL_BLEND_ALPHA);
    glDepthFunc(GL_LEQUAL);
    rlEnableDepthTest();
    rlEnableDepthMask();
    rlEnableBackfaceCulling();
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
    int order[6];
    capture_order(camera, order);
    for (int k = 0; k < kNumFaces; ++k) {
        const int face = order[k];
        if ((mask & (1u << face)) == 0) continue;
        if ((set_ready[set] & (1u << face)) == 0) continue;

        if (loc_face >= 0) rlSetUniform(loc_face, &face, SHADER_UNIFORM_INT, 1);
        if (loc_origin >= 0) {
            const Vector3 rel_origin = Vector3Subtract(set_face_origin[set][face], camera.position);
            rlSetUniform(loc_origin, &rel_origin, SHADER_UNIFORM_VEC3, 1);
        }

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
    // MVP relativo a la camara: evita el jitter de precision float32 al hacer
    // zoom lejos de (0,0,0). Los splats reciben faceOrigin tambien relativo.
    const Vector3 cam_fwd = Vector3Subtract(camera.target, camera.position);
    const Matrix view_rel = MatrixLookAt({ 0.0f, 0.0f, 0.0f }, cam_fwd, camera.up);
    const Matrix proj = MatrixPerspective(camera.fovy * DEG2RAD, aspect, kProbeNear, far_clip);
    const Matrix mvp_rel = MatrixMultiply(view_rel, proj);

    const bool use_eye = (eye_enabled && eye_valid && eye_shader.id != 0);

    if (!use_eye) {
        draw_probe_background(camera, mvp_rel);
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
    if (loc_mvp >= 0) rlSetUniformMatrix(loc_mvp, mvp_rel);
    if (loc_near >= 0) rlSetUniform(loc_near, &kProbeNear, SHADER_UNIFORM_FLOAT, 1);
    if (loc_far >= 0) rlSetUniform(loc_far, &far_clip, SHADER_UNIFORM_FLOAT, 1);
    if (loc_res >= 0) rlSetUniform(loc_res, &res, SHADER_UNIFORM_INT, 1);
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

    // ---- 2. Pase de sonda de ojo ----
    if (use_eye) {
        draw_eye_background(screen_w, screen_h, far_clip);
    }

    // ---- 3. Capa dinamica pixelada (mobs, items, 3ra persona, particulas) ----
    if (dyn_valid) {
        draw_dynamic_overlay(screen_w, screen_h);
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
