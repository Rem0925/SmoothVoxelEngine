#pragma once
#include <raylib.h>

class World;

struct PlayerPhysicsState {
    float player_vel_y = 0.0f;
    bool is_grounded = false;
    float smooth_step_offset = 0.0f;
    bool spectator_mode = false;
    bool creative_mode = false;
    bool is_flying = false;
    float fall_distance = 0.0f;
    bool just_landed = false;
    float landed_fall_distance = 0.0f;
    bool feet_in_water = false;
    bool body_in_water = false;
    bool head_in_water = false;
    bool in_lava = false;
    bool head_in_lava = false;
    bool is_crouching = false;
};

// pre_move_pos = position before WASD (for collision fallback)
// post_move_pos = position after WASD, before physics (for target compensation)
void UpdatePlayerPhysics(World& world, Camera3D& camera, PlayerPhysicsState& state,
                         Vector3 pre_move_pos, Vector3 post_move_pos,
                         float dt, bool jump_pressed, bool jump_held,
                         bool crouch_held = false);
