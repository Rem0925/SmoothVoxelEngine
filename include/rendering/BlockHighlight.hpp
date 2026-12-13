#pragma once
#include <raylib.h>
#include "rendering/Raycast.hpp"

class World;
class UI;

struct BlockHighlightParams {
    World& world;
    UI& ui;
    Camera3D camera;
    bool ray_hit_valid;
    Vector3 target_solid;
    Vector3 target_empty;
    Vector3 hit;
    Texture2D spritesheet;
    float mining_progress = 0.0f;
    const PlantHitResult* plant_hit = nullptr;
    Vector3 sun_dir = { 0.45f, 0.85f, 0.25f };
    float light_intensity = 1.0f;
    int hammer_flatten_y = -1;
    bool pixel_art_pass = false;
};

void DrawBlockHighlight(const BlockHighlightParams& params);
