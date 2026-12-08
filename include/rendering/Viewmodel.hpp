#pragma once
#include <raylib.h>
#include <string>

class UI;
namespace Config { struct BlockType; }

struct ViewmodelState {
    float walk_bob_timer = 0.0f;
    float bob_x = 0.0f, bob_y = 0.0f;
    float swing_timer = 0.0f;
    int prev_slot = -1;
    int prev_tool_idx = -2;
    float equip_anim = 1.0f;
    float sway_x = 0.0f, sway_y = 0.0f;
    float land_dip = 0.0f;
    float hit_recoil = 0.0f;
    bool is_drawing_bow = false;
    float bow_draw_progress = 0.0f;
    bool is_eating = false;
    float eat_progress = 0.0f;
};

struct ThirdPersonPlayerParams {
    Vector3 feet_pos;
    float body_yaw_deg;
    float head_yaw_deg;
    float head_pitch_deg;
    float walk_phase;
    float walk_amount;
    float light;
    float hurt_flash;
    bool is_dead;
    bool is_grounded;
    float crouch_amount = 0.0f;
};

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
    float attack_charge = 1.0f,
    bool render_mesh = true,
    float walk_phase = -1.0f,
    float walk_amount = 0.0f,
    float crouch_amount = 0.0f
);

void DrawThirdPersonPlayer(
    const ThirdPersonPlayerParams& p,
    const ViewmodelState& vm_state,
    UI& ui,
    Texture2D spritesheet_tiles,
    Texture2D spritesheet_items
);

void DrawBedMini3D(
    Texture2D spritesheet_tiles,
    const Config::BlockType& bt,
    float half_w,
    Color tint
);

void DrawTorchMini3D(
    Texture2D spritesheet_tiles,
    const Config::BlockType& bt,
    float total_scale,
    float time_sec,
    Color tint
);

void DrawFenceMini3D(
    Texture2D spritesheet_tiles,
    const Config::BlockType& bt,
    float total_scale,
    Color tint
);

void DrawFenceGateMini3D(
    Texture2D spritesheet_tiles,
    const Config::BlockType& bt,
    float total_scale,
    Color tint
);

void DrawDoorMini3D(
    Texture2D spritesheet_tiles,
    const Config::BlockType& bt,
    float total_scale,
    Color tint
);

void DrawChestMini3D(
    Texture2D spritesheet_tiles,
    const Config::BlockType& bt,
    float total_scale,
    Color tint
);

void ReloadPlayerSkinTexture(const std::string& pack_path = "");
