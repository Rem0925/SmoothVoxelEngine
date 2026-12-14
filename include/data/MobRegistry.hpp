#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>
#include <raylib.h>
#include "core/AudioManager.hpp"
#include "rendering/ArticulatedMesh.hpp"

enum class MobBehavior : uint8_t {
    WALKER = 0,
    SLIME = 1
};

enum class MobAnimType : uint8_t {
    NONE = 0,
    BIPED_LEG = 1,
    BIPED_ARM = 2,
    QUAD_LEG = 3,
    GRAZE_HEAD = 4,
    BURN_ONLY = 5
};

enum class MobPrimType : uint8_t {
    ELLIPSOID = 0,
    DOME = 1,
    TAPER = 2,
    CONE = 3,
    QUAD_LEG = 4
};

struct MobModelPart {
    MobPrimType type = MobPrimType::ELLIPSOID;
    Vector3 p0 = { 0.0f, 0.0f, 0.0f };     // center (ellipsoid), base (dome/taper/cone), hip (quad_leg)
    Vector3 p1 = { 0.0f, 0.0f, 0.0f };     // top (taper), tip (cone)
    Vector3 radii = { 0.1f, 0.1f, 0.1f };  // rx,ry,rz (ellipsoid/dome) | r_bot_x,r_bot_z,0 (taper) | leg_len,0,0 (quad_leg)
    Vector2 r_top = { 0.1f, 0.1f };        // rx_top,rz_top (taper) | r_top,r_bot (quad_leg)
    float extra = 0.0f;                    // cone radius | quad_leg hoof_h
    int rings = 3;
    int segs = 6;

    std::string color_key;
    std::string secondary_color_key;       // hoof color for quad_leg
    Color resolved_color = WHITE;
    Color resolved_secondary_color = BLACK;
    unsigned char alpha = 255;

    Vector2 uv_min = { 0.0f, 0.0f };
    Vector2 uv_max = { 1.0f, 1.0f };

    bool emissive = false;
    bool no_hurt_tint = false;
    float p0_graze_y = 1.0f;
    float p1_graze_y = 1.0f;
    float tip_flicker_y = 0.0f;
};

struct MobModelGroup {
    std::string name;
    MobAnimType anim = MobAnimType::NONE;
    bool translucent_pass = false;
    Vector3 pivot = { 0.0f, 0.0f, 0.0f };
    float phase_sign = 1.0f;
    float amp = 0.0f;
    float base_rot_x = 0.0f;
    float base_rot_z = 0.0f;
    float pause_amp = 0.0f;
    float pause_bias = 0.0f;
    float walk_amp = 0.0f;
    std::vector<MobModelPart> parts;
};

struct MobSizeVariant {
    int size = 1;
    int health = 10;
    float half_width = 0.34f;
    float height = 1.0f;
    int attack_damage = 1;
    int split_count = 0;
};

struct MobDropRule {
    bool is_item = true;
    uint8_t id = 0;
    int min_count = 1;
    int max_count = 1;
    float chance = 1.0f;
    int max_size_filter = 99;
};

struct MobPackOption {
    int count = 1;
    float weight = 1.0f;
};

struct MobDefinition {
    std::string id;
    std::string name;
    std::vector<std::string> aliases;
    bool hostile = false;
    MobBehavior behavior = MobBehavior::WALKER;

    int health = 10;
    float half_width = 0.35f;
    float height = 1.50f;
    std::vector<MobSizeVariant> size_variants;

    float idle_speed = 1.4f;
    float active_speed = 3.2f;
    float active_speed_per_size = 0.0f;
    bool can_graze_pause = false;
    float hop_vel_base = 5.4f;
    float hop_vel_per_size = 0.45f;

    int attack_damage = 0;
    float attack_cooldown = 1.0f;
    float attack_reach = 0.88f;
    bool ranged_attack = false;
    float preferred_min_dist = 5.5f;
    float preferred_max_dist = 11.5f;
    float bow_draw_duration = 0.65f;
    float arrow_speed = 23.5f;
    float aggro_start = 13.0f;
    float aggro_lose = 20.0f;
    bool burns_in_daylight = false;
    std::string death_message;
    Color hit_particle_color = { 225, 110, 95, 255 };

    bool natural_spawn = true;
    float spawn_weight = 1.0f;
    std::vector<MobPackOption> pack_options;
    std::vector<int> spawn_sizes;

    SoundType hurt_sound = SoundType::MOB_ANIMAL_HURT;
    SoundType death_sound = SoundType::MOB_ANIMAL_DEATH;
    float base_pitch = 1.0f;
    float pitch_per_size_down = 0.0f;

    std::vector<MobDropRule> drops;

    std::string texture_path;
    Texture2D texture = { 0 };
    bool has_texture = false;
    int egg_tex_x = -1;
    int egg_tex_y = -1;

    std::string mesh_model_path;
    std::shared_ptr<ArticulatedModel> mesh_model;

    bool scale_by_half_width = false;
    bool squash_stretch = false;
    std::unordered_map<std::string, Color> palette;
    std::vector<MobModelGroup> groups;

    const MobSizeVariant* find_variant(int size) const {
        for (const auto& v : size_variants) {
            if (v.size == size) return &v;
        }
        return nullptr;
    }
};

namespace MobRegistry {
    bool load_all(const std::string& mobs_dir = "assets/data/mobs");
    void load_textures(const std::string& pack_path = "");
    void unload_textures();

    int find(const std::string& id_or_alias);
    const std::vector<MobDefinition>& all();
    std::vector<MobDefinition>& all_mutable();
    const MobDefinition& get(int index);
    bool run_self_test();
}
