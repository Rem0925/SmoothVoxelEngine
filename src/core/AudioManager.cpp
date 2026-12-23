#include "core/AudioManager.hpp"
#include <iostream>
#include <filesystem>
#include <algorithm>
#include <cmath>
#include <chrono>
#include <numeric>
#include <random>
#include <cstdint>

AudioManager& AudioManager::get() {
    static AudioManager instance;
    return instance;
}

void AudioManager::generate_procedural_bow_sounds() {
    auto register_wave_if_missing = [&](SoundType type, const std::vector<int16_t>& samples, unsigned int sample_rate) {
        if (sounds.count(type) && sounds[type].valid) return;
        if (samples.empty()) return;
        Wave w = {};
        w.frameCount = static_cast<unsigned int>(samples.size());
        w.sampleRate = sample_rate;
        w.sampleSize = 16;
        w.channels = 1;
        int16_t* buf = static_cast<int16_t*>(RL_MALLOC(samples.size() * sizeof(int16_t)));
        if (!buf) return;
        for (size_t i = 0; i < samples.size(); ++i) buf[i] = samples[i];
        w.data = buf;

        Sound base = LoadSoundFromWave(w);
        UnloadWave(w);
        if (base.frameCount > 0) {
            SoundPool pool;
            pool.base = base;
            for (int i = 0; i < ALIAS_COUNT; ++i) {
                pool.aliases[i] = LoadSoundAlias(pool.base);
            }
            pool.valid = true;
            sounds[type] = pool;
        }
    };

    constexpr unsigned int SR = 22050;
    std::mt19937 rng(1337u);
    std::uniform_real_distribution<float> uni(-1.0f, 1.0f);

    // 1. BOW_SHOOT: crisp string twang + air whoosh
    if (!sounds.count(SoundType::BOW_SHOOT) || !sounds[SoundType::BOW_SHOOT].valid) {
        const size_t N = static_cast<size_t>(SR * 0.24f);
        std::vector<int16_t> s(N);
        float lp = 0.0f;
        for (size_t i = 0; i < N; ++i) {
            float t = static_cast<float>(i) / static_cast<float>(SR);
            float env_str = std::exp(-t * 17.0f) * std::min(1.0f, t / 0.004f);
            float f_str = 215.0f * (1.0f - t * 1.4f) + 95.0f;
            float twang = (std::sin(2.0f * PI * f_str * t) * 0.65f +
                           std::sin(2.0f * PI * (f_str * 1.98f) * t) * 0.28f) * env_str;
            lp = lp * 0.65f + uni(rng) * 0.35f;
            float whoosh = lp * std::exp(-t * 24.0f) * std::min(1.0f, t / 0.008f) * 0.48f;
            float v = std::clamp((twang + whoosh) * 0.55f, -0.95f, 0.95f);
            s[i] = static_cast<int16_t>(v * 32000.0f);
        }
        register_wave_if_missing(SoundType::BOW_SHOOT, s, SR);
    }

    // 2. BOW_DRAW: subtle wood/rope creak
    if (!sounds.count(SoundType::BOW_DRAW) || !sounds[SoundType::BOW_DRAW].valid) {
        const size_t N = static_cast<size_t>(SR * 0.16f);
        std::vector<int16_t> s(N);
        float lp = 0.0f;
        for (size_t i = 0; i < N; ++i) {
            float t = static_cast<float>(i) / static_cast<float>(SR);
            float env = std::sin(PI * std::clamp(t / 0.16f, 0.0f, 1.0f));
            lp = lp * 0.78f + uni(rng) * 0.22f;
            float creak = std::sin(2.0f * PI * (120.0f + 160.0f * t) * t) * 0.25f;
            float v = std::clamp((lp * 0.65f + creak) * env * 0.35f, -0.95f, 0.95f);
            s[i] = static_cast<int16_t>(v * 32000.0f);
        }
        register_wave_if_missing(SoundType::BOW_DRAW, s, SR);
    }

    // 3. ARROW_HIT: tight thud + metallic pin
    if (!sounds.count(SoundType::ARROW_HIT) || !sounds[SoundType::ARROW_HIT].valid) {
        const size_t N = static_cast<size_t>(SR * 0.14f);
        std::vector<int16_t> s(N);
        float lp = 0.0f;
        for (size_t i = 0; i < N; ++i) {
            float t = static_cast<float>(i) / static_cast<float>(SR);
            float env = std::exp(-t * 32.0f) * std::min(1.0f, t / 0.002f);
            lp = lp * 0.55f + uni(rng) * 0.45f;
            float ping = std::sin(2.0f * PI * 980.0f * t) * std::exp(-t * 55.0f) * 0.32f;
            float thump = std::sin(2.0f * PI * (185.0f - t * 650.0f) * t) * 0.55f;
            float v = std::clamp((thump + lp * 0.45f) * env + ping * 0.45f, -0.95f, 0.95f);
            s[i] = static_cast<int16_t>(v * 32000.0f);
        }
        register_wave_if_missing(SoundType::ARROW_HIT, s, SR);
    }
}

void AudioManager::load_sound(SoundType type, const std::string& filepath, bool warn_if_missing) {
    if (std::filesystem::exists(filepath)) {
        Sound base = LoadSound(filepath.c_str());
        if (base.frameCount > 0) {
            SoundPool pool;
            pool.base = base;
            for (int i = 0; i < ALIAS_COUNT; ++i) {
                pool.aliases[i] = LoadSoundAlias(pool.base);
            }
            pool.valid = true;
            sounds[type] = pool;
            return;
        }
    }
    if (warn_if_missing) {
        std::cout << "[Audio] Aviso: No se pudo cargar el audio: " << filepath << std::endl;
    }
}

void AudioManager::load_sound_prefer(SoundType type, const std::string& preferred_path, const std::string& fallback_path, bool warn_if_missing) {
    if (std::filesystem::exists(preferred_path)) {
        Sound base = LoadSound(preferred_path.c_str());
        if (base.frameCount > 0) {
            SoundPool pool;
            pool.base = base;
            for (int i = 0; i < ALIAS_COUNT; ++i) {
                pool.aliases[i] = LoadSoundAlias(pool.base);
            }
            pool.valid = true;
            sounds[type] = pool;
            return;
        }
    }
    load_sound(type, fallback_path, warn_if_missing);
}

void AudioManager::init() {
    if (initialized) return;

    InitAudioDevice();
    if (!IsAudioDeviceReady()) {
        std::cerr << "[Audio] Error: No se pudo inicializar el dispositivo de audio." << std::endl;
        return;
    }

    initialized = true;
    SetMasterVolume(master_volume);

    load_sound_prefer(SoundType::STEP_GRASS,  "assets/audio/step_grass.ogg",  "assets/audio/step_grass.wav");
    load_sound_prefer(SoundType::STEP_DIRT,   "assets/audio/step_dirt.ogg",   "assets/audio/step_dirt.wav");
    load_sound_prefer(SoundType::STEP_STONE,  "assets/audio/step_stone.ogg",  "assets/audio/step_stone.wav");
    load_sound_prefer(SoundType::STEP_WOOD,   "assets/audio/step_wood.ogg",   "assets/audio/step_wood.wav");
    load_sound(SoundType::STEP_WATER,         "assets/audio/step_water.wav");

    load_sound(SoundType::HIT_DIRT,    "assets/audio/hit_dirt.wav");
    load_sound(SoundType::HIT_STONE,   "assets/audio/hit_stone.wav");
    load_sound_prefer(SoundType::HIT_WOOD,    "assets/audio/hit_wood.ogg",    "assets/audio/hit_wood.wav");

    load_sound(SoundType::BREAK_DIRT,  "assets/audio/break_dirt.wav");
    load_sound(SoundType::BREAK_STONE, "assets/audio/break_stone.wav");
    load_sound_prefer(SoundType::BREAK_WOOD,  "assets/audio/break_wood.ogg",  "assets/audio/break_wood.wav");

    load_sound_prefer(SoundType::PLACE_BLOCK, "assets/audio/place.ogg",       "assets/audio/place.wav");
    load_sound(SoundType::PICKUP_ITEM, "assets/audio/pop.wav");

    load_sound_prefer(SoundType::DOOR_OPEN,   "assets/audio/door_open.ogg",   "assets/audio/door_open.wav");
    load_sound_prefer(SoundType::DOOR_CLOSE,  "assets/audio/door_close.ogg",  "assets/audio/door_close.wav");
    load_sound_prefer(SoundType::CHEST_OPEN,  "assets/audio/chest_open.ogg",  "assets/audio/chest_open.wav");
    load_sound_prefer(SoundType::CHEST_CLOSE, "assets/audio/chest_close.ogg", "assets/audio/chest_close.wav");

    load_sound(SoundType::PLAYER_HURT, "assets/audio/hurt.wav");
    load_sound(SoundType::PLAYER_EAT,  "assets/audio/eat.wav");

    load_sound(SoundType::MOB_ZOMBIE_HURT,  "assets/audio/mob_zombie_hurt.wav");
    load_sound(SoundType::MOB_ZOMBIE_DEATH, "assets/audio/mob_zombie_death.wav");
    load_sound(SoundType::MOB_SLIME_HURT,   "assets/audio/mob_slime_hurt.wav");
    load_sound(SoundType::MOB_SLIME_DEATH,  "assets/audio/mob_slime_death.wav");
    load_sound(SoundType::MOB_ANIMAL_HURT,  "assets/audio/mob_animal_hurt.wav");
    load_sound(SoundType::MOB_ANIMAL_DEATH, "assets/audio/mob_animal_death.wav");

    load_sound(SoundType::UI_CLICK, "assets/audio/ui_click.wav");
    load_sound_prefer(SoundType::UI_OPEN,  "assets/audio/ui_open.ogg",  "assets/audio/ui_open.wav");
    load_sound_prefer(SoundType::UI_CLOSE, "assets/audio/ui_close.ogg", "assets/audio/ui_close.wav");
    load_sound(SoundType::UI_CRAFT, "assets/audio/ui_craft.wav");

    load_sound_prefer(SoundType::BOW_DRAW,  "assets/audio/bow_draw.ogg",  "assets/audio/bow_draw.wav", false);
    load_sound_prefer(SoundType::BOW_SHOOT, "assets/audio/bow_shoot.ogg", "assets/audio/bow_shoot.wav", false);
    load_sound_prefer(SoundType::ARROW_HIT, "assets/audio/arrow_hit.ogg", "assets/audio/arrow_hit.wav", false);
    generate_procedural_bow_sounds();

    const char* rain_path = std::filesystem::exists("assets/audio/rain_loop.ogg")
        ? "assets/audio/rain_loop.ogg"
        : "assets/audio/rain_loop.wav";
    if (std::filesystem::exists(rain_path)) {
        rain_music = LoadMusicStream(rain_path);
        rain_music.looping = true;
        rain_music_loaded = (rain_music.stream.buffer != nullptr);
    }
    const char* rain_indoor_path = "assets/audio/rain_indoor_loop.wav";
    if (std::filesystem::exists(rain_indoor_path)) {
        rain_indoor_music = LoadMusicStream(rain_indoor_path);
        rain_indoor_music.looping = true;
        rain_indoor_loaded = (rain_indoor_music.stream.buffer != nullptr);
    }

    {
        std::random_device rd;
        auto t_hr = static_cast<uint64_t>(std::chrono::high_resolution_clock::now().time_since_epoch().count());
        auto t_sys = static_cast<uint64_t>(std::chrono::system_clock::now().time_since_epoch().count());
        std::seed_seq seq{ rd(), rd(),
                           static_cast<uint32_t>(t_hr), static_cast<uint32_t>(t_hr >> 32),
                           static_cast<uint32_t>(t_sys), static_cast<uint32_t>(t_sys >> 32),
                           static_cast<uint32_t>(reinterpret_cast<uintptr_t>(this)) };
        music_rng.seed(seq);
    }

    rescan_music_tracks();
    bg_music_wait = Config::rand_float(7.0f, 13.0f);

    std::cout << "[Audio] Sistema de audio inicializado con exito (" << sounds.size()
              << " sonidos, " << music_tracks.size() << " pistas musicales)." << std::endl;
}

void AudioManager::cleanup() {
    if (!initialized) return;

    if (bg_music_loaded) {
        if (bg_music_playing) StopMusicStream(bg_music);
        UnloadMusicStream(bg_music);
        bg_music_loaded = false;
        bg_music_playing = false;
    }

    if (rain_music_loaded) {
        if (rain_music_playing) StopMusicStream(rain_music);
        UnloadMusicStream(rain_music);
        rain_music_loaded = false;
    }
    if (rain_indoor_loaded) {
        if (rain_music_playing) StopMusicStream(rain_indoor_music);
        UnloadMusicStream(rain_indoor_music);
        rain_indoor_loaded = false;
    }
    rain_music_playing = false;

    for (auto& [type, pool] : sounds) {
        if (pool.valid) {
            for (int i = 0; i < ALIAS_COUNT; ++i) {
                if (pool.aliases[i].frameCount > 0) {
                    UnloadSoundAlias(pool.aliases[i]);
                }
            }
            if (pool.base.frameCount > 0) {
                UnloadSound(pool.base);
            }
        }
    }
    sounds.clear();

    CloseAudioDevice();
    initialized = false;
    std::cout << "[Audio] Dispositivo de audio cerrado." << std::endl;
}

void AudioManager::set_master_volume(float vol) {
    master_volume = std::clamp(vol, 0.0f, 1.0f);
    if (initialized) {
        SetMasterVolume(master_volume);
    }
}

void AudioManager::set_music_volume(float vol) {
    music_volume = std::clamp(vol, 0.0f, 1.0f);
}

void AudioManager::set_sfx_volume(float vol) {
    sfx_volume = std::clamp(vol, 0.0f, 1.0f);
}

void AudioManager::set_ambient_volume(float vol) {
    ambient_volume = std::clamp(vol, 0.0f, 1.0f);
}

void AudioManager::set_listener(Vector3 pos, Vector3 forward, Vector3 up) {
    listener_pos = pos;
    Vector3 f = Vector3Normalize(forward);
    Vector3 r = Vector3CrossProduct(f, up);
    float rlen2 = Vector3LengthSqr(r);
    if (rlen2 > 1e-6f) {
        listener_right = Vector3Scale(r, 1.0f / std::sqrt(rlen2));
    } else {
        listener_right = { 1.0f, 0.0f, 0.0f };
    }
}

void AudioManager::play(SoundType type, float volume, float pitch_var, float base_pitch) {
    if (!initialized) return;
    auto it = sounds.find(type);
    if (it == sounds.end() || !it->second.valid) return;

    SoundPool& pool = it->second;
    Sound& snd = pool.aliases[pool.next_idx];
    pool.next_idx = (pool.next_idx + 1) % ALIAS_COUNT;
    if (snd.frameCount == 0) return;

    float pitch = std::clamp(base_pitch + Config::rand_float(-pitch_var, pitch_var), 0.35f, 2.5f);
    SetSoundPan(snd, 0.0f);
    SetSoundPitch(snd, pitch);
    SetSoundVolume(snd, std::clamp(volume * sfx_volume, 0.0f, 1.0f));
    PlaySound(snd);
}

void AudioManager::play_at(SoundType type, Vector3 world_pos, float volume, float max_dist, float pitch_var, float base_pitch) {
    if (!initialized || sfx_volume <= 0.005f) return;
    auto it = sounds.find(type);
    if (it == sounds.end() || !it->second.valid) return;

    Vector3 delta = Vector3Subtract(world_pos, listener_pos);
    float dist = Vector3Length(delta);
    if (dist >= max_dist) return;

    float norm = 1.0f - (dist / std::max(0.1f, max_dist));
    float atten = norm * norm;
    float final_vol = volume * atten * sfx_volume;
    if (final_vol < 0.015f) return;

    float pan = 0.0f;
    if (dist > 0.35f) {
        Vector3 dir = Vector3Scale(delta, 1.0f / dist);
        pan = std::clamp(Vector3DotProduct(dir, listener_right), -0.85f, 0.85f);
    }

    SoundPool& pool = it->second;
    Sound& snd = pool.aliases[pool.next_idx];
    pool.next_idx = (pool.next_idx + 1) % ALIAS_COUNT;
    if (snd.frameCount == 0) return;

    float pitch = std::clamp(base_pitch + Config::rand_float(-pitch_var, pitch_var), 0.35f, 2.5f);
    SetSoundPan(snd, pan);
    SetSoundPitch(snd, pitch);
    SetSoundVolume(snd, std::clamp(final_vol, 0.0f, 1.0f));
    PlaySound(snd);
}

MaterialCategory AudioManager::get_block_material(uint8_t block_id) const {
    using namespace Config;
    switch (block_id) {
        case GRASS:
        case TALL_GRASS:
        case FIREFLY_GRASS:
        case LEAVES:
        case RED_MUSHROOM:
        case BROWN_MUSHROOM:
        case DEAD_BUSH:
        case CACTUS:
        case WHEAT_STAGE_0:
        case WHEAT_STAGE_1:
        case WHEAT_STAGE_2:
        case WHEAT_STAGE_3:
            return MaterialCategory::PLANT;

        case DIRT:
        case FARMLAND:
        case FARMLAND_MOIST:
        case SAND:
        case GRAVEL:
        case RED_CLAY:
            return MaterialCategory::DIRT;

        case STONE:
        case COBBLESTONE:
        case STONE_BRICK:
        case MOSSY_STONE_BRICK:
        case CRACKED_STONE_BRICK:
        case CHISELED_STONE_BRICK:
        case SANDSTONE:
        case SANDSTONE_BRICK:
        case CARVED_SANDSTONE:
        case DARK_BASALT:
        case STAIRS_SANDSTONE:
        case COAL_ORE:
        case IRON_ORE:
        case SILVER_ORE:
        case GOLD_ORE:
        case DIAMOND_ORE:
        case FURNACE:
        case STAIRS_STONE:
        case GLASS:
            return MaterialCategory::STONE;

        case WOOD:
        case BIRCH_WOOD:
        case PLANKS_CUBE:
        case BIRCH_PLANKS:
        case STAIRS_WOOD:
        case STAIRS_BIRCH:
        case FENCE_WOOD:
        case FENCE_BIRCH:
        case FENCE_GATE_WOOD:
        case FENCE_GATE_BIRCH:
        case DOOR_WOOD:
        case DOOR_BIRCH:
        case CHEST:
        case CRAFTING_TABLE:
            return MaterialCategory::WOOD;

        case WATER:
            return MaterialCategory::WATER;

        default:
            return MaterialCategory::OTHER;
    }
}

void AudioManager::play_step(uint8_t block_id, bool in_water) {
    if (in_water) {
        play(SoundType::STEP_WATER, 0.40f, 0.15f);
        return;
    }

    MaterialCategory mat = get_block_material(block_id);
    switch (mat) {
        case MaterialCategory::PLANT:
            play(SoundType::STEP_GRASS, 0.26f, 0.15f);
            break;
        case MaterialCategory::STONE:
            play(SoundType::STEP_STONE, 0.28f, 0.12f);
            break;
        case MaterialCategory::WOOD:
            play(SoundType::STEP_WOOD, 0.28f, 0.12f);
            break;
        case MaterialCategory::DIRT:
        default:
            play(SoundType::STEP_DIRT, 0.30f, 0.15f);
            break;
    }
}

void AudioManager::play_hit(uint8_t block_id) {
    MaterialCategory mat = get_block_material(block_id);
    switch (mat) {
        case MaterialCategory::STONE:
            play(SoundType::HIT_STONE, 0.75f, 0.12f);
            break;
        case MaterialCategory::WOOD:
            play(SoundType::HIT_WOOD, 0.70f, 0.12f);
            break;
        case MaterialCategory::PLANT:
        case MaterialCategory::DIRT:
        default:
            play(SoundType::HIT_DIRT, 0.65f, 0.14f);
            break;
    }
}

void AudioManager::play_break(uint8_t block_id) {
    MaterialCategory mat = get_block_material(block_id);
    switch (mat) {
        case MaterialCategory::STONE:
            play(SoundType::BREAK_STONE, 0.85f, 0.12f);
            break;
        case MaterialCategory::WOOD:
            play(SoundType::BREAK_WOOD, 0.85f, 0.12f);
            break;
        case MaterialCategory::PLANT:
        case MaterialCategory::DIRT:
        default:
            play(SoundType::BREAK_DIRT, 0.80f, 0.14f);
            break;
    }
}

void AudioManager::play_place(uint8_t block_id) {
    (void)block_id;
    play(SoundType::PLACE_BLOCK, 0.75f, 0.15f);
}

void AudioManager::play_hit_at(uint8_t block_id, Vector3 world_pos) {
    MaterialCategory mat = get_block_material(block_id);
    switch (mat) {
        case MaterialCategory::STONE:
            play_at(SoundType::HIT_STONE, world_pos, 0.75f, 18.0f, 0.12f);
            break;
        case MaterialCategory::WOOD:
            play_at(SoundType::HIT_WOOD, world_pos, 0.70f, 18.0f, 0.12f);
            break;
        case MaterialCategory::PLANT:
        case MaterialCategory::DIRT:
        default:
            play_at(SoundType::HIT_DIRT, world_pos, 0.65f, 18.0f, 0.14f);
            break;
    }
}

void AudioManager::play_break_at(uint8_t block_id, Vector3 world_pos) {
    MaterialCategory mat = get_block_material(block_id);
    switch (mat) {
        case MaterialCategory::STONE:
            play_at(SoundType::BREAK_STONE, world_pos, 0.85f, 20.0f, 0.12f);
            break;
        case MaterialCategory::WOOD:
            play_at(SoundType::BREAK_WOOD, world_pos, 0.85f, 20.0f, 0.12f);
            break;
        case MaterialCategory::PLANT:
        case MaterialCategory::DIRT:
        default:
            play_at(SoundType::BREAK_DIRT, world_pos, 0.80f, 20.0f, 0.14f);
            break;
    }
}

void AudioManager::play_place_at(uint8_t block_id, Vector3 world_pos) {
    (void)block_id;
    play_at(SoundType::PLACE_BLOCK, world_pos, 0.75f, 18.0f, 0.15f);
}

void AudioManager::update_footsteps(float dt, bool is_grounded, bool in_water, float speed, uint8_t block_below) {
    if ((!is_grounded && !in_water) || speed < 0.35f) {
        // Reducir acumulador para que el primer paso no se dispare de inmediato al aterrizar
        step_accumulator = std::min(step_accumulator, 0.3f);
        return;
    }

    step_accumulator += speed * dt;
    // Frecuencia de pasos ajustada según si camina o corre
    float step_distance = in_water ? 1.6f : (speed > 5.5f ? 2.3f : 1.9f);

    if (step_accumulator >= step_distance) {
        step_accumulator -= step_distance;
        play_step(block_below, in_water);
    }
}

void AudioManager::update_rain_ambient(float dt, float target_rain, float target_shelter) {
    if (!initialized || !rain_music_loaded) return;
    float cdt = std::clamp(dt, 0.0f, 0.1f);
    float tr = std::clamp(target_rain, 0.0f, 1.0f) * ambient_volume;
    float ts = std::clamp(target_shelter, 0.0f, 1.0f);

    rain_vol_smooth += (tr - rain_vol_smooth) * (1.0f - std::exp(-cdt * 2.2f));
    rain_shelter_smooth += (ts - rain_shelter_smooth) * (1.0f - std::exp(-cdt * 2.0f));

    if (rain_vol_smooth > 0.004f) {
        if (!rain_music_playing) {
            PlayMusicStream(rain_music);
            if (rain_indoor_loaded) PlayMusicStream(rain_indoor_music);
            rain_music_playing = true;
        }
        float s = std::clamp(rain_shelter_smooth, 0.0f, 1.0f);
        float sc = s * s * (3.0f - 2.0f * s);
        if (rain_indoor_loaded) {
            float outdoor_vol = rain_vol_smooth * std::cos(sc * PI * 0.5f) * 0.34f;
            float indoor_vol  = rain_vol_smooth * std::sin(sc * PI * 0.5f) * 0.22f;
            SetMusicVolume(rain_music, outdoor_vol);
            UpdateMusicStream(rain_music);
            SetMusicVolume(rain_indoor_music, indoor_vol);
            UpdateMusicStream(rain_indoor_music);
        } else {
            float fb_vol = rain_vol_smooth * (0.34f + (0.11f - 0.34f) * sc);
            SetMusicVolume(rain_music, fb_vol);
            UpdateMusicStream(rain_music);
        }
    } else if (rain_music_playing) {
        StopMusicStream(rain_music);
        if (rain_indoor_loaded) StopMusicStream(rain_indoor_music);
        rain_music_playing = false;
    }
}

void AudioManager::rescan_music_tracks() {
    music_tracks.clear();
    music_queue.clear();
    std::error_code ec;
    std::filesystem::create_directories("assets/audio/music", ec);
    if (!std::filesystem::exists("assets/audio/music", ec)) return;

    for (const auto& entry : std::filesystem::recursive_directory_iterator("assets/audio/music", ec)) {
        if (!entry.is_regular_file()) continue;
        std::string ext = entry.path().extension().string();
        std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (ext == ".ogg" || ext == ".mp3" || ext == ".wav" || ext == ".flac") {
            music_tracks.push_back(entry.path().string());
        }
    }
    std::sort(music_tracks.begin(), music_tracks.end());
}

std::string AudioManager::get_current_track_name() const {
    if (!bg_music_playing || bg_track_idx < 0 || bg_track_idx >= static_cast<int>(music_tracks.size())) {
        return "";
    }
    return std::filesystem::path(music_tracks[bg_track_idx]).stem().string();
}

bool AudioManager::skip_music_track() {
    if (!initialized || music_tracks.empty()) return false;
    if (bg_music_loaded) {
        if (bg_music_playing) StopMusicStream(bg_music);
        UnloadMusicStream(bg_music);
        bg_music_loaded = false;
        bg_music_playing = false;
    }
    bg_fading_out = false;
    bg_music_fade = 0.0f;
    bg_music_wait = 0.05f;
    return true;
}

int AudioManager::pick_next_music_track() {
    int n = static_cast<int>(music_tracks.size());
    if (n <= 0) return -1;
    if (n == 1) return 0;
    if (music_queue.empty()) {
        music_queue.resize(n);
        std::iota(music_queue.begin(), music_queue.end(), 0);
        std::shuffle(music_queue.begin(), music_queue.end(), music_rng);
        // Evitar repetir la ultima pista al empezar una nueva vuelta (se toma desde back())
        if (music_queue.back() == bg_track_idx) std::swap(music_queue.front(), music_queue.back());
    }
    int idx = music_queue.back();
    music_queue.pop_back();
    return std::clamp(idx, 0, n - 1);
}

void AudioManager::update_ambient_music(float dt, bool in_world, bool is_paused) {
    if (!initialized || music_tracks.empty()) return;
    float cdt = std::clamp(dt, 0.0f, 0.1f);
    (void)in_world;

    if (music_volume <= 0.005f) {
        if (bg_music_loaded) {
            if (bg_music_playing) StopMusicStream(bg_music);
            UnloadMusicStream(bg_music);
            bg_music_loaded = false;
            bg_music_playing = false;
        }
        return;
    }

    if (!bg_music_playing) {
        bg_music_wait -= cdt;
        if (bg_music_wait <= 0.0f) {
            int next_idx = pick_next_music_track();
            if (next_idx < 0) return;
            bg_music = LoadMusicStream(music_tracks[next_idx].c_str());
            bg_music.looping = false;
            if (bg_music.stream.buffer != nullptr) {
                bg_track_idx = next_idx;
                bg_music_loaded = true;
                bg_music_playing = true;
                bg_fading_out = false;
                bg_music_fade = 0.0f;
                SetMusicVolume(bg_music, 0.0f);
                PlayMusicStream(bg_music);
                std::cout << "[Music] Reproduciendo pista ambiental: " << get_current_track_name() << std::endl;
            } else {
                bg_music_wait = 30.0f;
            }
        }
        return;
    }

    float len = GetMusicTimeLength(bg_music);
    float played = GetMusicTimePlayed(bg_music);
    if (len > 4.0f && played >= len - 3.5f) {
        bg_fading_out = true;
    }

    if (bg_fading_out) {
        bg_music_fade = std::max(0.0f, bg_music_fade - cdt / 3.5f);
    } else {
        bg_music_fade = std::min(1.0f, bg_music_fade + cdt / 3.5f);
    }

    float pause_mul = is_paused ? 0.50f : 1.0f;
    SetMusicVolume(bg_music, std::clamp(music_volume * 0.42f * bg_music_fade * pause_mul, 0.0f, 1.0f));
    UpdateMusicStream(bg_music);

    if (!IsMusicStreamPlaying(bg_music) || (bg_fading_out && bg_music_fade <= 0.002f) || (len > 0.5f && played >= len - 0.05f)) {
        StopMusicStream(bg_music);
        UnloadMusicStream(bg_music);
        bg_music_loaded = false;
        bg_music_playing = false;
        bg_fading_out = false;
        bg_music_fade = 0.0f;
        bg_music_wait = Config::rand_float(35.0f, 75.0f);
    }
}
