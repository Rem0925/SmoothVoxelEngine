#pragma once
#include <raylib.h>
#include <raymath.h>
#include <string>
#include <vector>
#include <unordered_map>
#include <cstdint>
#include <random>
#include "core/Config.hpp"

enum class SoundType {
    STEP_GRASS,
    STEP_DIRT,
    STEP_STONE,
    STEP_WOOD,
    STEP_WATER,
    HIT_DIRT,
    HIT_STONE,
    HIT_WOOD,
    BREAK_DIRT,
    BREAK_STONE,
    BREAK_WOOD,
    PLACE_BLOCK,
    PICKUP_ITEM,
    DOOR_OPEN,
    DOOR_CLOSE,
    CHEST_OPEN,
    CHEST_CLOSE,
    PLAYER_HURT,
    PLAYER_EAT,
    MOB_ZOMBIE_HURT,
    MOB_ZOMBIE_DEATH,
    MOB_SLIME_HURT,
    MOB_SLIME_DEATH,
    MOB_ANIMAL_HURT,
    MOB_ANIMAL_DEATH,
    UI_CLICK,
    UI_OPEN,
    UI_CLOSE,
    UI_CRAFT,
    BOW_DRAW,
    BOW_SHOOT,
    ARROW_HIT
};

enum class MaterialCategory {
    DIRT,
    STONE,
    WOOD,
    PLANT,
    WATER,
    OTHER
};

class AudioManager {
public:
    static AudioManager& get();

    void init();
    void cleanup();

    void play(SoundType type, float volume = 1.0f, float pitch_var = 0.12f, float base_pitch = 1.0f);
    void set_listener(Vector3 pos, Vector3 forward, Vector3 up = {0.0f, 1.0f, 0.0f});
    void play_at(SoundType type, Vector3 world_pos, float volume = 1.0f, float max_dist = 22.0f, float pitch_var = 0.12f, float base_pitch = 1.0f);

    // Helpers contextuales
    void play_step(uint8_t block_id, bool in_water);
    void play_hit(uint8_t block_id);
    void play_break(uint8_t block_id);
    void play_place(uint8_t block_id);
    void play_hit_at(uint8_t block_id, Vector3 world_pos);
    void play_break_at(uint8_t block_id, Vector3 world_pos);
    void play_place_at(uint8_t block_id, Vector3 world_pos);

    // Actualización de pasos del jugador
    void update_footsteps(float dt, bool is_grounded, bool in_water, float speed, uint8_t block_below);

    // Loop ambiental de lluvia con crossfade suave bajo techo
    void update_rain_ambient(float dt, float target_rain, float target_shelter);

    // Musica ambiental intermitente estilo Minecraft (lee assets/audio/music/)
    void update_ambient_music(float dt, bool in_world, bool is_paused);
    void rescan_music_tracks();
    int get_music_track_count() const { return static_cast<int>(music_tracks.size()); }
    std::string get_current_track_name() const;
    bool skip_music_track();

    // Volumenes (0.0f a 1.0f)
    void set_master_volume(float vol);
    float get_master_volume() const { return master_volume; }
    void set_music_volume(float vol);
    float get_music_volume() const { return music_volume; }
    void set_sfx_volume(float vol);
    float get_sfx_volume() const { return sfx_volume; }
    void set_ambient_volume(float vol);
    float get_ambient_volume() const { return ambient_volume; }

private:
    AudioManager() = default;
    ~AudioManager() = default;
    AudioManager(const AudioManager&) = delete;
    AudioManager& operator=(const AudioManager&) = delete;

    static constexpr int ALIAS_COUNT = 4;
    struct SoundPool {
        Sound base = {};
        Sound aliases[ALIAS_COUNT] = {};
        int next_idx = 0;
        bool valid = false;
    };

    bool initialized = false;
    float master_volume = 1.0f;
    float music_volume = 0.65f;
    float sfx_volume = 1.0f;
    float ambient_volume = 1.0f;
    float step_accumulator = 0.0f;
    Vector3 listener_pos = {0.0f, 0.0f, 0.0f};
    Vector3 listener_right = {1.0f, 0.0f, 0.0f};

    std::unordered_map<SoundType, SoundPool> sounds;
    Music rain_music = {};
    Music rain_indoor_music = {};
    bool rain_music_loaded = false;
    bool rain_indoor_loaded = false;
    bool rain_music_playing = false;
    float rain_vol_smooth = 0.0f;
    float rain_shelter_smooth = 0.0f;

    std::vector<std::string> music_tracks;
    std::vector<int> music_queue;   // Bolsa barajada de pistas pendientes
    std::mt19937 music_rng;
    Music bg_music = {};
    bool bg_music_loaded = false;
    bool bg_music_playing = false;
    int bg_track_idx = -1;
    float bg_music_wait = 10.0f;
    float bg_music_fade = 0.0f;
    bool bg_fading_out = false;

    int pick_next_music_track();
    void load_sound(SoundType type, const std::string& filepath, bool warn_if_missing = true);
    void load_sound_prefer(SoundType type, const std::string& preferred_path, const std::string& fallback_path, bool warn_if_missing = true);
    void generate_procedural_bow_sounds();
    MaterialCategory get_block_material(uint8_t block_id) const;
};
