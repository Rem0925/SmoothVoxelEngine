#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>
#include <raylib.h>

class World;
class ItemDropManager;

enum class MobType : uint8_t {
    ZOMBIE = 0,
    SLIME = 1,
    DEER = 2,
    SHEEP = 3,
    BOAR = 4
};

inline bool is_hostile_mob(MobType t) {
    return t == MobType::ZOMBIE || t == MobType::SLIME;
}

struct MobEntity {
    int id = 0;
    MobType type = MobType::ZOMBIE;

    Vector3 pos = { 0.0f, 0.0f, 0.0f };      // Pies (centro inferior)
    Vector3 prev_pos = { 0.0f, 0.0f, 0.0f };
    Vector3 vel = { 0.0f, 0.0f, 0.0f };

    float yaw = 0.0f;      // Grados: 0 = +Z
    float prev_yaw = 0.0f;

    int health = 20;
    int max_health = 20;
    int slime_size = 3;    // 3 = Grande, 2 = Mediano, 1 = Chico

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

    float squash_y = 1.0f;
    float prev_squash_y = 1.0f;

    bool is_dying = false;
    float death_timer = 0.0f;
    float prev_death_timer = 0.0f;
    float death_fall_dir = 1.0f;
    bool is_aggro = false;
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
    int next_id = 1;
    float spawn_timer = 0.0f;

    void clear();
    int clear_all();
    int active_count() const;

    void spawn_mob(MobType type, Vector3 feet_pos, int slime_size = 3);

    MobHitResult raycast(Vector3 origin, Vector3 dir, float max_dist) const;

    bool damage_mob(int mob_id,
                    int amount,
                    Vector3 knockback_dir,
                    float knockback_strength,
                    bool is_crit,
                    ItemDropManager& drops,
                    Vector3& out_hit_pos,
                    MobType& out_type);

    void update(float dt,
                World& world,
                Vector3 player_eye_pos,
                bool player_alive,
                bool player_spectator,
                float day_time,
                ItemDropManager& drops,
                const std::function<void(int, const std::string&)>& damage_player_cb,
                std::vector<Vector3>* out_death_poofs = nullptr);

    void draw(const Camera3D& camera, World& world, float day_light_intensity, float partial_ticks) const;
    void draw_health_bars(const Camera3D& camera) const;
};
