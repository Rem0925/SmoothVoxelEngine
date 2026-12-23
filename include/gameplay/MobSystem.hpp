#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>
#include <raylib.h>

class World;
class ItemDropManager;
class UI;

struct MobEntity {
    int id = 0;
    int def_idx = -1;
    std::string type_id = "zombie";

    Vector3 pos = { 0.0f, 0.0f, 0.0f };      // Pies (centro inferior)
    Vector3 prev_pos = { 0.0f, 0.0f, 0.0f };
    Vector3 vel = { 0.0f, 0.0f, 0.0f };

    float yaw = 0.0f;      // Grados: 0 = +Z
    float prev_yaw = 0.0f;

    int health = 20;
    int max_health = 20;
    int slime_size = 3;    // Variante de tamano (ej. Slime 3/2/1)

    float half_width = 0.34f;
    float height = 1.90f;

    bool grounded = false;
    bool in_water = false;
    bool in_lava = false;

    float hurt_timer = 0.0f;
    float burn_timer = 0.0f;
    float burn_tick_timer = 0.0f;
    float lava_tick_timer = 0.0f;
    float attack_cooldown = 0.0f;
    float jump_timer = 0.0f;
    float jump_cooldown = 0.0f;
    float walk_phase = 0.0f;
    float head_bob_phase = 0.0f;
    float wander_timer = 0.0f;
    float wander_yaw = 0.0f;
    bool wander_paused = false;

    float flee_timer = 0.0f;
    float flee_yaw = 0.0f;

    float love_timer = 0.0f;
    float breed_cooldown = 0.0f;

    float squash_y = 1.0f;
    float prev_squash_y = 1.0f;

    bool is_dying = false;
    float death_timer = 0.0f;
    float prev_death_timer = 0.0f;
    float death_fall_dir = 1.0f;
    bool is_aggro = false;

    float ranged_charge = 0.0f;
    float prev_ranged_charge = 0.0f;
    float ranged_cooldown = 0.55f;
    float strafe_dir = 1.0f;
    float strafe_timer = 1.6f;
    float avoid_timer = 0.0f;
    float avoid_yaw = 0.0f;
    float stuck_timer = 0.0f;
    bool has_los = false;
};

struct ArrowProjectile {
    Vector3 pos = { 0.0f, 0.0f, 0.0f };
    Vector3 prev_pos = { 0.0f, 0.0f, 0.0f };
    Vector3 vel = { 0.0f, 0.0f, 0.0f };
    Vector3 dir = { 0.0f, 0.0f, 1.0f };
    int damage = 4;
    int shooter_id = -1;
    bool from_player = false;
    bool crit = false;
    bool stuck = false;
    float age = 0.0f;
    float stuck_timer = 18.0f;
    float shake_timer = 0.0f;
};

struct MobHitResult {
    bool hit = false;
    int mob_id = -1;
    float dist = 999.0f;
    Vector3 hit_point = { 0.0f, 0.0f, 0.0f };
};

class MobSystem {
public:
    std::vector<MobEntity> mobs;
    std::vector<ArrowProjectile> arrows;
    int next_id = 1;
    float spawn_timer = 0.0f;

    void clear();
    int clear_all();
    int active_count() const;

    bool spawn_mob(const std::string& id_or_alias, Vector3 feet_pos, int size_override = 0);
    void spawn_mob_idx(int def_idx, Vector3 feet_pos, int size_override = 0);
    bool restore_mob(const std::string& type_id, Vector3 feet_pos, float yaw, int health, int slime_size);
    void on_definitions_reloaded();

    void spawn_arrow(Vector3 origin, Vector3 velocity, int damage, bool from_player, bool crit = false, int shooter_id = -1);

    MobHitResult raycast(Vector3 origin, Vector3 dir, float max_dist) const;
    const MobEntity* find_mob(int mob_id) const;

    bool damage_mob(int mob_id,
                    int amount,
                    Vector3 knockback_dir,
                    float knockback_strength,
                    bool is_crit,
                    ItemDropManager& drops,
                    Vector3& out_hit_pos,
                    Color& out_hit_color);

    bool try_feed_mob(int mob_id, Vector3& out_fx_pos);

    void update(float dt,
                World& world,
                Vector3 player_eye_pos,
                bool player_alive,
                bool player_spectator,
                float day_time,
                ItemDropManager& drops,
                const std::function<void(int, const std::string&)>& damage_player_cb,
                std::vector<Vector3>* out_death_poofs = nullptr,
                UI* player_ui = nullptr,
                const std::function<void(Vector3, Color, bool)>& on_player_arrow_hit_cb = nullptr,
                bool player_holding_wheat = false);

    bool has_nearby_hostile(Vector3 pos, float radius) const;

    void draw(const Camera3D& camera, World& world, float day_light_intensity, float partial_ticks,
              Vector3 dyn_light_pos = { 0.0f, 0.0f, 0.0f },
              Vector3 dyn_light_col = { 1.0f, 0.85f, 0.55f },
              float dyn_light_radius = 0.0f) const;
    void draw_health_bars(const Camera3D& camera) const;

    static bool run_ai_spawn_self_test();
};
