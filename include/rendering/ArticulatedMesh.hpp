#pragma once

#include <raylib.h>
#include <string>
#include <unordered_map>
#include <vector>

struct ArticulatedMaterial {
    Color color = WHITE;
    unsigned char alpha = 255;
    bool emissive = false;
};

struct ArticulatedTri {
    Vector3 p0 = { 0.0f, 0.0f, 0.0f };
    Vector3 p1 = { 0.0f, 0.0f, 0.0f };
    Vector3 p2 = { 0.0f, 0.0f, 0.0f };
    Vector3 normal = { 0.0f, 1.0f, 0.0f };
    Color color = WHITE;
    unsigned char alpha = 255;
    bool emissive = false;
};

struct ArticulatedPart {
    std::string name;
    std::string parent = "root";
    Vector3 pivot = { 0.0f, 0.0f, 0.0f };
    Vector3 base_rot_deg = { 0.0f, 0.0f, 0.0f }; // rx, ry, rz matching Ry*Rx*Rz order
    bool translucent = false;
    std::vector<ArticulatedTri> tris;
};

struct ArticulatedModel {
    float scale_ref = 1.0f;
    std::vector<ArticulatedPart> parts;

    const ArticulatedPart* find_part(const std::string& name) const {
        for (const auto& p : parts) {
            if (p.name == name) return &p;
        }
        return nullptr;
    }
};

namespace ArticulatedMeshLoader {
    bool load_obj(const std::string& obj_path, ArticulatedModel& out_model);

    void draw_part(const ArticulatedPart& part,
                   float light,
                   float hurt_mix = 0.0f,
                   float scale_k = 1.0f,
                   unsigned char alpha_override = 255);

    void draw_part_scaled_axes(const ArticulatedPart& part,
                               float light,
                               Vector3 scale_xyz,
                               float hurt_mix = 0.0f);
}
