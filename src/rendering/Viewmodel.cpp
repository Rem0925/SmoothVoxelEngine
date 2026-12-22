#include "rendering/Viewmodel.hpp"
#include "rendering/ArticulatedMesh.hpp"
#include "ui/UI.hpp"
#include "core/Config.hpp"
#include "data/MobRegistry.hpp"
#include "gameplay/ItemModel3D.hpp"
#include "rlgl.h"
#if defined(_WIN32)
    #if !defined(APIENTRY)
        #define APIENTRY __stdcall
    #endif
    #if !defined(WINGDIAPI)
        #define WINGDIAPI __declspec(dllimport)
    #endif
#endif
#include <GL/gl.h>
#include <raylib.h>
#include <raymath.h>
#include <cmath>
#include <algorithm>
#include <cstring>
#include <filesystem>
#include <unordered_map>
#include <vector>

using namespace Config;

static void DrawFenceBoxHelper(float x0, float y0, float z0, float x1, float y1, float z1,
                               int side_tx, int side_ty, int top_tx, int top_ty, Color tint);
static const ArticulatedModel* GetPlayerArticulatedModel();
static const ArticulatedModel* GetArmorArticulatedModel(Config::ArmorTier tier);

// Computes draw_tool / draw_item origin so a chosen local sprite anchor lands at grip_target after Rx*Ry*Rz
static Vector3 SolveGripPosition(Vector3 grip_target, Vector3 anchor_uv, Vector3 rot_deg, Vector3 scale) {
    Vector3 p = { anchor_uv.x * scale.x, anchor_uv.y * scale.y, anchor_uv.z * scale.z };
    p = Vector3RotateByAxisAngle(p, { 0.0f, 0.0f, 1.0f }, rot_deg.z * DEG2RAD);
    p = Vector3RotateByAxisAngle(p, { 0.0f, 1.0f, 0.0f }, rot_deg.y * DEG2RAD);
    p = Vector3RotateByAxisAngle(p, { 1.0f, 0.0f, 0.0f }, rot_deg.x * DEG2RAD);
    return { grip_target.x - p.x, grip_target.y - p.y, grip_target.z - p.z };
}

static float SmoothStep01(float x) {
    float t = std::clamp(x, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

static void AxisAngleFromBasis(Vector3 c0, Vector3 c1, Vector3 c2, Vector3& out_axis, float& out_deg) {
    Matrix m = {
        c0.x, c1.x, c2.x, 0.0f,
        c0.y, c1.y, c2.y, 0.0f,
        c0.z, c1.z, c2.z, 0.0f,
        0.0f, 0.0f, 0.0f, 1.0f
    };
    Quaternion q = QuaternionNormalize(QuaternionFromMatrix(m));
    float rad = 0.0f;
    QuaternionToAxisAngle(q, &out_axis, &rad);
    out_deg = rad * RAD2DEG;
    if (Vector3Length(out_axis) < 1e-4f || std::abs(out_deg) < 0.01f) {
        out_axis = { 0.0f, 1.0f, 0.0f };
        out_deg = 0.0f;
    }
}

static void DrawRigidArmToFist(const ArticulatedModel* art, const char* part_name,
                                Vector3 target_fist, Vector3 arm_dir,
                                Vector3 arm_scale, float light) {
    float dir_len = Vector3Length(arm_dir);
    if (dir_len < 1e-4f) return;

    // Articulated player arm meshes extend along -Y from shoulder (0) to fist (-0.51) at fixed uniform scale
    Vector3 neg_y = Vector3Scale(arm_dir, 1.0f / dir_len);
    Vector3 shoulder = Vector3Subtract(target_fist, Vector3Scale(neg_y, 0.51f * arm_scale.y));
    Vector3 pos_y = Vector3Negate(neg_y);
    Vector3 up_hint = { 0.0f, 1.0f, 0.0f };
    Vector3 pos_x = Vector3CrossProduct(up_hint, neg_y);
    if (Vector3Length(pos_x) < 1e-4f) pos_x = { 1.0f, 0.0f, 0.0f };
    else pos_x = Vector3Normalize(pos_x);
    Vector3 pos_z = Vector3Normalize(Vector3CrossProduct(pos_x, pos_y));

    Vector3 axis = { 0.0f, 1.0f, 0.0f };
    float ang_deg = 0.0f;
    AxisAngleFromBasis(pos_x, pos_y, pos_z, axis, ang_deg);

    const ArticulatedPart* part = art ? art->find_part(part_name) : nullptr;
    rlPushMatrix();
        rlTranslatef(shoulder.x, shoulder.y, shoulder.z);
        if (std::abs(ang_deg) > 0.01f) {
            rlRotatef(ang_deg, axis.x, axis.y, axis.z);
        }
        if (part && !part->tris.empty()) {
            ArticulatedMeshLoader::draw_part_scaled_axes(*part, light, arm_scale);
        } else {
            auto draw_box = [&](float x0, float y0, float z0, float x1, float y1, float z1, Color base) {
                Color col = { (unsigned char)(base.r * light), (unsigned char)(base.g * light), (unsigned char)(base.b * light), 255 };
                rlSetTexture(0);
                rlBegin(RL_QUADS);
                    rlColor4ub(col.r, col.g, col.b, 255);
                    rlVertex3f(x0, y1, z0); rlVertex3f(x0, y1, z1); rlVertex3f(x1, y1, z1); rlVertex3f(x1, y1, z0);
                    rlVertex3f(x0, y0, z1); rlVertex3f(x0, y0, z0); rlVertex3f(x1, y0, z0); rlVertex3f(x1, y0, z1);
                    rlVertex3f(x0, y0, z1); rlVertex3f(x1, y0, z1); rlVertex3f(x1, y1, z1); rlVertex3f(x0, y1, z1);
                    rlVertex3f(x1, y0, z0); rlVertex3f(x0, y0, z0); rlVertex3f(x0, y1, z0); rlVertex3f(x1, y1, z0);
                    rlVertex3f(x1, y0, z1); rlVertex3f(x1, y0, z0); rlVertex3f(x1, y1, z0); rlVertex3f(x1, y1, z1);
                    rlVertex3f(x0, y0, z0); rlVertex3f(x0, y0, z1); rlVertex3f(x0, y1, z1); rlVertex3f(x0, y1, z0);
                rlEnd();
            };
            float r = 0.068f * arm_scale.x;
            draw_box(-r, -0.22f * arm_scale.y, -r, r, 0.02f * arm_scale.y, r, Color{ 225, 118, 36, 255 });
            draw_box(-r * 0.92f, -0.55f * arm_scale.y, -r * 0.92f, r * 0.92f, -0.22f * arm_scale.y, r * 0.92f, Color{ 238, 196, 158, 255 });
        }
    rlPopMatrix();
}

static void DrawFirstPersonBowRig(const ViewmodelState& state, float light, Vector3 root_offset, float chop_val) {
    const float bow_pull = state.is_drawing_bow ? std::clamp(state.bow_draw_progress, 0.0f, 1.0f) : 0.0f;
    const float t_raise = SmoothStep01(bow_pull / 0.28f);
    const float t_pinch = SmoothStep01(bow_pull / 0.22f);
    const float t_draw  = SmoothStep01((bow_pull - 0.15f) / 0.85f);

    Vector3 tremble = { 0.0f, 0.0f, 0.0f };
    if (bow_pull > 0.85f) {
        float shake_t = static_cast<float>(GetTime()) * 54.0f;
        tremble.x = std::sin(shake_t) * 0.0018f;
        tremble.y = std::cos(shake_t * 1.17f) * 0.0018f;
    }

    // Idle grip sits exactly where the regular item rig puts the palm (same distance and
    // hand size as swords, tools and blocks); aiming only raises it, never toward the face.
    Vector3 bow_handle = Vector3Lerp({ -0.186f, -0.057f, 0.615f }, { -0.080f, -0.042f, 0.61f }, t_raise);
    bow_handle = Vector3Add(bow_handle, Vector3Scale(tremble, 0.35f));
    Vector3 aim_target = Vector3Lerp({ -0.05f, 0.015f, 2.20f }, { 0.00f, 0.00f, 2.05f }, t_raise);
    float bow_roll_deg = Lerp(22.0f, 30.0f, t_raise);
    float bow_scale = Lerp(0.365f, 0.405f, t_raise);

    Vector3 aim_dir = Vector3Normalize(Vector3Subtract(aim_target, bow_handle));
    Vector3 s = Vector3Normalize(Vector3CrossProduct(aim_dir, Vector3{ 0.0f, 1.0f, 0.0f }));
    Vector3 u = Vector3Normalize(Vector3CrossProduct(s, aim_dir));
    float roll_rad = bow_roll_deg * DEG2RAD;
    Vector3 u_r = Vector3Add(Vector3Scale(u, std::cos(roll_rad)), Vector3Scale(s, std::sin(roll_rad)));
    Vector3 e3 = Vector3Normalize(Vector3CrossProduct(aim_dir, u_r));

    const float sq = 0.70710678f;
    Vector3 c0 = Vector3Scale(Vector3Subtract(aim_dir, u_r), sq);
    Vector3 c1 = Vector3Scale(Vector3Add(aim_dir, u_r), sq);
    Vector3 c2 = e3;

    // Centroid of dark leather wrap on 128x128 bow sprites
    const float anchor_u = 0.663f;
    const float anchor_v = 0.636f;
    Vector3 nock_uv = Vector3Lerp({ 0.258f, 0.273f, 0.0f }, { 0.102f, 0.125f, 0.0f }, t_draw);
    Vector3 nock_rel = Vector3Scale(Vector3{ nock_uv.x - anchor_u, nock_uv.y - anchor_v, nock_uv.z }, bow_scale);
    Vector3 nock_cam = bow_handle;
    nock_cam = Vector3Add(nock_cam, Vector3Scale(c0, nock_rel.x));
    nock_cam = Vector3Add(nock_cam, Vector3Scale(c1, nock_rel.y));
    nock_cam = Vector3Add(nock_cam, Vector3Scale(c2, nock_rel.z));

    const ArticulatedModel* fp_art = GetPlayerArticulatedModel();
    // Same per-axis arm scale as the regular first-person item rig.
    const Vector3 kRigidArmScale = { 0.76f, 0.64f, 0.76f };

    rlPushMatrix();
        rlTranslatef(root_offset.x, root_offset.y, root_offset.z);
        if (bow_pull < 0.05f && state.swing_timer > 0.0f) {
            float pos_chop = std::max(0.0f, chop_val);
            float swing_fade = 1.0f - t_raise;
            rlTranslatef(pos_chop * 0.040f * swing_fade, pos_chop * 0.022f * swing_fade, pos_chop * 0.080f * swing_fade);
            rlRotatef(pos_chop * 18.0f * swing_fade, 1.0f, 0.0f, 0.0f);
        }

        if (bow_pull > 0.001f) {
            Vector3 dir_l = { -0.74f, 0.50f, 0.45f };
            Vector3 grip_l_idle = Vector3Add(bow_handle, { 0.36f, -0.28f, -0.10f });
            Vector3 grip_l_hold = Vector3Add(bow_handle, { 0.024f, -0.050f, -0.006f });
            Vector3 grip_l = Vector3Lerp(grip_l_idle, grip_l_hold, t_raise);
            DrawRigidArmToFist(fp_art, "arm_left", grip_l, dir_l, kRigidArmScale, light);
        }

        Vector3 dir_r = Vector3Lerp({ 0.44f, 0.44f, 0.78f }, { 0.78f, 0.44f, 0.44f }, t_raise);
        Vector3 grip_r_idle = Vector3Add(bow_handle, { -0.014f, -0.056f, -0.008f });
        Vector3 grip_r_pull = Vector3Add(nock_cam, Vector3Add({ -0.012f, -0.030f, -0.005f }, tremble));
        Vector3 grip_r = Vector3Lerp(grip_r_idle, grip_r_pull, t_pinch);
        DrawRigidArmToFist(fp_art, "arm_right", grip_r, dir_r, kRigidArmScale, light);

        Vector3 bow_axis = { 0.0f, 1.0f, 0.0f };
        float bow_ang_deg = 0.0f;
        AxisAngleFromBasis(c0, c1, c2, bow_axis, bow_ang_deg);
        unsigned char c_tool = (unsigned char)(255 * light);
        Color tint = { c_tool, c_tool, c_tool, 255 };

        rlPushMatrix();
            rlTranslatef(bow_handle.x, bow_handle.y, bow_handle.z);
            if (std::abs(bow_ang_deg) > 0.01f) {
                rlRotatef(bow_ang_deg, bow_axis.x, bow_axis.y, bow_axis.z);
            }
            Vector3 local_origin = { -anchor_u * bow_scale, -anchor_v * bow_scale, 0.0f };
            ItemModel3D::get().draw_bow(bow_pull, local_origin, { 0.0f, 0.0f, 0.0f },
                                        { bow_scale, bow_scale, bow_scale }, tint);
        rlPopMatrix();
    rlPopMatrix();
}

static bool IsRodLikeItem(uint8_t item_id) {
    return item_id == Config::ITEM_STICK || item_id == Config::ITEM_BONE || item_id == Config::ITEM_ARROW;
}

void DrawFirstPersonViewmodel(
    ViewmodelState& state,
    UI& ui,
    Texture2D spritesheet_tiles,
    Texture2D spritesheet_items,
    float light_intensity,
    bool is_mining,
    float mining_progress,
    bool is_grounded,
    float dt,
    float attack_charge,
    bool render_mesh,
    float walk_phase,
    float walk_amount,
    float crouch_amount
) {
    bool is_moving = is_grounded && (IsKeyDown(KEY_W) || IsKeyDown(KEY_A) || IsKeyDown(KEY_S) || IsKeyDown(KEY_D));
    if (walk_phase >= 0.0f) {
        float target_bob_x = std::cos(walk_phase) * 0.013f * walk_amount;
        float target_bob_y = -std::abs(std::sin(walk_phase)) * 0.012f * walk_amount;
        state.bob_x = Lerp(state.bob_x, target_bob_x, std::min(1.0f, 18.0f * dt));
        state.bob_y = Lerp(state.bob_y, target_bob_y, std::min(1.0f, 18.0f * dt));
    } else if (is_moving) {
        state.walk_bob_timer += dt * 9.0f;
        float target_bob_x = std::sin(state.walk_bob_timer) * 0.012f;
        float target_bob_y = std::abs(std::cos(state.walk_bob_timer)) * 0.010f;
        state.bob_x = Lerp(state.bob_x, target_bob_x, 15.0f * dt);
        state.bob_y = Lerp(state.bob_y, target_bob_y, 15.0f * dt);
    } else {
        state.bob_x = Lerp(state.bob_x, 0.0f, 10.0f * dt);
        state.bob_y = Lerp(state.bob_y, 0.0f, 10.0f * dt);
    }

    int current_tool_idx = (ui.selected_slot == 0) ? ui.selected_tool_idx : -2;
    if (ui.selected_slot != state.prev_slot || current_tool_idx != state.prev_tool_idx) {
        state.prev_slot = ui.selected_slot;
        state.prev_tool_idx = current_tool_idx;
        state.equip_anim = 0.0f;
    }
    if (state.equip_anim < 1.0f) {
        state.equip_anim = std::min(1.0f, state.equip_anim + dt * 6.0f);
    }
    float equip_y = (1.0f - state.equip_anim) * -0.32f;
    float cooldown_dip = (!is_mining && attack_charge < 1.0f) ? (1.0f - attack_charge) * -0.22f : 0.0f;

    if (is_mining) {
        state.swing_timer += dt * (1.0f / 0.22f);
        if (state.swing_timer >= 1.0f) state.swing_timer -= 1.0f;
    } else {
        if (IsMouseButtonPressed(MOUSE_LEFT_BUTTON) && state.swing_timer <= 0.0f) {
            state.swing_timer = 0.01f;
        }
        if (state.swing_timer > 0.0f) {
            state.swing_timer += dt * 4.8f;
            if (state.swing_timer >= 1.0f) state.swing_timer = 0.0f;
        }
    }

    float chop_val = 0.0f;
    if (state.swing_timer > 0.0f) {
        float t = state.swing_timer;
        if (t < 0.22f) {
            // Fase 1: impulso breve hacia arriba y atrás antes del golpe
            float k = t / 0.22f;
            chop_val = -0.25f * std::sin(k * PI * 0.5f);
        } else if (t < 0.58f) {
            // Fase 2: golpe frontal enérgico hacia el bloque
            float k = (t - 0.22f) / 0.36f;
            float smooth_k = k * k * (3.0f - 2.0f * k);
            chop_val = -0.25f + 1.25f * smooth_k;
        } else {
            // Fase 3: rebote amortiguado de regreso al reposo
            float k = (t - 0.58f) / 0.42f;
            float ease_out = 1.0f - (1.0f - k) * (1.0f - k);
            chop_val = 1.0f - ease_out;
        }
    }

    float bob_x = state.bob_x;
    float bob_y = state.bob_y;

    state.sway_x = Lerp(state.sway_x, 0.0f, std::min(1.0f, 12.0f * dt));
    state.sway_y = Lerp(state.sway_y, 0.0f, std::min(1.0f, 12.0f * dt));
    state.land_dip = Lerp(state.land_dip, 0.0f, std::min(1.0f, 10.0f * dt));
    state.hit_recoil = Lerp(state.hit_recoil, 0.0f, std::min(1.0f, 14.0f * dt));

    if (!render_mesh) {
        return;
    }

    Camera3D vm_cam = { 0 };
    vm_cam.position = { 0.0f, 0.0f, 0.0f };
    vm_cam.target = { 0.0f, 0.0f, 1.0f };
    vm_cam.up = { 0.0f, 1.0f, 0.0f };
    vm_cam.fovy = 54.0f;
    vm_cam.projection = CAMERA_PERSPECTIVE;

    BeginMode3D(vm_cam);
    rlDrawRenderBatchActive();
    glClear(GL_DEPTH_BUFFER_BIT);
    rlEnableDepthTest();
    rlEnableDepthMask();
    rlEnableBackfaceCulling();
    rlEnableColorBlend();

    float light = std::clamp(light_intensity, 0.25f, 1.0f);
    if (Config::DYNAMIC_HAND_LIGHT && ui.selected_slot >= 1 && ui.selected_slot <= 9) {
        const InventorySlot& hs = ui.slots[ui.selected_slot];
        if (hs.count > 0) {
            bool hand_glows = (hs.id == Config::TORCH || hs.id == Config::LAVA ||
                               hs.id == Config::FURNACE || hs.id == Config::FIREFLY_GRASS);
            if (!hand_glows && hs.id == 254 && ui.resolve_item_id(hs) == Config::ITEM_BUCKET_LAVA) {
                hand_glows = true;
            }
            if (hand_glows) {
                light = std::max(light, 0.92f);
            }
        }
    }

    float crouch_dip = std::clamp(crouch_amount, 0.0f, 1.0f) * 0.025f;

    uint8_t held_block = AIR;
    uint8_t held_item = 255;
    int held_mob_egg = -1;
    Config::ToolType held_tool_type = Config::TOOL_COUNT;
    Config::ToolTier held_tool_tier = Config::TIER_COUNT;
    bool holding_tool = false;
    bool holding_item = false;
    bool holding_block = false;

    if (ui.selected_slot == 0) {
        ToolSlot* t = ui.get_active_tool();
        if (t != nullptr) {
            holding_tool = true;
            held_tool_type = t->type;
            held_tool_tier = t->tier;
        }
    } else if (ui.selected_slot >= 1 && ui.selected_slot <= 9) {
        const InventorySlot& s = ui.slots[ui.selected_slot];
        if (s.count > 0) {
            if (s.id == 254) {
                for (auto& [iid, itype] : Config::ITEMS) {
                    if (itype.name == s.name) {
                        held_item = iid;
                        holding_item = true;
                        break;
                    }
                }
            } else if (s.id == 253) {
                held_mob_egg = ui.resolve_mob_spawn_id(s);
            } else if (s.id != AIR && Config::BLOCKS.count(s.id)) {
                held_block = s.id;
                holding_block = true;
            }
        }
    }

    if (holding_tool && held_tool_type == Config::TOOL_BOW) {
        Vector3 root_offset = {
            -bob_x + state.sway_x,
            bob_y + equip_y + cooldown_dip + state.sway_y - state.land_dip - crouch_dip,
            -state.hit_recoil
        };
        DrawFirstPersonBowRig(state, light, root_offset, chop_val);
        rlDrawRenderBatchActive();
        rlEnableDepthMask();
        rlEnableBackfaceCulling();
        EndMode3D();
        return;
    }

    rlPushMatrix();
        rlTranslatef(-0.28f - bob_x + state.sway_x, -0.20f + bob_y + equip_y + cooldown_dip + state.sway_y - state.land_dip - crouch_dip, 0.50f - state.hit_recoil);

        if (state.is_eating) {
            float eat_p = std::clamp(state.eat_progress, 0.0f, 1.0f);
            float raise_amt = std::min(1.0f, eat_p * 8.0f);
            float chew = std::sin(eat_p * 46.0f) * 0.012f * raise_amt;
            rlTranslatef(0.18f * raise_amt, 0.030f * raise_amt + chew, -0.20f * raise_amt);
            rlRotatef(-24.0f * raise_amt, 1.0f, 0.0f, 0.0f);
            rlRotatef(8.0f * raise_amt, 0.0f, 1.0f, 0.0f);
        }

        if (state.swing_timer > 0.0f) {
            float pos_chop = std::max(0.0f, chop_val);
            float wind_up = std::max(0.0f, -chop_val);
            // Minecraft-like swing: wind back a hair, then jab the held item toward the
            // block (away from the camera) instead of swinging it into the player's face.
            rlTranslatef(pos_chop * 0.055f - wind_up * 0.012f,
                         pos_chop * 0.030f - wind_up * 0.010f,
                         pos_chop * 0.120f + wind_up * 0.020f);
            rlRotatef(pos_chop * 24.0f - wind_up * 10.0f, 1.0f, 0.0f, 0.0f);
            rlRotatef(-pos_chop * 16.0f, 0.0f, 1.0f, 0.0f);
            rlRotatef(-pos_chop * 12.0f, 0.0f, 0.0f, 1.0f);
        }

        rlRotatef(-14.0f, 1.0f, 0.0f, 0.0f);
        rlRotatef(14.0f, 0.0f, 1.0f, 0.0f);
        rlRotatef(-4.0f, 0.0f, 0.0f, 1.0f);

        auto draw_shaded_box = [&](float x0, float y0, float z0, float x1, float y1, float z1, Color base_col) {
            Color c_top = ColorAlpha(ColorBrightness(base_col, 0.06f), 1.0f);
            Color c_front = ColorAlpha(ColorBrightness(base_col, -0.04f), 1.0f);
            Color c_right = ColorAlpha(ColorBrightness(base_col, -0.10f), 1.0f);
            Color c_left = ColorAlpha(ColorBrightness(base_col, -0.16f), 1.0f);
            Color c_bot = ColorAlpha(ColorBrightness(base_col, -0.28f), 1.0f);

            auto mul_light = [&](Color c) -> Color {
                return Color{ (unsigned char)(c.r * light), (unsigned char)(c.g * light), (unsigned char)(c.b * light), c.a };
            };
            c_top = mul_light(c_top);
            c_front = mul_light(c_front);
            c_right = mul_light(c_right);
            c_left = mul_light(c_left);
            c_bot = mul_light(c_bot);

            rlSetTexture(0);
            rlBegin(RL_QUADS);
                rlColor4ub(c_top.r, c_top.g, c_top.b, c_top.a);
                rlVertex3f(x0, y1, z0); rlVertex3f(x0, y1, z1); rlVertex3f(x1, y1, z1); rlVertex3f(x1, y1, z0);
                rlColor4ub(c_bot.r, c_bot.g, c_bot.b, c_bot.a);
                rlVertex3f(x0, y0, z1); rlVertex3f(x0, y0, z0); rlVertex3f(x1, y0, z0); rlVertex3f(x1, y0, z1);
                rlColor4ub(c_front.r, c_front.g, c_front.b, c_front.a);
                rlVertex3f(x0, y0, z1); rlVertex3f(x1, y0, z1); rlVertex3f(x1, y1, z1); rlVertex3f(x0, y1, z1);
                rlColor4ub(c_front.r, c_front.g, c_front.b, c_front.a);
                rlVertex3f(x1, y0, z0); rlVertex3f(x0, y0, z0); rlVertex3f(x0, y1, z0); rlVertex3f(x1, y1, z0);
                rlColor4ub(c_right.r, c_right.g, c_right.b, c_right.a);
                rlVertex3f(x1, y0, z1); rlVertex3f(x1, y0, z0); rlVertex3f(x1, y1, z0); rlVertex3f(x1, y1, z1);
                rlColor4ub(c_left.r, c_left.g, c_left.b, c_left.a);
                rlVertex3f(x0, y0, z0); rlVertex3f(x0, y0, z1); rlVertex3f(x0, y1, z1); rlVertex3f(x0, y1, z0);
            rlEnd();
        };

        const ArticulatedModel* fp_art = GetPlayerArticulatedModel();
        const ArticulatedPart* fp_arm = fp_art ? fp_art->find_part("arm_right") : nullptr;
        if (fp_arm && !fp_arm->tris.empty()) {
            rlPushMatrix();
                rlTranslatef(0.030f, 0.035f, -0.19f);
                rlRotatef(-90.0f, 1.0f, 0.0f, 0.0f);
                ArticulatedMeshLoader::draw_part_scaled_axes(*fp_arm, light, Vector3{ 0.76f, 0.64f, 0.76f });
                if (ui.armor_slots[Config::ARMOR_CHESTPLATE].equipped) {
                    if (const ArticulatedModel* am = GetArmorArticulatedModel(ui.armor_slots[Config::ARMOR_CHESTPLATE].tier)) {
                        if (const ArticulatedPart* ap = am->find_part("chest_arm_right")) {
                            ArticulatedMeshLoader::draw_part_scaled_axes(*ap, light, Vector3{ 0.76f, 0.64f, 0.76f });
                        }
                    }
                }
            rlPopMatrix();
        } else {
            draw_shaded_box(-0.065f, -0.065f, -0.50f, 0.065f, 0.065f, -0.16f, Color{ 234, 112, 34, 255 });
            draw_shaded_box(-0.060f, -0.060f, -0.16f, 0.060f, 0.060f, 0.06f, Color{ 247, 204, 162, 255 });
        }

        float tw = 1.0f / (float)Config::TILES_ATLAS_COLS;
        float th = 1.0f / (float)Config::TILES_ATLAS_ROWS;

        auto draw_tex_box = [&](float x0, float y0, float z0, float x1, float y1, float z1,
                                 int top_tx, int top_ty, int bot_tx, int bot_ty,
                                 int front_tx, int front_ty, int back_tx, int back_ty,
                                 int right_tx, int right_ty, int left_tx, int left_ty) {
            rlSetTexture(spritesheet_tiles.id);
            rlBegin(RL_QUADS);
                unsigned char c_t = (unsigned char)(255 * light);
                rlColor4ub(c_t, c_t, c_t, 255);
                auto uvs = Config::get_tile_uv(top_tx, top_ty);
                rlTexCoord2f(uvs[3].x, uvs[3].y); rlVertex3f(x0, y1, z0);
                rlTexCoord2f(uvs[0].x, uvs[0].y); rlVertex3f(x0, y1, z1);
                rlTexCoord2f(uvs[1].x, uvs[1].y); rlVertex3f(x1, y1, z1);
                rlTexCoord2f(uvs[2].x, uvs[2].y); rlVertex3f(x1, y1, z0);

                unsigned char c_b = (unsigned char)(140 * light);
                rlColor4ub(c_b, c_b, c_b, 255);
                uvs = Config::get_tile_uv(bot_tx, bot_ty);
                rlTexCoord2f(uvs[0].x, uvs[0].y); rlVertex3f(x0, y0, z1);
                rlTexCoord2f(uvs[3].x, uvs[3].y); rlVertex3f(x0, y0, z0);
                rlTexCoord2f(uvs[2].x, uvs[2].y); rlVertex3f(x1, y0, z0);
                rlTexCoord2f(uvs[1].x, uvs[1].y); rlVertex3f(x1, y0, z1);

                unsigned char c_f = (unsigned char)(215 * light);
                rlColor4ub(c_f, c_f, c_f, 255);
                uvs = Config::get_tile_uv(front_tx, front_ty);
                rlTexCoord2f(uvs[0].x, uvs[0].y); rlVertex3f(x0, y0, z1);
                rlTexCoord2f(uvs[1].x, uvs[1].y); rlVertex3f(x1, y0, z1);
                rlTexCoord2f(uvs[2].x, uvs[2].y); rlVertex3f(x1, y1, z1);
                rlTexCoord2f(uvs[3].x, uvs[3].y); rlVertex3f(x0, y1, z1);

                unsigned char c_bk = (unsigned char)(190 * light);
                rlColor4ub(c_bk, c_bk, c_bk, 255);
                uvs = Config::get_tile_uv(back_tx, back_ty);
                rlTexCoord2f(uvs[1].x, uvs[1].y); rlVertex3f(x1, y0, z0);
                rlTexCoord2f(uvs[0].x, uvs[0].y); rlVertex3f(x0, y0, z0);
                rlTexCoord2f(uvs[3].x, uvs[3].y); rlVertex3f(x0, y1, z0);
                rlTexCoord2f(uvs[2].x, uvs[2].y); rlVertex3f(x1, y1, z0);

                unsigned char c_r = (unsigned char)(200 * light);
                rlColor4ub(c_r, c_r, c_r, 255);
                uvs = Config::get_tile_uv(right_tx, right_ty);
                rlTexCoord2f(uvs[1].x, uvs[1].y); rlVertex3f(x1, y0, z1);
                rlTexCoord2f(uvs[0].x, uvs[0].y); rlVertex3f(x1, y0, z0);
                rlTexCoord2f(uvs[3].x, uvs[3].y); rlVertex3f(x1, y1, z0);
                rlTexCoord2f(uvs[2].x, uvs[2].y); rlVertex3f(x1, y1, z1);

                unsigned char c_l = (unsigned char)(175 * light);
                rlColor4ub(c_l, c_l, c_l, 255);
                uvs = Config::get_tile_uv(left_tx, left_ty);
                rlTexCoord2f(uvs[0].x, uvs[0].y); rlVertex3f(x0, y0, z0);
                rlTexCoord2f(uvs[1].x, uvs[1].y); rlVertex3f(x0, y0, z1);
                rlTexCoord2f(uvs[2].x, uvs[2].y); rlVertex3f(x0, y1, z1);
                rlTexCoord2f(uvs[3].x, uvs[3].y); rlVertex3f(x0, y1, z0);
            rlEnd();
            rlSetTexture(0);
        };

        Vector3 palm_grip = { 0.046f, 0.060f, 0.140f };
        // Minecraft-like hold: the tool is turned sideways in the grip (not shown flat
        // face-on to the camera) and rolled so the head sits up and to the left.
        Vector3 held_rot = { -18.0f, -60.0f, 48.0f };
        Vector3 held_scale = { 0.30f, 0.30f, 0.30f };
        Vector3 held_pos = SolveGripPosition(palm_grip, { 0.18f, 0.18f, 0.0f }, held_rot, held_scale);

        if (holding_tool) {
            unsigned char c_tool = (unsigned char)(255 * light);
            Color tint = { c_tool, c_tool, c_tool, 255 };
            ItemModel3D::get().draw_tool(held_tool_type, held_tool_tier, held_pos, held_rot, held_scale, tint);
        }
        else if (holding_item && held_item != 255 && Config::ITEMS.count(held_item)) {
            unsigned char c_item = (unsigned char)(255 * light);
            Color tint = { c_item, c_item, c_item, 255 };
            if (IsRodLikeItem(held_item)) {
                Vector3 rod_scale = { 0.22f, 0.22f, 0.22f };
                Vector3 rod_pos = SolveGripPosition(palm_grip, { 0.22f, 0.22f, 0.0f }, held_rot, rod_scale);
                ItemModel3D::get().draw_item(held_item, rod_pos, held_rot, rod_scale, tint);
            } else {
                Vector3 item_pos = { 0.068f, 0.086f, 0.168f };
                Vector3 item_rot = { -16.0f, -68.0f, 8.0f };
                Vector3 item_scale = { 0.19f, 0.19f, 0.19f };
                ItemModel3D::get().draw_item(held_item, item_pos, item_rot, item_scale, tint);
            }
        }
        else if (held_mob_egg >= 0) {
            unsigned char c_egg = (unsigned char)(255 * light);
            Color tint = { c_egg, c_egg, c_egg, 255 };
            Vector3 egg_pos = { 0.068f, 0.086f, 0.168f };
            Vector3 egg_rot = { -16.0f, -68.0f, 8.0f };
            Vector3 egg_scale = { 0.19f, 0.19f, 0.19f };
            ItemModel3D::get().draw_mob_egg(held_mob_egg, egg_pos, egg_rot, egg_scale, tint);
        }
        else if (holding_block && held_block != AIR && Config::BLOCKS.count(held_block)) {
            const auto& bt = Config::BLOCKS.at(held_block);
            bool is_plant = bt.transparent && Config::is_plant_block(held_block);

            Color block_tint = WHITE;
            if (bt.is_foliage || held_block == Config::LEAVES) {
                block_tint = Color{ 85, 168, 55, 255 };
            } else if (bt.is_grass || held_block == Config::GRASS || held_block == Config::TALL_GRASS) {
                block_tint = Color{ 117, 185, 68, 255 };
            }

            auto tint_c = [&](unsigned char light_v, Color t) -> Color {
                return Color{
                    (unsigned char)((light_v * t.r) / 255),
                    (unsigned char)((light_v * t.g) / 255),
                    (unsigned char)((light_v * t.b) / 255),
                    255
                };
            };

            if (is_plant) {
                auto uvs = Config::get_tile_uv(bt.tex_x, bt.tex_y);
                unsigned char c_plant = (unsigned char)(255 * light);
                Color col_p = tint_c(c_plant, block_tint);

                rlPushMatrix();
                    rlTranslatef(0.058f, 0.068f, 0.165f);
                    rlRotatef(18.0f, 1.0f, 0.0f, 0.0f);
                    rlRotatef(26.0f, 0.0f, 1.0f, 0.0f);
                    float ps_w = 0.110f;
                    float ps_h = 0.150f;
                    rlSetTexture(spritesheet_tiles.id);
                    rlBegin(RL_QUADS);
                        rlColor4ub(col_p.r, col_p.g, col_p.b, 255);
                        rlTexCoord2f(uvs[0].x, uvs[0].y); rlVertex3f(-ps_w*0.5f, 0.0f, -ps_w*0.5f);
                        rlTexCoord2f(uvs[1].x, uvs[1].y); rlVertex3f( ps_w*0.5f, 0.0f,  ps_w*0.5f);
                        rlTexCoord2f(uvs[2].x, uvs[2].y); rlVertex3f( ps_w*0.5f, ps_h,  ps_w*0.5f);
                        rlTexCoord2f(uvs[3].x, uvs[3].y); rlVertex3f(-ps_w*0.5f, ps_h, -ps_w*0.5f);

                        rlTexCoord2f(uvs[1].x, uvs[1].y); rlVertex3f( ps_w*0.5f, 0.0f,  ps_w*0.5f);
                        rlTexCoord2f(uvs[0].x, uvs[0].y); rlVertex3f(-ps_w*0.5f, 0.0f, -ps_w*0.5f);
                        rlTexCoord2f(uvs[3].x, uvs[3].y); rlVertex3f(-ps_w*0.5f, ps_h, -ps_w*0.5f);
                        rlTexCoord2f(uvs[2].x, uvs[2].y); rlVertex3f( ps_w*0.5f, ps_h,  ps_w*0.5f);

                        rlTexCoord2f(uvs[0].x, uvs[0].y); rlVertex3f(-ps_w*0.5f, 0.0f,  ps_w*0.5f);
                        rlTexCoord2f(uvs[1].x, uvs[1].y); rlVertex3f( ps_w*0.5f, 0.0f, -ps_w*0.5f);
                        rlTexCoord2f(uvs[2].x, uvs[2].y); rlVertex3f( ps_w*0.5f, ps_h, -ps_w*0.5f);
                        rlTexCoord2f(uvs[3].x, uvs[3].y); rlVertex3f(-ps_w*0.5f, ps_h,  ps_w*0.5f);

                        rlTexCoord2f(uvs[1].x, uvs[1].y); rlVertex3f( ps_w*0.5f, 0.0f, -ps_w*0.5f);
                        rlTexCoord2f(uvs[0].x, uvs[0].y); rlVertex3f(-ps_w*0.5f, 0.0f,  ps_w*0.5f);
                        rlTexCoord2f(uvs[3].x, uvs[3].y); rlVertex3f(-ps_w*0.5f, ps_h,  ps_w*0.5f);
                        rlTexCoord2f(uvs[2].x, uvs[2].y); rlVertex3f( ps_w*0.5f, ps_h, -ps_w*0.5f);
                    rlEnd();
                    rlSetTexture(0);
                rlPopMatrix();
            }
            else if (bt.shape == Config::SHAPE_TORCH) {
                rlPushMatrix();
                    rlTranslatef(0.044f, 0.025f, 0.145f);
                    rlRotatef(20.0f, 1.0f, 0.0f, 0.0f);
                    rlRotatef(-10.0f, 0.0f, 0.0f, 1.0f);
                    rlRotatef(15.0f, 0.0f, 1.0f, 0.0f);
                    unsigned char vc = (unsigned char)std::clamp((int)(255.0f * light), 0, 255);
                    DrawTorchMini3D(spritesheet_tiles, bt, 0.23f, static_cast<float>(GetTime()), Color{ vc, vc, vc, 255 });
                rlPopMatrix();
            }
            else if (bt.shape != Config::SHAPE_TERRAIN) {
                int def_tx = bt.tex_x, def_ty = bt.tex_y;
                int top_tx = bt.tex_top_x >= 0 ? bt.tex_top_x : def_tx, top_ty = bt.tex_top_y >= 0 ? bt.tex_top_y : def_ty;
                int bot_tx = bt.tex_bottom_x >= 0 ? bt.tex_bottom_x : def_tx, bot_ty = bt.tex_bottom_y >= 0 ? bt.tex_bottom_y : def_ty;
                int front_tx = bt.tex_front_x >= 0 ? bt.tex_front_x : def_tx, front_ty = bt.tex_front_y >= 0 ? bt.tex_front_y : def_ty;

                rlPushMatrix();
                    rlTranslatef(0.076f, 0.104f, 0.178f);
                    rlRotatef(45.0f, 0.0f, 1.0f, 0.0f);
                    rlRotatef(22.0f, 1.0f, 0.0f, 0.0f);
                    rlRotatef(-10.0f, 0.0f, 0.0f, 1.0f);

                    float scale = 0.58f;
                    if (bt.shape == Config::SHAPE_CHEST) {
                        rlRotatef(-90.0f, 0.0f, 1.0f, 0.0f);
                        unsigned char vc = (unsigned char)std::clamp((int)(255.0f * light), 0, 255);
                        DrawChestMini3D(spritesheet_tiles, bt, 0.145f, Color{ vc, vc, vc, 255 });
                    } else if (bt.shape == Config::SHAPE_DOOR) {
                        rlRotatef(-75.0f, 0.0f, 1.0f, 0.0f);
                        rlRotatef(8.0f, 1.0f, 0.0f, 0.0f);
                        rlTranslatef(0.0f, -0.01f, 0.0f);
                        unsigned char vc = (unsigned char)std::clamp((int)(255.0f * light), 0, 255);
                        DrawDoorMini3D(spritesheet_tiles, bt, 0.105f, Color{ vc, vc, vc, 255 });
                    } else if (!bt.elements.empty()) {
                        float unit = 0.16f * scale / 16.0f;
                        for (const auto& elem : bt.elements) {
                            float x0 = (elem.from.x - 8.0f) * unit;
                            float y0 = (elem.from.y - 8.0f) * unit;
                            float z0 = (elem.from.z - 8.0f) * unit;
                            float x1 = (elem.to.x - 8.0f) * unit;
                            float y1 = (elem.to.y - 8.0f) * unit;
                            float z1 = (elem.to.z - 8.0f) * unit;

                            int top_x = elem.faces[Config::FACE_UP].tex_x >= 0 ? elem.faces[Config::FACE_UP].tex_x : def_tx;
                            int top_y = elem.faces[Config::FACE_UP].tex_y >= 0 ? elem.faces[Config::FACE_UP].tex_y : def_ty;
                            int bot_x = elem.faces[Config::FACE_DOWN].tex_x >= 0 ? elem.faces[Config::FACE_DOWN].tex_x : def_tx;
                            int bot_y = elem.faces[Config::FACE_DOWN].tex_y >= 0 ? elem.faces[Config::FACE_DOWN].tex_y : def_ty;
                            int front_x = elem.faces[Config::FACE_SOUTH].tex_x >= 0 ? elem.faces[Config::FACE_SOUTH].tex_x : def_tx;
                            int front_y = elem.faces[Config::FACE_SOUTH].tex_y >= 0 ? elem.faces[Config::FACE_SOUTH].tex_y : def_ty;
                            int back_x = elem.faces[Config::FACE_NORTH].tex_x >= 0 ? elem.faces[Config::FACE_NORTH].tex_x : def_tx;
                            int back_y = elem.faces[Config::FACE_NORTH].tex_y >= 0 ? elem.faces[Config::FACE_NORTH].tex_y : def_ty;
                            int left_x = elem.faces[Config::FACE_WEST].tex_x >= 0 ? elem.faces[Config::FACE_WEST].tex_x : def_tx;
                            int left_y = elem.faces[Config::FACE_WEST].tex_y >= 0 ? elem.faces[Config::FACE_WEST].tex_y : def_ty;
                            int right_x = elem.faces[Config::FACE_EAST].tex_x >= 0 ? elem.faces[Config::FACE_EAST].tex_x : def_tx;
                            int right_y = elem.faces[Config::FACE_EAST].tex_y >= 0 ? elem.faces[Config::FACE_EAST].tex_y : def_ty;

                            draw_tex_box(x0, y0, z0, x1, y1, z1, top_x, top_y, bot_x, bot_y, front_x, front_y, back_x, back_y, right_x, right_y, left_x, left_y);
                        }
                    } else if (bt.shape == Config::SHAPE_TORCH) {
                        draw_tex_box(-0.02f, -0.14f, -0.02f, 0.02f, 0.14f, 0.02f, def_tx, def_ty, def_tx, def_ty, def_tx, def_ty, def_tx, def_ty, def_tx, def_ty, def_tx, def_ty);
                    } else if (bt.shape == Config::SHAPE_STAIRS) {
                        float cs = 0.06f * scale;
                        draw_tex_box(-cs, -cs, -cs, cs, 0.0f, cs, top_tx, top_ty, bot_tx, bot_ty, front_tx, front_ty, def_tx, def_ty, def_tx, def_ty, def_tx, def_ty);
                        draw_tex_box(-cs, 0.0f, 0.0f, cs, cs, cs, top_tx, top_ty, bot_tx, bot_ty, front_tx, front_ty, def_tx, def_ty, def_tx, def_ty, def_tx, def_ty);
                    } else if (bt.shape == Config::SHAPE_CHEST) {
                        float cs = 0.07f * scale;
                        int latch_tx = bt.tex_latch_x >= 0 ? bt.tex_latch_x : 2;
                        int latch_ty = bt.tex_latch_y >= 0 ? bt.tex_latch_y : 3;
                        draw_tex_box(-0.02f*scale, -0.02f*scale, cs, 0.02f*scale, 0.04f*scale, cs + 0.02f*scale, latch_tx, latch_ty, latch_tx, latch_ty, latch_tx, latch_ty, latch_tx, latch_ty, latch_tx, latch_ty, latch_tx, latch_ty);
                        draw_tex_box(-cs, -cs, -cs, cs, cs, cs, top_tx, top_ty, bot_tx, bot_ty, front_tx, front_ty, def_tx, def_ty, def_tx, def_ty, def_tx, def_ty);
                    } else if (bt.shape == Config::SHAPE_BED) {
                        rlRotatef(-28.0f, 0.0f, 1.0f, 0.0f);
                        rlRotatef(10.0f, 1.0f, 0.0f, 0.0f);
                        rlTranslatef(0.0f, -0.01f, 0.0f);
                        unsigned char vc = (unsigned char)std::clamp((int)(255.0f * light), 0, 255);
                        DrawBedMini3D(spritesheet_tiles, bt, 0.056f, Color{ vc, vc, vc, 255 });
                    } else if (bt.shape == Config::SHAPE_FENCE) {
                        rlRotatef(-22.0f, 0.0f, 1.0f, 0.0f);
                        rlRotatef(8.0f, 1.0f, 0.0f, 0.0f);
                        rlTranslatef(0.0f, -0.01f, 0.0f);
                        unsigned char vc = (unsigned char)std::clamp((int)(255.0f * light), 0, 255);
                        DrawFenceMini3D(spritesheet_tiles, bt, 0.145f, Color{ vc, vc, vc, 255 });
                    } else if (bt.shape == Config::SHAPE_FENCE_GATE) {
                        rlRotatef(-22.0f, 0.0f, 1.0f, 0.0f);
                        rlRotatef(8.0f, 1.0f, 0.0f, 0.0f);
                        rlTranslatef(0.0f, -0.01f, 0.0f);
                        unsigned char vc = (unsigned char)std::clamp((int)(255.0f * light), 0, 255);
                        DrawFenceGateMini3D(spritesheet_tiles, bt, 0.145f, Color{ vc, vc, vc, 255 });
                    } else {
                        float cs = 0.08f * scale;
                        draw_tex_box(-cs, -cs, -cs, cs, cs, cs, top_tx, top_ty, bot_tx, bot_ty, front_tx, front_ty, def_tx, def_ty, def_tx, def_ty, def_tx, def_ty);
                    }
                rlPopMatrix();
            }
            else {
                rlPushMatrix();
                    rlTranslatef(0.076f, 0.104f, 0.178f);
                    rlRotatef(32.0f, 0.0f, 1.0f, 0.0f);
                    rlRotatef(18.0f, 1.0f, 0.0f, 0.0f);
                    DrawNaturalBlockMini3D(spritesheet_tiles, held_block, bt, 0.92f, light, true);
                rlPopMatrix();
            }
        }

    rlPopMatrix();

    rlDrawRenderBatchActive();
    rlEnableDepthMask();
    rlEnableBackfaceCulling();
    EndMode3D();
}

struct SkinUV {
    float u0, v0, u1, v1;
};

static SkinUV MakeSkinUV(int px, int py, int pw, int ph) {
    const float S = 128.0f;
    const float eps = 0.04f; // evita sangrado en bordes del atlas 128x128
    return {
        (px + eps) / S,
        (py + eps) / S,
        (px + pw - eps) / S,
        (py + ph - eps) / S
    };
}

static Texture2D s_player_tex = { 0 };
static ArticulatedModel s_armor_art_models[Config::ARMOR_TIER_COUNT];
static bool s_armor_art_loaded[Config::ARMOR_TIER_COUNT] = {};
static bool s_armor_art_ok[Config::ARMOR_TIER_COUNT] = {};
static RenderTexture2D s_inv_preview_raw = { 0 };
static RenderTexture2D s_inv_preview_rt = { 0 };
static Shader s_inv_preview_pa_shader = { 0 };
static int s_inv_pa_color_loc = -1;
static int s_inv_pa_depth_loc = -1;
static int s_inv_pa_pal_loc = -1;
static int s_inv_pa_res_loc = -1;
static int s_inv_pa_near_loc = -1;
static int s_inv_pa_far_loc = -1;
static int s_inv_pa_has_pal_loc = -1;
static Texture2D s_armor_slot_silhouettes = { 0 };
static Texture2D s_natural_icons_tex = { 0 };
static std::unordered_map<uint8_t, Rectangle> s_natural_icon_rects;
static ArticulatedModel s_player_art_model;
static bool s_player_art_loaded = false;
static bool s_player_art_ok = false;

static const ArticulatedModel* GetArmorArticulatedModel(Config::ArmorTier tier) {
    int idx = std::clamp((int)tier, 0, (int)Config::ARMOR_TIER_COUNT - 1);
    if (!s_armor_art_loaded[idx]) {
        s_armor_art_loaded[idx] = true;
        static const char* kArmorObjPaths[Config::ARMOR_TIER_COUNT] = {
            "assets/models/armor_leather.obj",
            "assets/models/armor_iron.obj",
            "assets/models/armor_silver.obj",
            "assets/models/armor_gold.obj",
            "assets/models/armor_diamond.obj",
        };
        if (std::filesystem::exists(kArmorObjPaths[idx])) {
            s_armor_art_ok[idx] = ArticulatedMeshLoader::load_obj(kArmorObjPaths[idx], s_armor_art_models[idx]);
        } else {
            s_armor_art_ok[idx] = false;
        }
    }
    return s_armor_art_ok[idx] ? &s_armor_art_models[idx] : nullptr;
}

static const ArticulatedModel* GetPlayerArticulatedModel() {
    if (!s_player_art_loaded) {
        s_player_art_loaded = true;
        if (std::filesystem::exists("assets/models/player.obj")) {
            s_player_art_ok = ArticulatedMeshLoader::load_obj("assets/models/player.obj", s_player_art_model);
        } else {
            s_player_art_ok = false;
        }
    }
    return s_player_art_ok ? &s_player_art_model : nullptr;
}

static Texture2D GetPlayerSkinTexture() {
    if (s_player_tex.id != 0) return s_player_tex;

    if (std::filesystem::exists("assets/textures/entity/player.png")) {
        s_player_tex = LoadTexture("assets/textures/entity/player.png");
        if (s_player_tex.id > 0) {
            SetTextureFilter(s_player_tex, TEXTURE_FILTER_POINT);
            SetTextureWrap(s_player_tex, TEXTURE_WRAP_CLAMP);
            return s_player_tex;
        }
    }

    std::vector<Color> pixels(128 * 128, BLANK);

    auto pset = [&](int x, int y, Color c) {
        if (x >= 0 && x < 128 && y >= 0 && y < 128) {
            pixels[y * 128 + x] = c;
        }
    };
    auto fill_rect = [&](int x0, int y0, int w, int h, Color c) {
        for (int y = y0; y < y0 + h; y++)
            for (int x = x0; x < x0 + w; x++)
                pset(x, y, c);
    };

    const Color skin_base   = { 247, 204, 162, 255 };
    const Color skin_hi     = { 255, 226, 192, 255 };
    const Color skin_sh     = { 228, 179, 134, 255 };
    const Color cheek_blush = { 242, 176, 144, 255 };

    const Color hair_base   = { 198, 134, 66,  255 };
    const Color hair_hi     = { 216, 154, 84,  255 };
    const Color hair_sh     = { 168, 108, 46,  255 };

    const Color eye_col     = { 92,  54,  30,  255 };

    const Color tunic_base  = { 234, 112, 34,  255 };
    const Color tunic_hi    = { 246, 138, 64,  255 };
    const Color tunic_sh    = { 202, 86,  18,  255 };
    const Color collar_col  = { 245, 226, 202, 255 };

    const Color belt_base   = { 138, 84,  42,  255 };
    const Color gold_base   = { 244, 196, 78,  255 };

    const Color pants_base  = { 223, 192, 150, 255 };
    const Color pants_hi    = { 238, 210, 172, 255 };
    const Color pants_sh    = { 196, 162, 118, 255 };

    const Color boot_cuff   = { 206, 142, 80,  255 };
    const Color boot_base   = { 180, 116, 56,  255 };
    const Color boot_sh     = { 136, 82,  36,  255 };

    // 1. CABEZA (y=0..15) estilo limpio Kenney
    fill_rect(0, 0, 16, 16, skin_base);
    fill_rect(0, 15, 16, 1, skin_sh);
    fill_rect(0, 0, 1, 16, skin_sh);
    fill_rect(15, 0, 1, 16, skin_sh);
    fill_rect(3, 4, 10, 2, skin_hi);
    fill_rect(0, 0, 16, 2, hair_base);
    fill_rect(1, 0, 14, 1, hair_hi);
    fill_rect(0, 2, 3, 2, hair_base);
    fill_rect(13, 2, 3, 2, hair_base);
    fill_rect(4, 2, 4, 1, hair_base);
    fill_rect(2, 3, 12, 1, skin_sh);
    fill_rect(4, 7, 2, 3, eye_col);
    fill_rect(10, 7, 2, 3, eye_col);
    fill_rect(3, 10, 2, 1, cheek_blush);
    fill_rect(11, 10, 2, 1, cheek_blush);
    fill_rect(7, 12, 2, 1, skin_sh);

    fill_rect(16, 0, 16, 16, hair_base);
    fill_rect(17, 1, 14, 3, hair_hi);
    fill_rect(16, 14, 16, 2, hair_sh);

    fill_rect(32, 0, 16, 16, skin_base);
    fill_rect(32, 15, 16, 1, skin_sh);
    fill_rect(32, 0, 16, 4, hair_base);
    fill_rect(41, 0, 7, 15, hair_base);
    fill_rect(38, 4, 5, 5, hair_base);
    fill_rect(38, 8, 2, 3, skin_sh);

    fill_rect(48, 0, 16, 16, hair_base);
    fill_rect(50, 2, 12, 12, hair_hi);
    fill_rect(64, 0, 16, 16, skin_sh);
    fill_rect(80, 0, 16, 16, hair_hi);
    fill_rect(96, 0, 16, 16, hair_base);
    fill_rect(96, 14, 16, 2, hair_sh);

    // 2. TORSO (y=20..43)
    fill_rect(0, 20, 16, 24, tunic_base);
    fill_rect(0, 20, 1, 24, tunic_sh);
    fill_rect(15, 20, 1, 24, tunic_sh);
    fill_rect(2, 22, 12, 10, tunic_hi);
    fill_rect(6, 20, 4, 2, skin_base);
    fill_rect(5, 20, 1, 2, collar_col);
    fill_rect(10, 20, 1, 2, collar_col);
    fill_rect(6, 22, 4, 1, collar_col);
    fill_rect(0, 38, 16, 3, belt_base);
    fill_rect(6, 38, 4, 3, gold_base);
    fill_rect(0, 41, 16, 3, tunic_sh);

    fill_rect(16, 20, 16, 24, tunic_base);
    fill_rect(16, 20, 1, 24, tunic_sh);
    fill_rect(31, 20, 1, 24, tunic_sh);
    fill_rect(18, 22, 12, 12, tunic_hi);
    fill_rect(16, 38, 16, 3, belt_base);
    fill_rect(16, 41, 16, 3, tunic_sh);

    fill_rect(32, 20, 8, 24, tunic_base);
    fill_rect(32, 20, 1, 24, tunic_sh);
    fill_rect(39, 20, 1, 24, tunic_sh);
    fill_rect(32, 38, 8, 3, belt_base);
    fill_rect(32, 41, 8, 3, tunic_sh);
    fill_rect(40, 20, 16, 8, tunic_hi);
    fill_rect(45, 22, 6, 4, collar_col);
    fill_rect(56, 20, 16, 8, pants_sh);

    // 3. BRAZOS (y=48..71)
    for (int side = 0; side < 3; side++) {
        int ox = side * 8;
        fill_rect(ox, 48, 8, 9, tunic_base);
        fill_rect(ox, 48, 1, 9, tunic_sh);
        fill_rect(ox + 7, 48, 1, 9, tunic_sh);
        fill_rect(ox + 2, 49, 4, 6, tunic_hi);
        fill_rect(ox, 56, 8, 1, tunic_sh);
        fill_rect(ox, 57, 8, 15, skin_base);
        fill_rect(ox, 57, 1, 15, skin_sh);
        fill_rect(ox + 7, 57, 1, 15, skin_sh);
        fill_rect(ox + 2, 59, 4, 10, skin_hi);
        fill_rect(ox, 71, 8, 1, skin_sh);
    }
    fill_rect(24, 48, 8, 8, tunic_hi);
    fill_rect(32, 48, 8, 8, skin_sh);

    // 4. PIERNAS Y BOTAS (y=76..91)
    for (int side = 0; side < 3; side++) {
        int ox = side * 8;
        fill_rect(ox, 76, 8, 16, pants_base);
        fill_rect(ox, 76, 1, 16, pants_sh);
        fill_rect(ox + 7, 76, 1, 16, pants_sh);
        fill_rect(ox + 2, 78, 4, 11, pants_hi);
        fill_rect(ox, 91, 8, 1, pants_sh);
    }
    fill_rect(24, 76, 8, 8, pants_sh);

    for (int side = 0; side < 3; side++) {
        int ox = 32 + side * 8;
        fill_rect(ox, 76, 8, 2, boot_cuff);
        fill_rect(ox, 78, 8, 4, boot_base);
        fill_rect(ox, 82, 8, 2, boot_sh);
        fill_rect(ox, 78, 1, 4, boot_sh);
        fill_rect(ox + 7, 78, 1, 4, boot_sh);
    }
    fill_rect(56, 76, 8, 8, boot_base);
    fill_rect(64, 76, 8, 8, boot_sh);

    Image img = { 0 };
    img.data = pixels.data();
    img.width = 128;
    img.height = 128;
    img.mipmaps = 1;
    img.format = PIXELFORMAT_UNCOMPRESSED_R8G8B8A8;

    s_player_tex = LoadTextureFromImage(img);
    SetTextureFilter(s_player_tex, TEXTURE_FILTER_POINT);
    SetTextureWrap(s_player_tex, TEXTURE_WRAP_CLAMP);
    return s_player_tex;
}

void ReloadPlayerSkinTexture() {
    if (s_player_tex.id != 0 && IsWindowReady()) {
        UnloadTexture(s_player_tex);
    }
    s_player_tex = { 0 };
    if (s_inv_preview_raw.id != 0 && IsWindowReady()) {
        rlUnloadFramebuffer(s_inv_preview_raw.id);
        if (s_inv_preview_raw.texture.id != 0) rlUnloadTexture(s_inv_preview_raw.texture.id);
        if (s_inv_preview_raw.depth.id != 0) rlUnloadTexture(s_inv_preview_raw.depth.id);
    }
    s_inv_preview_raw = { 0 };
    if (s_inv_preview_rt.id != 0 && IsWindowReady()) {
        UnloadRenderTexture(s_inv_preview_rt);
    }
    s_inv_preview_rt = { 0 };
    if (s_inv_preview_pa_shader.id != 0 && IsWindowReady()) {
        UnloadShader(s_inv_preview_pa_shader);
    }
    s_inv_preview_pa_shader = { 0 };
    s_inv_pa_color_loc = s_inv_pa_depth_loc = s_inv_pa_pal_loc = -1;
    s_inv_pa_res_loc = s_inv_pa_near_loc = s_inv_pa_far_loc = s_inv_pa_has_pal_loc = -1;
    if (s_armor_slot_silhouettes.id != 0 && IsWindowReady()) {
        UnloadTexture(s_armor_slot_silhouettes);
    }
    s_armor_slot_silhouettes = { 0 };
    if (s_natural_icons_tex.id != 0 && IsWindowReady()) {
        UnloadTexture(s_natural_icons_tex);
    }
    s_natural_icons_tex = { 0 };
    s_natural_icon_rects.clear();
    for (int i = 0; i < (int)Config::ARMOR_TIER_COUNT; ++i) {
        s_armor_art_loaded[i] = false;
        s_armor_art_ok[i] = false;
    }
    s_player_art_loaded = false;
    s_player_art_ok = false;
}

void DrawThirdPersonPlayer(
    const ThirdPersonPlayerParams& p,
    const ViewmodelState& vm_state,
    UI& ui,
    Texture2D spritesheet_tiles,
    Texture2D spritesheet_items
) {
    rlDrawRenderBatchActive();
    rlEnableDepthTest();
    rlEnableDepthMask();
    rlEnableBackfaceCulling();
    rlSetTexture(0);

    Texture2D skin_tex = GetPlayerSkinTexture();

    float light = std::clamp(p.light, 0.16f, 1.0f);
    float hurt_m = std::clamp(p.hurt_flash, 0.0f, 1.0f);

    auto shade_and_tint = [&](Color base, float mul) -> Color {
        float r = (base.r * (1.0f - hurt_m * 0.65f) + 235.0f * (hurt_m * 0.65f)) * light * mul;
        float g = (base.g * (1.0f - hurt_m * 0.65f) + 60.0f  * (hurt_m * 0.65f)) * light * mul;
        float b = (base.b * (1.0f - hurt_m * 0.65f) + 60.0f  * (hurt_m * 0.65f)) * light * mul;
        return Color{
            (unsigned char)std::clamp((int)r, 0, 255),
            (unsigned char)std::clamp((int)g, 0, 255),
            (unsigned char)std::clamp((int)b, 0, 255),
            base.a
        };
    };

    auto draw_part_box = [&](float x0, float y0, float z0, float x1, float y1, float z1, Color base_col) {
        Color c_top   = shade_and_tint(base_col, 1.00f);
        Color c_front = shade_and_tint(base_col, 0.88f);
        Color c_back  = shade_and_tint(base_col, 0.80f);
        Color c_side  = shade_and_tint(base_col, 0.74f);
        Color c_bot   = shade_and_tint(base_col, 0.58f);

        rlSetTexture(0);
        rlBegin(RL_QUADS);
            rlColor4ub(c_top.r, c_top.g, c_top.b, c_top.a);
            rlVertex3f(x0, y1, z0); rlVertex3f(x0, y1, z1); rlVertex3f(x1, y1, z1); rlVertex3f(x1, y1, z0);
            rlColor4ub(c_bot.r, c_bot.g, c_bot.b, c_bot.a);
            rlVertex3f(x0, y0, z1); rlVertex3f(x0, y0, z0); rlVertex3f(x1, y0, z0); rlVertex3f(x1, y0, z1);
            rlColor4ub(c_front.r, c_front.g, c_front.b, c_front.a);
            rlVertex3f(x0, y0, z1); rlVertex3f(x1, y0, z1); rlVertex3f(x1, y1, z1); rlVertex3f(x0, y1, z1);
            rlColor4ub(c_back.r, c_back.g, c_back.b, c_back.a);
            rlVertex3f(x1, y0, z0); rlVertex3f(x0, y0, z0); rlVertex3f(x0, y1, z0); rlVertex3f(x1, y1, z0);
            rlColor4ub(c_side.r, c_side.g, c_side.b, c_side.a);
            rlVertex3f(x1, y0, z1); rlVertex3f(x1, y0, z0); rlVertex3f(x1, y1, z0); rlVertex3f(x1, y1, z1);
            rlVertex3f(x0, y0, z0); rlVertex3f(x0, y0, z1); rlVertex3f(x0, y1, z1); rlVertex3f(x0, y1, z0);
        rlEnd();
    };

    auto draw_tex_box_with = [&](Texture2D tex, float x0, float y0, float z0, float x1, float y1, float z1,
                                 SkinUV uv_top, SkinUV uv_bot, SkinUV uv_front, SkinUV uv_back,
                                 SkinUV uv_left, SkinUV uv_right) {
        if (tex.id == 0) return;
        Color c_top   = shade_and_tint(WHITE, 1.00f);
        Color c_front = shade_and_tint(WHITE, 0.92f);
        Color c_back  = shade_and_tint(WHITE, 0.84f);
        Color c_side  = shade_and_tint(WHITE, 0.78f);
        Color c_bot   = shade_and_tint(WHITE, 0.62f);

        rlSetTexture(tex.id);
        rlBegin(RL_QUADS);
            // +Y Top
            rlColor4ub(c_top.r, c_top.g, c_top.b, c_top.a);
            rlTexCoord2f(uv_top.u0, uv_top.v0); rlVertex3f(x0, y1, z0);
            rlTexCoord2f(uv_top.u0, uv_top.v1); rlVertex3f(x0, y1, z1);
            rlTexCoord2f(uv_top.u1, uv_top.v1); rlVertex3f(x1, y1, z1);
            rlTexCoord2f(uv_top.u1, uv_top.v0); rlVertex3f(x1, y1, z0);

            // -Y Bottom
            rlColor4ub(c_bot.r, c_bot.g, c_bot.b, c_bot.a);
            rlTexCoord2f(uv_bot.u0, uv_bot.v0); rlVertex3f(x0, y0, z1);
            rlTexCoord2f(uv_bot.u0, uv_bot.v1); rlVertex3f(x0, y0, z0);
            rlTexCoord2f(uv_bot.u1, uv_bot.v1); rlVertex3f(x1, y0, z0);
            rlTexCoord2f(uv_bot.u1, uv_bot.v0); rlVertex3f(x1, y0, z1);

            // +Z Front
            rlColor4ub(c_front.r, c_front.g, c_front.b, c_front.a);
            rlTexCoord2f(uv_front.u1, uv_front.v1); rlVertex3f(x0, y0, z1);
            rlTexCoord2f(uv_front.u0, uv_front.v1); rlVertex3f(x1, y0, z1);
            rlTexCoord2f(uv_front.u0, uv_front.v0); rlVertex3f(x1, y1, z1);
            rlTexCoord2f(uv_front.u1, uv_front.v0); rlVertex3f(x0, y1, z1);

            // -Z Back
            rlColor4ub(c_back.r, c_back.g, c_back.b, c_back.a);
            rlTexCoord2f(uv_back.u1, uv_back.v1); rlVertex3f(x1, y0, z0);
            rlTexCoord2f(uv_back.u0, uv_back.v1); rlVertex3f(x0, y0, z0);
            rlTexCoord2f(uv_back.u0, uv_back.v0); rlVertex3f(x0, y1, z0);
            rlTexCoord2f(uv_back.u1, uv_back.v0); rlVertex3f(x1, y1, z0);

            // +X Left side (u0=+Z front, u1=-Z back)
            rlColor4ub(c_side.r, c_side.g, c_side.b, c_side.a);
            rlTexCoord2f(uv_left.u0, uv_left.v1); rlVertex3f(x1, y0, z1);
            rlTexCoord2f(uv_left.u1, uv_left.v1); rlVertex3f(x1, y0, z0);
            rlTexCoord2f(uv_left.u1, uv_left.v0); rlVertex3f(x1, y1, z0);
            rlTexCoord2f(uv_left.u0, uv_left.v0); rlVertex3f(x1, y1, z1);

            // -X Right side (u0=+Z front, u1=-Z back)
            rlTexCoord2f(uv_right.u1, uv_right.v1); rlVertex3f(x0, y0, z0);
            rlTexCoord2f(uv_right.u0, uv_right.v1); rlVertex3f(x0, y0, z1);
            rlTexCoord2f(uv_right.u0, uv_right.v0); rlVertex3f(x0, y1, z1);
            rlTexCoord2f(uv_right.u1, uv_right.v0); rlVertex3f(x0, y1, z0);
        rlEnd();
        rlSetTexture(0);
    };

    auto draw_tex_box = [&](float x0, float y0, float z0, float x1, float y1, float z1,
                            SkinUV uv_top, SkinUV uv_bot, SkinUV uv_front, SkinUV uv_back,
                            SkinUV uv_left, SkinUV uv_right) {
        draw_tex_box_with(skin_tex, x0, y0, z0, x1, y1, z1, uv_top, uv_bot, uv_front, uv_back, uv_left, uv_right);
    };

    const SkinUV uv_head_front = MakeSkinUV(0,  0, 16, 16);
    const SkinUV uv_head_back  = MakeSkinUV(16, 0, 16, 16);
    const SkinUV uv_head_side  = MakeSkinUV(32, 0, 16, 16);
    const SkinUV uv_head_top   = MakeSkinUV(48, 0, 16, 16);
    const SkinUV uv_head_bot   = MakeSkinUV(64, 0, 16, 16);
    const SkinUV uv_hair_cap   = MakeSkinUV(80, 0, 16, 16);
    const SkinUV uv_hair_side  = MakeSkinUV(96, 0, 16, 16);

    const SkinUV uv_torso_front = MakeSkinUV(0,  20, 16, 24);
    const SkinUV uv_torso_back  = MakeSkinUV(16, 20, 16, 24);
    const SkinUV uv_torso_side  = MakeSkinUV(32, 20,  8, 24);
    const SkinUV uv_torso_top   = MakeSkinUV(40, 20, 16,  8);
    const SkinUV uv_torso_bot   = MakeSkinUV(56, 20, 16,  8);

    const SkinUV uv_arm_front = MakeSkinUV(0,  48, 8, 24);
    const SkinUV uv_arm_back  = MakeSkinUV(8,  48, 8, 24);
    const SkinUV uv_arm_side  = MakeSkinUV(16, 48, 8, 24);
    const SkinUV uv_arm_top   = MakeSkinUV(24, 48, 8,  8);
    const SkinUV uv_arm_bot   = MakeSkinUV(32, 48, 8,  8);

    const SkinUV uv_leg_front = MakeSkinUV(0,  76, 8, 16);
    const SkinUV uv_leg_back  = MakeSkinUV(8,  76, 8, 16);
    const SkinUV uv_leg_side  = MakeSkinUV(16, 76, 8, 16);
    const SkinUV uv_leg_top   = MakeSkinUV(24, 76, 8,  8);

    const SkinUV uv_boot_front = MakeSkinUV(32, 76, 8, 8);
    const SkinUV uv_boot_side  = MakeSkinUV(40, 76, 8, 8);
    const SkinUV uv_boot_back  = MakeSkinUV(48, 76, 8, 8);
    const SkinUV uv_boot_top   = MakeSkinUV(56, 76, 8, 8);
    const SkinUV uv_boot_bot   = MakeSkinUV(64, 76, 8, 8);

    const auto& arm_helm = ui.armor_slots[Config::ARMOR_HELMET];
    const auto& arm_ch   = ui.armor_slots[Config::ARMOR_CHESTPLATE];
    const auto& arm_leg  = ui.armor_slots[Config::ARMOR_LEGGINGS];
    const auto& arm_boot = ui.armor_slots[Config::ARMOR_BOOTS];
    const ArticulatedModel* mod_helm = arm_helm.equipped ? GetArmorArticulatedModel(arm_helm.tier) : nullptr;
    const ArticulatedModel* mod_ch   = arm_ch.equipped   ? GetArmorArticulatedModel(arm_ch.tier)   : nullptr;
    const ArticulatedModel* mod_leg  = arm_leg.equipped  ? GetArmorArticulatedModel(arm_leg.tier)  : nullptr;
    const ArticulatedModel* mod_boot = arm_boot.equipped ? GetArmorArticulatedModel(arm_boot.tier) : nullptr;

    auto angle_diff_deg = [](float target, float base) -> float {
        float d = target - base;
        if (!std::isfinite(d)) return 0.0f;
        while (d > 180.0f) d -= 360.0f;
        while (d < -180.0f) d += 360.0f;
        return d;
    };

    const Color col_tunic_cuff = { 202, 86, 18, 255 };
    const Color col_collar     = { 245, 226, 202, 255 };
    const Color col_belt       = { 138, 84, 42, 255 };
    const Color col_buckle     = { 244, 196, 78, 255 };

    float crouch = std::clamp(p.crouch_amount, 0.0f, 1.0f);
    float leg_swing = std::sin(p.walk_phase) * 38.0f * p.walk_amount * (1.0f - crouch * 0.40f);
    float arm_swing = std::sin(p.walk_phase) * 32.0f * p.walk_amount * (1.0f - crouch * 0.35f);

    // Curva de swing al minar/atacar (misma que 1ra persona)
    float chop_val = 0.0f;
    if (vm_state.swing_timer > 0.0f) {
        float t = vm_state.swing_timer;
        if (t < 0.22f) {
            chop_val = -0.25f * std::sin((t / 0.22f) * PI * 0.5f);
        } else if (t < 0.58f) {
            float k = (t - 0.22f) / 0.36f;
            float smooth_k = k * k * (3.0f - 2.0f * k);
            chop_val = -0.25f + 1.25f * smooth_k;
        } else {
            float k = (t - 0.58f) / 0.42f;
            chop_val = 1.0f - (1.0f - (1.0f - k) * (1.0f - k));
        }
    }

    uint8_t held_block = AIR;
    uint8_t held_item = 255;
    int held_mob_egg = -1;
    Config::ToolType held_tool_type = Config::TOOL_COUNT;
    Config::ToolTier held_tool_tier = Config::TIER_COUNT;
    bool holding_tool = false, holding_item = false, holding_block = false;
    if (ui.selected_slot == 0) {
        ToolSlot* t = ui.get_active_tool();
        if (t != nullptr) {
            holding_tool = true;
            held_tool_type = t->type;
            held_tool_tier = t->tier;
        }
    } else if (ui.selected_slot >= 1 && ui.selected_slot <= 9) {
        const InventorySlot& s = ui.slots[ui.selected_slot];
        if (s.count > 0) {
            if (s.id == 254) {
                for (auto& [iid, itype] : Config::ITEMS) {
                    if (itype.name == s.name) { held_item = iid; holding_item = true; break; }
                }
            } else if (s.id == 253) {
                held_mob_egg = ui.resolve_mob_spawn_id(s);
            } else if (s.id != AIR && Config::BLOCKS.count(s.id)) {
                held_block = s.id;
                holding_block = true;
            }
        }
    }
    bool holding_any = holding_tool || holding_item || holding_block || (held_mob_egg >= 0);

    rlPushMatrix();
        rlTranslatef(p.feet_pos.x, p.feet_pos.y, p.feet_pos.z);
        rlRotatef(p.body_yaw_deg, 0.0f, 1.0f, 0.0f);
        if (p.is_dead) {
            rlRotatef(85.0f, 0.0f, 0.0f, 1.0f);
        }

        const ArticulatedModel* player_art = GetPlayerArticulatedModel();
        const bool use_art_player = (player_art != nullptr &&
                                     player_art->find_part("body") != nullptr &&
                                     player_art->find_part("head") != nullptr &&
                                     player_art->find_part("arm_left") != nullptr &&
                                     player_art->find_part("arm_right") != nullptr &&
                                     player_art->find_part("leg_left") != nullptr &&
                                     player_art->find_part("leg_right") != nullptr);
        const float hurt_mix_art = hurt_m * 0.65f;

        // Piernas (se flexionan y bajan la cadera al agacharse)
        float hip_y = 0.72f - crouch * 0.14f;
        float leg_crouch_pitch = crouch * 16.0f;
        float leg_z_shift = -crouch * 0.05f;
        float leg_top_lift = crouch * 0.14f;

        if (use_art_player) {
            const auto* leg_r = player_art->find_part("leg_right");
            const auto* leg_l = player_art->find_part("leg_left");
            auto draw_armor_part = [&](const ArticulatedModel* m, const char* pname) {
                if (!m) return;
                if (const ArticulatedPart* ap = m->find_part(pname)) {
                    ArticulatedMeshLoader::draw_part(*ap, light, hurt_mix_art, 1.0f);
                }
            };
            rlPushMatrix();
                rlTranslatef(leg_r->pivot.x, hip_y, leg_z_shift + leg_r->pivot.z);
                rlRotatef(-leg_swing - leg_crouch_pitch, 1.0f, 0.0f, 0.0f);
                rlTranslatef(0.0f, leg_top_lift, 0.0f);
                ArticulatedMeshLoader::draw_part(*leg_r, light, hurt_mix_art, 1.0f);
                draw_armor_part(mod_leg, "legs_right");
                draw_armor_part(mod_boot, "boots_right");
            rlPopMatrix();
            rlPushMatrix();
                rlTranslatef(leg_l->pivot.x, hip_y, leg_z_shift + leg_l->pivot.z);
                rlRotatef(+leg_swing - leg_crouch_pitch, 1.0f, 0.0f, 0.0f);
                rlTranslatef(0.0f, leg_top_lift, 0.0f);
                ArticulatedMeshLoader::draw_part(*leg_l, light, hurt_mix_art, 1.0f);
                draw_armor_part(mod_leg, "legs_left");
                draw_armor_part(mod_boot, "boots_left");
            rlPopMatrix();
        } else {
            auto draw_armor_part_fb = [&](const ArticulatedModel* m, const char* pname) {
                if (!m) return;
                if (const ArticulatedPart* ap = m->find_part(pname)) {
                    ArticulatedMeshLoader::draw_part(*ap, light, hurt_mix_art, 1.0f);
                }
            };
            // Pierna Derecha (-X) y Pierna Izquierda (+X) con pantalones y botas detalladas
            rlPushMatrix();
                rlTranslatef(-0.115f, hip_y, leg_z_shift);
                rlRotatef(-leg_swing - leg_crouch_pitch, 1.0f, 0.0f, 0.0f);
                draw_tex_box(-0.105f, -0.56f + leg_top_lift, -0.108f, 0.105f, 0.0f, 0.108f,
                             uv_leg_top, uv_leg_top, uv_leg_front, uv_leg_back, uv_leg_side, uv_leg_side);
                draw_tex_box(-0.112f, -0.72f + leg_top_lift, -0.118f, 0.112f, -0.545f + leg_top_lift, 0.138f,
                             uv_boot_top, uv_boot_bot, uv_boot_front, uv_boot_back, uv_boot_side, uv_boot_side);
                rlTranslatef(0.0f, leg_top_lift, 0.0f);
                draw_armor_part_fb(mod_leg, "legs_right");
                draw_armor_part_fb(mod_boot, "boots_right");
            rlPopMatrix();

            rlPushMatrix();
                rlTranslatef(+0.115f, hip_y, leg_z_shift);
                rlRotatef(+leg_swing - leg_crouch_pitch, 1.0f, 0.0f, 0.0f);
                draw_tex_box(-0.105f, -0.56f + leg_top_lift, -0.108f, 0.105f, 0.0f, 0.108f,
                             uv_leg_top, uv_leg_top, uv_leg_front, uv_leg_back, uv_leg_side, uv_leg_side);
                draw_tex_box(-0.112f, -0.72f + leg_top_lift, -0.118f, 0.112f, -0.545f + leg_top_lift, 0.138f,
                             uv_boot_top, uv_boot_bot, uv_boot_front, uv_boot_back, uv_boot_side, uv_boot_side);
                rlTranslatef(0.0f, leg_top_lift, 0.0f);
                draw_armor_part_fb(mod_leg, "legs_left");
                draw_armor_part_fb(mod_boot, "boots_left");
            rlPopMatrix();
        }

        auto draw_body_armor = [&](const ArticulatedModel* m, const char* pname) {
            if (!m) return;
            if (const ArticulatedPart* ap = m->find_part(pname)) {
                ArticulatedMeshLoader::draw_part(*ap, light, hurt_mix_art, 1.0f);
            }
        };

        // Bloque superior (Torso + Cabeza + Brazos): se inclina hacia adelante al agacharse
        float torso_lean = crouch * 26.0f;
        rlPushMatrix();
            rlTranslatef(0.0f, hip_y, leg_z_shift);
            rlRotatef(torso_lean, 1.0f, 0.0f, 0.0f);

            if (use_art_player) {
                ArticulatedMeshLoader::draw_part(*player_art->find_part("body"), light, hurt_mix_art, 1.0f);
                draw_body_armor(mod_leg, "legs_body");
                draw_body_armor(mod_ch, "chest_body");
            } else {
                // Torso texturizado + cuello 3D + cinturon con hebilla dorada
                draw_tex_box(-0.23f, 0.0f, -0.12f, 0.23f, 0.64f, 0.12f,
                             uv_torso_top, uv_torso_bot, uv_torso_front, uv_torso_back, uv_torso_side, uv_torso_side);
                draw_part_box(-0.115f, 0.625f, -0.095f, 0.115f, 0.652f, 0.105f, col_collar);
                draw_part_box(-0.237f, 0.065f, -0.127f, 0.237f, 0.145f, 0.127f, col_belt);
                draw_part_box(-0.055f, 0.058f,  0.122f, 0.055f, 0.152f, 0.138f, col_buckle);
                draw_body_armor(mod_leg, "legs_body");
                draw_body_armor(mod_ch, "chest_body");
            }

            // Cabeza articulada (compensa inclinacion del torso para mirar al frente real)
            float rel_yaw = std::clamp(angle_diff_deg(p.head_yaw_deg, p.body_yaw_deg), -65.0f, 65.0f);
            float pitch_clamped = std::clamp(p.head_pitch_deg, -80.0f, 80.0f);
            rlPushMatrix();
                if (use_art_player) {
                    const auto* head_p = player_art->find_part("head");
                    rlTranslatef(head_p->pivot.x, head_p->pivot.y, head_p->pivot.z);
                    rlRotatef(rel_yaw + head_p->base_rot_deg.y, 0.0f, 1.0f, 0.0f);
                    rlRotatef(-pitch_clamped - torso_lean * 0.85f, 1.0f, 0.0f, 0.0f);
                    ArticulatedMeshLoader::draw_part(*head_p, light, hurt_mix_art, 1.0f);
                    draw_body_armor(mod_helm, "helmet");
                } else {
                    rlTranslatef(0.0f, 0.64f, 0.0f);
                    rlRotatef(rel_yaw, 0.0f, 1.0f, 0.0f);
                    rlRotatef(-pitch_clamped - torso_lean * 0.85f, 1.0f, 0.0f, 0.0f);
                    draw_tex_box(-0.22f, 0.0f, -0.22f, 0.22f, 0.44f, 0.22f,
                                 uv_head_top, uv_head_bot, uv_head_front, uv_head_back, uv_head_side, uv_head_side);
                    // Capa de cabello 3D con volumen y textura (coronilla + flequillo + nuca + patillas)
                    draw_tex_box(-0.234f, 0.345f, -0.234f, 0.234f, 0.464f, 0.234f,
                                 uv_hair_cap, uv_hair_cap, uv_hair_side, uv_hair_cap, uv_hair_side, uv_hair_side);
                    draw_tex_box(-0.232f, 0.110f, -0.232f, 0.232f, 0.355f, -0.100f,
                                 uv_hair_cap, uv_hair_cap, uv_hair_cap, uv_hair_side, uv_hair_side, uv_hair_side);
                    draw_tex_box(-0.234f, 0.240f, -0.120f, -0.175f, 0.355f, 0.185f,
                                 uv_hair_cap, uv_hair_cap, uv_hair_side, uv_hair_cap, uv_hair_side, uv_hair_side);
                    draw_tex_box( 0.175f, 0.240f, -0.120f,  0.234f, 0.355f, 0.185f,
                                 uv_hair_cap, uv_hair_cap, uv_hair_side, uv_hair_cap, uv_hair_side, uv_hair_side);
                    draw_tex_box(-0.234f, 0.305f,  0.170f, -0.090f, 0.358f, 0.235f,
                                 uv_hair_cap, uv_hair_cap, uv_hair_side, uv_hair_cap, uv_hair_side, uv_hair_side);
                    draw_body_armor(mod_helm, "helmet");
                }
            rlPopMatrix();

            const bool tp_bow_aiming = (holding_tool && held_tool_type == Config::TOOL_BOW &&
                                        vm_state.is_drawing_bow && vm_state.bow_draw_progress > 0.01f);
            const float tp_bow_u = tp_bow_aiming ? std::clamp(vm_state.bow_draw_progress, 0.0f, 1.0f) : 0.0f;

            // Brazo Izquierdo (+X)
            float left_arm_x = +arm_swing - crouch * 12.0f;
            float left_arm_y = 0.0f;
            if (tp_bow_aiming) {
                left_arm_x = -82.0f - pitch_clamped * 0.85f;
                left_arm_y = -34.0f - tp_bow_u * 8.0f;
            }
            rlPushMatrix();
                if (use_art_player) {
                    const auto* arm_l = player_art->find_part("arm_left");
                    rlTranslatef(arm_l->pivot.x, arm_l->pivot.y, arm_l->pivot.z);
                    if (std::abs(left_arm_y) > 0.01f) rlRotatef(left_arm_y, 0.0f, 1.0f, 0.0f);
                    rlRotatef(left_arm_x, 1.0f, 0.0f, 0.0f);
                    rlRotatef(arm_l->base_rot_deg.z * (tp_bow_aiming ? 0.15f : 1.0f), 0.0f, 0.0f, 1.0f);
                    ArticulatedMeshLoader::draw_part(*arm_l, light, hurt_mix_art, 1.0f);
                    draw_body_armor(mod_ch, "chest_arm_left");
                } else {
                    rlTranslatef(+0.315f, 0.62f, 0.0f);
                    if (std::abs(left_arm_y) > 0.01f) rlRotatef(left_arm_y, 0.0f, 1.0f, 0.0f);
                    rlRotatef(left_arm_x, 1.0f, 0.0f, 0.0f);
                    draw_tex_box(-0.082f, -0.58f, -0.082f, 0.082f, 0.02f, 0.082f,
                                 uv_arm_top, uv_arm_bot, uv_arm_front, uv_arm_back, uv_arm_side, uv_arm_side);
                    draw_part_box(-0.090f, -0.225f, -0.090f, 0.090f, -0.175f, 0.090f, col_tunic_cuff);
                    draw_body_armor(mod_ch, "chest_arm_left");
                }
            rlPopMatrix();

            // Brazo Derecho (-X) + Item/Herramienta/Bloque equipado
            float right_arm_x = -arm_swing - crouch * 12.0f;
            float right_arm_y = 0.0f;
            if (tp_bow_aiming) {
                right_arm_x = -86.0f - pitch_clamped * 0.85f;
                right_arm_y = 14.0f;
            } else if (holding_any || vm_state.swing_timer > 0.0f) {
                right_arm_x = -arm_swing * 0.45f - crouch * 8.0f - (holding_any ? 24.0f : 6.0f) - chop_val * 62.0f;
            }
            rlPushMatrix();
                const ArticulatedPart* arm_r_art = use_art_player ? player_art->find_part("arm_right") : nullptr;
                if (use_art_player) {
                    rlTranslatef(arm_r_art->pivot.x, arm_r_art->pivot.y, arm_r_art->pivot.z);
                    if (std::abs(right_arm_y) > 0.01f) rlRotatef(right_arm_y, 0.0f, 1.0f, 0.0f);
                    rlRotatef(right_arm_x, 1.0f, 0.0f, 0.0f);
                    rlRotatef(arm_r_art->base_rot_deg.z * (tp_bow_aiming ? 0.15f : 1.0f), 0.0f, 0.0f, 1.0f);
                    ArticulatedMeshLoader::draw_part(*arm_r_art, light, hurt_mix_art, 1.0f);
                    draw_body_armor(mod_ch, "chest_arm_right");
                } else {
                    rlTranslatef(-0.315f, 0.62f, 0.0f);
                    if (std::abs(right_arm_y) > 0.01f) rlRotatef(right_arm_y, 0.0f, 1.0f, 0.0f);
                    rlRotatef(right_arm_x, 1.0f, 0.0f, 0.0f);
                    draw_tex_box(-0.082f, -0.58f, -0.082f, 0.082f, 0.02f, 0.082f,
                                 uv_arm_top, uv_arm_bot, uv_arm_front, uv_arm_back, uv_arm_side, uv_arm_side);
                    draw_part_box(-0.090f, -0.225f, -0.090f, 0.090f, -0.175f, 0.090f, col_tunic_cuff);
                    draw_body_armor(mod_ch, "chest_arm_right");
                }

                if (holding_any) {
                    rlPushMatrix();
                        if (use_art_player && arm_r_art) {
                            rlTranslatef(0.0f, -0.51f, 0.015f);
                            rlRotatef(-arm_r_art->base_rot_deg.z * (tp_bow_aiming ? 0.15f : 1.0f), 0.0f, 0.0f, 1.0f);
                        } else {
                            rlTranslatef(0.0f, -0.52f, 0.02f);
                        }
                        unsigned char uc = (unsigned char)(light * 255.0f);
                        Color itint = {
                            (unsigned char)std::clamp((int)(uc * (1.0f - hurt_m * 0.5f) + 235.0f * (hurt_m * 0.5f)), 0, 255),
                            (unsigned char)std::clamp((int)(uc * (1.0f - hurt_m * 0.5f)), 0, 255),
                            (unsigned char)std::clamp((int)(uc * (1.0f - hurt_m * 0.5f)), 0, 255),
                            255
                        };
                        if (holding_tool) {
                            if (held_tool_type == Config::TOOL_BOW) {
                                Vector3 bow_rot = tp_bow_aiming ? Vector3{ 90.0f, -90.0f, -45.0f } : Vector3{ 26.0f, -90.0f, -45.0f };
                                Vector3 bow_scale = tp_bow_aiming ? Vector3{ 0.62f, 0.62f, 0.62f } : Vector3{ 0.56f, 0.56f, 0.56f };
                                Vector3 bow_pos = SolveGripPosition({ 0.0f, tp_bow_aiming ? -0.02f : 0.0f, 0.0f }, { 0.663f, 0.636f, 0.0f }, bow_rot, bow_scale);
                                ItemModel3D::get().draw_bow(tp_bow_u, bow_pos, bow_rot, bow_scale, itint);
                            } else {
                                Vector3 t_rot = { 14.0f, -96.0f, -6.0f };
                                Vector3 t_scale = { 0.50f, 0.50f, 0.50f };
                                Vector3 t_pos = SolveGripPosition({ 0.0f, 0.0f, 0.0f }, { 0.22f, 0.22f, 0.0f }, t_rot, t_scale);
                                ItemModel3D::get().draw_tool(held_tool_type, held_tool_tier, t_pos, t_rot, t_scale, itint);
                            }
                        } else if (holding_item && held_item != 255 && Config::ITEMS.count(held_item)) {
                            if (IsRodLikeItem(held_item)) {
                                Vector3 r_rot = { 14.0f, -96.0f, -6.0f };
                                Vector3 r_scale = { 0.44f, 0.44f, 0.44f };
                                Vector3 r_pos = SolveGripPosition({ 0.0f, 0.0f, 0.0f }, { 0.22f, 0.22f, 0.0f }, r_rot, r_scale);
                                ItemModel3D::get().draw_item(held_item, r_pos, r_rot, r_scale, itint);
                            } else {
                                ItemModel3D::get().draw_item(held_item,
                                                             { 0.0f, -0.01f, 0.11f }, { 12.0f, -72.0f, 10.0f }, { 0.25f, 0.25f, 0.25f }, itint);
                            }
                        } else if (held_mob_egg >= 0) {
                            ItemModel3D::get().draw_mob_egg(held_mob_egg,
                                                            { 0.0f, -0.01f, 0.11f }, { 12.0f, -72.0f, 10.0f }, { 0.25f, 0.25f, 0.25f }, itint);
                        } else if (holding_block && Config::BLOCKS.count(held_block)) {
                            const auto& bt = Config::BLOCKS.at(held_block);
                            if (bt.transparent && Config::is_plant_block(held_block)) {
                                int p_tx = bt.tex_x, p_ty = bt.tex_y;
                                Color pcol = itint;
                                if (bt.is_grass || held_block == Config::TALL_GRASS) {
                                    pcol = Color{ (unsigned char)((itint.r * 117) / 255), (unsigned char)((itint.g * 185) / 255), (unsigned char)((itint.b * 68) / 255), 255 };
                                }
                                auto uvs = Config::get_tile_uv(p_tx, p_ty);
                                float pw = 0.14f, ph = 0.20f;
                                rlTranslatef(0.0f, -0.02f, 0.07f);
                                rlRotatef(26.0f, 1.0f, 0.0f, 0.0f);
                                rlSetTexture(spritesheet_tiles.id);
                                rlBegin(RL_QUADS);
                                    rlColor4ub(pcol.r, pcol.g, pcol.b, 255);
                                    rlTexCoord2f(uvs[0].x, uvs[0].y); rlVertex3f(-pw*0.5f, 0.0f, -pw*0.5f);
                                    rlTexCoord2f(uvs[1].x, uvs[1].y); rlVertex3f( pw*0.5f, 0.0f,  pw*0.5f);
                                    rlTexCoord2f(uvs[2].x, uvs[2].y); rlVertex3f( pw*0.5f, ph,    pw*0.5f);
                                    rlTexCoord2f(uvs[3].x, uvs[3].y); rlVertex3f(-pw*0.5f, ph,   -pw*0.5f);

                                    rlTexCoord2f(uvs[1].x, uvs[1].y); rlVertex3f( pw*0.5f, 0.0f,  pw*0.5f);
                                    rlTexCoord2f(uvs[0].x, uvs[0].y); rlVertex3f(-pw*0.5f, 0.0f, -pw*0.5f);
                                    rlTexCoord2f(uvs[3].x, uvs[3].y); rlVertex3f(-pw*0.5f, ph,   -pw*0.5f);
                                    rlTexCoord2f(uvs[2].x, uvs[2].y); rlVertex3f( pw*0.5f, ph,    pw*0.5f);

                                    rlTexCoord2f(uvs[0].x, uvs[0].y); rlVertex3f(-pw*0.5f, 0.0f,  pw*0.5f);
                                    rlTexCoord2f(uvs[1].x, uvs[1].y); rlVertex3f( pw*0.5f, 0.0f, -pw*0.5f);
                                    rlTexCoord2f(uvs[2].x, uvs[2].y); rlVertex3f( pw*0.5f, ph,   -pw*0.5f);
                                    rlTexCoord2f(uvs[3].x, uvs[3].y); rlVertex3f(-pw*0.5f, ph,    pw*0.5f);

                                    rlTexCoord2f(uvs[1].x, uvs[1].y); rlVertex3f( pw*0.5f, 0.0f, -pw*0.5f);
                                    rlTexCoord2f(uvs[0].x, uvs[0].y); rlVertex3f(-pw*0.5f, 0.0f,  pw*0.5f);
                                    rlTexCoord2f(uvs[3].x, uvs[3].y); rlVertex3f(-pw*0.5f, ph,    pw*0.5f);
                                    rlTexCoord2f(uvs[2].x, uvs[2].y); rlVertex3f( pw*0.5f, ph,   -pw*0.5f);
                                rlEnd();
                                rlSetTexture(0);
                            } else if (bt.shape == Config::SHAPE_BED) {
                                rlTranslatef(0.0f, -0.01f, 0.10f);
                                rlRotatef(25.0f, 0.0f, 1.0f, 0.0f);
                                rlRotatef(20.0f, 1.0f, 0.0f, 0.0f);
                                DrawBedMini3D(spritesheet_tiles, bt, 0.068f, itint);
                            } else if (bt.shape == Config::SHAPE_TORCH) {
                                rlTranslatef(0.0f, -0.02f, 0.05f);
                                rlRotatef(38.0f, 1.0f, 0.0f, 0.0f);
                                DrawTorchMini3D(spritesheet_tiles, bt, 0.30f, static_cast<float>(GetTime()), itint);
                            } else if (bt.shape == Config::SHAPE_FENCE) {
                                rlTranslatef(0.0f, -0.01f, 0.10f);
                                rlRotatef(25.0f, 0.0f, 1.0f, 0.0f);
                                rlRotatef(20.0f, 1.0f, 0.0f, 0.0f);
                                DrawFenceMini3D(spritesheet_tiles, bt, 0.16f, itint);
                            } else if (bt.shape == Config::SHAPE_FENCE_GATE) {
                                rlTranslatef(0.0f, -0.01f, 0.10f);
                                rlRotatef(25.0f, 0.0f, 1.0f, 0.0f);
                                rlRotatef(20.0f, 1.0f, 0.0f, 0.0f);
                                DrawFenceGateMini3D(spritesheet_tiles, bt, 0.16f, itint);
                            } else if (bt.shape == Config::SHAPE_DOOR) {
                                rlTranslatef(0.0f, 0.00f, 0.10f);
                                rlRotatef(25.0f, 0.0f, 1.0f, 0.0f);
                                rlRotatef(15.0f, 1.0f, 0.0f, 0.0f);
                                DrawDoorMini3D(spritesheet_tiles, bt, 0.12f, itint);
                            } else if (bt.shape == Config::SHAPE_CHEST) {
                                rlTranslatef(0.0f, -0.01f, 0.10f);
                                rlRotatef(25.0f, 0.0f, 1.0f, 0.0f);
                                rlRotatef(20.0f, 1.0f, 0.0f, 0.0f);
                                DrawChestMini3D(spritesheet_tiles, bt, 0.18f, itint);
                            } else if (bt.shape == Config::SHAPE_STAIRS) {
                                int def_tx = bt.tex_x, def_ty = bt.tex_y;
                                rlTranslatef(0.0f, -0.01f, 0.10f);
                                rlRotatef(25.0f, 0.0f, 1.0f, 0.0f);
                                rlRotatef(20.0f, 1.0f, 0.0f, 0.0f);
                                float s = 0.090f;
                                rlSetTexture(spritesheet_tiles.id);
                                rlBegin(RL_QUADS);
                                    DrawFenceBoxHelper(-s, -s, -s, s, 0.0f, s, def_tx, def_ty, def_tx, def_ty, itint);
                                    DrawFenceBoxHelper(-s, 0.0f, -s, s, s, 0.0f, def_tx, def_ty, def_tx, def_ty, itint);
                                rlEnd();
                                rlSetTexture(0);
                            } else {
                                int def_tx = bt.tex_x, def_ty = bt.tex_y;
                                int top_tx = bt.tex_top_x >= 0 ? bt.tex_top_x : def_tx;
                                int top_ty = bt.tex_top_y >= 0 ? bt.tex_top_y : def_ty;
                                if (held_block == Config::GRASS) { def_tx = top_tx; def_ty = top_ty; }
                                Color bcol = itint;
                                if (bt.is_foliage || held_block == Config::LEAVES) {
                                    bcol = Color{ (unsigned char)((itint.r * 85) / 255), (unsigned char)((itint.g * 168) / 255), (unsigned char)((itint.b * 55) / 255), 255 };
                                } else if (bt.is_grass || held_block == Config::GRASS || held_block == Config::TALL_GRASS) {
                                    bcol = Color{ (unsigned char)((itint.r * 117) / 255), (unsigned char)((itint.g * 185) / 255), (unsigned char)((itint.b * 68) / 255), 255 };
                                }
                                auto uvs = Config::get_tile_uv(def_tx, def_ty);
                                float hs = 0.092f;
                                rlTranslatef(0.0f, -0.02f, 0.10f);
                                rlRotatef(25.0f, 0.0f, 1.0f, 0.0f);
                                rlRotatef(20.0f, 1.0f, 0.0f, 0.0f);
                                rlSetTexture(spritesheet_tiles.id);
                                rlBegin(RL_QUADS);
                                    rlColor4ub(bcol.r, bcol.g, bcol.b, 255);
                                    // Top
                                    rlTexCoord2f(uvs[3].x, uvs[3].y); rlVertex3f(-hs, hs, -hs);
                                    rlTexCoord2f(uvs[0].x, uvs[0].y); rlVertex3f(-hs, hs,  hs);
                                    rlTexCoord2f(uvs[1].x, uvs[1].y); rlVertex3f( hs, hs,  hs);
                                    rlTexCoord2f(uvs[2].x, uvs[2].y); rlVertex3f( hs, hs, -hs);
                                    // Front
                                    rlTexCoord2f(uvs[0].x, uvs[0].y); rlVertex3f(-hs, -hs, hs);
                                    rlTexCoord2f(uvs[1].x, uvs[1].y); rlVertex3f( hs, -hs, hs);
                                    rlTexCoord2f(uvs[2].x, uvs[2].y); rlVertex3f( hs,  hs, hs);
                                    rlTexCoord2f(uvs[3].x, uvs[3].y); rlVertex3f(-hs,  hs, hs);
                                    // Back
                                    rlTexCoord2f(uvs[1].x, uvs[1].y); rlVertex3f( hs, -hs, -hs);
                                    rlTexCoord2f(uvs[0].x, uvs[0].y); rlVertex3f(-hs, -hs, -hs);
                                    rlTexCoord2f(uvs[3].x, uvs[3].y); rlVertex3f(-hs,  hs, -hs);
                                    rlTexCoord2f(uvs[2].x, uvs[2].y); rlVertex3f( hs,  hs, -hs);
                                    // Right
                                    rlTexCoord2f(uvs[1].x, uvs[1].y); rlVertex3f(hs, -hs,  hs);
                                    rlTexCoord2f(uvs[0].x, uvs[0].y); rlVertex3f(hs, -hs, -hs);
                                    rlTexCoord2f(uvs[3].x, uvs[3].y); rlVertex3f(hs,  hs, -hs);
                                    rlTexCoord2f(uvs[2].x, uvs[2].y); rlVertex3f(hs,  hs,  hs);
                                    // Left
                                    rlTexCoord2f(uvs[0].x, uvs[0].y); rlVertex3f(-hs, -hs, -hs);
                                    rlTexCoord2f(uvs[1].x, uvs[1].y); rlVertex3f(-hs, -hs,  hs);
                                    rlTexCoord2f(uvs[2].x, uvs[2].y); rlVertex3f(-hs,  hs,  hs);
                                    rlTexCoord2f(uvs[3].x, uvs[3].y); rlVertex3f(-hs,  hs, -hs);
                                    // Bottom
                                    rlTexCoord2f(uvs[0].x, uvs[0].y); rlVertex3f(-hs, -hs,  hs);
                                    rlTexCoord2f(uvs[3].x, uvs[3].y); rlVertex3f(-hs, -hs, -hs);
                                    rlTexCoord2f(uvs[2].x, uvs[2].y); rlVertex3f( hs, -hs, -hs);
                                    rlTexCoord2f(uvs[1].x, uvs[1].y); rlVertex3f( hs, -hs,  hs);
                                rlEnd();
                                rlSetTexture(0);
                            }
                        }
                    rlPopMatrix();
                }
            rlPopMatrix();
        rlPopMatrix();
    rlPopMatrix();
    rlDrawRenderBatchActive();
}

void DrawBedMini3D(Texture2D spritesheet_tiles, const Config::BlockType& bt, float half_w, Color tint) {
    int def_tx = bt.tex_x, def_ty = bt.tex_y;
    int foot_top_tx = bt.tex_top_x >= 0 ? bt.tex_top_x : def_tx;
    int foot_top_ty = bt.tex_top_y >= 0 ? bt.tex_top_y : def_ty;
    int head_top_tx = bt.tex_head_top_x >= 0 ? bt.tex_head_top_x : foot_top_tx;
    int head_top_ty = bt.tex_head_top_y >= 0 ? bt.tex_head_top_y : foot_top_ty;
    int foot_end_tx = bt.tex_front_x >= 0 ? bt.tex_front_x : def_tx;
    int foot_end_ty = bt.tex_front_y >= 0 ? bt.tex_front_y : def_ty;
    int head_end_tx = bt.tex_back_x >= 0 ? bt.tex_back_x : def_tx;
    int head_end_ty = bt.tex_back_y >= 0 ? bt.tex_back_y : def_ty;
    int side_foot_tx = bt.tex_side_foot_x >= 0 ? bt.tex_side_foot_x : def_tx;
    int side_foot_ty = bt.tex_side_foot_y >= 0 ? bt.tex_side_foot_y : def_ty;
    int side_head_tx = bt.tex_side_head_x >= 0 ? bt.tex_side_head_x : side_foot_tx;
    int side_head_ty = bt.tex_side_head_y >= 0 ? bt.tex_side_head_y : side_foot_ty;
    int wood_tx = bt.tex_bottom_x >= 0 ? bt.tex_bottom_x : def_tx;
    int wood_ty = bt.tex_bottom_y >= 0 ? bt.tex_bottom_y : def_ty;
    if (Config::BLOCKS.count(Config::PLANKS_CUBE)) {
        wood_tx = Config::BLOCKS.at(Config::PLANKS_CUBE).tex_x;
        wood_ty = Config::BLOCKS.at(Config::PLANKS_CUBE).tex_y;
    }

    auto mul_col = [&](float m) -> Color {
        return Color{
            (unsigned char)std::clamp((int)(tint.r * m), 0, 255),
            (unsigned char)std::clamp((int)(tint.g * m), 0, 255),
            (unsigned char)std::clamp((int)(tint.b * m), 0, 255),
            tint.a
        };
    };

    auto draw_quad = [&](Vector3 v0, Vector3 v1, Vector3 v2, Vector3 v3, int tx, int ty, float shade, bool flip_u = false) {
        auto uvs = Config::get_tile_uv(tx, ty);
        Color c = mul_col(shade);
        Vector2 q0 = flip_u ? uvs[1] : uvs[0];
        Vector2 q1 = flip_u ? uvs[0] : uvs[1];
        Vector2 q2 = flip_u ? uvs[3] : uvs[2];
        Vector2 q3 = flip_u ? uvs[2] : uvs[3];
        rlColor4ub(c.r, c.g, c.b, c.a);
        rlTexCoord2f(q0.x, q0.y); rlVertex3f(v0.x, v0.y, v0.z);
        rlTexCoord2f(q1.x, q1.y); rlVertex3f(v1.x, v1.y, v1.z);
        rlTexCoord2f(q2.x, q2.y); rlVertex3f(v2.x, v2.y, v2.z);
        rlTexCoord2f(q3.x, q3.y); rlVertex3f(v3.x, v3.y, v3.z);
    };

    float w = half_w;
    float y_leg = -w * 0.56f;
    float y0 = -w * 0.18f;
    float y1 =  w * 0.56f;
    float z_head = -w * 2.0f;
    float z_mid  =  0.0f;
    float z_foot =  w * 2.0f;
    float lw = w * 0.375f;

    rlSetTexture(spritesheet_tiles.id);
    rlBegin(RL_QUADS);
        // Cabecera (-Z .. 0)
        draw_quad({-w,y1,z_mid},  { w,y1,z_mid},  { w,y1,z_head}, {-w,y1,z_head}, head_top_tx, head_top_ty, 1.00f);
        draw_quad({-w,y0,z_head}, { w,y0,z_head}, { w,y0,z_mid},  {-w,y0,z_mid},  wood_tx, wood_ty, 0.58f);
        draw_quad({ w,y0,z_head}, {-w,y0,z_head}, {-w,y1,z_head}, { w,y1,z_head}, head_end_tx, head_end_ty, 0.80f);
        draw_quad({ w,y0,z_mid},  { w,y0,z_head}, { w,y1,z_head}, { w,y1,z_mid},  side_head_tx, side_head_ty, 0.84f, true);
        draw_quad({-w,y0,z_head}, {-w,y0,z_mid},  {-w,y1,z_mid},  {-w,y1,z_head}, side_head_tx, side_head_ty, 0.74f, false);

        // Pies (0 .. +Z)
        draw_quad({-w,y1,z_foot}, { w,y1,z_foot}, { w,y1,z_mid},  {-w,y1,z_mid},  foot_top_tx, foot_top_ty, 1.00f);
        draw_quad({-w,y0,z_mid},  { w,y0,z_mid},  { w,y0,z_foot}, {-w,y0,z_foot}, wood_tx, wood_ty, 0.58f);
        draw_quad({-w,y0,z_foot}, { w,y0,z_foot}, { w,y1,z_foot}, {-w,y1,z_foot}, foot_end_tx, foot_end_ty, 0.88f);
        draw_quad({ w,y0,z_foot}, { w,y0,z_mid},  { w,y1,z_mid},  { w,y1,z_foot}, side_foot_tx, side_foot_ty, 0.84f, true);
        draw_quad({-w,y0,z_mid},  {-w,y0,z_foot}, {-w,y1,z_foot}, {-w,y1,z_mid},  side_foot_tx, side_foot_ty, 0.74f, false);

        // 4 patas de madera en las esquinas exteriores
        auto draw_leg = [&](float lx0, float lz0) {
            float lx1 = lx0 + lw, lz1 = lz0 + lw;
            draw_quad({lx0,y_leg,lz0}, {lx1,y_leg,lz0}, {lx1,y_leg,lz1}, {lx0,y_leg,lz1}, wood_tx, wood_ty, 0.55f);
            draw_quad({lx0,y_leg,lz1}, {lx1,y_leg,lz1}, {lx1,y0,lz1},    {lx0,y0,lz1},    wood_tx, wood_ty, 0.82f);
            draw_quad({lx1,y_leg,lz0}, {lx0,y_leg,lz0}, {lx0,y0,lz0},    {lx1,y0,lz0},    wood_tx, wood_ty, 0.76f);
            draw_quad({lx1,y_leg,lz1}, {lx1,y_leg,lz0}, {lx1,y0,lz0},    {lx1,y0,lz1},    wood_tx, wood_ty, 0.80f);
            draw_quad({lx0,y_leg,lz0}, {lx0,y_leg,lz1}, {lx0,y0,lz1},    {lx0,y0,lz0},    wood_tx, wood_ty, 0.72f);
        };
        draw_leg(-w, z_head);
        draw_leg(w - lw, z_head);
        draw_leg(-w, z_foot - lw);
        draw_leg(w - lw, z_foot - lw);
    rlEnd();
    rlSetTexture(0);
}

void DrawTorchMini3D(Texture2D spritesheet_tiles, const Config::BlockType& bt, float total_scale, float time_sec, Color tint) {
    int def_tx = bt.tex_x, def_ty = bt.tex_y;
    int stick_tx = def_tx, stick_ty = def_ty;
    int collar_tx = def_tx, collar_ty = def_ty;
    int flame_tx = def_tx, flame_ty = def_ty;
    if (bt.elements.size() >= 1 && bt.elements[0].faces[Config::FACE_SOUTH].tex_x >= 0) {
        stick_tx = bt.elements[0].faces[Config::FACE_SOUTH].tex_x;
        stick_ty = bt.elements[0].faces[Config::FACE_SOUTH].tex_y;
    }
    if (bt.elements.size() >= 2 && bt.elements[1].faces[Config::FACE_SOUTH].tex_x >= 0) {
        collar_tx = bt.elements[1].faces[Config::FACE_SOUTH].tex_x;
        collar_ty = bt.elements[1].faces[Config::FACE_SOUTH].tex_y;
    }
    if (bt.elements.size() >= 3 && bt.elements[2].faces[Config::FACE_SOUTH].tex_x >= 0) {
        flame_tx = bt.elements[2].faces[Config::FACE_SOUTH].tex_x;
        flame_ty = bt.elements[2].faces[Config::FACE_SOUTH].tex_y;
    }

    float u = total_scale / 16.0f;
    float sway_x = std::sin(time_sec * 2.6f) * 0.08f * u;
    float sway_z = std::cos(time_sec * 2.2f) * 0.08f * u;
    float bob_y  = std::sin(time_sec * 3.8f) * 0.14f * u;
    float pulse  = 0.95f + 0.07f * std::sin(time_sec * 4.2f) + 0.04f * std::sin(time_sec * 7.3f);

    auto emit_quad = [&](Vector3 v0, Vector3 v1, Vector3 v2, Vector3 v3, int tx, int ty, Color c) {
        auto uvs = Config::get_tile_uv(tx, ty);
        rlColor4ub(c.r, c.g, c.b, c.a);
        rlTexCoord2f(uvs[0].x, uvs[0].y); rlVertex3f(v0.x, v0.y, v0.z);
        rlTexCoord2f(uvs[1].x, uvs[1].y); rlVertex3f(v1.x, v1.y, v1.z);
        rlTexCoord2f(uvs[2].x, uvs[2].y); rlVertex3f(v2.x, v2.y, v2.z);
        rlTexCoord2f(uvs[3].x, uvs[3].y); rlVertex3f(v3.x, v3.y, v3.z);
    };

    auto shade_tint = [&](float m) -> Color {
        return Color{
            (unsigned char)std::clamp((int)(tint.r * m), 0, 255),
            (unsigned char)std::clamp((int)(tint.g * m), 0, 255),
            (unsigned char)std::clamp((int)(tint.b * m), 0, 255),
            tint.a
        };
    };

    auto emit_box = [&](float x0, float y0, float z0, float x1, float y1, float z1, int tx, int ty) {
        emit_quad({x0,y1,z1}, {x1,y1,z1}, {x1,y1,z0}, {x0,y1,z0}, tx, ty, shade_tint(1.00f));
        emit_quad({x0,y0,z0}, {x1,y0,z0}, {x1,y0,z1}, {x0,y0,z1}, tx, ty, shade_tint(0.60f));
        emit_quad({x0,y0,z1}, {x1,y0,z1}, {x1,y1,z1}, {x0,y1,z1}, tx, ty, shade_tint(0.88f));
        emit_quad({x1,y0,z0}, {x0,y0,z0}, {x0,y1,z0}, {x1,y1,z0}, tx, ty, shade_tint(0.80f));
        emit_quad({x1,y0,z1}, {x1,y0,z0}, {x1,y1,z0}, {x1,y1,z1}, tx, ty, shade_tint(0.84f));
        emit_quad({x0,y0,z0}, {x0,y0,z1}, {x0,y1,z1}, {x0,y1,z0}, tx, ty, shade_tint(0.75f));
    };

    rlDrawRenderBatchActive();
    rlEnableBackfaceCulling();
    rlSetTexture(spritesheet_tiles.id);
    rlBegin(RL_QUADS);
        // 1. Palo de madera y collar de carbon (estilo Minecraft 2/16)
        emit_box(-1.0f * u, 0.0f, -1.0f * u, 1.0f * u, 7.5f * u, 1.0f * u, stick_tx, stick_ty);
        emit_box(-1.05f * u, 7.5f * u, -1.05f * u, 1.05f * u, 8.5f * u, 1.05f * u, collar_tx, collar_ty);

        // 2. Nucleo interior brillante (solido y firme con leve parpadeo de intensidad)
        auto pulse_col = [&](unsigned char r, unsigned char g, unsigned char b) -> Color {
            return Color{
                (unsigned char)std::clamp((int)(r * pulse), 0, 255),
                (unsigned char)std::clamp((int)(g * pulse), 0, 255),
                (unsigned char)std::clamp((int)(b * pulse), 0, 255),
                255
            };
        };
        Color core_c = pulse_col(255, 245, 215);
        float cx0 = -0.9f * u, cx1 = 0.9f * u, cz0 = -0.9f * u, cz1 = 0.9f * u;
        float cy0 = 8.4f * u, cy1 = 10.25f * u;
        emit_quad({cx0,cy1,cz1}, {cx1,cy1,cz1}, {cx1,cy1,cz0}, {cx0,cy1,cz0}, flame_tx, flame_ty, core_c);
        emit_quad({cx0,cy0,cz1}, {cx1,cy0,cz1}, {cx1,cy1,cz1}, {cx0,cy1,cz1}, flame_tx, flame_ty, core_c);
        emit_quad({cx1,cy0,cz0}, {cx0,cy0,cz0}, {cx0,cy1,cz0}, {cx1,cy1,cz0}, flame_tx, flame_ty, core_c);
        emit_quad({cx1,cy0,cz1}, {cx1,cy0,cz0}, {cx1,cy1,cz0}, {cx1,cy1,cz1}, flame_tx, flame_ty, core_c);
        emit_quad({cx0,cy0,cz0}, {cx0,cy0,cz1}, {cx0,cy1,cz1}, {cx0,cy1,cz0}, flame_tx, flame_ty, core_c);

        // 3. Halo exterior con CARAS INVERTIDAS (respiracion sutil estilo fuego, sin bamboleo gelatinoso)
        Color halo_c = pulse_col(255, 175, 70);
        float hx0b = -1.55f * u, hx1b = 1.55f * u, hz0b = -1.55f * u, hz1b = 1.55f * u;
        float hx0t = -0.88f * u + sway_x, hx1t = 0.88f * u + sway_x;
        float hz0t = -0.88f * u + sway_z, hz1t = 0.88f * u + sway_z;
        float hy0  = 8.05f * u, hy1 = 11.45f * u + bob_y;
        emit_quad({hx0t,hy1,hz0t}, {hx1t,hy1,hz0t}, {hx1t,hy1,hz1t}, {hx0t,hy1,hz1t}, flame_tx, flame_ty, halo_c);
        emit_quad({hx0b,hy0,hz1b}, {hx1b,hy0,hz1b}, {hx1b,hy0,hz0b}, {hx0b,hy0,hz0b}, flame_tx, flame_ty, halo_c);
        emit_quad({hx0t,hy1,hz1t}, {hx1t,hy1,hz1t}, {hx1b,hy0,hz1b}, {hx0b,hy0,hz1b}, flame_tx, flame_ty, halo_c);
        emit_quad({hx1t,hy1,hz0t}, {hx0t,hy1,hz0t}, {hx0b,hy0,hz0b}, {hx1b,hy0,hz0b}, flame_tx, flame_ty, halo_c);
        emit_quad({hx1t,hy1,hz1t}, {hx1t,hy1,hz0t}, {hx1b,hy0,hz0b}, {hx1b,hy0,hz1b}, flame_tx, flame_ty, halo_c);
        emit_quad({hx0t,hy1,hz0t}, {hx0t,hy1,hz1t}, {hx0b,hy0,hz1b}, {hx0b,hy0,hz0b}, flame_tx, flame_ty, halo_c);
    rlEnd();
    rlDrawRenderBatchActive();
    rlSetTexture(0);
}

static void DrawFenceBoxHelper(float x0, float y0, float z0, float x1, float y1, float z1,
                               int side_tx, int side_ty, int top_tx, int top_ty, Color tint) {
    auto uvs_side = Config::get_tile_uv(side_tx, side_ty);
    auto uvs_top  = Config::get_tile_uv(top_tx, top_ty);
    auto shade_c = [&](float m) -> Color {
        return Color{
            (unsigned char)std::clamp((int)(tint.r * m), 0, 255),
            (unsigned char)std::clamp((int)(tint.g * m), 0, 255),
            (unsigned char)std::clamp((int)(tint.b * m), 0, 255),
            tint.a
        };
    };
    auto quad = [&](Vector3 v0, Vector3 v1, Vector3 v2, Vector3 v3, const std::array<Vector2, 4>& uvs, float s) {
        Color c = shade_c(s);
        rlColor4ub(c.r, c.g, c.b, c.a);
        rlTexCoord2f(uvs[0].x, uvs[0].y); rlVertex3f(v0.x, v0.y, v0.z);
        rlTexCoord2f(uvs[1].x, uvs[1].y); rlVertex3f(v1.x, v1.y, v1.z);
        rlTexCoord2f(uvs[2].x, uvs[2].y); rlVertex3f(v2.x, v2.y, v2.z);
        rlTexCoord2f(uvs[3].x, uvs[3].y); rlVertex3f(v3.x, v3.y, v3.z);
    };
    quad({x0,y1,z1}, {x1,y1,z1}, {x1,y1,z0}, {x0,y1,z0}, uvs_top,  1.00f);
    quad({x0,y0,z0}, {x1,y0,z0}, {x1,y0,z1}, {x0,y0,z1}, uvs_top,  0.60f);
    quad({x0,y0,z1}, {x1,y0,z1}, {x1,y1,z1}, {x0,y1,z1}, uvs_side, 0.88f);
    quad({x1,y0,z0}, {x0,y0,z0}, {x0,y1,z0}, {x1,y1,z0}, uvs_side, 0.80f);
    quad({x1,y0,z1}, {x1,y0,z0}, {x1,y1,z0}, {x1,y1,z1}, uvs_side, 0.84f);
    quad({x0,y0,z0}, {x0,y0,z1}, {x0,y1,z1}, {x0,y1,z0}, uvs_side, 0.74f);
}

void DrawFenceMini3D(Texture2D spritesheet_tiles, const Config::BlockType& bt, float total_scale, Color tint) {
    int post_tx = bt.tex_x, post_ty = bt.tex_y;
    int top_tx  = bt.tex_top_x >= 0 ? bt.tex_top_x : post_tx;
    int top_ty  = bt.tex_top_y >= 0 ? bt.tex_top_y : post_ty;
    int rail_tx = bt.tex_front_x >= 0 ? bt.tex_front_x : post_tx;
    int rail_ty = bt.tex_front_y >= 0 ? bt.tex_front_y : post_ty;

    float s = total_scale;
    float pw = 0.25f * s;
    float px = 0.34f * s;
    float y0 = -0.50f * s, y1 = 0.50f * s;
    float rz = 0.085f * s;

    rlDrawRenderBatchActive();
    rlEnableBackfaceCulling();
    rlSetTexture(spritesheet_tiles.id);
    rlBegin(RL_QUADS);
        // Dos postes exteriores
        DrawFenceBoxHelper(-px - pw*0.5f, y0, -pw*0.5f, -px + pw*0.5f, y1, pw*0.5f, post_tx, post_ty, top_tx, top_ty, tint);
        DrawFenceBoxHelper( px - pw*0.5f, y0, -pw*0.5f,  px + pw*0.5f, y1, pw*0.5f, post_tx, post_ty, top_tx, top_ty, tint);
        // Dos travesaños horizontales
        DrawFenceBoxHelper(-px + pw*0.5f, -0.28f*s, -rz, px - pw*0.5f, -0.10f*s, rz, rail_tx, rail_ty, rail_tx, rail_ty, tint);
        DrawFenceBoxHelper(-px + pw*0.5f,  0.14f*s, -rz, px - pw*0.5f,  0.32f*s, rz, rail_tx, rail_ty, rail_tx, rail_ty, tint);
    rlEnd();
    rlDrawRenderBatchActive();
    rlSetTexture(0);
}

void DrawFenceGateMini3D(Texture2D spritesheet_tiles, const Config::BlockType& bt, float total_scale, Color tint) {
    int post_tx  = bt.tex_x, post_ty = bt.tex_y;
    int top_tx   = bt.tex_top_x >= 0 ? bt.tex_top_x : post_tx;
    int top_ty   = bt.tex_top_y >= 0 ? bt.tex_top_y : post_ty;
    int rail_tx  = bt.tex_front_x >= 0 ? bt.tex_front_x : post_tx;
    int rail_ty  = bt.tex_front_y >= 0 ? bt.tex_front_y : post_ty;
    int panel_tx = bt.tex_back_x >= 0 ? bt.tex_back_x : post_tx;
    int panel_ty = bt.tex_back_y >= 0 ? bt.tex_back_y : post_ty;

    float s = total_scale;
    float post_w = 0.14f * s;
    float post_x = 0.43f * s;
    float gz = 0.08f * s;

    rlDrawRenderBatchActive();
    rlEnableBackfaceCulling();
    rlSetTexture(spritesheet_tiles.id);
    rlBegin(RL_QUADS);
        // Dos postes fijos exteriores (flotantes estilo puerta de valla)
        DrawFenceBoxHelper(-post_x - post_w*0.5f, -0.32f*s, -gz, -post_x + post_w*0.5f, 0.46f*s, gz, post_tx, post_ty, top_tx, top_ty, tint);
        DrawFenceBoxHelper( post_x - post_w*0.5f, -0.32f*s, -gz,  post_x + post_w*0.5f, 0.46f*s, gz, post_tx, post_ty, top_tx, top_ty, tint);
        // Hojas izquierda y derecha con barras horizontales + montantes centrales
        DrawFenceBoxHelper(-post_x + post_w*0.5f, -0.30f*s, -gz*0.85f, -0.02f*s, -0.12f*s, gz*0.85f, rail_tx, rail_ty, rail_tx, rail_ty, tint);
        DrawFenceBoxHelper(-post_x + post_w*0.5f,  0.14f*s, -gz*0.85f, -0.02f*s,  0.32f*s, gz*0.85f, rail_tx, rail_ty, rail_tx, rail_ty, tint);
        DrawFenceBoxHelper(-0.14f*s,              -0.12f*s, -gz*0.75f, -0.02f*s,  0.14f*s, gz*0.75f, panel_tx, panel_ty, top_tx, top_ty, tint);

        DrawFenceBoxHelper( 0.02f*s,              -0.30f*s, -gz*0.85f,  post_x - post_w*0.5f, -0.12f*s, gz*0.85f, rail_tx, rail_ty, rail_tx, rail_ty, tint);
        DrawFenceBoxHelper( 0.02f*s,               0.14f*s, -gz*0.85f,  post_x - post_w*0.5f,  0.32f*s, gz*0.85f, rail_tx, rail_ty, rail_tx, rail_ty, tint);
        DrawFenceBoxHelper( 0.02f*s,              -0.12f*s, -gz*0.75f,  0.14f*s,              0.14f*s, gz*0.75f, panel_tx, panel_ty, top_tx, top_ty, tint);
    rlEnd();
    rlDrawRenderBatchActive();
    rlSetTexture(0);
}

void DrawDoorMini3D(Texture2D spritesheet_tiles, const Config::BlockType& bt, float total_scale, Color tint) {
    int bot_tx = bt.tex_x, bot_ty = bt.tex_y;
    int top_tx = (bt.tex_top_x >= 0) ? bt.tex_top_x : bot_tx;
    int top_ty = (bt.tex_top_y >= 0) ? bt.tex_top_y : bot_ty;

    float w = 0.50f * total_scale;
    float h = 1.00f * total_scale; // altura total 2*h = proporción 2:1 de puerta real
    float d = 0.11f * total_scale; // espesor fino (aprox 3/16 respecto a 16)

    auto uvs_bot = Config::get_tile_uv(bot_tx, bot_ty);
    auto uvs_top = Config::get_tile_uv(top_tx, top_ty);
    auto uvs_edge = Config::get_tile_uv(bot_tx, bot_ty, 0.25f, 0.25f, 0.75f, 0.75f);
    auto uvs_bot_flip = Config::get_tile_uv(bot_tx, bot_ty, 1.0f, 0.0f, 0.0f, 1.0f);
    auto uvs_top_flip = Config::get_tile_uv(top_tx, top_ty, 1.0f, 0.0f, 0.0f, 1.0f);
    auto shade_c = [&](float m) -> Color {
        return Color{
            (unsigned char)std::clamp((int)(tint.r * m), 0, 255),
            (unsigned char)std::clamp((int)(tint.g * m), 0, 255),
            (unsigned char)std::clamp((int)(tint.b * m), 0, 255),
            tint.a
        };
    };
    auto quad = [&](Vector3 v0, Vector3 v1, Vector3 v2, Vector3 v3, const std::array<Vector2, 4>& uvs, float s) {
        Color c = shade_c(s);
        rlColor4ub(c.r, c.g, c.b, c.a);
        rlTexCoord2f(uvs[0].x, uvs[0].y); rlVertex3f(v0.x, v0.y, v0.z);
        rlTexCoord2f(uvs[1].x, uvs[1].y); rlVertex3f(v1.x, v1.y, v1.z);
        rlTexCoord2f(uvs[2].x, uvs[2].y); rlVertex3f(v2.x, v2.y, v2.z);
        rlTexCoord2f(uvs[3].x, uvs[3].y); rlVertex3f(v3.x, v3.y, v3.z);
    };

    rlDrawRenderBatchActive();
    rlEnableBackfaceCulling();
    rlSetTexture(spritesheet_tiles.id);
    rlBegin(RL_QUADS);
        // Mitad inferior (-h .. 0): caras anchas espejadas para que manilla/bisagra coincidan, cantos limpios
        quad({-w, 0.0f,  d}, { w, 0.0f,  d}, { w, 0.0f, -d}, {-w, 0.0f, -d}, uvs_edge, 0.90f);
        quad({-w, -h,   -d}, { w, -h,   -d}, { w, -h,    d}, {-w, -h,    d}, uvs_edge, 0.58f);
        quad({-w, -h,    d}, { w, -h,    d}, { w, 0.0f,  d}, {-w, 0.0f,  d}, uvs_bot,  0.92f);
        quad({ w, -h,   -d}, {-w, -h,   -d}, {-w, 0.0f, -d}, { w, 0.0f, -d}, uvs_bot_flip, 0.84f);
        quad({ w, -h,    d}, { w, -h,   -d}, { w, 0.0f, -d}, { w, 0.0f,  d}, uvs_edge, 0.80f);
        quad({-w, -h,   -d}, {-w, -h,    d}, {-w, 0.0f,  d}, {-w, 0.0f, -d}, uvs_edge, 0.74f);

        // Mitad superior (0 .. +h): caras amplias (+Z/-Z) con textura superior de ventana espejada, cantos sólidos
        quad({-w,  h,    d}, { w,  h,    d}, { w,  h,   -d}, {-w,  h,   -d}, uvs_edge, 1.00f);
        quad({-w, 0.0f, -d}, { w, 0.0f, -d}, { w, 0.0f,  d}, {-w, 0.0f,  d}, uvs_edge, 0.65f);
        quad({-w, 0.0f,  d}, { w, 0.0f,  d}, { w,  h,    d}, {-w,  h,    d}, uvs_top,  0.96f);
        quad({ w, 0.0f, -d}, {-w, 0.0f, -d}, {-w,  h,   -d}, { w,  h,   -d}, uvs_top_flip, 0.86f);
        quad({ w, 0.0f,  d}, { w, 0.0f, -d}, { w,  h,   -d}, { w,  h,    d}, uvs_edge, 0.80f);
        quad({-w, 0.0f, -d}, {-w, 0.0f,  d}, {-w,  h,    d}, {-w,  h,   -d}, uvs_edge, 0.74f);
    rlEnd();
    rlDrawRenderBatchActive();
    rlSetTexture(0);
}

void DrawChestMini3D(Texture2D spritesheet_tiles, const Config::BlockType& bt, float total_scale, Color tint) {
    int side_tx  = bt.tex_x, side_ty = bt.tex_y;
    int top_tx   = (bt.tex_top_x >= 0) ? bt.tex_top_x : side_tx;
    int top_ty   = (bt.tex_top_y >= 0) ? bt.tex_top_y : side_ty;
    int front_tx = (bt.tex_front_x >= 0) ? bt.tex_front_x : side_tx;
    int front_ty = (bt.tex_front_y >= 0) ? bt.tex_front_y : side_ty;
    int latch_tx = (bt.tex_latch_x >= 0) ? bt.tex_latch_x : side_tx;
    int latch_ty = (bt.tex_latch_y >= 0) ? bt.tex_latch_y : side_ty;

    float hs = 0.4375f * total_scale; // 14/16 de bloque
    auto uvs_top   = Config::get_tile_uv(top_tx, top_ty);
    auto uvs_side  = Config::get_tile_uv(side_tx, side_ty);
    auto uvs_front = Config::get_tile_uv(front_tx, front_ty);
    auto uvs_latch = Config::get_tile_uv(latch_tx, latch_ty);

    auto shade_c = [&](float m) -> Color {
        return Color{
            (unsigned char)std::clamp((int)(tint.r * m), 0, 255),
            (unsigned char)std::clamp((int)(tint.g * m), 0, 255),
            (unsigned char)std::clamp((int)(tint.b * m), 0, 255),
            tint.a
        };
    };
    auto quad = [&](Vector3 v0, Vector3 v1, Vector3 v2, Vector3 v3, const std::array<Vector2, 4>& uvs, float s) {
        Color c = shade_c(s);
        rlColor4ub(c.r, c.g, c.b, c.a);
        rlTexCoord2f(uvs[0].x, uvs[0].y); rlVertex3f(v0.x, v0.y, v0.z);
        rlTexCoord2f(uvs[1].x, uvs[1].y); rlVertex3f(v1.x, v1.y, v1.z);
        rlTexCoord2f(uvs[2].x, uvs[2].y); rlVertex3f(v2.x, v2.y, v2.z);
        rlTexCoord2f(uvs[3].x, uvs[3].y); rlVertex3f(v3.x, v3.y, v3.z);
    };

    rlDrawRenderBatchActive();
    rlEnableBackfaceCulling();
    rlSetTexture(spritesheet_tiles.id);
    rlBegin(RL_QUADS);
        // Cuerpo principal (14x14x14)
        quad({-hs,  hs,  hs}, { hs,  hs,  hs}, { hs,  hs, -hs}, {-hs,  hs, -hs}, uvs_top,   1.00f);
        quad({-hs, -hs, -hs}, { hs, -hs, -hs}, { hs, -hs,  hs}, {-hs, -hs,  hs}, uvs_top,   0.58f);
        quad({-hs, -hs,  hs}, { hs, -hs,  hs}, { hs,  hs,  hs}, {-hs,  hs,  hs}, uvs_front, 0.92f);
        quad({ hs, -hs, -hs}, {-hs, -hs, -hs}, {-hs,  hs, -hs}, { hs,  hs, -hs}, uvs_side,  0.80f);
        quad({ hs, -hs,  hs}, { hs, -hs, -hs}, { hs,  hs, -hs}, { hs,  hs,  hs}, uvs_side,  0.86f);
        quad({-hs, -hs, -hs}, {-hs, -hs,  hs}, {-hs,  hs,  hs}, {-hs,  hs, -hs}, uvs_side,  0.76f);

        // Cerrojo frontal (+Z)
        float lx = 0.08f * total_scale;
        float ly0 = -0.02f * total_scale;
        float ly1 =  0.19f * total_scale;
        float lz1 = hs + 0.065f * total_scale;
        quad({-lx, ly1, lz1}, { lx, ly1, lz1}, { lx, ly1, hs}, {-lx, ly1, hs}, uvs_latch, 1.00f);
        quad({-lx, ly0,  hs}, { lx, ly0,  hs}, { lx, ly0, lz1}, {-lx, ly0, lz1}, uvs_latch, 0.65f);
        quad({-lx, ly0, lz1}, { lx, ly0, lz1}, { lx, ly1, lz1}, {-lx, ly1, lz1}, uvs_latch, 0.95f);
        quad({ lx, ly0, lz1}, { lx, ly0,  hs}, { lx, ly1,  hs}, { lx, ly1, lz1}, uvs_latch, 0.85f);
        quad({-lx, ly0,  hs}, {-lx, ly0, lz1}, {-lx, ly1, lz1}, {-lx, ly1,  hs}, uvs_latch, 0.78f);
    rlEnd();
    rlDrawRenderBatchActive();
    rlSetTexture(0);
}

void DrawNaturalBlockMini3D(
    Texture2D spritesheet_tiles,
    uint8_t block_id,
    const Config::BlockType& bt,
    float scale,
    float light,
    bool directional_shade
) {
    if (spritesheet_tiles.id == 0) return;

    int def_tx = bt.tex_x, def_ty = bt.tex_y;
    int top_tx = (bt.tex_top_x >= 0) ? bt.tex_top_x : def_tx;
    int top_ty = (bt.tex_top_y >= 0) ? bt.tex_top_y : def_ty;
    int bot_tx = (bt.tex_bottom_x >= 0) ? bt.tex_bottom_x : def_tx;
    int bot_ty = (bt.tex_bottom_y >= 0) ? bt.tex_bottom_y : def_ty;

    bool is_grass = (block_id == Config::GRASS);
    bool is_foliage = (bt.is_foliage || block_id == Config::LEAVES);

    if (is_grass && bt.tex_bottom_x < 0) {
        auto dit = Config::BLOCKS.find(Config::DIRT);
        if (dit != Config::BLOCKS.end() && dit->second.tex_x >= 0) {
            bot_tx = dit->second.tex_x;
            bot_ty = dit->second.tex_y;
        }
    }

    Color top_tint = WHITE;
    Color upper_tint = WHITE;
    Color lower_tint = WHITE;
    Color bot_tint = WHITE;
    if (is_foliage) {
        Color fcol{ 85, 168, 55, 255 };
        top_tint = upper_tint = lower_tint = bot_tint = fcol;
    } else if (is_grass) {
        Color gcol{ 117, 185, 68, 255 };
        top_tint = upper_tint = gcol;
        // La mitad inferior y la base usan textura de tierra sin tinte verde
        lower_tint = WHITE;
        bot_tint = WHITE;
    } else if (bt.is_grass) {
        Color gcol{ 117, 185, 68, 255 };
        top_tint = upper_tint = gcol;
    }

    auto mul_col = [&](Color base, float lum) -> Color {
        float f = std::clamp(lum * light, 0.0f, 1.0f);
        return Color{
            (unsigned char)std::clamp((int)(base.r * f), 0, 255),
            (unsigned char)std::clamp((int)(base.g * f), 0, 255),
            (unsigned char)std::clamp((int)(base.b * f), 0, 255),
            255
        };
    };

    float tw = 1.0f / (float)Config::TILES_ATLAS_COLS;
    float th = 1.0f / (float)Config::TILES_ATLAS_ROWS;

    float r_top  = 0.048f * scale;
    float r_mid  = 0.060f * scale;
    float r_bot  = 0.048f * scale;
    float y_peak = +0.048f * scale;
    float y_top  = +0.036f * scale;
    float y_mid  =  0.00f;
    float y_bot  = -0.042f * scale;

    auto uvs_top = Config::get_tile_uv(top_tx, top_ty);
    auto uvs_bot = Config::get_tile_uv(bot_tx, bot_ty);

    rlDisableBackfaceCulling();
    rlSetTexture(spritesheet_tiles.id);
    rlBegin(RL_QUADS);

    // Tapa superior octogonal
    for (int i = 0; i < 8; ++i) {
        int next = (i + 1) % 8;
        float a0 = i * (PI / 4.0f);
        float a1 = next * (PI / 4.0f);
        float mid_a = (a0 + a1) * 0.5f;
        float dir = directional_shade ? (0.90f + 0.10f * std::cos(mid_a - 2.35f)) : 1.0f;

        float u_cen_top = (uvs_top[0].x + uvs_top[1].x) * 0.5f;
        float v_cen_top = (uvs_top[0].y + uvs_top[2].y) * 0.5f;
        float uv_x0 = u_cen_top + std::cos(a0) * (tw * 0.45f);
        float uv_y0 = v_cen_top - std::sin(a0) * (th * 0.45f);
        float uv_x1 = u_cen_top + std::cos(a1) * (tw * 0.45f);
        float uv_y1 = v_cen_top - std::sin(a1) * (th * 0.45f);

        Color col_t = mul_col(top_tint, dir);
        rlColor4ub(col_t.r, col_t.g, col_t.b, 255);
        rlTexCoord2f(u_cen_top, v_cen_top); rlVertex3f(0.0f, y_peak, 0.0f);
        rlTexCoord2f(u_cen_top, v_cen_top); rlVertex3f(0.0f, y_peak, 0.0f);
        rlTexCoord2f(uv_x1, uv_y1); rlVertex3f(r_top * std::cos(a1), y_top, r_top * std::sin(a1));
        rlTexCoord2f(uv_x0, uv_y0); rlVertex3f(r_top * std::cos(a0), y_top, r_top * std::sin(a0));
    }

    // Banda lateral superior
    for (int i = 0; i < 8; ++i) {
        int next = (i + 1) % 8;
        float a0 = i * (PI / 4.0f);
        float a1 = next * (PI / 4.0f);
        float mid_a = (a0 + a1) * 0.5f;
        float dir = directional_shade ? (0.82f + 0.18f * std::cos(mid_a - 2.35f)) : 1.0f;

        float u0 = (i % 2) * 0.5f;
        float u1 = u0 + 0.5f;
        auto uvs_up = is_grass
            ? Config::get_tile_uv(top_tx, top_ty, u0, 0.0f, u1, 1.0f)
            : Config::get_tile_uv(def_tx, def_ty, u0, 0.0f, u1, 0.5f);

        Color col_s = mul_col(upper_tint, 0.88f * dir);
        rlColor4ub(col_s.r, col_s.g, col_s.b, 255);
        rlTexCoord2f(uvs_up[3].x, uvs_up[3].y); rlVertex3f(r_top * std::cos(a0), y_top, r_top * std::sin(a0));
        rlTexCoord2f(uvs_up[2].x, uvs_up[2].y); rlVertex3f(r_top * std::cos(a1), y_top, r_top * std::sin(a1));
        rlTexCoord2f(uvs_up[1].x, uvs_up[1].y); rlVertex3f(r_mid * std::cos(a1), y_mid, r_mid * std::sin(a1));
        rlTexCoord2f(uvs_up[0].x, uvs_up[0].y); rlVertex3f(r_mid * std::cos(a0), y_mid, r_mid * std::sin(a0));
    }

    // Banda lateral inferior
    for (int i = 0; i < 8; ++i) {
        int next = (i + 1) % 8;
        float a0 = i * (PI / 4.0f);
        float a1 = next * (PI / 4.0f);
        float mid_a = (a0 + a1) * 0.5f;
        float dir = directional_shade ? (0.82f + 0.18f * std::cos(mid_a - 2.35f)) : 1.0f;

        float u0 = (i % 2) * 0.5f;
        float u1 = u0 + 0.5f;
        auto uvs_lo = is_grass
            ? Config::get_tile_uv(bot_tx, bot_ty, u0, 0.0f, u1, 1.0f)
            : Config::get_tile_uv(def_tx, def_ty, u0, 0.5f, u1, 1.0f);

        Color col_ls = mul_col(lower_tint, 0.72f * dir);
        rlColor4ub(col_ls.r, col_ls.g, col_ls.b, 255);
        rlTexCoord2f(uvs_lo[3].x, uvs_lo[3].y); rlVertex3f(r_mid * std::cos(a0), y_mid, r_mid * std::sin(a0));
        rlTexCoord2f(uvs_lo[2].x, uvs_lo[2].y); rlVertex3f(r_mid * std::cos(a1), y_mid, r_mid * std::sin(a1));
        rlTexCoord2f(uvs_lo[1].x, uvs_lo[1].y); rlVertex3f(r_bot * std::cos(a1), y_bot, r_bot * std::sin(a1));
        rlTexCoord2f(uvs_lo[0].x, uvs_lo[0].y); rlVertex3f(r_bot * std::cos(a0), y_bot, r_bot * std::sin(a0));
    }

    // Tapa inferior octogonal
    for (int i = 0; i < 8; ++i) {
        int next = (i + 1) % 8;
        float a0 = i * (PI / 4.0f);
        float a1 = next * (PI / 4.0f);

        float u_cen_bot = (uvs_bot[0].x + uvs_bot[1].x) * 0.5f;
        float v_cen_bot = (uvs_bot[0].y + uvs_bot[2].y) * 0.5f;
        float uv_x0 = u_cen_bot + std::cos(a0) * (tw * 0.45f);
        float uv_y0 = v_cen_bot - std::sin(a0) * (th * 0.45f);
        float uv_x1 = u_cen_bot + std::cos(a1) * (tw * 0.45f);
        float uv_y1 = v_cen_bot - std::sin(a1) * (th * 0.45f);

        Color col_b = mul_col(bot_tint, 0.52f);
        rlColor4ub(col_b.r, col_b.g, col_b.b, 255);
        rlTexCoord2f(u_cen_bot, v_cen_bot); rlVertex3f(0.0f, y_bot, 0.0f);
        rlTexCoord2f(u_cen_bot, v_cen_bot); rlVertex3f(0.0f, y_bot, 0.0f);
        rlTexCoord2f(uv_x0, uv_y0); rlVertex3f(r_bot * std::cos(a0), y_bot, r_bot * std::sin(a0));
        rlTexCoord2f(uv_x1, uv_y1); rlVertex3f(r_bot * std::cos(a1), y_bot, r_bot * std::sin(a1));
    }

    rlEnd();
    rlDrawRenderBatchActive();
    rlSetTexture(0);
    rlEnableBackfaceCulling();
}

static void DrawCubeBlockMini3D(
    Texture2D spritesheet_tiles,
    const Config::BlockType& bt,
    float half_size,
    float light
) {
    if (spritesheet_tiles.id == 0) return;

    int def_tx = bt.tex_x, def_ty = bt.tex_y;
    int top_tx = (bt.tex_top_x >= 0) ? bt.tex_top_x : def_tx;
    int top_ty = (bt.tex_top_y >= 0) ? bt.tex_top_y : def_ty;
    int bot_tx = (bt.tex_bottom_x >= 0) ? bt.tex_bottom_x : def_tx;
    int bot_ty = (bt.tex_bottom_y >= 0) ? bt.tex_bottom_y : def_ty;
    int front_tx = (bt.tex_front_x >= 0) ? bt.tex_front_x : def_tx;
    int front_ty = (bt.tex_front_y >= 0) ? bt.tex_front_y : def_ty;

    auto uvs_top   = Config::get_tile_uv(top_tx, top_ty);
    auto uvs_bot   = Config::get_tile_uv(bot_tx, bot_ty);
    auto uvs_front = Config::get_tile_uv(front_tx, front_ty);
    auto uvs_side  = Config::get_tile_uv(def_tx, def_ty);

    auto quad = [&](Vector3 v0, Vector3 v1, Vector3 v2, Vector3 v3, const std::array<Vector2, 4>& uvs, float shade) {
        unsigned char c = (unsigned char)std::clamp((int)(255.0f * shade * light), 0, 255);
        rlColor4ub(c, c, c, 255);
        rlTexCoord2f(uvs[0].x, uvs[0].y); rlVertex3f(v0.x, v0.y, v0.z);
        rlTexCoord2f(uvs[1].x, uvs[1].y); rlVertex3f(v1.x, v1.y, v1.z);
        rlTexCoord2f(uvs[2].x, uvs[2].y); rlVertex3f(v2.x, v2.y, v2.z);
        rlTexCoord2f(uvs[3].x, uvs[3].y); rlVertex3f(v3.x, v3.y, v3.z);
    };

    const float hs = half_size;
    const bool is_glass = (bt.shape == Config::SHAPE_GLASS);

    rlDisableBackfaceCulling();
    if (is_glass) {
        BeginBlendMode(BLEND_ALPHA);
        rlSetTexture(spritesheet_tiles.id);
        rlBegin(RL_QUADS);
            // Caras traseras primero para ver los bordes interiores del vidrio
            quad({-hs, -hs, -hs}, { hs, -hs, -hs}, { hs, -hs,  hs}, {-hs, -hs,  hs}, uvs_bot,   0.58f);
            quad({ hs, -hs, -hs}, {-hs, -hs, -hs}, {-hs,  hs, -hs}, { hs,  hs, -hs}, uvs_side,  0.58f);
            quad({-hs, -hs, -hs}, {-hs, -hs,  hs}, {-hs,  hs,  hs}, {-hs,  hs, -hs}, uvs_side,  0.58f);
            // Caras frontales visibles
            quad({-hs,  hs,  hs}, { hs,  hs,  hs}, { hs,  hs, -hs}, {-hs,  hs, -hs}, uvs_top,   1.00f);
            quad({-hs, -hs,  hs}, { hs, -hs,  hs}, { hs,  hs,  hs}, {-hs,  hs,  hs}, uvs_front, 0.90f);
            quad({ hs, -hs,  hs}, { hs, -hs, -hs}, { hs,  hs, -hs}, { hs,  hs,  hs}, uvs_side,  0.78f);
        rlEnd();
        rlDrawRenderBatchActive();
        rlSetTexture(0);
        EndBlendMode();
    } else {
        rlSetTexture(spritesheet_tiles.id);
        rlBegin(RL_QUADS);
            quad({-hs,  hs,  hs}, { hs,  hs,  hs}, { hs,  hs, -hs}, {-hs,  hs, -hs}, uvs_top,   1.00f);
            quad({-hs, -hs, -hs}, { hs, -hs, -hs}, { hs, -hs,  hs}, {-hs, -hs,  hs}, uvs_bot,   0.55f);
            quad({-hs, -hs,  hs}, { hs, -hs,  hs}, { hs,  hs,  hs}, {-hs,  hs,  hs}, uvs_front, 0.88f);
            quad({ hs, -hs, -hs}, {-hs, -hs, -hs}, {-hs,  hs, -hs}, { hs,  hs, -hs}, uvs_side,  0.74f);
            quad({ hs, -hs,  hs}, { hs, -hs, -hs}, { hs,  hs, -hs}, { hs,  hs,  hs}, uvs_side,  0.70f);
            quad({-hs, -hs, -hs}, {-hs, -hs,  hs}, {-hs,  hs,  hs}, {-hs,  hs, -hs}, uvs_side,  0.78f);
        rlEnd();
        rlDrawRenderBatchActive();
        rlSetTexture(0);
    }
    rlEnableBackfaceCulling();
}

void PrebakeNaturalBlockIcons(Texture2D spritesheet_tiles) {
    if (!IsWindowReady() || spritesheet_tiles.id == 0) return;

    if (s_natural_icons_tex.id != 0) {
        UnloadTexture(s_natural_icons_tex);
        s_natural_icons_tex = { 0 };
    }
    s_natural_icon_rects.clear();

    auto is_cube_shape = [](uint8_t shape) {
        return shape == Config::SHAPE_CUBE
            || shape == Config::SHAPE_GLASS
            || shape == Config::SHAPE_FURNACE
            || shape == Config::SHAPE_CRAFTING_TABLE;
    };

    std::vector<uint8_t> ids;
    for (const auto& [id, bt] : Config::BLOCKS) {
        if (id == Config::AIR) continue;
        if ((bt.shape == Config::SHAPE_TERRAIN && bt.tex_icon_x < 0) || is_cube_shape(bt.shape)) {
            ids.push_back(id);
        }
    }
    if (ids.empty()) return;
    std::sort(ids.begin(), ids.end());

    const int kCell = 64;
    const int kCols = 8;
    const int kRows = ((int)ids.size() + kCols - 1) / kCols;

    RenderTexture2D cell_rt = LoadRenderTexture(kCell, kCell);
    if (cell_rt.id == 0) return;
    SetTextureFilter(cell_rt.texture, TEXTURE_FILTER_POINT);

    Image atlas_img = GenImageColor(kCols * kCell, kRows * kCell, BLANK);
    if (atlas_img.format != PIXELFORMAT_UNCOMPRESSED_R8G8B8A8) {
        ImageFormat(&atlas_img, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8);
    }

    Camera3D cam_terrain{};
    cam_terrain.position = { 0.0f, 0.130f, 0.215f };
    cam_terrain.target   = { 0.0f, 0.0f, 0.0f };
    cam_terrain.up       = { 0.0f, 1.0f, 0.0f };
    cam_terrain.fovy     = 34.0f;
    cam_terrain.projection = CAMERA_PERSPECTIVE;

    Camera3D cam_cube{};
    cam_cube.position = { 0.0f, 0.150f, 0.212f };
    cam_cube.target   = { 0.0f, 0.0f, 0.0f };
    cam_cube.up       = { 0.0f, 1.0f, 0.0f };
    cam_cube.fovy     = 34.0f;
    cam_cube.projection = CAMERA_PERSPECTIVE;

    auto* dst_bytes = static_cast<unsigned char*>(atlas_img.data);

    for (size_t i = 0; i < ids.size(); ++i) {
        uint8_t id = ids[i];
        const auto& bt = Config::BLOCKS.at(id);
        int col = (int)i % kCols;
        int row = (int)i / kCols;
        const bool is_cube = is_cube_shape(bt.shape);

        rlDrawRenderBatchActive();
        BeginTextureMode(cell_rt);
            ClearBackground(BLANK);
            BeginMode3D(is_cube ? cam_cube : cam_terrain);
                rlEnableDepthTest();
                rlEnableDepthMask();
                rlPushMatrix();
                    if (is_cube) {
                        rlRotatef(-45.0f, 0.0f, 1.0f, 0.0f);
                        DrawCubeBlockMini3D(spritesheet_tiles, bt, 0.044f, 1.0f);
                    } else {
                        rlRotatef(22.0f, 0.0f, 1.0f, 0.0f);
                        DrawNaturalBlockMini3D(spritesheet_tiles, id, bt, 1.06f, 1.0f, true);
                    }
                rlPopMatrix();
            EndMode3D();
        EndTextureMode();
        rlDrawRenderBatchActive();

        Image snap = LoadImageFromTexture(cell_rt.texture);
        if (snap.data && snap.width == kCell && snap.height == kCell) {
            if (snap.format != PIXELFORMAT_UNCOMPRESSED_R8G8B8A8) {
                ImageFormat(&snap, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8);
            }
            ImageFlipVertical(&snap);
            const auto* src_bytes = static_cast<const unsigned char*>(snap.data);

            // Auto-centrado exacto por bounding-box visible (alpha > 0)
            int min_x = kCell, min_y = kCell, max_x = -1, max_y = -1;
            for (int y = 0; y < kCell; ++y) {
                for (int x = 0; x < kCell; ++x) {
                    if (src_bytes[(static_cast<size_t>(y) * kCell + x) * 4u + 3u] > 0) {
                        if (x < min_x) min_x = x;
                        if (x > max_x) max_x = x;
                        if (y < min_y) min_y = y;
                        if (y > max_y) max_y = y;
                    }
                }
            }

            int dst_cell_x = col * kCell;
            int dst_cell_y = row * kCell;
            if (max_x >= min_x && max_y >= min_y) {
                int bw = max_x - min_x + 1;
                int bh = max_y - min_y + 1;
                int pad_x = (kCell - bw) / 2;
                int pad_y = (kCell - bh) / 2;
                const size_t copy_bytes = static_cast<size_t>(bw) * 4u;
                for (int y = 0; y < bh; ++y) {
                    std::memcpy(
                        dst_bytes + (static_cast<size_t>(dst_cell_y + pad_y + y) * static_cast<size_t>(atlas_img.width) + static_cast<size_t>(dst_cell_x + pad_x)) * 4u,
                        src_bytes + (static_cast<size_t>(min_y + y) * static_cast<size_t>(kCell) + static_cast<size_t>(min_x)) * 4u,
                        copy_bytes
                    );
                }
            }
            s_natural_icon_rects[id] = { (float)dst_cell_x, (float)dst_cell_y, (float)kCell, (float)kCell };
        }
        if (snap.data) UnloadImage(snap);
    }

    s_natural_icons_tex = LoadTextureFromImage(atlas_img);
    if (s_natural_icons_tex.id != 0) {
        SetTextureFilter(s_natural_icons_tex, TEXTURE_FILTER_POINT);
    }
    UnloadImage(atlas_img);
    UnloadRenderTexture(cell_rt);

    // Pre-horneado de siluetas de ranuras de armadura vacías a partir de los sprites reales de hierro
    if (s_armor_slot_silhouettes.id != 0) {
        UnloadTexture(s_armor_slot_silhouettes);
        s_armor_slot_silhouettes = { 0 };
    }
    static const char* kSilPaths[4] = {
        "assets/textures/item/iron_helmet.png",
        "assets/textures/item/iron_chestplate.png",
        "assets/textures/item/iron_leggings.png",
        "assets/textures/item/iron_boots.png"
    };
    const int kSilSize = 128;
    Image strip = GenImageColor(kSilSize * 4, kSilSize, BLANK);
    if (strip.format != PIXELFORMAT_UNCOMPRESSED_R8G8B8A8) {
        ImageFormat(&strip, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8);
    }
    auto* strip_px = static_cast<unsigned char*>(strip.data);
    bool any_sil = false;
    for (int i = 0; i < 4; ++i) {
        if (!std::filesystem::exists(kSilPaths[i])) continue;
        Image img = LoadImage(kSilPaths[i]);
        if (!img.data) continue;
        if (img.width != kSilSize || img.height != kSilSize) {
            ImageResizeNN(&img, kSilSize, kSilSize);
        }
        if (img.format != PIXELFORMAT_UNCOMPRESSED_R8G8B8A8) {
            ImageFormat(&img, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8);
        }
        const auto* src_px = static_cast<const unsigned char*>(img.data);
        const int ox = i * kSilSize;
        for (int y = 0; y < kSilSize; ++y) {
            for (int x = 0; x < kSilSize; ++x) {
                const size_t si = (static_cast<size_t>(y) * kSilSize + x) * 4u;
                unsigned char a = src_px[si + 3];
                if (a == 0) continue;
                float lum = (0.299f * src_px[si] + 0.587f * src_px[si + 1] + 0.114f * src_px[si + 2]) / 255.0f;
                float shade = 0.68f + 0.42f * lum;
                const size_t di = (static_cast<size_t>(y) * (kSilSize * 4) + (ox + x)) * 4u;
                strip_px[di + 0] = static_cast<unsigned char>(std::clamp((int)(94.0f * shade), 0, 255));
                strip_px[di + 1] = static_cast<unsigned char>(std::clamp((int)(109.0f * shade), 0, 255));
                strip_px[di + 2] = static_cast<unsigned char>(std::clamp((int)(132.0f * shade), 0, 255));
                strip_px[di + 3] = static_cast<unsigned char>(std::clamp((int)(a * 0.62f), 0, 255));
            }
        }
        UnloadImage(img);
        any_sil = true;
    }
    if (any_sil) {
        s_armor_slot_silhouettes = LoadTextureFromImage(strip);
        if (s_armor_slot_silhouettes.id != 0) {
            SetTextureFilter(s_armor_slot_silhouettes, TEXTURE_FILTER_POINT);
        }
    }
    UnloadImage(strip);
}

Texture2D GetArmorSlotSilhouettesTex() {
    return s_armor_slot_silhouettes;
}

bool GetPrebakedBlockIconUV(uint8_t block_id, Texture2D& out_tex, Rectangle& out_src) {
    if (s_natural_icons_tex.id == 0) return false;
    auto it = s_natural_icon_rects.find(block_id);
    if (it == s_natural_icon_rects.end()) return false;
    out_tex = s_natural_icons_tex;
    out_src = it->second;
    return true;
}

static const char* kInvPreviewPixelArtFs = R"GLSL(
#version 330
uniform sampler2D colorTex;
uniform sampler2D depthTex;
uniform sampler2D paletteLut;
uniform vec2 texRes;
uniform float nearPlane;
uniform float farPlane;
uniform int hasPaletteLut;
out vec4 finalColor;

float linear_d(float d) {
    if (d >= 0.99999) return farPlane;
    float ndc = d * 2.0 - 1.0;
    return (2.0 * nearPlane * farPlane) /
           max(farPlane + nearPlane - ndc * (farPlane - nearPlane), 1e-4);
}

vec3 sample_palette(vec3 rgb) {
    vec3 c = clamp(rgb, 0.0, 1.0) * 63.0;
    int r = clamp(int(c.r + 0.5), 0, 63);
    int g = clamp(int(c.g + 0.5), 0, 63);
    int b = clamp(int(c.b + 0.5), 0, 63);
    int tileX = b & 7;
    int tileY = b >> 3;
    return texelFetch(paletteLut, ivec2(tileX * 64 + r, tileY * 64 + g), 0).rgb;
}

vec3 srgb_to_linear(vec3 c) {
    c = clamp(c, 0.0, 1.0);
    vec3 lo = c / 12.92;
    vec3 hi = pow((c + 0.055) / 1.055, vec3(2.4));
    return mix(hi, lo, vec3(lessThanEqual(c, vec3(0.04045))));
}

vec3 linear_to_srgb(vec3 c) {
    c = max(c, vec3(0.0));
    vec3 lo = c * 12.92;
    vec3 hi = 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055;
    return clamp(mix(hi, lo, vec3(lessThanEqual(c, vec3(0.0031308)))), 0.0, 1.0);
}

vec3 linear_to_oklab(vec3 c) {
    float l = 0.4122214708 * c.r + 0.5363325363 * c.g + 0.0514459929 * c.b;
    float m = 0.2119034982 * c.r + 0.6806995451 * c.g + 0.1073969566 * c.b;
    float s = 0.0883024619 * c.r + 0.2817188376 * c.g + 0.6299787005 * c.b;
    vec3 lms = vec3(l, m, s);
    vec3 cbrt = sign(lms) * pow(max(abs(lms), vec3(1e-7)), vec3(1.0 / 3.0));
    return vec3(
        0.2104542553 * cbrt.x + 0.7936177850 * cbrt.y - 0.0040720468 * cbrt.z,
        1.9779984951 * cbrt.x - 2.4285922050 * cbrt.y + 0.4505937099 * cbrt.z,
        0.0259040371 * cbrt.x + 0.7827717662 * cbrt.y - 0.8086757660 * cbrt.z
    );
}

vec3 oklab_to_linear(vec3 lab) {
    float l_ = lab.x + 0.3963377774 * lab.y + 0.2158037573 * lab.z;
    float m_ = lab.x - 0.1055613458 * lab.y - 0.0638541728 * lab.z;
    float s_ = lab.x - 0.0894841775 * lab.y - 1.2914855480 * lab.z;
    float l = l_ * l_ * l_;
    float m = m_ * m_ * m_;
    float s = s_ * s_ * s_;
    return vec3(
        +4.0767416621 * l - 3.3077115913 * m + 0.2309699292 * s,
        -1.2684380046 * l + 2.6097574011 * m - 0.3413193965 * s,
        -0.0041960863 * l - 0.7034186147 * m + 1.7076147010 * s
    );
}

void main() {
    int maxX = max(int(texRes.x) - 1, 0);
    int maxY = max(int(texRes.y) - 1, 0);
    ivec2 p = clamp(ivec2(gl_FragCoord.xy), ivec2(0), ivec2(maxX, maxY));

    vec4 col = texelFetch(colorTex, p, 0);
    if (col.a < 0.5) discard;

    float d = texelFetch(depthTex, p, 0).r;
    float zc = linear_d(d);
    float invZc = 1.0 / max(zc, 0.05);
    float edgeShift = 0.0;

    ivec2 offs[4] = ivec2[4](ivec2(-1, 0), ivec2(1, 0), ivec2(0, -1), ivec2(0, 1));
    for (int i = 0; i < 4; ++i) {
        ivec2 q = p + offs[i];
        if (q.x < 0 || q.y < 0 || q.x > maxX || q.y > maxY) {
            edgeShift = min(edgeShift, -0.14);
            continue;
        }
        vec4 cq = texelFetch(colorTex, q, 0);
        if (cq.a < 0.5) {
            edgeShift = min(edgeShift, -0.14);
        } else {
            float zq = linear_d(texelFetch(depthTex, q, 0).r);
            float invZq = 1.0 / max(zq, 0.05);
            if (invZc - invZq > 0.14) {
                edgeShift = min(edgeShift, -0.10);
            }
        }
    }

    vec3 lab = linear_to_oklab(srgb_to_linear(col.rgb));
    if (edgeShift < 0.0) {
        float k = clamp(-edgeShift / 0.14, 0.0, 1.0);
        lab.x = max(0.12, lab.x * mix(1.0, 0.64, k));
        lab.z -= 0.008 * k;
    }

    vec3 outRgb = linear_to_srgb(oklab_to_linear(lab));
    if (hasPaletteLut == 1) {
        vec3 palRgb = sample_palette(outRgb);
        float qLuma = dot(outRgb, vec3(0.2126, 0.7152, 0.0722));
        float snapW = 0.40 * smoothstep(0.10, 0.42, qLuma);
        outRgb = mix(outRgb, palRgb, snapW);
    }
    finalColor = vec4(outRgb, 1.0);
}
)GLSL";

static void EnsureInvPreviewTargets(int rt_w, int rt_h) {
    if (s_inv_preview_raw.id == 0 || s_inv_preview_raw.texture.width != rt_w || s_inv_preview_raw.texture.height != rt_h) {
        if (s_inv_preview_raw.id != 0) {
            rlUnloadFramebuffer(s_inv_preview_raw.id);
            if (s_inv_preview_raw.texture.id != 0) rlUnloadTexture(s_inv_preview_raw.texture.id);
            if (s_inv_preview_raw.depth.id != 0) rlUnloadTexture(s_inv_preview_raw.depth.id);
            s_inv_preview_raw = { 0 };
        }
        unsigned int fbo = rlLoadFramebuffer();
        if (fbo != 0) {
            rlEnableFramebuffer(fbo);
            unsigned int col_id = rlLoadTexture(nullptr, rt_w, rt_h, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8, 1);
            unsigned int dep_id = rlLoadTextureDepth(rt_w, rt_h, false);
            rlFramebufferAttach(fbo, col_id, RL_ATTACHMENT_COLOR_CHANNEL0, RL_ATTACHMENT_TEXTURE2D, 0);
            rlFramebufferAttach(fbo, dep_id, RL_ATTACHMENT_DEPTH, RL_ATTACHMENT_TEXTURE2D, 0);
            bool ok = rlFramebufferComplete(fbo);
            rlDisableFramebuffer();
            if (ok && col_id != 0 && dep_id != 0) {
                s_inv_preview_raw.id = fbo;
                s_inv_preview_raw.texture = { col_id, rt_w, rt_h, 1, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8 };
                s_inv_preview_raw.depth = { dep_id, rt_w, rt_h, 1, 19 };
                SetTextureFilter(s_inv_preview_raw.texture, TEXTURE_FILTER_POINT);
                SetTextureWrap(s_inv_preview_raw.texture, TEXTURE_WRAP_CLAMP);
                SetTextureFilter(s_inv_preview_raw.depth, TEXTURE_FILTER_POINT);
                SetTextureWrap(s_inv_preview_raw.depth, TEXTURE_WRAP_CLAMP);
            } else {
                rlUnloadFramebuffer(fbo);
                if (col_id != 0) rlUnloadTexture(col_id);
                if (dep_id != 0) rlUnloadTexture(dep_id);
            }
        }
    }
    if (s_inv_preview_rt.id == 0 || s_inv_preview_rt.texture.width != rt_w || s_inv_preview_rt.texture.height != rt_h) {
        if (s_inv_preview_rt.id != 0) UnloadRenderTexture(s_inv_preview_rt);
        s_inv_preview_rt = LoadRenderTexture(rt_w, rt_h);
        if (s_inv_preview_rt.id != 0) {
            SetTextureFilter(s_inv_preview_rt.texture, TEXTURE_FILTER_POINT);
            SetTextureWrap(s_inv_preview_rt.texture, TEXTURE_WRAP_CLAMP);
        }
    }
    if (s_inv_preview_pa_shader.id == 0) {
        s_inv_preview_pa_shader = LoadShaderFromMemory(nullptr, kInvPreviewPixelArtFs);
        if (s_inv_preview_pa_shader.id != 0) {
            s_inv_pa_color_loc   = GetShaderLocation(s_inv_preview_pa_shader, "colorTex");
            s_inv_pa_depth_loc   = GetShaderLocation(s_inv_preview_pa_shader, "depthTex");
            s_inv_pa_pal_loc     = GetShaderLocation(s_inv_preview_pa_shader, "paletteLut");
            s_inv_pa_res_loc     = GetShaderLocation(s_inv_preview_pa_shader, "texRes");
            s_inv_pa_near_loc    = GetShaderLocation(s_inv_preview_pa_shader, "nearPlane");
            s_inv_pa_far_loc     = GetShaderLocation(s_inv_preview_pa_shader, "farPlane");
            s_inv_pa_has_pal_loc = GetShaderLocation(s_inv_preview_pa_shader, "hasPaletteLut");
        }
    }
}

void UpdateInventoryPlayerPreview(
    Rectangle box,
    Vector2 mouse_pos,
    UI& ui,
    Texture2D spritesheet_tiles,
    Texture2D spritesheet_items,
    Texture2D palette_lut
) {
    if (!IsWindowReady() || box.width <= 4.0f || box.height <= 4.0f) return;

    // Resolución 124x124: mantiene el estilo pixel-art con mejor definición del rostro y armadura
    const int rt_w = 124;
    const int rt_h = 124;
    EnsureInvPreviewTargets(rt_w, rt_h);
    if (s_inv_preview_rt.id == 0) return;

    float cx = box.x + box.width * 0.5f;
    float cy = box.y + box.height * 0.36f;
    float dx = std::clamp((mouse_pos.x - cx) / 140.0f, -1.0f, 1.0f);
    float dy = std::clamp((mouse_pos.y - cy) / 130.0f, -1.0f, 1.0f);

    ThirdPersonPlayerParams tp{};
    tp.feet_pos = { 0.0f, 0.0f, 0.0f };
    tp.body_yaw_deg = dx * 22.0f - 10.0f;
    tp.head_yaw_deg = dx * 48.0f;
    tp.head_pitch_deg = -dy * 24.0f;
    tp.walk_phase = static_cast<float>(GetTime()) * 1.4f;
    tp.walk_amount = 0.04f;
    tp.light = 1.0f;
    tp.hurt_flash = 0.0f;
    tp.is_dead = false;
    tp.is_grounded = true;
    tp.crouch_amount = 0.0f;

    ViewmodelState dummy_vm{};
    Camera3D cam{};
    cam.position = { 0.0f, 1.02f, 3.65f };
    cam.target   = { 0.0f, 0.90f, 0.0f };
    cam.up       = { 0.0f, 1.0f, 0.0f };
    cam.fovy     = 39.0f;
    cam.projection = CAMERA_PERSPECTIVE;

    const float near_p = 0.05f;
    const float far_p = 30.0f;
    const bool use_pa_pass = (s_inv_preview_raw.id != 0 && s_inv_preview_raw.depth.id != 0 && s_inv_preview_pa_shader.id != 0);

    rlDrawRenderBatchActive();
    rlSetClipPlanes(near_p, far_p);
    if (use_pa_pass) {
        // Paso 1: renderizar el modelo 3D a baja resolución (color + depth)
        BeginTextureMode(s_inv_preview_raw);
            ClearBackground(BLANK);
            BeginMode3D(cam);
                rlEnableDepthTest();
                rlEnableDepthMask();
                DrawThirdPersonPlayer(tp, dummy_vm, ui, spritesheet_tiles, spritesheet_items);
            EndMode3D();
        EndTextureMode();
        rlDrawRenderBatchActive();

        // Paso 2: aplicar contorno por profundidad en OKLab y snap a paleta pixel-art
        float res_v[2] = { (float)rt_w, (float)rt_h };
        int has_pal = (palette_lut.id != 0) ? 1 : 0;
        BeginTextureMode(s_inv_preview_rt);
            ClearBackground(BLANK);
            rlDisableDepthTest();
            BeginShaderMode(s_inv_preview_pa_shader);
                if (s_inv_pa_res_loc >= 0) SetShaderValue(s_inv_preview_pa_shader, s_inv_pa_res_loc, res_v, SHADER_UNIFORM_VEC2);
                if (s_inv_pa_near_loc >= 0) SetShaderValue(s_inv_preview_pa_shader, s_inv_pa_near_loc, &near_p, SHADER_UNIFORM_FLOAT);
                if (s_inv_pa_far_loc >= 0) SetShaderValue(s_inv_preview_pa_shader, s_inv_pa_far_loc, &far_p, SHADER_UNIFORM_FLOAT);
                if (s_inv_pa_has_pal_loc >= 0) SetShaderValue(s_inv_preview_pa_shader, s_inv_pa_has_pal_loc, &has_pal, SHADER_UNIFORM_INT);
                if (s_inv_pa_color_loc >= 0) SetShaderValueTexture(s_inv_preview_pa_shader, s_inv_pa_color_loc, s_inv_preview_raw.texture);
                if (s_inv_pa_depth_loc >= 0) SetShaderValueTexture(s_inv_preview_pa_shader, s_inv_pa_depth_loc, s_inv_preview_raw.depth);
                if (has_pal && s_inv_pa_pal_loc >= 0) SetShaderValueTexture(s_inv_preview_pa_shader, s_inv_pa_pal_loc, palette_lut);
                DrawRectangle(0, 0, rt_w, rt_h, WHITE);
                rlDrawRenderBatchActive();
            EndShaderMode();
            rlEnableDepthTest();
        EndTextureMode();
    } else {
        BeginTextureMode(s_inv_preview_rt);
            ClearBackground(BLANK);
            BeginMode3D(cam);
                rlEnableDepthTest();
                rlEnableDepthMask();
                DrawThirdPersonPlayer(tp, dummy_vm, ui, spritesheet_tiles, spritesheet_items);
            EndMode3D();
        EndTextureMode();
    }
    rlSetClipPlanes(0.05f, Config::get_far_clip());
    rlDrawRenderBatchActive();
}

static void draw_pixel_ellipse(int cx, int cy, int rx, int ry, int step, Color col) {
    if (rx <= 0 || ry <= 0 || step <= 0) return;
    const float inv_rx2 = 1.0f / (float)(rx * rx);
    const float inv_ry2 = 1.0f / (float)(ry * ry);
    for (int dy = -ry; dy <= ry; dy += step) {
        float y = (float)dy + step * 0.5f;
        float t = 1.0f - y * y * inv_ry2;
        if (t <= 0.0f) continue;
        int half_w = (int)(std::sqrt(t) * (float)rx);
        half_w = (half_w / step) * step;
        if (half_w <= 0) continue;
        DrawRectangle(cx - half_w, cy + dy, half_w * 2, step, col);
    }
}

void DrawInventoryPlayerPreview(Rectangle box) {
    const int bx = (int)box.x;
    const int by = (int)box.y;
    const int bw = (int)box.width;
    const int bh = (int)box.height;
    const int ps = 2; // Grilla pixel-art 2x2 igual que el personaje 82x82 -> 164x164

    // 1. Degradado vertical escalonado en pizarra profunda
    const int bands = 8;
    static const Color kBgTop = { 20, 26, 38, 255 };
    static const Color kBgMid = { 36, 47, 65, 255 };
    static const Color kBgBot = { 24, 31, 45, 255 };
    for (int i = 0; i < bands; ++i) {
        float t = (float)i / (float)(bands - 1);
        Color c;
        if (t < 0.55f) {
            float u = t / 0.55f;
            c = {
                (unsigned char)(kBgTop.r + (kBgMid.r - kBgTop.r) * u),
                (unsigned char)(kBgTop.g + (kBgMid.g - kBgTop.g) * u),
                (unsigned char)(kBgTop.b + (kBgMid.b - kBgTop.b) * u),
                255
            };
        } else {
            float u = (t - 0.55f) / 0.45f;
            c = {
                (unsigned char)(kBgMid.r + (kBgBot.r - kBgMid.r) * u),
                (unsigned char)(kBgMid.g + (kBgBot.g - kBgMid.g) * u),
                (unsigned char)(kBgMid.b + (kBgBot.b - kBgMid.b) * u),
                255
            };
        }
        int y0 = by + (i * bh) / bands;
        int y1 = by + ((i + 1) * bh) / bands;
        DrawRectangle(bx, y0, bw, y1 - y0, c);
    }

    // 2. Halo radial suave escalonado detrás del torso para dar profundidad
    const int hcx = bx + bw / 2;
    const int hcy = by + (int)(bh * 0.46f);
    draw_pixel_ellipse(hcx, hcy, 62, 66, ps, Color{ 68, 92, 124, 30 });
    draw_pixel_ellipse(hcx, hcy, 46, 50, ps, Color{ 82, 110, 148, 36 });
    draw_pixel_ellipse(hcx, hcy, 30, 34, ps, Color{ 98, 128, 168, 34 });

    // 3. Pedestal elíptico pixel-art + sombra de contacto bicapa bajo las botas
    const int pcy = by + (int)(bh * 0.848f);
    // Sombra proyectada en el suelo bajo el pedestal
    draw_pixel_ellipse(hcx, pcy + 8, 52, 13, ps, Color{ 10, 14, 22, 115 });
    // Canto frontal biselado del pedestal
    draw_pixel_ellipse(hcx, pcy + 6, 46, 11, ps, Color{ 20, 26, 38, 255 });
    draw_pixel_ellipse(hcx, pcy + 3, 46, 11, ps, Color{ 32, 41, 56, 255 });
    // Borde superior iluminado y superficie de pizarra
    draw_pixel_ellipse(hcx, pcy, 46, 11, ps, Color{ 64, 79, 102, 255 });
    draw_pixel_ellipse(hcx, pcy + 1, 42, 9, ps, Color{ 44, 54, 72, 255 });
    // Sombra de contacto elíptica bicapa bajo las botas
    draw_pixel_ellipse(hcx, pcy + 1, 26, 6, ps, Color{ 10, 14, 22, 120 });
    draw_pixel_ellipse(hcx, pcy + 1, 16, 4, ps, Color{ 8, 10, 18, 180 });

    // 4. Viñeta interior sutil (marco pixel-art 2px)
    DrawRectangle(bx, by, bw, ps, Color{ 14, 18, 28, 130 });
    DrawRectangle(bx, by + bh - ps, bw, ps, Color{ 14, 18, 28, 145 });
    DrawRectangle(bx, by, ps, bh, Color{ 14, 18, 28, 110 });
    DrawRectangle(bx + bw - ps, by, ps, bh, Color{ 14, 18, 28, 110 });

    // 5. Personaje 3D con estética pixel-art
    if (s_inv_preview_rt.id == 0) return;
    Rectangle src = { 0.0f, 0.0f, (float)s_inv_preview_rt.texture.width, -(float)s_inv_preview_rt.texture.height };
    DrawTexturePro(s_inv_preview_rt.texture, src, box, { 0.0f, 0.0f }, 0.0f, WHITE);
}
