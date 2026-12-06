#pragma once
#include <raylib.h>
#include <cstdint>
class World;

struct PlantHitResult {
    bool hit = false;
    uint8_t plant_id = 255;
    Vector3 base = { 0.0f, 0.0f, 0.0f };
    float half_w = 0.30f;
    float height = 0.70f;
    int vx = 0, vy = 0, vz = 0;
    bool is_placed = false;
    float dist = 999.0f;
};

bool VoxelRaycastSmooth(World& world, Vector3 origin, Vector3 dir, float max_dist,
                        Vector3& out_hit, Vector3& out_solid, Vector3& out_empty,
                        bool include_plants = false, PlantHitResult* out_plant = nullptr);
