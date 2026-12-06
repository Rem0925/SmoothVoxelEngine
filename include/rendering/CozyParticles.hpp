#pragma once
#include <raylib.h>
#include <vector>
#include <cstdint>

class World;
class UI;

enum class CozyParticleKind {
    FIREFLY,
    SMOKE,
    SPARK,
    LEAF,
    SPLASH,
    RAIN_RIPPLE,
    DUST,
    STAR
};

struct CozyParticle {
    Vector3 pos;
    Vector3 vel;
    Color color;
    float size;
    float life;
    float max_life;
    float phase;
    float angle = 0.0f;
    float spin_speed = 0.0f;
    CozyParticleKind kind;
};

struct RainDrop {
    Vector3 pos;
    float target_y;
    uint8_t target_block = 0;
    float speed;
    float length;
    bool active;
};

class CozySystem {
public:
    void init();
    void cleanup();
    void reset();

    void update(float dt, World& world, const UI& ui, Vector3 player_pos,
                float day_factor, bool is_paused);
    void draw(Camera3D camera, World& world, float light_intensity,
              Vector3 dyn_light_pos = { 0.0f, 0.0f, 0.0f },
              Vector3 dyn_light_col = { 1.0f, 0.85f, 0.55f },
              float dyn_light_radius = 0.0f) const;

    // Game juice burst triggers
    void spawn_land_dust(Vector3 feet_pos, float impact_speed);
    void spawn_place_burst(Vector3 block_center, Color tint = Color{245, 240, 220, 255});
    void spawn_hit_sparks(Vector3 hit_pos, Color tint, bool is_crit);

    // Minecraft-style weather control
    void set_raining(bool rain);
    void toggle_weather() { set_raining(!is_raining); }
    bool get_is_raining() const { return is_raining; }
    float get_rain_intensity() const { return rain_intensity; }
    float get_rain_shelter() const { return rain_shelter; }
    bool is_player_under_roof() const { return rain_shelter > 0.5f; }

private:
    bool initialized = false;
    Texture2D tex_light = {};
    Texture2D tex_smoke = {};
    Texture2D tex_spark = {};
    Texture2D tex_leaf  = {};
    Texture2D tex_splash = {};
    Texture2D tex_rain_drop = {};
    Texture2D tex_rain_ripple = {};
    Texture2D tex_star  = {};

    std::vector<CozyParticle> particles;
    std::vector<RainDrop> rain_drops;
    std::vector<Vector3> cached_torches;
    std::vector<Vector3> cached_firefly_bushes;

    bool is_raining = false;
    float rain_intensity = 0.0f;
    float weather_timer = 260.0f;
    float rain_shelter = 0.0f;

    float leaf_accum = 0.0f;
    float firefly_accum = 0.0f;
    float furnace_accum = 0.0f;
    float torch_scan_accum = 0.0f;
    float torch_emit_accum = 0.0f;
    float bush_scan_accum = 0.0f;
};
