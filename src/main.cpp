#include <raylib.h>
#include <raymath.h>
#include <iostream>
#include <cmath>
#include <algorithm>
#include <memory>
#include <thread>
#include <chrono>
#include "core/Config.hpp"
#include "data/BlockRegistry.hpp"
#include "data/MobRegistry.hpp"
#include "world/MarchingCubes.hpp"
#include "generation/Biome.hpp"
#include "generation/Noise.hpp"
#include "generation/StructureSystem.hpp"
#include "world/World.hpp"
#include "ui/UI.hpp"
#include "ui/Chat.hpp"
#include "gameplay/CommandHandler.hpp"
#include <rlgl.h>
#include <filesystem>
#include <fstream>
#include <cstdio>
#include "core/sqlite3.h"
#include "data/DatabaseIO.hpp"
#include "data/ChunkCodec.hpp"
#include "gameplay/ItemDrop.hpp"
#include "gameplay/ItemModel3D.hpp"
#include "gameplay/MobSystem.hpp"
#include "world/VoxelLighting.hpp"
#include "core/json.hpp"
#include "ui/MenuManager.hpp"
#include "ui/MenuMain.hpp"
#include "ui/MenuWorlds.hpp"
#include "ui/MenuOptions.hpp"
#include "ui/KenneyUI.hpp"
#include "data/TextureAtlasManager.hpp"
#include "rendering/Raycast.hpp"
#include "rendering/Skybox.hpp"
#include "rendering/Viewmodel.hpp"
#include "rendering/BlockHighlight.hpp"
#include "rendering/CelestialRenderer.hpp"
#include "rendering/PixelArtRenderer.hpp"
#include "rendering/ChunkDebugDraw.hpp"
#include "rendering/CozyParticles.hpp"
#include "ui/DebugOverlay.hpp"
#include "gameplay/PlayerSaveData.hpp"
#include "gameplay/PlayerPhysics.hpp"
#include "core/AudioManager.hpp"
#include "gpu/GpuContext.hpp"
#include "gpu/GpuMarchingCubes.hpp"
#include "cli/CliTools.hpp"
#include <cmath>
#include <cstdlib>
#if defined(_WIN32)
    #if !defined(APIENTRY)
        #define APIENTRY __stdcall
    #endif
    #if !defined(WINGDIAPI)
        #define WINGDIAPI __declspec(dllimport)
    #endif
#endif
#include <GL/gl.h>

#if defined(_WIN32)
extern "C" {
    __declspec(dllexport) unsigned long NvOptimusEnablement = 0x00000001;
    __declspec(dllexport) int AmdPowerXpressRequestHighPerformance = 1;
}
#endif

using json = nlohmann::json;
using namespace Config;

World* g_world = nullptr;
static ViewmodelState g_viewmodel_state;
static CozySystem g_cozy_system;

int main(int argc, char** argv) {
    const CliOptions cli = CliTools::parse_args(argc, argv);
    GpuContext gpu_ctx;
    bool gpu_ok = false;
    if (int cli_rc = CliTools::run_headless(cli, gpu_ctx, gpu_ok); cli_rc >= 0) {
        return cli_rc;
    }

    SetTraceLogLevel(LOG_WARNING);
    if (cli.capture_panorama) {
        SetConfigFlags(FLAG_WINDOW_HIDDEN);
        InitWindow(1024, 1024, "Smooth Voxel Engine Panorama Capture");
    } else if (cli.capture_mobs) {
        SetConfigFlags(FLAG_WINDOW_HIDDEN);
        InitWindow(1280, 720, "Smooth Voxel Engine Mob Capture");
    } else if (cli.capture_pixelart) {
        SetConfigFlags(FLAG_WINDOW_HIDDEN);
        InitWindow(1280, 720, "Smooth Voxel Engine PixelArt Capture");
    } else if (cli.capture_armor) {
        SetConfigFlags(FLAG_WINDOW_HIDDEN);
        InitWindow(1280, 720, "Smooth Voxel Engine Armor Capture");
    } else if (cli.capture_structures) {
        SetConfigFlags(FLAG_WINDOW_HIDDEN);
        InitWindow(1280, 720, "Smooth Voxel Engine Structure Capture");
    } else {
        InitWindow(1280, 720, "Smooth Voxel");
    }
    if (const unsigned char* gl_renderer = glGetString(GL_RENDERER)) {
        const unsigned char* gl_version = glGetString(GL_VERSION);
        std::cout << "[GL] Renderer: " << reinterpret_cast<const char*>(gl_renderer)
                  << " | Version: " << (gl_version ? reinterpret_cast<const char*>(gl_version) : "unknown")
                  << std::endl;
    }
    std::string gpu_label = gpu_ok ? ("WGPU: " + gpu_ctx.short_label()) : "WGPU: Unavailable (OpenGL only)";
    SetExitKey(0);
    SetTargetFPS(0); // Sin limite de FPS; la simulacion corre en ticks fijos de 20 TPS
    AudioManager::get().init();
    KenneyUI::init();
    g_cozy_system.init();

    BlockRegistry::load_all("assets/data");
    StructureSystem::get().load_all("assets/data/structures");
    MobRegistry::load_textures();
    MenuOptions::load_settings();

    TextureAtlasManager texture_atlas;
    texture_atlas.load_all("assets/textures");

    GpuMarchingCubes gpu_mc;
    if (gpu_ok && gpu_ctx.summary().tier == GpuTier::FullGpuCompute && !cli.cpu_meshing) {
        if (gpu_mc.init(gpu_ctx, "assets/shaders/compute_marching_cubes.wgsl")) {
            g_gpu_mc = &gpu_mc;
            gpu_label += " | MC: GPU";
        } else {
            gpu_label += " | MC: CPU (fallback)";
        }
    } else {
        gpu_label += " | MC: CPU";
    }

    Texture2D spritesheet = texture_atlas.get_tiles_atlas();
    Texture2D spritesheet_items = texture_atlas.get_items_atlas();
    PrebakeNaturalBlockIcons(spritesheet);

    Texture2D tex_sun = texture_atlas.get_sun();
    Texture2D tex_moon = texture_atlas.get_moon();
    Texture2D tex_clouds = texture_atlas.get_clouds();
    Texture2D sky_side = texture_atlas.get_sky_side();
    Texture2D sky_top = texture_atlas.get_sky_top();
    Texture2D sky_bottom = texture_atlas.get_sky_bottom();


    Shader terrainSolidShader = LoadShader("assets/shaders/terrain.vs", "assets/shaders/terrain_solid.fs");
    Shader terrainPlantsShader = LoadShader("assets/shaders/terrain.vs", "assets/shaders/terrain.fs");
    Shader waterShader = LoadShader("assets/shaders/water.vs", "assets/shaders/water.fs");
    Shader waterDepthShader = LoadShader("assets/shaders/water_depth.vs", "assets/shaders/water_depth.fs");
    Shader skyboxShader = LoadShader("assets/shaders/skybox.vs", "assets/shaders/skybox.fs");
    Shader postProcessShader = LoadShader(nullptr, "assets/shaders/postprocess.fs");

    int skyboxSunDirLoc = GetShaderLocation(skyboxShader, "sunDir");
    int skyboxViewRotLoc = GetShaderLocation(skyboxShader, "viewRotation");
    int skyboxCamPosLoc = GetShaderLocation(skyboxShader, "cameraPos");
    int skyboxRainLoc = GetShaderLocation(skyboxShader, "rainFactor");
    int terrainSolidSunDirLoc = GetShaderLocation(terrainSolidShader, "sunDir");
    int terrainSolidRainLoc = GetShaderLocation(terrainSolidShader, "rainFactor");
    int terrainPlantsSunDirLoc = GetShaderLocation(terrainPlantsShader, "sunDir");
    int terrainPlantsRainLoc = GetShaderLocation(terrainPlantsShader, "rainFactor");
    int waterSunDirLoc = GetShaderLocation(waterShader, "sunDir");
    int waterRainLoc = GetShaderLocation(waterShader, "rainFactor");
    int atlasGridLocSolid = GetShaderLocation(terrainSolidShader, "atlasGrid");

    int dynLightPosLocSolid = GetShaderLocation(terrainSolidShader, "dynLightPos");
    int dynLightColLocSolid = GetShaderLocation(terrainSolidShader, "dynLightColor");
    int dynLightRadLocSolid = GetShaderLocation(terrainSolidShader, "dynLightRadius");
    int dynLightPosLocPlants = GetShaderLocation(terrainPlantsShader, "dynLightPos");
    int dynLightColLocPlants = GetShaderLocation(terrainPlantsShader, "dynLightColor");
    int dynLightRadLocPlants = GetShaderLocation(terrainPlantsShader, "dynLightRadius");
    int dynLightPosLocWater = GetShaderLocation(waterShader, "dynLightPos");
    int dynLightColLocWater = GetShaderLocation(waterShader, "dynLightColor");
    int dynLightRadLocWater = GetShaderLocation(waterShader, "dynLightRadius");

    int ppResLoc = GetShaderLocation(postProcessShader, "resolution");
    int ppTimeLoc = GetShaderLocation(postProcessShader, "time");
    int ppFluidLoc = GetShaderLocation(postProcessShader, "fluidState");
    int ppDayLoc = GetShaderLocation(postProcessShader, "dayFactor");
    int ppLowHpLoc = GetShaderLocation(postProcessShader, "lowHealthFactor");
    int ppHurtLoc = GetShaderLocation(postProcessShader, "hurtFactor");
    int ppDepthTexLoc = GetShaderLocation(postProcessShader, "depthTex");
    int ppNearLoc = GetShaderLocation(postProcessShader, "nearPlane");
    int ppFarLoc = GetShaderLocation(postProcessShader, "farPlane");
    int ppSunUvLoc = GetShaderLocation(postProcessShader, "sunUv");
    int ppSunVisLoc = GetShaderLocation(postProcessShader, "sunVisibility");
    int ppRainLoc = GetShaderLocation(postProcessShader, "rainFactor");
    int ppVignetteLoc = GetShaderLocation(postProcessShader, "vignetteStrength");
    int ppPixelArtLoc = GetShaderLocation(postProcessShader, "pixelArtMode");
    int ppPixelScaleLoc = GetShaderLocation(postProcessShader, "pixelScale");
    int ppPaletteLutLoc = GetShaderLocation(postProcessShader, "paletteLut");
    int ppHasPaletteLutLoc = GetShaderLocation(postProcessShader, "hasPaletteLut");
    RenderTexture2D scene_rt = { 0 };
    auto unload_scene_rt = [&]() {
        if (scene_rt.id != 0) {
            rlUnloadFramebuffer(scene_rt.id);
            if (scene_rt.texture.id != 0) rlUnloadTexture(scene_rt.texture.id);
            if (scene_rt.depth.id != 0) rlUnloadTexture(scene_rt.depth.id);
            scene_rt = { 0 };
        }
    };
    auto ensure_scene_rt = [&](int w, int h) {
        if (w <= 0 || h <= 0) return;
        if (scene_rt.id != 0 && scene_rt.texture.width == w && scene_rt.texture.height == h) return;
        unload_scene_rt();
        unsigned int fbo = rlLoadFramebuffer();
        if (fbo == 0) return;
        rlEnableFramebuffer(fbo);
        unsigned int col_id = rlLoadTexture(nullptr, w, h, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8, 1);
        unsigned int dep_id = rlLoadTextureDepth(w, h, false);
        rlFramebufferAttach(fbo, col_id, RL_ATTACHMENT_COLOR_CHANNEL0, RL_ATTACHMENT_TEXTURE2D, 0);
        rlFramebufferAttach(fbo, dep_id, RL_ATTACHMENT_DEPTH, RL_ATTACHMENT_TEXTURE2D, 0);
        bool ok = rlFramebufferComplete(fbo);
        rlDisableFramebuffer();
        if (!ok || col_id == 0 || dep_id == 0) {
            rlUnloadFramebuffer(fbo);
            if (col_id != 0) rlUnloadTexture(col_id);
            if (dep_id != 0) rlUnloadTexture(dep_id);
            return;
        }
        scene_rt.id = fbo;
        scene_rt.texture.id = col_id;
        scene_rt.texture.width = w;
        scene_rt.texture.height = h;
        scene_rt.texture.mipmaps = 1;
        scene_rt.texture.format = PIXELFORMAT_UNCOMPRESSED_R8G8B8A8;
        scene_rt.depth.id = dep_id;
        scene_rt.depth.width = w;
        scene_rt.depth.height = h;
        scene_rt.depth.mipmaps = 1;
        scene_rt.depth.format = 19;
        SetTextureFilter(scene_rt.texture, TEXTURE_FILTER_BILINEAR);
        SetTextureWrap(scene_rt.texture, TEXTURE_WRAP_CLAMP);
        SetTextureFilter(scene_rt.depth, TEXTURE_FILTER_POINT);
        SetTextureWrap(scene_rt.depth, TEXTURE_WRAP_CLAMP);
    };

    // Pixel art 3D (texel splatting): sonda fija + splats de mundo.
    PixelArtRenderer pixel_art;
    bool pixel_art_init_failed = false;

    int timeLocSolid = GetShaderLocation(terrainSolidShader, "time");    int camPosLocSolid = GetShaderLocation(terrainSolidShader, "cameraPos");
    int timeLocPlants = GetShaderLocation(terrainPlantsShader, "time");
    int camPosLocPlants = GetShaderLocation(terrainPlantsShader, "cameraPos");
    int pixelArtModeLocSolid = GetShaderLocation(terrainSolidShader, "pixelArtMode");
    int pixelArtModeLocPlants = GetShaderLocation(terrainPlantsShader, "pixelArtMode");
    int pixelArtModeLocWater = GetShaderLocation(waterShader, "pixelArtMode");
    int timeLocWater = GetShaderLocation(waterShader, "time");
    int camPosLocWater = GetShaderLocation(waterShader, "cameraPos");
    int timeLocWaterDepth = GetShaderLocation(waterDepthShader, "time");

    int fogLocSolid = GetShaderLocation(terrainSolidShader, "fogColor");
    int fogLocPlants = GetShaderLocation(terrainPlantsShader, "fogColor");
    int fogLocWater = GetShaderLocation(waterShader, "fogColor");
    int fogStartLocSolid = GetShaderLocation(terrainSolidShader, "fogStart");
    int fogEndLocSolid = GetShaderLocation(terrainSolidShader, "fogEnd");
    int fogStartLocPlants = GetShaderLocation(terrainPlantsShader, "fogStart");
    int fogEndLocPlants = GetShaderLocation(terrainPlantsShader, "fogEnd");
    int fogStartLocWater = GetShaderLocation(waterShader, "fogStart");
    int fogEndLocWater = GetShaderLocation(waterShader, "fogEnd");

    Material mat_solid = LoadMaterialDefault();
    mat_solid.shader = terrainSolidShader;
    mat_solid.maps[MATERIAL_MAP_DIFFUSE].texture = spritesheet;
    if (atlasGridLocSolid >= 0) {
        float ag[2] = { static_cast<float>(Config::TILES_ATLAS_COLS), static_cast<float>(Config::TILES_ATLAS_ROWS) };
        SetShaderValue(terrainSolidShader, atlasGridLocSolid, ag, SHADER_UNIFORM_VEC2);
    }

    Material mat_plants = LoadMaterialDefault();
    mat_plants.shader = terrainPlantsShader;
    mat_plants.maps[MATERIAL_MAP_DIFFUSE].texture = spritesheet;

    Material mat_water = LoadMaterialDefault();
    mat_water.shader = waterShader;
    mat_water.maps[MATERIAL_MAP_DIFFUSE].texture = spritesheet;
    mat_water.maps[MATERIAL_MAP_DIFFUSE].color = { 255, 255, 255, 200 };

    Material mat_water_depth = LoadMaterialDefault();
    mat_water_depth.shader = waterDepthShader;

    {
        CaptureContext cap_ctx{
            texture_atlas,
            terrainSolidShader, terrainPlantsShader, waterShader, waterDepthShader, skyboxShader, postProcessShader,
            mat_solid, mat_plants, mat_water, mat_water_depth,
            gpu_ctx, gpu_mc, g_cozy_system, scene_rt, ensure_scene_rt, unload_scene_rt
        };
        if (int cap_rc = CliTools::run_captures(cli, cap_ctx); cap_rc >= 0) {
            return cap_rc;
        }
    }

    MenuMain::load_panorama();

    std::unique_ptr<World> active_world_ptr;
    std::string save_dir;
    UI ui(spritesheet, spritesheet_items);
    Chat chat;
    ItemDropManager item_drops;
    MobSystem mob_system;
    MenuManager menu;

    Camera3D camera = { 0 };
    camera.position = { 0.0f, 100.0f, 0.0f };
    camera.target = { 0.0f, 100.0f, 1.0f };
    camera.up = { 0.0f, 1.0f, 0.0f };
    camera.fovy = 90.0f;
    camera.projection = CAMERA_PERSPECTIVE;

    // ==================== Game State ====================
    struct GameState {
        float player_vel_y = 0.0f;
        bool is_grounded = false;
        float day_time = 1.5f; // Start at noon
        int day_count = 1;
        bool spectator_mode = false;
        bool creative_mode = false;
        bool is_flying = false;
        double last_space_press_time = -10.0;
        bool show_chunks = false;
        bool show_debug_info = false;
        float smooth_step_offset = 0.0f;
        float mining_progress = 0.0f;
        Vector3 mining_target = {0, 0, 0};
        Vector3 mining_block = {0, 0, 0};
        bool is_mining = false;
        bool was_paused = false;
        float autosave_timer = 0.0f;
        float tick_accumulator = 0.0f;
        float mining_hit_timer = 0.0f;
        int mining_cooldown = 0;
        bool feet_in_water = false;
        bool body_in_water = false;
        bool head_in_water = false;
        bool in_lava = false;
        bool head_in_lava = false;
        float lava_damage_timer = 0.0f;
        float burn_timer = 0.0f;
        float burn_tick_timer = 0.0f;

        // Supervivencia (estilo Minecraft Beta pre-adventure)
        int health = 20;
        int max_health = 20;
        float hurt_timer = 0.0f;
        float hurt_flash_timer = 0.0f;
        float air_supply = 15.0f;
        float max_air = 15.0f;
        float drown_damage_timer = 0.0f;
        float fall_distance = 0.0f;
        bool has_landed_initial = false;
        bool is_dead = false;
        std::string death_reason = "";

        // Estamina para correr
        float stamina = 100.0f;
        float max_stamina = 100.0f;
        float stamina_regen_delay = 0.0f;
        bool stamina_exhausted = false;
        float stamina_hud_alpha = 0.0f;
        float stamina_full_hold = 0.0f;

        // Estado de simulacion a 20 TPS + interpolacion de render
        Vector3 prev_player_pos = {0, 0, 0};
        Vector3 curr_player_pos = {0, 0, 0};
        float prev_smooth_step_offset = 0.0f;
        bool jump_queued = false;
        uint64_t total_ticks = 0;
        float biome_haze[3] = {1.0f, 1.0f, 1.0f};
        float biome_haze_target[3] = {1.0f, 1.0f, 1.0f};
        float attack_cooldown_elapsed = 10.0f;
        float attack_cooldown_duration = 0.25f;
        int last_weapon_key = -1;
        bool is_drawing_bow = false;
        float bow_charge_time = 0.0f;
        bool is_eating = false;
        float eat_timer = 0.0f;
        int eat_slot = -1;

        // Game Juice (hitstop, trauma shake, FOV dinámico, tilt y hitmarker)
        float hitstop_timer = 0.0f;
        float cam_trauma = 0.0f;
        float cam_roll = 0.0f;
        float cam_damage_roll = 0.0f;
        float current_fov = 90.0f;
        float hitmarker_timer = 0.0f;
        bool hitmarker_crit = false;
        float shake_phase = 0.0f;

        // Camara en tercera persona (F5: 0 = 1ra, 1 = espalda, 2 = frente) y animacion del jugador 3D
        int camera_mode = 0;
        float body_yaw = 0.0f;
        float prev_body_yaw = 0.0f;
        float tp_walk_phase = 0.0f;
        float prev_tp_walk_phase = 0.0f;
        float tp_walk_amt = 0.0f;
        float prev_tp_walk_amt = 0.0f;

        // Agacharse y zoom (OptiFine Z)
        bool is_crouching = false;
        float crouch_amount = 0.0f;
        float prev_crouch_amount = 0.0f;
        bool is_zooming = false;

        // Bloqueo de altura para modo Aplanar del martillo al arrastrar
        bool hammer_flatten_locked = false;
        int hammer_flatten_y = 0;

        // Luz dinamica en la mano
        float dyn_light_radius = 0.0f;
        Vector3 dyn_light_col = { 1.0f, 0.86f, 0.58f };

        // Cama: punto de reaparicion y transicion de sueño
        bool has_bed_spawn = false;
        float bed_spawn_x = 0.5f;
        float bed_spawn_y = 80.0f;
        float bed_spawn_z = 0.5f;
        bool is_sleeping = false;
        float sleep_timer = 0.0f;
        bool sleep_advanced_time = false;
    };
    GameState gs;

    struct MiningChip {
        Vector3 pos;
        Vector3 prev_pos;
        Vector3 vel;
        Vector3 scale;
        float rot;
        float rot_speed;
        float age;
        float life;
        Color col;
        bool textured = false;
        Vector2 uv0 = { 0.0f, 0.0f };
        Vector2 uv1 = { 0.0f, 0.0f };
    };
    struct BreakBurst {
        Vector3 pos;
        Color col;
        float age;
        float life;
        float max_radius;
    };
    std::vector<MiningChip> mining_chips;
    std::vector<BreakBurst> break_bursts;

    auto block_chip_color = [](uint8_t b) -> Color {
        switch (b) {
            case Config::GRASS:
            case Config::TALL_GRASS:     return Color{76, 158, 52, 255};
            case Config::LEAVES:         return Color{52, 126, 44, 255};
            case Config::DIRT:
            case Config::FARMLAND:       return Color{134, 96, 67, 255};
            case Config::FARMLAND_MOIST: return Color{72, 52, 36, 255};
            case Config::WHEAT_STAGE_0:
            case Config::WHEAT_STAGE_1:  return Color{62, 168, 72, 255};
            case Config::WHEAT_STAGE_2:  return Color{186, 178, 74, 255};
            case Config::WHEAT_STAGE_3:  return Color{225, 192, 90, 255};
            case Config::SAND:           return Color{219, 207, 163, 255};
            case Config::GRAVEL:         return Color{136, 130, 127, 255};
            case Config::RED_CLAY:       return Color{162, 92, 66, 255};
            case Config::WOOD:
            case Config::PLANKS_CUBE:
            case Config::STAIRS_WOOD:
            case Config::FENCE_WOOD:
            case Config::FENCE_GATE_WOOD:
            case Config::DOOR_WOOD:
            case Config::CHEST:
            case Config::CRAFTING_TABLE: return Color{156, 122, 74, 255};
            case Config::BIRCH_WOOD:
            case Config::BIRCH_PLANKS:
            case Config::STAIRS_BIRCH:
            case Config::FENCE_BIRCH:
            case Config::FENCE_GATE_BIRCH:
            case Config::DOOR_BIRCH:     return Color{216, 206, 178, 255};
            case Config::CACTUS:         return Color{82, 138, 60, 255};
            case Config::GLASS:          return Color{185, 225, 240, 255};
            case Config::TORCH:          return Color{240, 185, 70, 255};
            case Config::RED_MUSHROOM:   return Color{198, 58, 52, 255};
            case Config::BROWN_MUSHROOM: return Color{152, 112, 78, 255};
            case Config::COAL_ORE:       return Color{68, 70, 74, 255};
            case Config::IRON_ORE:       return Color{178, 150, 130, 255};
            case Config::SILVER_ORE:     return Color{192, 204, 216, 255};
            case Config::GOLD_ORE:       return Color{212, 182, 78, 255};
            case Config::DIAMOND_ORE:    return Color{96, 206, 214, 255};
            case Config::LAVA:           return Color{250, 128, 24, 255};
            default:                     return Color{132, 136, 140, 255};
        }
    };

    auto spawn_mining_chips = [&](Vector3 center, uint8_t block_id, int count, float speed_scale, bool volumetric_break = false) {
        if (!active_world_ptr || block_id == Config::AIR || Config::is_fluid_block(block_id)) return;
        Color base = block_chip_color(block_id);
        Vector3 to_cam = Vector3Subtract(camera.position, center);
        to_cam = (Vector3LengthSqr(to_cam) > 1e-4f) ? Vector3Normalize(to_cam) : Vector3{0.0f, 1.0f, 0.0f};
        Vector3 origin = volumetric_break ? center : Vector3{
            center.x + to_cam.x * 0.20f,
            center.y + to_cam.y * 0.20f + 0.08f,
            center.z + to_cam.z * 0.20f
        };

        bool use_tex = false;
        int tx = 0, ty = 0;
        bool is_biome_tinted = (block_id == Config::GRASS || block_id == Config::TALL_GRASS || block_id == Config::LEAVES);
        if (Config::BLOCKS.count(block_id)) {
            const auto& bt = Config::BLOCKS.at(block_id);
            tx = (bt.tex_front_x >= 0) ? bt.tex_front_x : bt.tex_x;
            ty = (bt.tex_front_y >= 0) ? bt.tex_front_y : bt.tex_y;
            use_tex = (spritesheet.id != 0);
            if (bt.is_grass || bt.is_foliage) is_biome_tinted = true;
        }
        Color tex_tint_base = is_biome_tinted ? base : WHITE;

        float spread = volumetric_break ? 0.34f : (0.16f * speed_scale);
        for (int i = 0; i < count; ++i) {
            float shade = Config::rand_float(0.84f, 1.12f);
            Color src_col = use_tex ? tex_tint_base : base;
            Color c = {
                (unsigned char)std::clamp((int)(src_col.r * shade), 0, 255),
                (unsigned char)std::clamp((int)(src_col.g * shade), 0, 255),
                (unsigned char)std::clamp((int)(src_col.b * shade), 0, 255),
                255
            };
            MiningChip chip;
            Vector3 off = volumetric_break
                ? Vector3{
                    Config::rand_float(-spread, spread),
                    Config::rand_float(-spread * 0.85f, spread),
                    Config::rand_float(-spread, spread)
                }
                : Vector3{
                    Config::rand_float(-spread, spread),
                    Config::rand_float(-spread * 0.6f, spread),
                    Config::rand_float(-spread, spread)
                };
            chip.pos = Vector3Add(origin, off);
            if (!volumetric_break && active_world_ptr->sample_density_trilinear(chip.pos.x, chip.pos.y, chip.pos.z) >= Config::ISO_SURFACE - 0.02f) {
                chip.pos.x += to_cam.x * 0.22f;
                chip.pos.y += to_cam.y * 0.22f + 0.14f;
                chip.pos.z += to_cam.z * 0.22f;
            }
            chip.prev_pos = chip.pos;
            Vector3 radial = (volumetric_break && Vector3LengthSqr(off) > 1e-4f) ? Vector3Normalize(off) : Vector3{ 0.0f, 0.0f, 0.0f };
            chip.vel = {
                radial.x * Config::rand_float(1.2f, 2.6f) + to_cam.x * Config::rand_float(0.4f, 1.4f) * speed_scale + Config::rand_float(-1.2f, 1.2f) * speed_scale,
                Config::rand_float(volumetric_break ? 2.1f : 1.9f, volumetric_break ? 4.3f : 3.8f) * speed_scale + std::max(0.0f, to_cam.y) * 0.9f,
                radial.z * Config::rand_float(1.2f, 2.6f) + to_cam.z * Config::rand_float(0.4f, 1.4f) * speed_scale + Config::rand_float(-1.2f, 1.2f) * speed_scale
            };
            float base_s = Config::rand_float(0.062f, 0.105f) * (volumetric_break ? 1.15f : (speed_scale > 1.0f ? 1.18f : 1.0f));
            chip.scale = {
                base_s * Config::rand_float(0.75f, 1.30f),
                base_s * Config::rand_float(0.65f, 1.15f),
                base_s * Config::rand_float(0.75f, 1.30f)
            };
            chip.rot = Config::rand_float(0.0f, 360.0f);
            chip.rot_speed = Config::rand_float(-320.0f, 320.0f);
            chip.age = 0.0f;
            chip.life = Config::rand_float(0.38f, 0.68f) * (volumetric_break ? 1.18f : 1.0f);
            chip.col = c;
            if (use_tex) {
                float su = Config::rand_float(0.05f, 0.65f);
                float sv = Config::rand_float(0.05f, 0.65f);
                auto patch = Config::get_tile_uv(tx, ty, su, sv, su + 0.28f, sv + 0.28f);
                chip.textured = true;
                chip.uv0 = patch[0];
                chip.uv1 = patch[2];
            }
            mining_chips.push_back(chip);
        }
        if (volumetric_break) {
            break_bursts.push_back(BreakBurst{ origin, base, 0.0f, 0.19f, 0.66f });
            if (break_bursts.size() > 24) {
                break_bursts.erase(break_bursts.begin(), break_bursts.begin() + (break_bursts.size() - 24));
            }
        }
        if (mining_chips.size() > 240) {
            mining_chips.erase(mining_chips.begin(), mining_chips.begin() + (mining_chips.size() - 240));
        }
    };

    auto close_world = [&]() {
        if (active_world_ptr) {
            save_player_data(save_dir, camera, ui, gs.day_time, gs.health,
                             gs.has_bed_spawn, gs.bed_spawn_x, gs.bed_spawn_y, gs.bed_spawn_z,
                             gs.creative_mode, gs.is_flying, gs.day_count);
            active_world_ptr->stop_simulation();
            global_thread_pool.clear_queue();
            global_thread_pool.wait_idle();
            active_world_ptr->save_all();
            DatabaseIO::get().wait_idle();
            save_containers_to_db(ui);
            save_mobs_to_db(mob_system);
            DatabaseIO::get().close_reader();
            if (db) {
                sqlite3_close(db);
                db = nullptr;
            }
            active_world_ptr.reset();
            Chunk::flush_gl_delete_queue(0);
        } else if (db) {
            DatabaseIO::get().close_reader();
            sqlite3_close(db);
            db = nullptr;
        }
        mining_chips.clear();
        item_drops.clear();
        mob_system.clear();
        chat.clear();
        menu.open_main();
    };

    auto open_world = [&](const std::string& world_dir, int world_seed) {
        close_world();

        save_dir = world_dir;
        std::filesystem::create_directories(save_dir);

        std::string display_name = std::filesystem::path(save_dir).filename().string();
        bool default_creative = menu.selected_world_creative;
        std::string meta_path = save_dir + "/world.json";
        if (std::filesystem::exists(meta_path)) {
            std::ifstream ifs(meta_path);
            if (ifs.is_open()) {
                try {
                    json mj;
                    ifs >> mj;
                    display_name = mj.value("name", display_name);
                    default_creative = mj.value("default_creative", default_creative);
                } catch (...) {}
            }
        }
        MenuWorlds::write_world_metadata(save_dir, display_name, world_seed, 0, default_creative);

        Config::WORLD_SEED = world_seed;
        reseed_global_noise(world_seed);

        if (sqlite3_open_v2((save_dir + "/chunks.db").c_str(), &db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX, nullptr) == SQLITE_OK) {
            sqlite3_busy_timeout(db, 3000);
            sqlite3_exec(db, "PRAGMA journal_mode=WAL;", 0, 0, 0);
            sqlite3_exec(db, "PRAGMA synchronous=NORMAL;", 0, 0, 0);
            sqlite3_exec(db, "CREATE TABLE IF NOT EXISTS chunks (cx INTEGER, cz INTEGER, chunk_data BLOB, PRIMARY KEY(cx, cz))", 0, 0, 0);
            sqlite3_exec(db, "CREATE TABLE IF NOT EXISTS chests (x INTEGER, y INTEGER, z INTEGER, data TEXT, PRIMARY KEY(x, y, z))", 0, 0, 0);
            sqlite3_exec(db, "CREATE TABLE IF NOT EXISTS furnaces (x INTEGER, y INTEGER, z INTEGER, data TEXT, PRIMARY KEY(x, y, z))", 0, 0, 0);
            sqlite3_exec(db, "CREATE TABLE IF NOT EXISTS mobs (id INTEGER PRIMARY KEY, data TEXT)", 0, 0, 0);
            DatabaseIO::get().init_world_index(save_dir + "/chunks.db", db);
        } else {
            std::cerr << "[World] Error opening chunks.db: " << (db ? sqlite3_errmsg(db) : "out of memory") << std::endl;
            if (db) {
                sqlite3_close(db);
                db = nullptr;
            }
        }

        ui.reset_for_world();
        g_cozy_system.reset();
        chat.clear();
        item_drops.clear();
        mining_chips.clear();
        mob_system.clear();
        gs = GameState{};
        load_containers_from_db(ui);
        load_mobs_from_db(mob_system);

        active_world_ptr = std::make_unique<World>(mat_solid, mat_plants, mat_water);
        active_world_ptr->mat_water_depth = mat_water_depth;
        g_world = active_world_ptr.get();

        camera.position = { 0.0f, 100.0f, 0.0f };
        camera.target = { 0.0f, 100.0f, 1.0f };
        camera.up = { 0.0f, 1.0f, 0.0f };
        bool has_player_file = load_player_data(save_dir, camera, ui, gs.day_time, gs.health,
                                                &gs.has_bed_spawn, &gs.bed_spawn_x, &gs.bed_spawn_y, &gs.bed_spawn_z,
                                                &gs.creative_mode, &gs.is_flying, &gs.day_count);
        if (!has_player_file) {
            gs.creative_mode = default_creative;
            gs.is_flying = false;
        }
        ui.creative_mode = gs.creative_mode;
        gs.body_yaw = gs.prev_body_yaw = std::atan2(camera.target.x - camera.position.x, camera.target.z - camera.position.z) * RAD2DEG;

        active_world_ptr->update(camera.position);
        if (!has_player_file) {
            float surface_y = active_world_ptr->get_spawn_surface_y(camera.position.x, camera.position.z);
            camera.position.y = surface_y + Config::PLAYER_EYE_HEIGHT;
            camera.target.y = camera.position.y;
        }
        gs.player_vel_y = 0.0f;
        gs.is_grounded = true;
        gs.has_landed_initial = false;
        gs.stamina = gs.max_stamina;
        gs.stamina_regen_delay = 0.0f;
        gs.stamina_exhausted = false;
        gs.stamina_hud_alpha = 0.0f;
        gs.stamina_full_hold = 0.0f;
        gs.prev_player_pos = camera.position;
        gs.curr_player_pos = camera.position;
        gs.prev_smooth_step_offset = 0.0f;

        menu.in_world = true;
        menu.root_menu = MENU_PAUSED;
        menu.wants_play_world = false;
        pixel_art.reset();
        menu.close();
    };

    MenuWorlds::scan_worlds();
    menu.open_main();

    while (!WindowShouldClose()) {
        float dt_frame = std::min(GetFrameTime(), 0.25f);
        bool ray_hit_valid = false;
        bool aiming_at_mob = false;
        MobHitResult mob_aim;
        PlantHitResult plant_aim;
        float attack_charge = 1.0f;
        Vector3 hit = {0}, target_solid = {0}, target_empty = {0};

        if (IsKeyPressed(KEY_ESCAPE)) {
            if (menu.is_paused()) {
                if (menu.state == MENU_OPTIONS && MenuOptions::is_rebinding()) {
                    MenuOptions::cancel_rebind();
                } else if (menu.state != MENU_MAIN) {
                    menu.go_back();
                }
            } else if (active_world_ptr) {
                if (chat.is_open) {
                    chat.toggle();
                } else if (ui.is_open) {
                    ui.close_ui();
                } else {
                    menu.open_pause();
                    EnableCursor();
                }
            }
        }

        if (menu.is_paused()) {
            menu.update();
            if (menu.wants_quit) break;
            if (menu.wants_return_to_main_menu) {
                menu.wants_return_to_main_menu = false;
                close_world();
                MenuWorlds::scan_worlds();
                continue;
            }
            if (menu.wants_play_world) {
                std::string dir = menu.selected_world_dir;
                int seed = menu.selected_world_seed;
                menu.wants_play_world = false;
                open_world(dir, seed);
                continue;
            }
            gs.was_paused = true;
        } else if (gs.was_paused) {
            gs.was_paused = false;
        }

        AudioManager::get().update_ambient_music(dt_frame, active_world_ptr != nullptr, menu.is_paused());

        if (!active_world_ptr) {
            BeginDrawing();
            ClearBackground(Color{ 18, 24, 36, 255 });
            MenuMain::draw_panorama_background();
            menu.draw();
            EndDrawing();
            continue;
        }

        World& world = *active_world_ptr;


        auto drop_all_inventory = [&]() {
            auto scatter_vel = [&]() -> Vector3 {
                return {
                    Config::rand_float(-2.8f, 2.8f),
                    Config::rand_float(2.2f, 4.5f),
                    Config::rand_float(-2.8f, 2.8f)
                };
            };
            Vector3 drop_pos = { camera.position.x, camera.position.y - 0.5f, camera.position.z };
            for (int i = 1; i < (int)ui.slots.size(); ++i) {
                auto& s = ui.slots[i];
                if (s.count > 0 && s.id != Config::AIR) {
                    bool is_item = (s.id == 254);
                    int actual_id = is_item ? ui.resolve_item_id(s) : (int)s.id;
                    if (actual_id >= 0) {
                        item_drops.spawn(drop_pos, (uint8_t)actual_id, is_item, s.count, scatter_vel(), 1.2f);
                    }
                    s.count = 0; s.id = Config::AIR; s.name = "";
                }
            }
            for (auto& s : ui.storage) {
                if (s.count > 0 && s.id != Config::AIR) {
                    bool is_item = (s.id == 254);
                    int actual_id = is_item ? ui.resolve_item_id(s) : (int)s.id;
                    if (actual_id >= 0) {
                        item_drops.spawn(drop_pos, (uint8_t)actual_id, is_item, s.count, scatter_vel(), 1.2f);
                    }
                    s.count = 0; s.id = Config::AIR; s.name = "";
                }
            }
            for (const auto& t : ui.tool_inventory) {
                if (t.durability_current > 0) {
                    item_drops.spawn_tool(drop_pos, t.type, t.tier, t.durability_current, scatter_vel(), 1.2f);
                }
            }
            for (const auto& a : ui.armor_slots) {
                if (a.equipped && a.durability_current > 0) {
                    if (const auto* info = Config::get_armor_info(a.slot, a.tier)) {
                        item_drops.spawn(drop_pos, info->item_id, true, 1, scatter_vel(), 1.2f);
                    }
                }
            }
            ui.clear_armor_slots();
            ui.tool_inventory.clear();
            ui.selected_tool_idx = -1;
            ui.slots[0].count = 0; ui.slots[0].id = Config::AIR; ui.slots[0].name = "";
        };

        auto apply_damage = [&](int amount, const std::string& reason) {
            if (gs.spectator_mode || gs.creative_mode || gs.is_dead || gs.hurt_timer > 0.0f || amount <= 0) return;
            const bool bypass_armor = (reason == "Caido al vacio" || reason == "Ahogado" || reason == "Caída desde gran altura");
            if (!bypass_armor) {
                int def = ui.get_total_armor_defense();
                if (def > 0) {
                    int raw_amount = amount;
                    float mult = 1.0f - std::min(20, def) * 0.04f;
                    amount = std::max(1, static_cast<int>(std::lround(static_cast<float>(raw_amount) * mult)));
                    auto broken_armor = ui.damage_equipped_armor(raw_amount);
                    for (const auto& bname : broken_armor) {
                        AudioManager::get().play(SoundType::BREAK_STONE, 0.85f, 0.08f, 1.45f);
                        chat.add_message(TextFormat("[Armadura] Tu %s se ha roto!", bname.c_str()));
                    }
                }
            }
            gs.health -= amount;
            gs.hurt_timer = 0.4f;
            gs.hurt_flash_timer = 0.25f;
            gs.cam_trauma = std::min(1.0f, gs.cam_trauma + std::min(0.65f, 0.25f + amount * 0.08f));
            gs.cam_damage_roll = (Config::rand_float(0.0f, 1.0f) < 0.5f ? -1.0f : 1.0f) * std::min(7.5f, 3.0f + amount * 0.8f);
            AudioManager::get().play(SoundType::PLAYER_HURT, 0.9f, 0.15f);
            if (gs.health <= 0) {
                gs.health = 0;
                gs.is_dead = true;
                gs.burn_timer = 0.0f;
                gs.burn_tick_timer = 0.0f;
                gs.lava_damage_timer = 0.0f;
                gs.death_reason = reason;
                drop_all_inventory();
                EnableCursor();
                chat.add_message(TextFormat("[Muerte] %s", reason.c_str()));
            }
        };

        auto get_attack_cooldown_duration = [](UI& ui_ref) -> float {
            if (ui_ref.selected_slot == 0) {
                ToolSlot* t = ui_ref.get_active_tool();
                if (t) {
                    if (t->type == TOOL_SWORD) return 1.0f / 1.6f;
                    if (t->type == TOOL_PICKAXE) return 1.0f / 1.2f;
                    if (t->type == TOOL_SHOVEL) return 1.0f;
                    if (t->type == TOOL_AXE) {
                        if (t->tier == TIER_WOOD || t->tier == TIER_STONE) return 1.0f / 0.85f;
                        if (t->tier == TIER_GOLD || t->tier == TIER_DIAMOND) return 1.0f;
                        return 1.0f / 0.9f;
                    }
                    if (t->type == TOOL_HAMMER) return 1.0f / 0.8f;
                    if (t->type == TOOL_BOW) return 1.0f / 1.6f;
                }
            }
            return 0.25f;
        };

        if (!menu.is_paused() && !gs.is_dead) {
            ToolSlot* cur_t = (ui.selected_slot == 0) ? ui.get_active_tool() : nullptr;
            int weapon_key = ui.selected_slot * 100 + (cur_t ? (static_cast<int>(cur_t->type) * 10 + static_cast<int>(cur_t->tier)) : -1);
            if (weapon_key != gs.last_weapon_key) {
                gs.last_weapon_key = weapon_key;
                gs.attack_cooldown_duration = get_attack_cooldown_duration(ui);
                gs.attack_cooldown_elapsed = 0.0f;
            }
            gs.attack_cooldown_elapsed = std::min(gs.attack_cooldown_duration, gs.attack_cooldown_elapsed + dt_frame);
            attack_charge = std::clamp(gs.attack_cooldown_elapsed / std::max(0.05f, gs.attack_cooldown_duration), 0.0f, 1.0f);
        }

        if (!ui.is_open && !chat.is_open && !menu.is_paused() && !gs.is_dead) {
            if (IsKeyPressed(Config::KEYS.jump)) {
                double now_t = GetTime();
                if (gs.creative_mode && !gs.spectator_mode && (now_t - gs.last_space_press_time) <= 0.28) {
                    gs.is_flying = !gs.is_flying;
                    gs.player_vel_y = 0.0f;
                    gs.fall_distance = 0.0f;
                    gs.is_crouching = false;
                    gs.jump_queued = false;
                    gs.last_space_press_time = -10.0;
                } else {
                    gs.last_space_press_time = now_t;
                    if (!gs.is_flying) gs.jump_queued = true;
                }
            }
            if (IsKeyPressed(Config::KEYS.drop_item)) {
                Vector3 forward_dir = Vector3Normalize(Vector3Subtract(camera.target, camera.position));
                Vector3 throw_pos = Vector3Add(camera.position, Vector3Scale(forward_dir, 0.6f));
                Vector3 throw_vel = Vector3Add(Vector3Scale(forward_dir, 5.0f), Vector3{ 0.0f, 2.0f, 0.0f });

                if (ui.selected_slot == 0) {
                    ToolSlot* tool = ui.get_active_tool();
                    if (tool && tool->durability_current > 0) {
                        item_drops.spawn_tool(throw_pos, tool->type, tool->tier, tool->durability_current, throw_vel, 0.8f);
                        if (!gs.creative_mode) ui.remove_active_tool();
                    }
                } else if (ui.selected_slot > 0 && ui.selected_slot < (int)ui.slots.size()) {
                    if (ui.slots[ui.selected_slot].count > 0 && ui.slots[ui.selected_slot].id != Config::AIR) {
                        if (ui.slots[ui.selected_slot].id == 253) {
                            int mid = ui.resolve_mob_spawn_id(ui.slots[ui.selected_slot]);
                            ui.consume_held_item();
                            if (mid >= 0) item_drops.spawn_mob_egg(throw_pos, mid, 1, throw_vel, 0.8f);
                        } else {
                            bool is_item = (ui.slots[ui.selected_slot].id == 254);
                            int actual_id = is_item ? ui.resolve_item_id(ui.slots[ui.selected_slot]) : (int)ui.slots[ui.selected_slot].id;
                            ui.consume_held_item();
                            if (actual_id >= 0) {
                                item_drops.spawn(throw_pos, (uint8_t)actual_id, is_item, 1, throw_vel, 0.8f);
                            }
                        }
                    }
                }
            }

            // Rotacion de camara libre por frame (con sensibilidad proporcional al zoom estilo OptiFine)
            Vector2 mouse_delta = GetMouseDelta();
            float zoom_sens_scale = std::clamp(gs.current_fov / std::max(30.0f, Config::FOV), 0.16f, 1.0f);
            float mouse_sensitivity = Config::MOUSE_SENSITIVITY * zoom_sens_scale;
            Vector3 rotation = { mouse_delta.x * mouse_sensitivity, mouse_delta.y * mouse_sensitivity, 0.0f };
            UpdateCameraPro(&camera, Vector3{ 0.0f, 0.0f, 0.0f }, rotation, 0.0f);
            g_viewmodel_state.sway_x = std::clamp(g_viewmodel_state.sway_x - mouse_delta.x * 0.00055f, -0.025f, 0.025f);
            g_viewmodel_state.sway_y = std::clamp(g_viewmodel_state.sway_y + mouse_delta.y * 0.00055f, -0.022f, 0.022f);

            Vector3 forward = Vector3Normalize(Vector3Subtract(camera.target, camera.position));
            Vector3 ray_origin = { camera.position.x, camera.position.y - gs.crouch_amount * Config::PLAYER_CROUCH_EYE_DROP, camera.position.z };
            bool raycast_plants = (ui.selected_slot == 0 || ui.slots[ui.selected_slot].count <= 0 || ui.slots[ui.selected_slot].id == 254);
            ray_hit_valid = VoxelRaycastSmooth(world, ray_origin, forward, 4.5f, hit, target_solid, target_empty, raycast_plants, &plant_aim);
            mob_aim = mob_system.raycast(ray_origin, forward, 4.2f);
            float block_dist = ray_hit_valid ? Vector3Distance(ray_origin, hit) : 999.0f;
            aiming_at_mob = mob_aim.hit && mob_aim.dist <= block_dist + 0.15f;
            if (aiming_at_mob) plant_aim.hit = false;

            // === PICK BLOCK / MOB (Clic Central en Creativo, estilo Minecraft) ===
            if (gs.creative_mode && IsMouseButtonPressed(MOUSE_MIDDLE_BUTTON)) {
                if (aiming_at_mob) {
                    const MobEntity* mp = mob_system.find_mob(mob_aim.mob_id);
                    if (mp) ui.give_or_select_mob_egg(mp->def_idx);
                } else if (plant_aim.hit) {
                    ui.give_or_select_block(plant_aim.plant_id);
                } else if (ray_hit_valid) {
                    int px = (int)std::round(target_solid.x);
                    int py = (int)std::round(target_solid.y);
                    int pz = (int)std::round(target_solid.z);
                    uint8_t pb = world.get_block(px, py, pz);
                    if (pb != Config::AIR && !Config::is_fluid_block(pb)) {
                        ui.give_or_select_block(pb);
                    }
                }
            }

            // === MARTILLO: alternar modo Aplanar / Densidad con R o Click Derecho ===
            if (ui.selected_slot == 0) {
                ToolSlot* ht = ui.get_active_tool();
                if (ht && ht->type == TOOL_HAMMER) {
                    bool toggle = IsKeyPressed(Config::KEYS.hammer_mode);
                    if (!toggle && IsMouseButtonPressed(MOUSE_RIGHT_BUTTON)) {
                        uint8_t lb = ray_hit_valid ? world.get_block((int)std::round(target_solid.x), (int)std::round(target_solid.y), (int)std::round(target_solid.z)) : (uint8_t)Config::AIR;
                        bool is_interactive = (lb == Config::CHEST || lb == Config::CRAFTING_TABLE ||
                                               lb == Config::FURNACE || lb == Config::DOOR_WOOD ||
                                               lb == Config::DOOR_BIRCH || lb == Config::FENCE_GATE_WOOD ||
                                               lb == Config::FENCE_GATE_BIRCH || lb == Config::BED);
                        toggle = !is_interactive;
                    }
                    if (toggle) {
                        ui.hammer_mode ^= 1;
                        gs.mining_progress = 0.0f;
                        gs.is_mining = false;
                        chat.add_message(ui.hammer_mode == 1 ? "[Martillo] Modo Densidad: suaviza y esculpe el terreno (malla azul)."
                                                             : "[Martillo] Modo Aplanar: nivela por bloques (malla dorada).");
                    }
                }
            }

            // === ARCO: mantener Clic Derecho para tensar, soltar para disparar flecha ===
            ToolSlot* bow_tool = (ui.selected_slot == 0) ? ui.get_active_tool() : nullptr;
            bool holding_bow = (bow_tool != nullptr && bow_tool->type == TOOL_BOW);
            if (holding_bow) {
                bool start_blocked_by_container = false;
                if (IsMouseButtonPressed(MOUSE_RIGHT_BUTTON) && ray_hit_valid) {
                    uint8_t lb = world.get_block((int)std::round(target_solid.x), (int)std::round(target_solid.y), (int)std::round(target_solid.z));
                    start_blocked_by_container = (lb == Config::CHEST || lb == Config::CRAFTING_TABLE ||
                                                  lb == Config::FURNACE || lb == Config::DOOR_WOOD ||
                                                  lb == Config::DOOR_BIRCH || lb == Config::FENCE_GATE_WOOD ||
                                                  lb == Config::FENCE_GATE_BIRCH || lb == Config::BED);
                }

                if (IsMouseButtonDown(MOUSE_RIGHT_BUTTON)) {
                    if (!gs.is_drawing_bow && !start_blocked_by_container) {
                        if (gs.creative_mode || ui.count_item(Config::ITEM_ARROW) > 0) {
                            gs.is_drawing_bow = true;
                            gs.bow_charge_time = 0.0f;
                            AudioManager::get().play(SoundType::BOW_DRAW, 0.52f, 0.08f, 1.0f);
                        } else if (IsMouseButtonPressed(MOUSE_RIGHT_BUTTON)) {
                            chat.add_message("[Arco] No tienes flechas en el inventario.");
                        }
                    }
                    if (gs.is_drawing_bow) {
                        gs.bow_charge_time = std::min(1.25f, gs.bow_charge_time + dt_frame);
                    }
                } else if (gs.is_drawing_bow) {
                    float pull = std::clamp(gs.bow_charge_time / 0.85f, 0.0f, 1.0f);
                    if (pull >= 0.14f && (gs.creative_mode || ui.remove_item(Config::ITEM_ARROW, 1))) {
                        Vector3 aim_right = Vector3Normalize(Vector3CrossProduct(forward, { 0.0f, 1.0f, 0.0f }));
                        Vector3 aim_up = Vector3CrossProduct(aim_right, forward);
                        Vector3 spawn_pos = Vector3Add(ray_origin, Vector3Add(Vector3Scale(forward, 0.42f),
                                                       Vector3Add(Vector3Scale(aim_right, 0.11f), Vector3Scale(aim_up, -0.05f))));
                        float arrow_spd = 12.0f + 26.0f * pull;
                        int dmg = 2 + static_cast<int>(std::round(pull * pull * 7.0f));
                        bool is_crit_shot = (pull >= 0.96f);
                        mob_system.spawn_arrow(spawn_pos, Vector3Scale(forward, arrow_spd), dmg, true, is_crit_shot, -1);

                        if (!gs.creative_mode) {
                            bow_tool->durability_current--;
                            if (bow_tool->durability_current <= 0) {
                                ui.remove_active_tool();
                            }
                        }
                        g_viewmodel_state.hit_recoil = 0.032f;
                        g_viewmodel_state.swing_timer = 0.01f;
                        AudioManager::get().play(SoundType::BOW_SHOOT, 0.88f, 0.08f, 0.96f + pull * 0.16f);
                    }
                    gs.is_drawing_bow = false;
                    gs.bow_charge_time = 0.0f;
                }
            } else {
                gs.is_drawing_bow = false;
                gs.bow_charge_time = 0.0f;
            }
            g_viewmodel_state.is_drawing_bow = gs.is_drawing_bow;
            g_viewmodel_state.bow_draw_progress = gs.is_drawing_bow ? std::clamp(gs.bow_charge_time / 0.85f, 0.0f, 1.0f) : 0.0f;

            // === CUBO DE AGUA: Click derecho recoge agua fuente o la vierte a cualquier altura ===
            if (IsMouseButtonPressed(MOUSE_RIGHT_BUTTON) && ui.selected_slot > 0 &&
                ui.selected_slot < (int)ui.slots.size() && ui.slots[ui.selected_slot].count > 0 &&
                ui.slots[ui.selected_slot].id == 254) {
                int held_item = ui.resolve_item_id(ui.slots[ui.selected_slot]);
                if (held_item >= 0 && Config::is_armor_item((uint8_t)held_item)) {
                    if (ui.equip_armor_from_slot(ui.slots[ui.selected_slot])) {
                        AudioManager::get().play(SoundType::UI_CLICK, 0.52f, 0.06f, 0.92f);
                    }
                    held_item = -1;
                }
                auto swap_held_bucket = [&](uint8_t new_item) {
                    if (gs.creative_mode) return;
                    InventorySlot& hs = ui.slots[ui.selected_slot];
                    if (hs.count == 1 && Config::ITEMS.count(new_item)) {
                        hs.name = Config::ITEMS.at(new_item).name; // Se transforma en el mismo slot
                    } else {
                        ui.consume_held_item();
                        ui.add_item(new_item, 1);
                    }
                };
                if (held_item == Config::ITEM_BUCKET_EMPTY) {
                    float max_d = ray_hit_valid ? Vector3Distance(camera.position, hit) : 4.5f;
                    bool scooped = false;
                    for (float t = 0.15f; t <= max_d + 0.1f && !scooped; t += 0.08f) {
                        Vector3 p = Vector3Add(camera.position, Vector3Scale(forward, t));
                        int wx = (int)std::round(p.x), wy = (int)std::round(p.y), wz = (int)std::round(p.z);
                        uint8_t fb = world.get_block(wx, wy, wz);
                        if (!Config::is_fluid_block(fb)) continue;
                        uint8_t wl = world.get_water_level(wx, wy, wz);
                        if (wl == 0) continue;
                        if (wl >= 8) {
                            world.set_block(wx, wy, wz, Config::AIR);
                            swap_held_bucket((fb == Config::LAVA) ? Config::ITEM_BUCKET_LAVA : Config::ITEM_BUCKET_WATER);
                            AudioManager::get().play(SoundType::STEP_WATER, 1.0f, 0.1f);
                            scooped = true;
                        } else {
                            chat.add_message("[Cubo] Apunta a fluido fuente (la corriente no se puede recoger).");
                            scooped = true;
                        }
                    }
                } else if ((held_item == Config::ITEM_BUCKET_WATER || held_item == Config::ITEM_BUCKET_LAVA) && ray_hit_valid) {
                    uint8_t look_b = world.get_block((int)std::round(target_solid.x), (int)std::round(target_solid.y), (int)std::round(target_solid.z));
                    bool is_interactive = (look_b == Config::CHEST || look_b == Config::CRAFTING_TABLE ||
                                           look_b == Config::FURNACE || look_b == Config::DOOR_WOOD ||
                                           look_b == Config::DOOR_BIRCH || look_b == Config::FENCE_GATE_WOOD ||
                                           look_b == Config::FENCE_GATE_BIRCH);
                    int px = (int)std::round(target_empty.x), py = (int)std::round(target_empty.y), pz = (int)std::round(target_empty.z);
                    if (!is_interactive && py >= 1 && py < Config::GRID_Y - 1) {
                        uint8_t tb = world.get_block(px, py, pz);
                        bool free_cell = (tb == Config::AIR || Config::is_fluid_block(tb) || tb == Config::TALL_GRASS || tb == Config::DEAD_BUSH) &&
                                         world.get_density(px, py, pz) < Config::ISO_SURFACE;
                        if (free_cell) {
                            uint8_t place_fluid = (held_item == Config::ITEM_BUCKET_LAVA) ? Config::LAVA : Config::WATER;
                            world.set_block(px, py, pz, place_fluid);
                            swap_held_bucket(Config::ITEM_BUCKET_EMPTY);
                            AudioManager::get().play(SoundType::STEP_WATER, 1.0f, 0.1f);
                        }
                    }
                }
            }
            bool attacked_mob = false;
            if (IsMouseButtonPressed(MOUSE_LEFT_BUTTON)) {
                if (aiming_at_mob) {
                    attacked_mob = true;
                    gs.mining_progress = 0.0f;
                    gs.is_mining = false;
                    g_viewmodel_state.swing_timer = 0.01f;

                    float charge = attack_charge;
                    gs.attack_cooldown_elapsed = 0.0f;
                    attack_charge = 0.0f;

                    int melee_dmg = 1;
                    ToolSlot* held_tool = (ui.selected_slot == 0) ? ui.get_active_tool() : nullptr;
                    if (held_tool) {
                        if (held_tool->type == TOOL_HOE || held_tool->type == TOOL_BOW) {
                            melee_dmg = 1;
                        } else if (held_tool->type == TOOL_SWORD) {
                            melee_dmg = (held_tool->tier == TIER_WOOD) ? 4 :
                                        (held_tool->tier == TIER_STONE) ? 5 :
                                        (held_tool->tier == TIER_IRON || held_tool->tier == TIER_SILVER) ? 6 :
                                        (held_tool->tier == TIER_DIAMOND) ? 7 : 4;
                        } else if (held_tool->type == TOOL_AXE || held_tool->type == TOOL_HAMMER) {
                            melee_dmg = (held_tool->tier == TIER_DIAMOND) ? 5 :
                                        (held_tool->tier == TIER_IRON || held_tool->tier == TIER_SILVER) ? 4 : 3;
                        } else {
                            melee_dmg = (held_tool->tier >= TIER_IRON && held_tool->tier != TIER_GOLD) ? 3 : 2;
                        }
                    }

                    float dmg_mul = 0.2f + charge * charge * 0.8f;
                    int final_dmg = std::max(1, static_cast<int>(std::round(static_cast<float>(melee_dmg) * dmg_mul)));
                    bool is_crit = (charge >= 0.9f && !gs.is_grounded && gs.player_vel_y < -0.5f && !gs.feet_in_water && !gs.in_lava);
                    float kb_strength = (charge >= 0.9f) ? (is_crit ? 9.5f : 7.0f) : (2.2f + 4.0f * charge);

                    Vector3 hit_pos = mob_aim.hit_point;
                    Color hit_color = Color{ 205, 55, 55, 255 };
                    if (mob_system.damage_mob(mob_aim.mob_id, final_dmg, forward, kb_strength, is_crit, item_drops, hit_pos, hit_color)) {
                        if (held_tool && !gs.creative_mode) {
                            held_tool->durability_current--;
                            if (held_tool->durability_current <= 0) ui.remove_active_tool();
                        }
                        gs.hitmarker_timer = 0.14f;
                        gs.hitmarker_crit = is_crit;
                        gs.cam_trauma = std::min(1.0f, gs.cam_trauma + (is_crit ? 0.34f : 0.14f));
                        g_cozy_system.spawn_hit_sparks(hit_pos, hit_color, is_crit);
                        if (is_crit) {
                            gs.hitstop_timer = 0.040f;
                            AudioManager::get().play(SoundType::HIT_STONE, 0.32f, 0.08f, 1.90f);
                        }
                        Color pcol = is_crit ? Color{ 255, 215, 70, 255 } : hit_color;
                        int cnt = is_crit ? 12 : 7;
                        for (int ci = 0; ci < cnt; ++ci) {
                            MiningChip chip;
                            chip.pos = hit_pos;
                            chip.prev_pos = hit_pos;
                            chip.vel = {
                                Config::rand_float(-2.2f, 2.2f),
                                Config::rand_float(1.6f, 4.0f),
                                Config::rand_float(-2.2f, 2.2f)
                            };
                            float bs = Config::rand_float(0.055f, 0.095f);
                            chip.scale = { bs, bs, bs };
                            chip.rot = Config::rand_float(0.0f, 360.0f);
                            chip.rot_speed = Config::rand_float(-240.0f, 240.0f);
                            chip.age = 0.0f;
                            chip.life = Config::rand_float(0.30f, 0.52f);
                            chip.col = pcol;
                            mining_chips.push_back(chip);
                        }
                    }
                } else if (!ray_hit_valid) {
                    gs.attack_cooldown_elapsed = 0.0f;
                    attack_charge = 0.0f;
                    g_viewmodel_state.swing_timer = 0.01f;
                }
            }
            bool harvested_plant = false;
            if (plant_aim.hit && !aiming_at_mob) {
                uint8_t live_plant = world.get_block(plant_aim.vx, plant_aim.vy, plant_aim.vz);
                if (live_plant == Config::AIR) live_plant = plant_aim.plant_id;
                bool is_mushroom = (live_plant == Config::RED_MUSHROOM || live_plant == Config::BROWN_MUSHROOM);
                bool is_wheat = Config::is_wheat_crop(live_plant) || Config::is_wheat_crop(plant_aim.plant_id);
                bool is_mature_wheat = (live_plant == Config::WHEAT_STAGE_3 || plant_aim.plant_id == Config::WHEAT_STAGE_3);
                bool can_left_break = (ui.selected_slot == 0) ||
                                      (is_wheat && ui.selected_slot > 0 && ui.selected_slot < (int)ui.slots.size() &&
                                       (ui.slots[ui.selected_slot].count <= 0 || ui.slots[ui.selected_slot].id == 254));
                bool left_break = (can_left_break && IsMouseButtonPressed(MOUSE_LEFT_BUTTON));
                bool right_pick = ((is_mushroom || is_mature_wheat) && IsMouseButtonPressed(MOUSE_RIGHT_BUTTON));
                if (left_break || right_pick) {
                    harvested_plant = true;
                    gs.mining_progress = 0.0f;
                    gs.is_mining = false;
                    g_viewmodel_state.swing_timer = 0.01f;
                    AudioManager::get().play_break_at(live_plant, plant_aim.base);
                    Vector3 p_center = { plant_aim.base.x, plant_aim.base.y + plant_aim.height * 0.45f, plant_aim.base.z };
                    spawn_mining_chips(p_center, live_plant, 12, 0.95f, true);
                    Vector3 p_drop = { plant_aim.base.x, plant_aim.base.y + 0.25f, plant_aim.base.z };
                    if (!gs.creative_mode) {
                        if (is_mature_wheat) {
                            item_drops.spawn(p_drop, Config::ITEM_WHEAT, true, 1,
                                             { Config::rand_float(-0.7f, 0.7f), 2.5f, Config::rand_float(-0.7f, 0.7f) }, 0.08f);
                            int extra_seeds = right_pick ? ((Config::rand_float(0.0f, 1.0f) < 0.65f) ? 1 : 2)
                                                         : (1 + (Config::rand_float(0.0f, 1.0f) < 0.5f ? 1 : 0) + (Config::rand_float(0.0f, 1.0f) < 0.25f ? 1 : 0));
                            item_drops.spawn(p_drop, Config::ITEM_WHEAT_SEEDS, true, extra_seeds,
                                             { Config::rand_float(-0.9f, 0.9f), 2.3f, Config::rand_float(-0.9f, 0.9f) }, 0.08f);
                        } else if (live_plant == Config::TALL_GRASS || live_plant == Config::FIREFLY_GRASS) {
                            if (Config::rand_float(0.0f, 1.0f) < 0.28f) {
                                item_drops.spawn(p_drop, Config::ITEM_WHEAT_SEEDS, true, 1,
                                                 { Config::rand_float(-0.8f, 0.8f), 2.4f, Config::rand_float(-0.8f, 0.8f) }, 0.08f);
                            }
                        } else if (Config::BLOCKS.count(live_plant)) {
                            const auto& pbt = Config::BLOCKS.at(live_plant);
                            if (pbt.drop_id != 255) {
                                item_drops.spawn(p_drop, pbt.drop_id, pbt.drop_is_item, 1,
                                                 { Config::rand_float(-0.8f, 0.8f), 2.4f, Config::rand_float(-0.8f, 0.8f) }, 0.08f);
                            }
                        }
                    }
                    if (is_mature_wheat && right_pick) {
                        world.set_block(plant_aim.vx, plant_aim.vy, plant_aim.vz, Config::WHEAT_STAGE_0, 0);
                    } else {
                        world.set_block(plant_aim.vx, plant_aim.vy, plant_aim.vz, Config::AIR, 0x80);
                    }
                    gs.cam_trauma = std::min(1.0f, gs.cam_trauma + 0.035f);
                    plant_aim.hit = false;
                    ray_hit_valid = false;
                }
            }

            bool rclick_interacted = false;

            // === GRANJA: alimentar/criar mobs pasivos con Trigo (clic derecho) ===
            if (aiming_at_mob && IsMouseButtonPressed(MOUSE_RIGHT_BUTTON) &&
                ui.selected_slot > 0 && ui.selected_slot < (int)ui.slots.size() &&
                ui.slots[ui.selected_slot].id == 254 && ui.slots[ui.selected_slot].count > 0 &&
                ui.resolve_item_id(ui.slots[ui.selected_slot]) == Config::ITEM_WHEAT) {
                Vector3 fx_pos{};
                if (mob_system.try_feed_mob(mob_aim.mob_id, fx_pos)) {
                    if (!gs.creative_mode) ui.consume_held_item();
                    g_cozy_system.spawn_hit_sparks(fx_pos, Color{ 250, 213, 96, 255 }, true);
                    AudioManager::get().play_at(SoundType::STEP_GRASS, fx_pos, 0.85f, 16.0f, 0.08f, 1.15f);
                    g_viewmodel_state.swing_timer = 0.01f;
                    rclick_interacted = true;
                }
            }

            // === GRANJA: Polvo de Hueso (acelerar trigo o hacer brotar pasto en 5x5) ===
            if (!rclick_interacted && !aiming_at_mob && IsMouseButtonPressed(MOUSE_RIGHT_BUTTON) &&
                ui.selected_slot > 0 && ui.selected_slot < (int)ui.slots.size() &&
                ui.slots[ui.selected_slot].id == 254 && ui.slots[ui.selected_slot].count > 0 &&
                ui.resolve_item_id(ui.slots[ui.selected_slot]) == Config::ITEM_BONE_MEAL) {
                bool found_wheat = false;
                int wx = 0, wy = 0, wz = 0;
                uint8_t wb = Config::AIR;
                if (plant_aim.hit) {
                    uint8_t lp = world.get_block(plant_aim.vx, plant_aim.vy, plant_aim.vz);
                    if (lp == Config::WHEAT_STAGE_0 || lp == Config::WHEAT_STAGE_1 || lp == Config::WHEAT_STAGE_2) {
                        found_wheat = true;
                        wx = plant_aim.vx; wy = plant_aim.vy; wz = plant_aim.vz; wb = lp;
                    }
                }
                if (!found_wheat && ray_hit_valid) {
                    int bx = (int)target_solid.x;
                    int by = (int)target_solid.y;
                    int bz = (int)target_solid.z;
                    if (Config::is_farmland(world.get_block(bx, by, bz)) && by + 1 < Config::GRID_Y) {
                        uint8_t ab = world.get_block(bx, by + 1, bz);
                        if (ab == Config::WHEAT_STAGE_0 || ab == Config::WHEAT_STAGE_1 || ab == Config::WHEAT_STAGE_2) {
                            found_wheat = true;
                            wx = bx; wy = by + 1; wz = bz; wb = ab;
                        }
                    }
                }
                if (found_wheat) {
                    int step = (Config::rand_float(0.0f, 1.0f) < 0.65f) ? 2 : 1;
                    uint8_t next_b = (uint8_t)std::min((int)Config::WHEAT_STAGE_3, (int)wb + step);
                    world.set_block(wx, wy, wz, next_b, 0);
                    if (!gs.creative_mode) ui.consume_held_item();
                    Vector3 fx_pos = { (float)wx, (float)wy + 0.45f, (float)wz };
                    g_cozy_system.spawn_hit_sparks(fx_pos, Color{ 92, 198, 74, 255 }, true);
                    AudioManager::get().play_at(SoundType::STEP_GRASS, fx_pos, 0.85f, 16.0f, 0.08f, 1.2f);
                    g_viewmodel_state.swing_timer = 0.01f;
                    rclick_interacted = true;
                    harvested_plant = true;
                } else if (ray_hit_valid) {
                    int bx = (int)target_solid.x;
                    int by = (int)target_solid.y;
                    int bz = (int)target_solid.z;
                    if (world.get_block(bx, by, bz) == Config::GRASS) {
                        struct Spot { int x, y, z; };
                        std::vector<Spot> spots;
                        for (int dx = -2; dx <= 2; ++dx) {
                            for (int dz = -2; dz <= 2; ++dz) {
                                for (int dy = 1; dy >= -1; --dy) {
                                    int gx = bx + dx, gy = by + dy, gz = bz + dz;
                                    if (gy < 1 || gy + 1 >= Config::GRID_Y) continue;
                                    if (world.get_block(gx, gy, gz) == Config::GRASS &&
                                        world.get_block(gx, gy + 1, gz) == Config::AIR &&
                                        world.get_density(gx, gy + 1, gz) < Config::ISO_SURFACE) {
                                        spots.push_back({ gx, gy + 1, gz });
                                        break;
                                    }
                                }
                            }
                        }
                        if (!spots.empty()) {
                            int target_n = 3 + (int)(Config::rand_float(0.0f, 3.99f));
                            int sprouted = 0;
                            while (sprouted < target_n && !spots.empty()) {
                                int idx = (int)(Config::rand_float(0.0f, (float)spots.size() - 0.01f));
                                Spot sp = spots[idx];
                                spots[idx] = spots.back();
                                spots.pop_back();
                                float r = Config::rand_float(0.0f, 1.0f);
                                uint8_t pb = Config::TALL_GRASS;
                                if (r < 0.07f) pb = Config::FIREFLY_GRASS;
                                else if (r < 0.11f) pb = Config::RED_MUSHROOM;
                                else if (r < 0.15f) pb = Config::BROWN_MUSHROOM;
                                world.set_block(sp.x, sp.y, sp.z, pb, 0);
                                g_cozy_system.spawn_hit_sparks({ (float)sp.x, (float)sp.y + 0.35f, (float)sp.z }, Color{ 92, 198, 74, 255 }, false);
                                ++sprouted;
                            }
                            if (sprouted > 0) {
                                if (!gs.creative_mode) ui.consume_held_item();
                                Vector3 fx_pos = { (float)bx, (float)by + 0.85f, (float)bz };
                                g_cozy_system.spawn_hit_sparks(fx_pos, Color{ 92, 198, 74, 255 }, true);
                                AudioManager::get().play_at(SoundType::STEP_GRASS, fx_pos, 0.85f, 16.0f, 0.08f, 1.15f);
                                g_viewmodel_state.swing_timer = 0.01f;
                                rclick_interacted = true;
                            }
                        }
                    }
                }
            }

            // === GRANJA: arar tierra/pasto con Azada (clic derecho) ===
            if (!rclick_interacted && ray_hit_valid && !aiming_at_mob && ui.selected_slot == 0 &&
                IsMouseButtonPressed(MOUSE_RIGHT_BUTTON)) {
                ToolSlot* hoe = ui.get_active_tool();
                if (hoe && hoe->type == Config::TOOL_HOE) {
                    int bx = (int)target_solid.x;
                    int by = (int)target_solid.y;
                    int bz = (int)target_solid.z;
                    uint8_t tb = world.get_block(bx, by, bz);
                    if (tb == Config::GRASS || tb == Config::DIRT) {
                        uint8_t above = (by + 1 < Config::GRID_Y) ? world.get_block(bx, by + 1, bz) : Config::AIR;
                        bool clear_above = (above == Config::AIR || above == Config::TALL_GRASS || above == Config::FIREFLY_GRASS);
                        if (clear_above && by + 1 < Config::GRID_Y &&
                            world.get_density(bx, by + 1, bz) < Config::ISO_SURFACE) {
                            if (above != Config::AIR) world.set_block(bx, by + 1, bz, Config::AIR, 0x80);
                            uint8_t farm_b = world.has_water_near_farmland(bx, by, bz) ? Config::FARMLAND_MOIST : Config::FARMLAND;
                            world.set_block(bx, by, bz, farm_b, 0);
                            AudioManager::get().play_place_at(Config::DIRT, { (float)bx + 0.5f, (float)by + 0.5f, (float)bz + 0.5f });
                            spawn_mining_chips({ (float)bx + 0.5f, (float)by + 1.0f, (float)bz + 0.5f }, Config::DIRT, 6, 0.85f);
                            g_viewmodel_state.swing_timer = 0.01f;
                            if (!gs.creative_mode) {
                                hoe->durability_current--;
                                if (hoe->durability_current <= 0) ui.remove_active_tool();
                            }
                            rclick_interacted = true;
                        }
                    }
                }
            }

            // === GRANJA: plantar Semillas de Trigo sobre Tierra Arada (clic izq o der) ===
            if (!rclick_interacted && ray_hit_valid && !aiming_at_mob &&
                ui.selected_slot > 0 && ui.selected_slot < (int)ui.slots.size() &&
                ui.slots[ui.selected_slot].id == 254 && ui.slots[ui.selected_slot].count > 0 &&
                ui.resolve_item_id(ui.slots[ui.selected_slot]) == Config::ITEM_WHEAT_SEEDS &&
                (IsMouseButtonPressed(MOUSE_LEFT_BUTTON) || IsMouseButtonPressed(MOUSE_RIGHT_BUTTON))) {
                int bx = (int)target_solid.x;
                int by = (int)target_solid.y;
                int bz = (int)target_solid.z;
                if (Config::is_farmland(world.get_block(bx, by, bz)) && by + 1 < Config::GRID_Y &&
                    world.get_block(bx, by + 1, bz) == Config::AIR &&
                    world.get_density(bx, by + 1, bz) < Config::ISO_SURFACE) {
                    world.set_block(bx, by + 1, bz, Config::WHEAT_STAGE_0, 0);
                    if (!gs.creative_mode) ui.consume_held_item();
                    AudioManager::get().play_place_at(Config::TALL_GRASS, { (float)bx + 0.5f, (float)by + 1.1f, (float)bz + 0.5f });
                    g_viewmodel_state.swing_timer = 0.01f;
                    rclick_interacted = true;
                }
            }
            constexpr float EAT_DURATION = 1.6f;

            // === HUEVO GENERADOR DE MOBS (slots 1-9, id == 253) funciona incluso apuntando al aire ===
            if (ui.selected_slot > 0 && ui.selected_slot < (int)ui.slots.size() &&
                ui.slots[ui.selected_slot].id == 253 && ui.slots[ui.selected_slot].count > 0 &&
                !attacked_mob && !harvested_plant && IsMouseButtonPressed(MOUSE_LEFT_BUTTON)) {
                int mid = ui.resolve_mob_spawn_id(ui.slots[ui.selected_slot]);
                if (mid >= 0) {
                    Vector3 spawn_pos = ray_hit_valid
                        ? Vector3{ hit.x, hit.y + 0.08f, hit.z }
                        : Vector3Add(ray_origin, Vector3Scale(forward, 3.5f));
                    mob_system.spawn_mob_idx(mid, spawn_pos, 0);
                    AudioManager::get().play_place_at(Config::GRASS, spawn_pos);
                    g_viewmodel_state.swing_timer = 0.01f;
                    ui.consume_held_item();
                }
            }

            if (ray_hit_valid && !harvested_plant) {
                // === SLOT 0: HERRAMIENTAS ===
                if (ui.selected_slot == 0) {
                    ToolSlot* cur_t = ui.get_active_tool();
                    bool is_hammer_flatten = (cur_t && cur_t->type == TOOL_HAMMER && ui.hammer_mode == 0);
                    if (!is_hammer_flatten) {
                        gs.hammer_flatten_locked = false;
                    } else if (!attacked_mob && !aiming_at_mob && IsMouseButtonPressed(MOUSE_LEFT_BUTTON)) {
                        gs.hammer_flatten_locked = true;
                        gs.hammer_flatten_y = (int)target_solid.y;
                    }

                    // Iniciar minado: en Creativo requiere un clic nuevo por bloque (evita romper de mas al mantener); en Supervivencia permite mantener click
                    bool start_mining_input = gs.creative_mode
                        ? IsMouseButtonPressed(MOUSE_LEFT_BUTTON)
                        : (IsMouseButtonDown(MOUSE_LEFT_BUTTON) && (IsMouseButtonPressed(MOUSE_LEFT_BUTTON) || gs.mining_cooldown <= 0));
                    if (!attacked_mob && !aiming_at_mob && !gs.is_mining && start_mining_input) {
                        int mb_x = (int)target_solid.x;
                        int mb_y = (is_hammer_flatten && gs.hammer_flatten_locked) ? gs.hammer_flatten_y : (int)target_solid.y;
                        int mb_z = (int)target_solid.z;
                        uint8_t target_block = world.get_block(mb_x, mb_y, mb_z);
                        if (is_hammer_flatten && (target_block == AIR || Config::is_fluid_block(target_block) || Config::is_plant_block(target_block))) {
                            // Permitir nivelar depresiones someras si hay terreno en la zona o debajo
                            if (mb_y > 1) {
                                uint8_t below_b = world.get_block(mb_x, mb_y - 1, mb_z);
                                if (below_b != AIR && BLOCKS.count(below_b) && BLOCKS.at(below_b).shape == SHAPE_TERRAIN) {
                                    target_block = below_b;
                                } else {
                                    HammerArea chk_a = get_hammer_area((int)cur_t->tier, hit, mb_x, mb_z);
                                    for (int dx = chk_a.min_dx; dx <= chk_a.max_dx && target_block == AIR; ++dx) {
                                        for (int dz = chk_a.min_dz; dz <= chk_a.max_dz && target_block == AIR; ++dz) {
                                            for (int dy = 1; dy <= chk_a.max_h; ++dy) {
                                                uint8_t ab = world.get_block(mb_x + dx, mb_y + dy, mb_z + dz);
                                                if (ab != AIR && !Config::is_fluid_block(ab) && BLOCKS.count(ab) && BLOCKS.at(ab).shape == SHAPE_TERRAIN) {
                                                    target_block = ab;
                                                    break;
                                                }
                                            }
                                        }
                                    }
                                }
                            }
                        }
                        if (target_block != AIR && !Config::is_fluid_block(target_block) && !Config::is_plant_block(target_block)) {
                            gs.mining_progress = 0.0f;
                            gs.mining_target = hit;
                            // Guardar coordenadas enteras del bloque para comparar
                            gs.mining_block.x = (float)mb_x;
                            gs.mining_block.y = (float)mb_y;
                            gs.mining_block.z = (float)mb_z;
                            gs.is_mining = true;
                            gs.mining_hit_timer = 0.0f;
                            AudioManager::get().play_hit_at(target_block, hit);
                            spawn_mining_chips(hit, target_block, 4, 0.85f);
                        }
                    }

                    // Cancelar minado si apunta a otro bloque (comparar coordenadas enteras)
                    if (gs.is_mining && !gs.creative_mode) {
                        int bx = (int)target_solid.x;
                        int by = (is_hammer_flatten && gs.hammer_flatten_locked) ? gs.hammer_flatten_y : (int)target_solid.y;
                        int bz = (int)target_solid.z;
                        if (bx != (int)gs.mining_block.x || by != (int)gs.mining_block.y || bz != (int)gs.mining_block.z) {
                            gs.mining_progress = 0.0f;
                            gs.is_mining = false;
                        } else {
                            gs.mining_target = hit;
                        }
                    }

                    // Reset al soltar click (en Creativo se completa el unico bloque clicado en el siguiente tick)
                    if (IsMouseButtonReleased(MOUSE_LEFT_BUTTON)) {
                        if (!gs.creative_mode) {
                            gs.mining_progress = 0.0f;
                            gs.is_mining = false;
                        }
                        gs.mining_cooldown = 0;
                        gs.hammer_flatten_locked = false;
                    }
                }
                // === SLOTS 1-9: COLOCAR BLOQUES O INTERACTUAR ===
                else if (ui.selected_slot != 0) {
                    gs.hammer_flatten_locked = false;
                    if (!attacked_mob && IsMouseButtonPressed(MOUSE_LEFT_BUTTON)) {
                        uint8_t held_id = ui.slots[ui.selected_slot].id;
                        if (ui.slots[ui.selected_slot].count > 0 && held_id != 254 && held_id != Config::AIR && Config::BLOCKS.find(held_id) != Config::BLOCKS.end()) {
                            uint8_t rot = 0;
                            if (std::abs(forward.z) >= std::abs(forward.x)) {
                                rot = (forward.z > 0.0f) ? 2 : 0; // Si el player mira al Sur (+Z), el bloque mira al Norte (2) hacia el player. Si mira al Norte (-Z), el bloque mira al Sur (0).
                            } else {
                                rot = (forward.x > 0.0f) ? 1 : 3; // Si el player mira al Este (+X), el bloque mira al Oeste (1) hacia el player. Si mira al Oeste (-X), el bloque mira al Este (3).
                            }
                            uint8_t held_shape = Config::BLOCKS.at(held_id).shape;
                            if (held_shape == Config::SHAPE_DOOR) {
                                if (target_empty.y + 1 < Config::GRID_Y && world.get_block(target_empty.x, target_empty.y + 1, target_empty.z) == Config::AIR) {
                                    world.set_block(target_empty.x, target_empty.y, target_empty.z, held_id, rot);
                                    world.set_block(target_empty.x, target_empty.y + 1, target_empty.z, held_id, rot | 8);
                                    AudioManager::get().play_place_at(held_id, { target_empty.x + 0.5f, target_empty.y + 0.5f, target_empty.z + 0.5f });
                                    g_cozy_system.spawn_place_burst({ target_empty.x + 0.5f, target_empty.y + 0.5f, target_empty.z + 0.5f }, block_chip_color(held_id));
                                    g_viewmodel_state.swing_timer = 0.01f;
                                    ui.consume_held_item();
                                } else {
                                    chat.add_message("[Puerta] Requiere 2 bloques de altura libre para colocarse.");
                                }
                            } else if (ui.slots[ui.selected_slot].id == Config::BED) {
                                int px = (int)std::round(target_empty.x);
                                int py = (int)std::round(target_empty.y);
                                int pz = (int)std::round(target_empty.z);
                                int hdx = 0, hdz = 0;
                                Config::bed_head_offset(rot, hdx, hdz);
                                int hx = px + hdx;
                                int hz = pz + hdz;
                                auto cell_free = [&](int cx, int cy, int cz) -> bool {
                                    if (cy < 1 || cy >= Config::GRID_Y - 1) return false;
                                    uint8_t cb = world.get_block(cx, cy, cz);
                                    return (cb == Config::AIR || Config::is_fluid_block(cb));
                                };
                                auto hits_player = [&](int cx, int cy, int cz) -> bool {
                                    float p_min_x = camera.position.x - 0.28f, p_max_x = camera.position.x + 0.28f;
                                    float p_min_z = camera.position.z - 0.28f, p_max_z = camera.position.z + 0.28f;
                                    float p_min_y = camera.position.y - Config::PLAYER_EYE_HEIGHT;
                                    float p_max_y = p_min_y + (gs.is_crouching ? Config::PLAYER_CROUCH_HEIGHT : Config::PLAYER_HEIGHT);
                                    return (p_max_x > cx - 0.5f && p_min_x < cx + 0.5f &&
                                            p_max_y > cy - 0.5f && p_min_y < cy + 0.0625f &&
                                            p_max_z > cz - 0.5f && p_min_z < cz + 0.5f);
                                };
                                if (cell_free(px, py, pz) && cell_free(hx, py, hz) &&
                                    !hits_player(px, py, pz) && !hits_player(hx, py, hz)) {
                                    world.set_block(px, py, pz, Config::BED, rot);
                                    world.set_block(hx, py, hz, Config::BED, rot | 8);
                                    Vector3 snd_p = { (float)px + hdx * 0.5f, (float)py - 0.1f, (float)pz + hdz * 0.5f };
                                    AudioManager::get().play_place_at(Config::BED, snd_p);
                                    g_cozy_system.spawn_place_burst(snd_p, block_chip_color(Config::BED));
                                    g_viewmodel_state.swing_timer = 0.01f;
                                    ui.consume_held_item();
                                } else {
                                    chat.add_message("[Cama] No hay espacio suficiente para colocar la cama doble.");
                                }
                            } else {
                                uint8_t place_id = ui.slots[ui.selected_slot].id;
                                uint8_t place_rot = rot;
                                bool can_place = true;
                                int px = (int)std::round(target_empty.x);
                                int py = (int)std::round(target_empty.y);
                                int pz = (int)std::round(target_empty.z);
                                if (Config::is_plant_block(place_id)) {
                                    uint8_t cur_at = world.get_block(px, py, pz);
                                    bool solid_below = (py > 0) && (world.get_density(px, py - 1, pz) >= Config::ISO_SURFACE);
                                    if (!solid_below && py > 0) {
                                        uint8_t bb = world.get_block(px, py - 1, pz);
                                        if (bb != Config::AIR && !Config::is_fluid_block(bb) && !Config::is_plant_block(bb) && bb != Config::TORCH) {
                                            solid_below = true;
                                        }
                                    }
                                    can_place = solid_below && (cur_at == Config::AIR);
                                    place_rot = 0;
                                }
                                if (can_place) {
                                    if (place_id == Config::LEAVES) {
                                        place_rot |= 0x10; // Persistente: hojas colocadas por el jugador no desaparecen
                                    }
                                    world.set_block(px, py, pz, place_id, place_rot);
                                    AudioManager::get().play_place_at(place_id, { px + 0.5f, py + 0.5f, pz + 0.5f });
                                    g_cozy_system.spawn_place_burst({ px + 0.5f, py + 0.5f, pz + 0.5f }, block_chip_color(place_id));
                                    g_viewmodel_state.swing_timer = 0.01f;
                                    ui.consume_held_item();
                                }
                            }
                        }
                    }
                }

                // Interaccion con objetos funcionales (Cofre, Horno, Mesa de Crafteo, Puerta, etc.) con Click Derecho
                if (IsMouseButtonPressed(MOUSE_RIGHT_BUTTON)) {
                    int bx = (int)target_solid.x;
                    int by = (int)target_solid.y;
                    int bz = (int)target_solid.z;
                    uint8_t look_b = world.get_block(bx, by, bz);
                    if (look_b == Config::AIR) {
                        bx = std::floor(hit.x);
                        by = std::floor(hit.y);
                        bz = std::floor(hit.z);
                        look_b = world.get_block(bx, by, bz);
                    }

                    bool interacted = false;
                    Vector3 bcenter = { (float)bx + 0.5f, (float)by + 0.5f, (float)bz + 0.5f };
                    if (look_b == Config::CHEST) {
                        interacted = true;
                        uint8_t chest_rot = world.get_rotation(bx, by, bz);
                        if ((chest_rot & Config::ROT_FLAG_UNLOOTED_CHEST) != 0) {
                            auto ckey = std::make_tuple(bx, by, bz);
                            StructureSystem::get().populate_chest_loot(bx, by, bz, Config::WORLD_SEED, ui.world_chests[ckey]);
                            world.set_block(bx, by, bz, Config::CHEST, chest_rot & static_cast<uint8_t>(~Config::ROT_FLAG_UNLOOTED_CHEST));
                        }
                        AudioManager::get().play_at(SoundType::CHEST_OPEN, bcenter, 0.85f, 16.0f);
                        ui.open_chest({ (float)bx, (float)by, (float)bz });
                    } else if (look_b == Config::CRAFTING_TABLE) {
                        interacted = true;
                        AudioManager::get().play_at(SoundType::STEP_WOOD, bcenter, 0.65f, 16.0f);
                        ui.open_crafting_table({ (float)bx, (float)by, (float)bz });
                    } else if (look_b == Config::FURNACE) {
                        interacted = true;
                        AudioManager::get().play_at(SoundType::STEP_STONE, bcenter, 0.65f, 16.0f);
                        ui.open_furnace({ (float)bx, (float)by, (float)bz });
                    } else if (look_b == Config::DOOR_WOOD || look_b == Config::DOOR_BIRCH) {
                        interacted = true;
                        uint8_t door_id = look_b;
                        uint8_t rot = world.get_rotation(bx, by, bz);
                        uint8_t new_rot = rot ^ 4; // Toggle open/close bit
                        world.set_block(bx, by, bz, door_id, new_rot);
                        bool is_opening = !(new_rot & 4);
                        if (is_opening) AudioManager::get().play_at(SoundType::DOOR_OPEN, bcenter, 0.85f, 18.0f);
                        else AudioManager::get().play_at(SoundType::DOOR_CLOSE, bcenter, 0.85f, 18.0f);

                        if (by + 1 < Config::GRID_Y && world.get_block(bx, by + 1, bz) == door_id) {
                            uint8_t top_rot = world.get_rotation(bx, by + 1, bz);
                            world.set_block(bx, by + 1, bz, door_id, (top_rot & ~4) | (new_rot & 4));
                        } else if (by > 0 && world.get_block(bx, by - 1, bz) == door_id) {
                            uint8_t bot_rot = world.get_rotation(bx, by - 1, bz);
                            world.set_block(bx, by - 1, bz, door_id, (bot_rot & ~4) | (new_rot & 4));
                        }
                    } else if (look_b == Config::FENCE_GATE_WOOD || look_b == Config::FENCE_GATE_BIRCH) {
                        interacted = true;
                        uint8_t gate_id = look_b;
                        uint8_t rot = world.get_rotation(bx, by, bz);
                        bool was_open = (rot & 4) != 0;
                        uint8_t facing = rot & 3;
                        if (!was_open) {
                            // Abrir hacia el lado opuesto al jugador (estilo Minecraft)
                            if ((facing & 1) == 0) {
                                facing = (camera.position.z > (float)bz) ? 0 : 2;
                            } else {
                                facing = (camera.position.x < (float)bx) ? 1 : 3;
                            }
                        }
                        uint8_t new_rot = facing | (was_open ? 0 : 4);
                        world.set_block(bx, by, bz, gate_id, new_rot);
                        if (!was_open) AudioManager::get().play_at(SoundType::DOOR_OPEN, bcenter, 0.80f, 18.0f);
                        else AudioManager::get().play_at(SoundType::DOOR_CLOSE, bcenter, 0.80f, 18.0f);
                    } else if (look_b == Config::BED) {
                        interacted = true;
                        float new_sx = (float)bx;
                        float new_sy = (float)by + 0.0625f;
                        float new_sz = (float)bz;
                        bool changed_spawn = (!gs.has_bed_spawn ||
                                              std::abs(gs.bed_spawn_x - new_sx) > 1.2f ||
                                              std::abs(gs.bed_spawn_y - new_sy) > 0.2f ||
                                              std::abs(gs.bed_spawn_z - new_sz) > 1.2f);
                        gs.has_bed_spawn = true;
                        gs.bed_spawn_x = new_sx;
                        gs.bed_spawn_y = new_sy;
                        gs.bed_spawn_z = new_sz;
                        if (changed_spawn) {
                            chat.add_message("[Cama] Punto de reaparicion establecido.");
                        }

                        bool can_sleep_time = (std::sin(gs.day_time) < 0.12f) || g_cozy_system.get_is_raining();
                        if (!can_sleep_time) {
                            chat.add_message("[Cama] Solo puedes dormir de noche o durante una tormenta.");
                        } else if (mob_system.has_nearby_hostile({ (float)bx, (float)by + 0.5f, (float)bz }, 8.0f)) {
                            chat.add_message("[Cama] No puedes dormir ahora, hay monstruos cerca.");
                        } else if (!gs.is_sleeping) {
                            gs.is_sleeping = true;
                            gs.sleep_timer = 0.0f;
                            gs.sleep_advanced_time = false;
                            AudioManager::get().play_at(SoundType::STEP_GRASS, { (float)bx, (float)by + 0.3f, (float)bz }, 0.65f, 12.0f, 0.05f, 0.78f);
                        }
                    }

                    rclick_interacted = interacted;
                }
            }
            if (!ray_hit_valid || aiming_at_mob || ui.selected_slot != 0 || IsMouseButtonReleased(MOUSE_LEFT_BUTTON)) {
                gs.mining_progress = 0.0f;
                gs.is_mining = false;
                if (IsMouseButtonReleased(MOUSE_LEFT_BUTTON) || ui.selected_slot != 0) {
                    gs.mining_cooldown = 0;
                }
            }

            // === COMER: mantener clic derecho; cada bocado tarda EAT_DURATION ===
            {
                bool holding_food = false;
                int heal_val = 0;
                if (ui.selected_slot > 0 && ui.selected_slot < (int)ui.slots.size() &&
                    ui.slots[ui.selected_slot].count > 0) {
                    heal_val = ui.get_slot_heal_amount(ui.slots[ui.selected_slot]);
                    holding_food = heal_val > 0;
                }
                bool want_eat = holding_food && gs.health < gs.max_health &&
                                !gs.spectator_mode && !gs.creative_mode && !gs.is_sleeping && !gs.is_drawing_bow &&
                                !rclick_interacted && IsMouseButtonDown(MOUSE_RIGHT_BUTTON);
                if (want_eat) {
                    if (!gs.is_eating || gs.eat_slot != ui.selected_slot) {
                        gs.is_eating = true;
                        gs.eat_timer = 0.0f;
                        gs.eat_slot = ui.selected_slot;
                    }
                    float prev_eat_timer = gs.eat_timer;
                    gs.eat_timer += dt_frame;
                    if ((int)(gs.eat_timer / 0.4f) != (int)(prev_eat_timer / 0.4f)) {
                        AudioManager::get().play(SoundType::PLAYER_EAT, 0.38f, 0.10f);
                    }
                    if (gs.eat_timer >= EAT_DURATION) {
                        gs.health = std::min(gs.max_health, gs.health + heal_val);
                        ui.consume_held_item();
                        gs.eat_timer = 0.0f;
                        gs.eat_slot = ui.selected_slot;
                    }
                } else {
                    gs.is_eating = false;
                    gs.eat_timer = 0.0f;
                    gs.eat_slot = -1;
                }
                g_viewmodel_state.is_eating = gs.is_eating;
                g_viewmodel_state.eat_progress = gs.is_eating
                    ? std::clamp(gs.eat_timer / EAT_DURATION, 0.0f, 1.0f) : 0.0f;
            }
        }

        if (!chat.is_open && !ui.is_open && !menu.is_paused()) {
            if (IsKeyPressed(Config::KEYS.chat)) {
                chat.toggle();
            } else if (IsKeyPressed(KEY_SLASH)) {
                chat.toggle();
                chat.current_input = "/";
            } else if (IsKeyDown(Config::KEYS.debug_overlay) && IsKeyPressed(KEY_G)) {
                gs.show_chunks = !gs.show_chunks;
                chat.add_message(gs.show_chunks ? "Límites de chunks visibles" : "Límites de chunks ocultos");
            } else if (IsKeyPressed(Config::KEYS.chunk_borders)) {
                gs.show_chunks = !gs.show_chunks;
                chat.add_message(gs.show_chunks ? "Límites de chunks visibles" : "Límites de chunks ocultos");
            } else if (IsKeyPressed(Config::KEYS.camera_mode)) {
                gs.camera_mode = (gs.camera_mode + 1) % 3;
            } else if (IsKeyPressed(Config::KEYS.debug_overlay)) {
                gs.show_debug_info = !gs.show_debug_info;
            }
        }

        chat.update();
        if (!chat.is_open) ui.update();
        if (ui.is_open || chat.is_open || menu.is_paused() || gs.is_dead) {
            gs.is_drawing_bow = false;
            gs.bow_charge_time = 0.0f;
            g_viewmodel_state.is_drawing_bow = false;
            g_viewmodel_state.bow_draw_progress = 0.0f;
            gs.is_eating = false;
            gs.eat_timer = 0.0f;
            gs.eat_slot = -1;
            g_viewmodel_state.is_eating = false;
            g_viewmodel_state.eat_progress = 0.0f;
        }

        CommandHandler::process(chat, gs.day_time, camera, gs.spectator_mode, gs.creative_mode, gs.is_flying, gs.player_vel_y, ui, gs.show_chunks, &mob_system, &g_cozy_system);
        if (Vector3DistanceSqr(camera.position, gs.curr_player_pos) > 1e-4f) {
            gs.prev_player_pos = camera.position;
            gs.curr_player_pos = camera.position;
        }
        world.update(camera.position);

        // ==================== 20 TPS FIXED TIMESTEP (Estilo Minecraft) ====================
        constexpr float TICK_TIME = 1.0f / 20.0f; // 0.05s por tick (20 TPS)
        if (gs.hitstop_timer > 0.0f) {
            gs.hitstop_timer = std::max(0.0f, gs.hitstop_timer - dt_frame);
        }
        float sim_dt = (gs.hitstop_timer > 0.0f) ? (dt_frame * 0.08f) : dt_frame;
        gs.tick_accumulator += sim_dt;

        if (gs.hitmarker_timer > 0.0f) gs.hitmarker_timer = std::max(0.0f, gs.hitmarker_timer - dt_frame);
        if (gs.cam_trauma > 0.0f) gs.cam_trauma = std::max(0.0f, gs.cam_trauma - dt_frame * 2.2f);
        gs.cam_damage_roll = Lerp(gs.cam_damage_roll, 0.0f, std::min(1.0f, 10.0f * dt_frame));
        gs.shake_phase += dt_frame * 48.0f;

        if (gs.is_sleeping && !menu.is_paused() && !gs.is_dead) {
            gs.sleep_timer += dt_frame;
            if (gs.sleep_timer >= 0.65f && !gs.sleep_advanced_time) {
                gs.sleep_advanced_time = true;
                gs.day_time = 0.28f;
                gs.day_count++;
                g_cozy_system.set_raining(false);
                gs.health = std::min(gs.max_health, gs.health + 4);
                chat.add_message("[Cama] Has dormido placidamente hasta el amanecer.");
            }
            if (gs.sleep_timer >= 1.35f) {
                gs.is_sleeping = false;
                gs.sleep_timer = 0.0f;
                gs.sleep_advanced_time = false;
            }
        }

        bool can_move_cam = (!menu.is_paused() && !ui.is_open && !chat.is_open && !gs.is_dead && !gs.is_sleeping);
        bool moving_horiz = can_move_cam && (IsKeyDown(Config::KEYS.move_forward) || IsKeyDown(Config::KEYS.move_left) || IsKeyDown(Config::KEYS.move_back) || IsKeyDown(Config::KEYS.move_right));
        bool sprinting_now = can_move_cam && !gs.spectator_mode && !gs.is_crouching && !IsKeyDown(Config::KEYS.crouch)
                          && IsKeyDown(Config::KEYS.sprint) && moving_horiz && !gs.head_in_water && !gs.head_in_lava
                          && (gs.creative_mode || (!gs.stamina_exhausted && gs.stamina > 0.0f))
                          && !gs.is_drawing_bow && !gs.is_eating;
        gs.is_zooming = can_move_cam && IsKeyDown(Config::KEYS.zoom);
        float base_fov = Config::FOV;
        float target_fov = base_fov;
        if (gs.is_zooming) {
            target_fov = std::clamp(base_fov * 0.28f, 16.0f, 30.0f);
        } else if (gs.is_drawing_bow) {
            float pull = std::clamp(gs.bow_charge_time / 0.85f, 0.0f, 1.0f);
            target_fov = std::max(45.0f, base_fov - 12.0f * (pull * pull));
        } else if (gs.head_in_lava) {
            target_fov = std::max(55.0f, base_fov - 5.0f);
        } else if (gs.head_in_water) {
            target_fov = std::max(55.0f, base_fov - 7.5f);
        } else if (sprinting_now) {
            target_fov = std::min(120.0f, base_fov + 6.5f);
        }
        float fov_lerp_spd = gs.is_zooming ? 15.0f : 11.0f;
        gs.current_fov = Lerp(gs.current_fov, target_fov, std::min(1.0f, fov_lerp_spd * dt_frame));

        if (!menu.is_paused()) {
            bool stamina_hud_active = !gs.spectator_mode && !gs.creative_mode && !gs.is_dead &&
                                      (gs.stamina < gs.max_stamina - 0.1f || gs.stamina_exhausted || sprinting_now);
            if (gs.spectator_mode || gs.creative_mode || gs.is_dead) {
                gs.stamina_full_hold = 0.0f;
                gs.stamina_hud_alpha = 0.0f;
            } else if (stamina_hud_active) {
                gs.stamina_full_hold = 1.35f;
                gs.stamina_hud_alpha = std::min(1.0f, gs.stamina_hud_alpha + dt_frame * 9.0f);
            } else if (gs.stamina_full_hold > 0.0f) {
                gs.stamina_full_hold = std::max(0.0f, gs.stamina_full_hold - dt_frame);
                gs.stamina_hud_alpha = std::min(1.0f, gs.stamina_hud_alpha + dt_frame * 9.0f);
            } else {
                gs.stamina_hud_alpha = std::max(0.0f, gs.stamina_hud_alpha - dt_frame * 2.5f);
            }
        }

        float strafe_dir = 0.0f;
        if (can_move_cam) {
            if (IsKeyDown(Config::KEYS.move_right)) strafe_dir += 1.0f;
            if (IsKeyDown(Config::KEYS.move_left)) strafe_dir -= 1.0f;
        }
        gs.cam_roll = Lerp(gs.cam_roll, strafe_dir * 1.25f, std::min(1.0f, 10.0f * dt_frame));

        if (menu.is_paused()) {
            gs.tick_accumulator = 0.0f;
            gs.jump_queued = false;
        }

        int ticks_this_frame = 0;
        while (gs.tick_accumulator >= TICK_TIME && ticks_this_frame < 5 && !menu.is_paused()) {
            gs.tick_accumulator -= TICK_TIME;
            ++ticks_this_frame;
            gs.total_ticks++;
            gs.prev_player_pos = gs.curr_player_pos;
            gs.prev_smooth_step_offset = gs.smooth_step_offset;
            gs.prev_body_yaw = gs.body_yaw;
            gs.prev_tp_walk_phase = gs.tp_walk_phase;
            gs.prev_tp_walk_amt = gs.tp_walk_amt;
            gs.prev_crouch_amount = gs.crouch_amount;

            if (gs.hurt_timer > 0.0f) gs.hurt_timer = std::max(0.0f, gs.hurt_timer - TICK_TIME);
            if (gs.hurt_flash_timer > 0.0f) gs.hurt_flash_timer = std::max(0.0f, gs.hurt_flash_timer - TICK_TIME);
            chat.tick(TICK_TIME);

            // Auto-guardado periódico cada 5 segundos (100 ticks)
            gs.autosave_timer += TICK_TIME;
            if (gs.autosave_timer >= 5.0f) {
                gs.autosave_timer = 0.0f;
                world.save_all();
                enqueue_containers_autosave(ui);
                enqueue_mobs_autosave(mob_system);
                enqueue_player_autosave(save_dir, camera, ui, gs.day_time, gs.health,
                                        gs.has_bed_spawn, gs.bed_spawn_x, gs.bed_spawn_y, gs.bed_spawn_z,
                                        gs.creative_mode, gs.is_flying, gs.day_count);
            }

            // Movimiento y físicas del jugador (2 sub-pasos deterministas de 25 ms por tick)
            bool tick_sprinted = false;
            float tick_horiz_speed = 0.0f;
            if (!ui.is_open && !chat.is_open && !gs.is_dead) {
                constexpr float SUB_DT = TICK_TIME * 0.5f;
                Vector3 tick_start_pos = camera.position;
                bool want_move_horiz = IsKeyDown(Config::KEYS.move_forward) || IsKeyDown(Config::KEYS.move_left) || IsKeyDown(Config::KEYS.move_back) || IsKeyDown(Config::KEYS.move_right);
                bool crouch_key_tick = IsKeyDown(Config::KEYS.crouch);
                bool can_sprint_tick = !gs.spectator_mode && !gs.is_sleeping && !gs.is_crouching && !crouch_key_tick
                                    && IsKeyDown(Config::KEYS.sprint) && want_move_horiz
                                    && !gs.head_in_water && !gs.head_in_lava
                                    && (gs.creative_mode || (!gs.stamina_exhausted && gs.stamina > 0.0f))
                                    && !gs.is_drawing_bow && !gs.is_eating;
                for (int sub = 0; sub < 2; ++sub) {
                    Vector3 old_pos = camera.position;
                    if (gs.spectator_mode) {
                        float spec_speed = (IsKeyDown(Config::KEYS.sprint) ? 40.0f : 15.0f) * SUB_DT;
                        Vector3 movement = { 0.0f, 0.0f, 0.0f };
                        if (IsKeyDown(Config::KEYS.move_forward)) movement.x += spec_speed;
                        if (IsKeyDown(Config::KEYS.move_back)) movement.x -= spec_speed;
                        if (IsKeyDown(Config::KEYS.move_right)) movement.y += spec_speed;
                        if (IsKeyDown(Config::KEYS.move_left)) movement.y -= spec_speed;
                        if (IsKeyDown(Config::KEYS.jump)) movement.z += spec_speed;
                        if (IsKeyDown(Config::KEYS.crouch)) movement.z -= spec_speed;
                        UpdateCameraPro(&camera, movement, Vector3{ 0.0f, 0.0f, 0.0f }, 0.0f);
                    } else if (gs.creative_mode && gs.is_flying) {
                        float fly_speed = (IsKeyDown(Config::KEYS.sprint) ? 19.5f : 10.8f) * SUB_DT;
                        Vector3 movement = { 0.0f, 0.0f, 0.0f };
                        if (IsKeyDown(Config::KEYS.move_forward)) movement.x += fly_speed;
                        if (IsKeyDown(Config::KEYS.move_back)) movement.x -= fly_speed;
                        if (IsKeyDown(Config::KEYS.move_right)) movement.y += fly_speed;
                        if (IsKeyDown(Config::KEYS.move_left)) movement.y -= fly_speed;
                        UpdateCameraPro(&camera, movement, Vector3{ 0.0f, 0.0f, 0.0f }, 0.0f);
                        float v_fly = 0.0f;
                        if (IsKeyDown(Config::KEYS.jump)) v_fly += 8.2f;
                        if (IsKeyDown(Config::KEYS.crouch)) v_fly -= 8.2f;
                        gs.player_vel_y = v_fly;
                    } else {
                        bool crouch_key = crouch_key_tick;
                        bool is_sprinting = can_sprint_tick;
                        float walk_speed = ((gs.is_crouching || crouch_key || gs.is_drawing_bow) ? 1.65f : (is_sprinting ? 8.5f : 4.5f)) * SUB_DT;
                        Vector3 movement = { 0.0f, 0.0f, 0.0f };
                        if (IsKeyDown(Config::KEYS.move_forward)) movement.x += walk_speed;
                        if (IsKeyDown(Config::KEYS.move_back)) movement.x -= walk_speed;
                        if (IsKeyDown(Config::KEYS.move_right)) movement.y += walk_speed;
                        if (IsKeyDown(Config::KEYS.move_left)) movement.y -= walk_speed;
                        UpdateCameraPro(&camera, movement, Vector3{ 0.0f, 0.0f, 0.0f }, 0.0f);
                    }

                    Vector3 post_update_pos = camera.position;
                    bool sub_jump = (sub == 0) ? gs.jump_queued : false;
                    gs.jump_queued = false;
                    PlayerPhysicsState pp_state;
                    pp_state.player_vel_y = gs.player_vel_y;
                    pp_state.is_grounded = gs.is_grounded;
                    pp_state.smooth_step_offset = gs.smooth_step_offset;
                    pp_state.spectator_mode = gs.spectator_mode;
                    pp_state.creative_mode = gs.creative_mode;
                    pp_state.is_flying = gs.is_flying;
                    pp_state.fall_distance = gs.fall_distance;
                    pp_state.is_crouching = gs.is_crouching;
                    bool crouch_in = !gs.spectator_mode && !(gs.creative_mode && gs.is_flying) && IsKeyDown(Config::KEYS.crouch);
                    UpdatePlayerPhysics(world, camera, pp_state, old_pos, post_update_pos, SUB_DT, sub_jump, IsKeyDown(Config::KEYS.jump), crouch_in);
                    gs.player_vel_y = pp_state.player_vel_y;
                    gs.is_grounded = pp_state.is_grounded;
                    gs.smooth_step_offset = pp_state.smooth_step_offset;
                    gs.fall_distance = pp_state.fall_distance;
                    gs.is_crouching = pp_state.is_crouching;
                    gs.is_flying = pp_state.is_flying;

                    if (pp_state.just_landed && !gs.spectator_mode) {
                        if (!gs.has_landed_initial) {
                            gs.has_landed_initial = true;
                        } else {
                            if (pp_state.landed_fall_distance > 1.2f) {
                                float impact = std::min(1.0f, (pp_state.landed_fall_distance - 1.2f) / 6.0f);
                                g_viewmodel_state.land_dip = std::max(g_viewmodel_state.land_dip, 0.025f + impact * 0.065f);
                                gs.cam_trauma = std::min(1.0f, gs.cam_trauma + impact * 0.32f);
                                float feet_y = camera.position.y - Config::PLAYER_EYE_HEIGHT;
                                g_cozy_system.spawn_land_dust({ camera.position.x, feet_y, camera.position.z }, pp_state.landed_fall_distance);
                                int lx = (int)std::floor(camera.position.x + 0.5f);
                                int lz = (int)std::floor(camera.position.z + 0.5f);
                                uint8_t land_b = world.get_block(lx, (int)std::floor(feet_y - 0.1f + 0.5f), lz);
                                Color dust_col = pp_state.feet_in_water ? Color{ 165, 215, 255, 255 } : block_chip_color(land_b == Config::AIR ? Config::DIRT : land_b);
                                int pcnt = 5 + static_cast<int>(impact * 6.0f);
                                for (int pi = 0; pi < pcnt; ++pi) {
                                    MiningChip chip;
                                    chip.pos = { camera.position.x + Config::rand_float(-0.25f, 0.25f), feet_y + 0.06f, camera.position.z + Config::rand_float(-0.25f, 0.25f) };
                                    chip.prev_pos = chip.pos;
                                    float ang = Config::rand_float(0.0f, 2.0f * PI);
                                    float spd = Config::rand_float(0.9f, 2.2f);
                                    chip.vel = { std::cos(ang) * spd, Config::rand_float(0.8f, 1.9f), std::sin(ang) * spd };
                                    float bs = Config::rand_float(0.05f, 0.09f);
                                    chip.scale = { bs, bs, bs };
                                    chip.rot = Config::rand_float(0.0f, 360.0f);
                                    chip.rot_speed = Config::rand_float(-180.0f, 180.0f);
                                    chip.age = 0.0f;
                                    chip.life = Config::rand_float(0.24f, 0.42f);
                                    chip.col = dust_col;
                                    mining_chips.push_back(chip);
                                }
                            }
                            if (pp_state.landed_fall_distance > 3.0f) {
                                int fall_dmg = (int)std::floor(pp_state.landed_fall_distance - 3.0f);
                                apply_damage(fall_dmg, "Caída desde gran altura");
                            }
                        }
                    }

                    gs.feet_in_water = pp_state.feet_in_water;
                    gs.body_in_water = pp_state.body_in_water;
                    gs.head_in_water = pp_state.head_in_water;
                    gs.in_lava = pp_state.in_lava;
                    gs.head_in_lava = pp_state.head_in_lava;
                }
                gs.curr_player_pos = camera.position;

                if (gs.spectator_mode) {
                    float feet_bottom = camera.position.y - Config::PLAYER_EYE_HEIGHT;
                    world.query_water_state(camera.position, feet_bottom, gs.feet_in_water, gs.body_in_water, gs.head_in_water);
                    world.query_lava_state(camera.position, feet_bottom, gs.in_lava, gs.head_in_lava);
                } else {
                    float dx = camera.position.x - tick_start_pos.x;
                    float dz = camera.position.z - tick_start_pos.z;
                    float horiz_dist = std::sqrt(dx * dx + dz * dz);
                    float horiz_speed = horiz_dist / TICK_TIME;
                    tick_horiz_speed = horiz_speed;
                    tick_sprinted = can_sprint_tick && (horiz_speed > 0.5f);

                    Vector3 fwd_tick = Vector3Normalize(Vector3Subtract(camera.target, camera.position));
                    float head_yaw = std::atan2(fwd_tick.x, fwd_tick.z) * RAD2DEG;
                    auto ang_diff = [](float target, float base) -> float {
                        float d = target - base;
                        while (d > 180.0f) d -= 360.0f;
                        while (d < -180.0f) d += 360.0f;
                        return d;
                    };
                    if (horiz_speed > 0.25f) {
                        float move_yaw = std::atan2(dx, dz) * RAD2DEG;
                        if (std::abs(ang_diff(move_yaw, head_yaw)) > 110.0f) {
                            move_yaw += 180.0f;
                        }
                        gs.body_yaw += ang_diff(move_yaw, gs.body_yaw) * std::min(1.0f, 10.0f * TICK_TIME);
                    }
                    float head_delta = ang_diff(head_yaw, gs.body_yaw);
                    if (head_delta > 50.0f) gs.body_yaw += (head_delta - 50.0f);
                    else if (head_delta < -50.0f) gs.body_yaw += (head_delta + 50.0f);
                    float sprint_t = std::clamp((horiz_speed - 4.5f) / 4.0f, 0.0f, 1.0f);
                    float stride_len = gs.feet_in_water ? 1.35f : (gs.is_crouching ? 0.95f : Lerp(1.42f, 1.90f, sprint_t));
                    float target_amt = gs.is_grounded ? std::clamp(horiz_speed / 4.3f, 0.0f, 1.0f) : 0.15f;
                    gs.tp_walk_amt = Lerp(gs.tp_walk_amt, target_amt, std::min(1.0f, 12.0f * TICK_TIME));
                    gs.crouch_amount = Lerp(gs.crouch_amount, gs.is_crouching ? 1.0f : 0.0f, std::min(1.0f, 16.0f * TICK_TIME));

                    int cam_x = (int)std::floor(camera.position.x + 0.5f);
                    int cam_z = (int)std::floor(camera.position.z + 0.5f);
                    float feet_bottom = camera.position.y - Config::PLAYER_EYE_HEIGHT;

                    uint8_t block_below = world.get_block(cam_x, (int)std::floor(feet_bottom - 0.1f + 0.5f), cam_z);
                    if (block_below == Config::AIR) {
                        block_below = world.get_block(cam_x, (int)std::floor(feet_bottom - 0.5f + 0.5f), cam_z);
                    }

                    if ((gs.is_grounded || gs.feet_in_water) && horiz_speed >= 0.35f) {
                        float prev_phase = gs.tp_walk_phase;
                        gs.tp_walk_phase += (horiz_speed * TICK_TIME) * (PI / stride_len);
                        int prev_step = (int)std::floor((prev_phase + PI * 0.5f) / PI);
                        int curr_step = (int)std::floor((gs.tp_walk_phase + PI * 0.5f) / PI);
                        if (curr_step > prev_step) {
                            AudioManager::get().play_step(block_below, gs.feet_in_water);
                        }
                    }

                    if (gs.creative_mode) {
                        gs.air_supply = gs.max_air;
                        gs.drown_damage_timer = 0.0f;
                        gs.burn_timer = 0.0f;
                        gs.burn_tick_timer = 0.0f;
                        gs.lava_damage_timer = 0.45f;
                    } else if (gs.head_in_water && !gs.is_dead) {
                        gs.air_supply -= TICK_TIME;
                        if (gs.air_supply <= 0.0f) {
                            gs.air_supply = 0.0f;
                            gs.drown_damage_timer += TICK_TIME;
                            if (gs.drown_damage_timer >= 1.0f) {
                                gs.drown_damage_timer = 0.0f;
                                apply_damage(2, "Ahogado");
                            }
                        }
                    } else {
                        gs.air_supply = gs.max_air;
                        gs.drown_damage_timer = 0.0f;
                    }

                    if (camera.position.y < -15.0f && !gs.is_dead) {
                        apply_damage(4, "Caido al vacio");
                    }

                    if (gs.creative_mode) {
                        // Sin dano por fuego/lava en Creativo
                    } else if (gs.in_lava && !gs.is_dead) {
                        gs.burn_timer = 3.0f;
                        gs.lava_damage_timer += TICK_TIME;
                        if (gs.lava_damage_timer >= 0.45f) {
                            gs.lava_damage_timer = 0.0f;
                            apply_damage(4, "Nadaste en lava");
                        }
                    } else {
                        gs.lava_damage_timer = 0.45f;
                    }

                    if (gs.creative_mode) {
                        gs.burn_timer = 0.0f;
                        gs.burn_tick_timer = 0.0f;
                    } else if (gs.feet_in_water || gs.body_in_water) {
                        gs.burn_timer = 0.0f;
                        gs.burn_tick_timer = 0.0f;
                    } else if (gs.burn_timer > 0.0f && !gs.is_dead) {
                        gs.burn_timer = std::max(0.0f, gs.burn_timer - TICK_TIME);
                        gs.burn_tick_timer += TICK_TIME;
                        if (gs.burn_tick_timer >= 1.0f) {
                            gs.burn_tick_timer = 0.0f;
                            apply_damage(1, "Quemado por lava");
                        }
                    } else {
                        gs.burn_tick_timer = 0.0f;
                    }
                }
            } else {
                gs.jump_queued = false;
            }

            if (gs.spectator_mode || gs.creative_mode) {
                gs.stamina = gs.max_stamina;
                gs.stamina_regen_delay = 0.0f;
                gs.stamina_exhausted = false;
            } else if (!gs.is_dead) {
                if (tick_sprinted) {
                    constexpr float STAMINA_DRAIN_PER_SEC = 20.0f;
                    gs.stamina = std::max(0.0f, gs.stamina - STAMINA_DRAIN_PER_SEC * TICK_TIME);
                    gs.stamina_regen_delay = 0.75f;
                    if (gs.stamina <= 0.0f) {
                        gs.stamina_exhausted = true;
                    }
                } else if (gs.stamina_regen_delay > 0.0f) {
                    gs.stamina_regen_delay = std::max(0.0f, gs.stamina_regen_delay - TICK_TIME);
                } else if (gs.stamina < gs.max_stamina) {
                    float regen_rate = gs.is_sleeping ? 50.0f : ((tick_horiz_speed < 0.25f) ? 28.0f : 18.0f);
                    gs.stamina = std::min(gs.max_stamina, gs.stamina + regen_rate * TICK_TIME);
                    if (gs.stamina_exhausted && gs.stamina >= 25.0f) {
                        gs.stamina_exhausted = false;
                    }
                }
            }

            if (!gs.spectator_mode) {
                gs.smooth_step_offset = Lerp(gs.smooth_step_offset, 0.0f, std::min(1.0f, 15.0f * TICK_TIME));
            } else {
                gs.smooth_step_offset = 0.0f;
            }

            // Bruma por bioma actualizada en ticks (cada 20 ticks = 1s)
            if ((gs.total_ticks % 20) == 1) {
                int seed_off = static_cast<int>(static_cast<uint32_t>(Config::WORLD_SEED) * 1000U);
                BiomeConfig bc = Biome::get_blended_biome(camera.position.x, camera.position.z, seed_off, 4);
                float tr = 1.0f, tg = 1.0f, tb = 1.0f;
                switch (bc.type) {
                    case BIOME_DESERT:    tr = 1.00f; tg = 0.90f; tb = 0.74f; break;
                    case BIOME_JUNGLE:    tr = 0.80f; tg = 0.96f; tb = 0.88f; break;
                    case BIOME_TAIGA:     tr = 0.84f; tg = 0.92f; tb = 1.00f; break;
                    case BIOME_MOUNTAINS: tr = 0.88f; tg = 0.94f; tb = 1.00f; break;
                    case BIOME_FOREST:    tr = 0.95f; tg = 1.00f; tb = 0.96f; break;
                    default: break;
                }
                gs.biome_haze_target[0] = tr;
                gs.biome_haze_target[1] = tg;
                gs.biome_haze_target[2] = tb;
            }
            {
                float k = std::min(1.0f, TICK_TIME * 0.8f);
                for (int c = 0; c < 3; ++c) {
                    gs.biome_haze[c] += (gs.biome_haze_target[c] - gs.biome_haze[c]) * k;
                }
            }

            // Partículas/astillas 3D actualizadas por tick
            for (size_t i = 0; i < mining_chips.size();) {
                auto& chip = mining_chips[i];
                chip.prev_pos = chip.pos;
                chip.age += TICK_TIME;
                if (chip.age >= chip.life) {
                    mining_chips.erase(mining_chips.begin() + i);
                    continue;
                }
                chip.vel.y -= 12.0f * TICK_TIME;
                chip.rot += chip.rot_speed * TICK_TIME;
                Vector3 next_pos = {
                    chip.pos.x + chip.vel.x * TICK_TIME,
                    chip.pos.y + chip.vel.y * TICK_TIME,
                    chip.pos.z + chip.vel.z * TICK_TIME
                };
                if (chip.vel.y < 0.0f) {
                    bool hit_floor = (world.sample_density_trilinear(next_pos.x, next_pos.y - chip.scale.y * 0.5f, next_pos.z) >= Config::ISO_SURFACE);
                    if (!hit_floor) {
                        int cbx = (int)std::floor(next_pos.x + 0.5f);
                        int cby = (int)std::floor(next_pos.y - chip.scale.y * 0.5f + 0.5f);
                        int cbz = (int)std::floor(next_pos.z + 0.5f);
                        uint8_t cb = world.get_block(cbx, cby, cbz);
                        if (cb != Config::AIR && !Config::is_fluid_block(cb) && !Config::is_plant_block(cb) && cb != Config::TORCH &&
                            Config::BLOCKS.count(cb) && Config::BLOCKS.at(cb).shape != Config::SHAPE_TERRAIN) {
                            hit_floor = true;
                        }
                    }
                    if (hit_floor) {
                        chip.vel.y = std::abs(chip.vel.y) * 0.42f;
                        chip.vel.x *= 0.72f;
                        chip.vel.z *= 0.72f;
                    } else {
                        chip.pos = next_pos;
                    }
                } else {
                    chip.pos = next_pos;
                }
                ++i;
            }
            for (size_t bi = 0; bi < break_bursts.size();) {
                break_bursts[bi].age += TICK_TIME;
                if (break_bursts[bi].age >= break_bursts[bi].life) {
                    break_bursts.erase(break_bursts.begin() + bi);
                } else {
                    ++bi;
                }
            }

            if (gs.mining_cooldown > 0) gs.mining_cooldown--;

            // 1. Progresión del ciclo día/noche en ticks (24000 ticks = 20 minutos de día completo)
            gs.day_time += (PI / 12000.0f);
            if (gs.day_time >= 2.0f * PI) {
                gs.day_time -= 2.0f * PI;
                gs.day_count++;
            }

            // 2. Físicas y recolección de Item Drops (si está muerto, no se magnetizan ni se recogen)
            Vector3 collect_pos = gs.is_dead ? Vector3{ -99999.0f, -99999.0f, -99999.0f } : camera.position;
            item_drops.update(TICK_TIME, world, collect_pos, ui);

            // 3. Procesamiento de hornos en tiempo real, mobs y peligro por contacto con cactus
            ui.tick_furnaces();
            std::vector<Vector3> death_poofs;
            auto on_arrow_hit_mob = [&](Vector3 hit_pt, Color hit_col, bool is_crit) {
                gs.hitmarker_timer = 0.14f;
                gs.hitmarker_crit = is_crit;
                g_cozy_system.spawn_hit_sparks(hit_pt, hit_col, is_crit);
                if (is_crit) {
                    AudioManager::get().play(SoundType::HIT_STONE, 0.30f, 0.08f, 1.90f);
                }
            };
            bool holding_wheat_item = (ui.selected_slot > 0 && ui.selected_slot < (int)ui.slots.size() &&
                                       ui.slots[ui.selected_slot].id == 254 && ui.slots[ui.selected_slot].count > 0 &&
                                       ui.resolve_item_id(ui.slots[ui.selected_slot]) == Config::ITEM_WHEAT);
            mob_system.update(TICK_TIME, world, camera.position, !gs.is_dead, gs.spectator_mode || gs.creative_mode, gs.day_time,
                              item_drops, apply_damage, &death_poofs, &ui, on_arrow_hit_mob, holding_wheat_item);
            for (const Vector3& poof : death_poofs) {
                for (int pi = 0; pi < 10; ++pi) {
                    MiningChip chip;
                    chip.pos = {
                        poof.x + Config::rand_float(-0.35f, 0.35f),
                        poof.y + Config::rand_float(-0.15f, 0.25f),
                        poof.z + Config::rand_float(-0.35f, 0.35f)
                    };
                    chip.prev_pos = chip.pos;
                    chip.vel = {
                        Config::rand_float(-0.75f, 0.75f),
                        Config::rand_float(0.9f, 1.8f),
                        Config::rand_float(-0.75f, 0.75f)
                    };
                    float bs = Config::rand_float(0.11f, 0.18f);
                    chip.scale = { bs, bs, bs };
                    chip.rot = Config::rand_float(0.0f, 360.0f);
                    chip.rot_speed = Config::rand_float(-120.0f, 120.0f);
                    chip.age = 0.0f;
                    chip.life = Config::rand_float(0.45f, 0.75f);
                    chip.col = Color{ 230, 232, 235, 255 };
                    mining_chips.push_back(chip);
                }
            }
            if (mining_chips.size() > 180) {
                mining_chips.erase(mining_chips.begin(), mining_chips.begin() + (mining_chips.size() - 180));
            }

            std::vector<Vector3> decayed_leaves;
            world.tick_leaf_decay(TICK_TIME, camera.position, item_drops, &decayed_leaves);
            world.tick_farming(TICK_TIME, camera.position, g_cozy_system.get_is_raining(), item_drops);
            if (!decayed_leaves.empty()) {
                Color lcol = block_chip_color(Config::LEAVES);
                for (const Vector3& lp : decayed_leaves) {
                    for (int li = 0; li < 3; ++li) {
                        MiningChip chip;
                        chip.pos = {
                            lp.x + Config::rand_float(-0.35f, 0.35f),
                            lp.y + Config::rand_float(-0.20f, 0.20f),
                            lp.z + Config::rand_float(-0.35f, 0.35f)
                        };
                        chip.prev_pos = chip.pos;
                        chip.vel = {
                            Config::rand_float(-0.55f, 0.55f),
                            Config::rand_float(-0.4f, 0.4f),
                            Config::rand_float(-0.55f, 0.55f)
                        };
                        float bs = Config::rand_float(0.06f, 0.10f);
                        chip.scale = { bs, bs * 0.45f, bs };
                        chip.rot = Config::rand_float(0.0f, 360.0f);
                        chip.rot_speed = Config::rand_float(-160.0f, 160.0f);
                        chip.age = 0.0f;
                        chip.life = Config::rand_float(0.45f, 0.85f);
                        chip.col = lcol;
                        mining_chips.push_back(chip);
                    }
                }
                if (mining_chips.size() > 180) {
                    mining_chips.erase(mining_chips.begin(), mining_chips.begin() + (mining_chips.size() - 180));
                }
            }

            if (!gs.spectator_mode && !gs.is_dead && gs.hurt_timer <= 0.0f) {
                float feet_y = camera.position.y - Config::PLAYER_EYE_HEIGHT;
                float head_y = camera.position.y + Config::PLAYER_HEAD_OFFSET;
                bool touched_cactus = false;
                for (int ix = (int)std::floor(camera.position.x - 0.34f + 0.5f); ix <= (int)std::floor(camera.position.x + 0.34f + 0.5f) && !touched_cactus; ++ix) {
                    for (int iz = (int)std::floor(camera.position.z - 0.34f + 0.5f); iz <= (int)std::floor(camera.position.z + 0.34f + 0.5f) && !touched_cactus; ++iz) {
                        for (int iy = (int)std::floor(feet_y + 0.05f + 0.5f); iy <= (int)std::floor(head_y + 0.5f); ++iy) {
                            if (world.get_block(ix, iy, iz) == Config::CACTUS) {
                                touched_cactus = true;
                                break;
                            }
                        }
                    }
                }
                if (touched_cactus) {
                    apply_damage(1, "Pinchado por un cactus");
                }
            }

            // 4. Daño de minado exacto por tick (fórmula y multiplicadores de Minecraft)
            if (gs.is_mining && (IsMouseButtonDown(MOUSE_LEFT_BUTTON) || gs.creative_mode) && ui.selected_slot == 0) {
                ToolSlot* tool = ui.get_active_tool();
                bool is_hammer_flat_tick = (tool && tool->type == TOOL_HAMMER && ui.hammer_mode == 0 && gs.hammer_flatten_locked);
                int mb_x = (int)gs.mining_block.x;
                int mb_y = (int)gs.mining_block.y;
                int mb_z = (int)gs.mining_block.z;
                uint8_t target_block = world.get_block(mb_x, mb_y, mb_z);
                if (is_hammer_flat_tick && (target_block == AIR || Config::is_fluid_block(target_block) || Config::is_plant_block(target_block))) {
                    target_block = (mb_y > 1) ? world.get_block(mb_x, mb_y - 1, mb_z) : Config::GRASS;
                    if (target_block == AIR || Config::is_fluid_block(target_block) || Config::is_plant_block(target_block)) {
                        target_block = Config::GRASS;
                    }
                }
                if (target_block != AIR && !Config::is_fluid_block(target_block)) {
                    gs.mining_hit_timer += TICK_TIME;
                    if (gs.mining_hit_timer >= 0.22f) {
                        gs.mining_hit_timer = 0.0f;
                        AudioManager::get().play_hit_at(target_block, gs.mining_target);
                        spawn_mining_chips(gs.mining_target, target_block, 5, 0.90f);
                    }

                    const BlockType& bt = BLOCKS.at(target_block);
                    bool can_break = gs.creative_mode || (bt.require_tier != 255);
                    bool can_harvest = !gs.creative_mode;
                    if (!gs.creative_mode && can_break && bt.require_tool != 255) {
                        if (!tool || (int)tool->type != (int)bt.require_tool) {
                            can_harvest = false;
                        } else {
                            // En Minecraft las herramientas de oro cosechan al nivel de madera (tier 0)
                            int eff_tier = (tool->tier == TIER_GOLD) ? 0 : (int)tool->tier;
                            if (eff_tier < (int)bt.require_tier) {
                                can_harvest = false;
                            }
                        }
                    }

                    if (can_break) {
                        float tool_speed = 1.0f;
                        if (tool && tool->type != TOOL_HOE) {
                            float tier_speed = (tool->tier == TIER_WOOD)    ? 2.0f :
                                               (tool->tier == TIER_STONE)   ? 4.0f :
                                               (tool->tier == TIER_IRON)    ? 6.0f :
                                               (tool->tier == TIER_SILVER)  ? 7.0f :
                                               (tool->tier == TIER_DIAMOND) ? 8.0f :
                                               (tool->tier == TIER_GOLD)    ? 12.0f : 1.0f;
                            for (const auto& td : Config::TOOLS) {
                                if (td.type == tool->type && td.tier == tool->tier) {
                                    tier_speed = td.mining_speed;
                                    break;
                                }
                            }

                            if (tool->type == TOOL_HAMMER) {
                                if (bt.ideal_tool == TOOL_PICKAXE || bt.ideal_tool == TOOL_SHOVEL) {
                                    tool_speed = tier_speed;
                                }
                            } else if (bt.ideal_tool != 255 && (int)tool->type == (int)bt.ideal_tool) {
                                tool_speed = tier_speed;
                            } else if (tool->type == TOOL_SWORD && (target_block == Config::LEAVES || target_block == Config::TALL_GRASS || target_block == Config::DEAD_BUSH)) {
                                tool_speed = tier_speed;
                            }
                        }

                        // Penalización de Minecraft bajo el agua (0.2x) y en el aire (0.2x)
                        if (gs.head_in_water) tool_speed *= 0.2f;
                        if (!gs.is_grounded && !gs.spectator_mode) tool_speed *= 0.2f;

                        float hardness = bt.hardness;
                        HammerArea hammer_area;
                        if (tool && tool->type == TOOL_HAMMER) {
                            hammer_area = get_hammer_area((int)tool->tier, hit, (int)gs.mining_block.x, (int)gs.mining_block.z);
                            hardness = world.get_hammer_mining_hardness((int)gs.mining_block.x, (int)gs.mining_block.y, (int)gs.mining_block.z, hammer_area, (int)tool->tier);
                        }

                        float damage_per_tick = 1.0f;
                        if (gs.creative_mode) {
                            damage_per_tick = 1.0f;
                        } else if (hardness > 0.0f) {
                            float divisor = can_harvest ? 30.0f : 100.0f;
                            damage_per_tick = (tool_speed / hardness) / divisor;
                        }

                        gs.mining_progress += damage_per_tick;

                        if (gs.mining_progress >= 1.0f) {
                            AudioManager::get().play_break_at(target_block, gs.mining_target);
                            Vector3 break_origin = gs.mining_target;
                            ItemDropManager* hammer_drops = gs.creative_mode ? nullptr : &item_drops;
                            if (tool && tool->type == TOOL_HAMMER) {
                                int broken = (ui.hammer_mode == 1)
                                    ? world.smooth_terrain_density((int)gs.mining_block.x, (int)gs.mining_block.y, (int)gs.mining_block.z, hammer_area, (int)tool->tier, hammer_drops)
                                    : world.flatten_terrain((int)gs.mining_block.x, (int)gs.mining_block.y, (int)gs.mining_block.z, hammer_area, (int)tool->tier, hammer_drops);
                                if (hardness > 0.0f && !gs.creative_mode) {
                                    int uses = std::max(1, broken);
                                    tool->durability_current -= uses;
                                    if (tool->durability_current <= 0) ui.remove_active_tool();
                                }
                            } else {
                                if (can_harvest && bt.drop_id != 255) {
                                    Vector3 drop_pos = { (float)gs.mining_block.x + 0.5f, (float)gs.mining_block.y + 0.5f, (float)gs.mining_block.z + 0.5f };
                                    Vector3 drop_vel = {
                                        Config::rand_float(-1.0f, 1.0f),
                                        Config::rand_float(2.5f, 3.0f),
                                        Config::rand_float(-1.0f, 1.0f)
                                    };
                                    item_drops.spawn(drop_pos, bt.drop_id, bt.drop_is_item, 1, drop_vel, 0.1f);
                                }
                                if (!gs.creative_mode && target_block == Config::LEAVES) {
                                    if (Config::rand_float(0.0f, 1.0f) < 0.25f) {
                                        Vector3 apple_pos = { (float)gs.mining_block.x + 0.5f, (float)gs.mining_block.y + 0.5f, (float)gs.mining_block.z + 0.5f };
                                        Vector3 apple_vel = { Config::rand_float(-0.6f, 0.6f), 2.5f, Config::rand_float(-0.6f, 0.6f) };
                                        item_drops.spawn(apple_pos, Config::ITEM_APPLE, true, 1, apple_vel, 0.1f);
                                    }
                                }
                                if (!gs.creative_mode && (target_block == Config::TALL_GRASS || target_block == Config::FIREFLY_GRASS)) {
                                    if (Config::rand_float(0.0f, 1.0f) < 0.28f) {
                                        Vector3 seed_pos = { (float)gs.mining_block.x + 0.5f, (float)gs.mining_block.y + 0.35f, (float)gs.mining_block.z + 0.5f };
                                        Vector3 seed_vel = { Config::rand_float(-0.6f, 0.6f), 2.4f, Config::rand_float(-0.6f, 0.6f) };
                                        item_drops.spawn(seed_pos, Config::ITEM_WHEAT_SEEDS, true, 1, seed_vel, 0.1f);
                                    }
                                }
                                if (target_block == Config::CHEST || target_block == Config::FURNACE) {
                                    int mx = (int)gs.mining_block.x;
                                    int my = (int)gs.mining_block.y;
                                    int mz = (int)gs.mining_block.z;
                                    auto ckey = std::make_tuple(mx, my, mz);
                                    if (ui.is_open && (int)ui.active_container_pos.x == mx && (int)ui.active_container_pos.y == my && (int)ui.active_container_pos.z == mz) {
                                        ui.close_ui();
                                    }
                                    Vector3 cdrop = { (float)mx + 0.5f, (float)my + 0.5f, (float)mz + 0.5f };
                                    auto drop_inv = [&](const InventorySlot& s) {
                                        if (s.count > 0 && s.id != Config::AIR) {
                                            bool is_item = (s.id == 254);
                                            int actual_id = is_item ? ui.resolve_item_id(s) : (int)s.id;
                                            if (actual_id >= 0) {
                                                Vector3 dv = { Config::rand_float(-1.4f, 1.4f), Config::rand_float(2.2f, 3.6f), Config::rand_float(-1.4f, 1.4f) };
                                                item_drops.spawn(cdrop, (uint8_t)actual_id, is_item, s.count, dv, 0.25f);
                                            }
                                        }
                                    };
                                    if (target_block == Config::CHEST) {
                                        uint8_t chest_rot = world.get_rotation(mx, my, mz);
                                        if ((chest_rot & Config::ROT_FLAG_UNLOOTED_CHEST) != 0) {
                                            StructureSystem::get().populate_chest_loot(mx, my, mz, Config::WORLD_SEED, ui.world_chests[ckey]);
                                        }
                                        auto it = ui.world_chests.find(ckey);
                                        if (it != ui.world_chests.end()) {
                                            for (const auto& cs : it->second.slots) {
                                                if (cs.is_tool) {
                                                    if (cs.tool.durability_current > 0) {
                                                        Vector3 dv = { Config::rand_float(-1.4f, 1.4f), Config::rand_float(2.2f, 3.6f), Config::rand_float(-1.4f, 1.4f) };
                                                        item_drops.spawn_tool(cdrop, cs.tool.type, cs.tool.tier, cs.tool.durability_current, dv, 0.25f);
                                                    }
                                                } else {
                                                    drop_inv(cs.item);
                                                }
                                            }
                                            ui.world_chests.erase(it);
                                        }
                                        DatabaseIO::get().enqueue([mx, my, mz]() {
                                            if (!db) return;
                                            sqlite3_stmt* stmt = nullptr;
                                            if (sqlite3_prepare_v2(db, "DELETE FROM chests WHERE x=? AND y=? AND z=?", -1, &stmt, 0) == SQLITE_OK) {
                                                sqlite3_bind_int(stmt, 1, mx); sqlite3_bind_int(stmt, 2, my); sqlite3_bind_int(stmt, 3, mz);
                                                sqlite3_step(stmt); sqlite3_finalize(stmt);
                                            }
                                        });
                                    } else {
                                        auto it = ui.world_furnaces.find(ckey);
                                        if (it != ui.world_furnaces.end()) {
                                            drop_inv(it->second.input);
                                            drop_inv(it->second.fuel);
                                            drop_inv(it->second.output);
                                            ui.world_furnaces.erase(it);
                                        }
                                        DatabaseIO::get().enqueue([mx, my, mz]() {
                                            if (!db) return;
                                            sqlite3_stmt* stmt = nullptr;
                                            if (sqlite3_prepare_v2(db, "DELETE FROM furnaces WHERE x=? AND y=? AND z=?", -1, &stmt, 0) == SQLITE_OK) {
                                                sqlite3_bind_int(stmt, 1, mx); sqlite3_bind_int(stmt, 2, my); sqlite3_bind_int(stmt, 3, mz);
                                                sqlite3_step(stmt); sqlite3_finalize(stmt);
                                            }
                                        });
                                    }
                                }
                                uint8_t target_rot_pre = world.get_rotation((int)gs.mining_block.x, (int)gs.mining_block.y, (int)gs.mining_block.z);
                                world.set_block((int)gs.mining_block.x, (int)gs.mining_block.y, (int)gs.mining_block.z, AIR);
                                int mx = (int)gs.mining_block.x;
                                int my = (int)gs.mining_block.y;
                                int mz = (int)gs.mining_block.z;
                                if (my + 1 < Config::GRID_Y) {
                                    uint8_t above_b = world.get_block(mx, my + 1, mz);
                                    if (Config::is_plant_block(above_b) && Config::BLOCKS.count(above_b)) {
                                        const auto& abt = Config::BLOCKS.at(above_b);
                                        if (!gs.creative_mode) {
                                            Vector3 pd = { (float)mx, (float)my + 0.75f, (float)mz };
                                            if (above_b == Config::WHEAT_STAGE_3) {
                                                item_drops.spawn(pd, Config::ITEM_WHEAT, true, 1,
                                                                 { Config::rand_float(-0.6f, 0.6f), 2.3f, Config::rand_float(-0.6f, 0.6f) }, 0.08f);
                                                int extra_seeds = (Config::rand_float(0.0f, 1.0f) < 0.65f) ? 2 : 1;
                                                item_drops.spawn(pd, Config::ITEM_WHEAT_SEEDS, true, extra_seeds,
                                                                 { Config::rand_float(-0.8f, 0.8f), 2.1f, Config::rand_float(-0.8f, 0.8f) }, 0.08f);
                                            } else if (above_b == Config::TALL_GRASS || above_b == Config::FIREFLY_GRASS) {
                                                if (Config::rand_float(0.0f, 1.0f) < 0.28f) {
                                                    item_drops.spawn(pd, Config::ITEM_WHEAT_SEEDS, true, 1,
                                                                     { Config::rand_float(-0.6f, 0.6f), 2.1f, Config::rand_float(-0.6f, 0.6f) }, 0.08f);
                                                }
                                            } else if (abt.drop_id != 255) {
                                                item_drops.spawn(pd, abt.drop_id, abt.drop_is_item, 1,
                                                                 { Config::rand_float(-0.6f, 0.6f), 2.1f, Config::rand_float(-0.6f, 0.6f) }, 0.08f);
                                            }
                                        }
                                        spawn_mining_chips({ (float)mx, (float)my + 0.85f, (float)mz }, above_b, 8, 0.85f, true);
                                        world.set_block(mx, my + 1, mz, Config::AIR, 0x80);
                                    }
                                }
                                if (bt.shape == Config::SHAPE_DOOR) {
                                    if (my + 1 < Config::GRID_Y && world.get_block(mx, my + 1, mz) == target_block) {
                                        world.set_block(mx, my + 1, mz, AIR);
                                    } else if (my > 0 && world.get_block(mx, my - 1, mz) == target_block) {
                                        world.set_block(mx, my - 1, mz, AIR);
                                    }
                                } else if (target_block == Config::BED) {
                                    int hdx = 0, hdz = 0;
                                    Config::bed_head_offset(target_rot_pre & 3, hdx, hdz);
                                    int px2 = (target_rot_pre & 8) ? (mx - hdx) : (mx + hdx);
                                    int pz2 = (target_rot_pre & 8) ? (mz - hdz) : (mz + hdz);
                                    if (world.get_block(px2, my, pz2) == Config::BED) {
                                        world.set_block(px2, my, pz2, AIR);
                                    }
                                    if (gs.has_bed_spawn) {
                                        int bsx = (int)std::round(gs.bed_spawn_x);
                                        int bsy = (int)std::round(gs.bed_spawn_y - 0.0625f);
                                        int bsz = (int)std::round(gs.bed_spawn_z);
                                        if (bsy == my && ((bsx == mx && bsz == mz) || (bsx == px2 && bsz == pz2))) {
                                            gs.has_bed_spawn = false;
                                        }
                                    }
                                }
                                if (tool && hardness > 0.0f && !gs.creative_mode) {
                                    tool->durability_current--;
                                    if (tool->durability_current <= 0) ui.remove_active_tool();
                                }
                            }
                            Vector3 burst_center = Vector3Lerp({ gs.mining_block.x, gs.mining_block.y, gs.mining_block.z }, break_origin, 0.35f);
                            spawn_mining_chips(burst_center, target_block, 24, 1.35f, true);
                            if (hardness >= 1.0f && !gs.creative_mode) gs.hitstop_timer = std::max(gs.hitstop_timer, 0.018f);
                            gs.cam_trauma = std::min(1.0f, gs.cam_trauma + (gs.creative_mode ? 0.04f : (hardness > 0.5f ? 0.14f : 0.06f)));
                            g_viewmodel_state.hit_recoil = std::max(g_viewmodel_state.hit_recoil, 0.035f);
                            gs.mining_progress = 0.0f;
                            gs.is_mining = false;
                            gs.mining_cooldown = gs.creative_mode ? 4 : ((hardness <= 0.0f) ? 1 : 5);
                        }
                    } else {
                        gs.mining_progress = 0.0f;
                        gs.is_mining = false;
                    }
                } else {
                    gs.mining_progress = 0.0f;
                    gs.is_mining = false;
                }
            }
        }

        float partial_ticks = menu.is_paused() ? 1.0f : std::clamp(gs.tick_accumulator / TICK_TIME, 0.0f, 1.0f);
        Vector3 cam_forward = Vector3Normalize(Vector3Subtract(camera.target, camera.position));
        Vector3 render_pos = Vector3Lerp(gs.prev_player_pos, gs.curr_player_pos, partial_ticks);
        float render_step = Lerp(gs.prev_smooth_step_offset, gs.smooth_step_offset, partial_ticks);
        float render_crouch = Lerp(gs.prev_crouch_amount, gs.crouch_amount, partial_ticks);
        float eye_drop = render_crouch * Config::PLAYER_CROUCH_EYE_DROP;
        camera.position = { render_pos.x, render_pos.y + render_step - eye_drop, render_pos.z };
        camera.target = Vector3Add(camera.position, cam_forward);
        AudioManager::get().set_listener(camera.position, cam_forward, camera.up);

        Camera3D render_cam = camera;
        render_cam.fovy = gs.current_fov;
        float render_walk_phase = Lerp(gs.prev_tp_walk_phase, gs.tp_walk_phase, partial_ticks);
        float render_walk_amt = Lerp(gs.prev_tp_walk_amt, gs.tp_walk_amt, partial_ticks);
        float zoom_bob_damp = std::clamp(gs.current_fov / std::max(30.0f, Config::FOV), 0.20f, 1.0f);
        if (Config::VIEW_BOBBING && gs.camera_mode == 0 && gs.is_grounded && !gs.spectator_mode && !menu.is_paused()) {
            if (render_walk_amt > 0.01f) {
                float bob_scale = (1.0f - 0.45f * render_crouch) * zoom_bob_damp;
                float bob_y = -std::abs(std::sin(render_walk_phase)) * 0.032f * render_walk_amt * bob_scale;
                float bob_x = std::cos(render_walk_phase) * 0.013f * render_walk_amt * bob_scale;
                Vector3 right_h = Vector3Normalize(Vector3CrossProduct({ cam_forward.x, 0.0f, cam_forward.z }, { 0.0f, 1.0f, 0.0f }));
                render_cam.position = Vector3Add(render_cam.position, Vector3Scale(right_h, bob_x));
                render_cam.target = Vector3Add(render_cam.target, Vector3Scale(right_h, bob_x * 0.65f));
                render_cam.position.y += bob_y;
                render_cam.target.y += bob_y * 0.85f;
            }
        }
        float total_roll_deg = gs.cam_roll + gs.cam_damage_roll;
        float shake_mag = gs.cam_trauma * gs.cam_trauma;
        if (shake_mag > 0.0005f) {
            float sx = std::sin(gs.shake_phase * 1.13f) * shake_mag * 0.045f;
            float sy = std::cos(gs.shake_phase * 1.47f) * shake_mag * 0.045f;
            Vector3 right_v = Vector3Normalize(Vector3CrossProduct(cam_forward, { 0.0f, 1.0f, 0.0f }));
            Vector3 up_v = Vector3CrossProduct(right_v, cam_forward);
            render_cam.position = Vector3Add(render_cam.position, Vector3Add(Vector3Scale(right_v, sx * 0.6f), Vector3Scale(up_v, sy * 0.6f)));
            render_cam.target = Vector3Add(render_cam.target, Vector3Add(Vector3Scale(right_v, sx), Vector3Scale(up_v, sy)));
            total_roll_deg += std::sin(gs.shake_phase * 1.79f) * shake_mag * 2.4f;
        }
        if (std::abs(total_roll_deg) > 0.01f) {
            render_cam.up = Vector3RotateByAxisAngle({ 0.0f, 1.0f, 0.0f }, cam_forward, total_roll_deg * DEG2RAD);
        }

        if (gs.camera_mode != 0 && !gs.spectator_mode) {
            Vector3 eye_pos = camera.position;
            Vector3 orbit_dir = (gs.camera_mode == 1) ? Vector3Scale(cam_forward, -1.0f) : cam_forward;
            Vector3 right_cam = Vector3Normalize(Vector3CrossProduct(cam_forward, { 0.0f, 1.0f, 0.0f }));
            float max_dist = 4.0f;
            float min_hit_dist = max_dist + 0.35f;
            for (int probe = -1; probe <= 1; ++probe) {
                Vector3 p_orig = Vector3Add(eye_pos, Vector3Scale(right_cam, static_cast<float>(probe) * 0.14f));
                Vector3 r_hit, r_sol, r_emp;
                if (VoxelRaycastSmooth(world, p_orig, orbit_dir, max_dist + 0.35f, r_hit, r_sol, r_emp, false, nullptr)) {
                    float d = Vector3Distance(p_orig, r_hit);
                    if (d < min_hit_dist) min_hit_dist = d;
                }
            }
            float cam_dist = std::clamp(min_hit_dist - 0.32f, 0.28f, max_dist);
            render_cam.position = Vector3Add(eye_pos, Vector3Scale(orbit_dir, cam_dist));
            if (gs.camera_mode == 1) {
                render_cam.target = Vector3Add(render_cam.position, cam_forward);
            } else {
                render_cam.target = { eye_pos.x, eye_pos.y - 0.18f, eye_pos.z };
            }
        }

        bool cam_head_in_water = gs.head_in_water;
        bool cam_head_in_lava = gs.head_in_lava;
        if (gs.camera_mode != 0 && !gs.spectator_mode) {
            bool dummy_f = false, dummy_b = false;
            world.query_water_state(render_cam.position, render_cam.position.y - 0.15f, dummy_f, dummy_b, cam_head_in_water);
            world.query_lava_state(render_cam.position, render_cam.position.y - 0.15f, dummy_f, cam_head_in_lava);
        }

        float shaderTime = GetTime();
        SetShaderValue(world.mat_solid.shader, timeLocSolid, &shaderTime, SHADER_UNIFORM_FLOAT);
        SetShaderValue(world.mat_solid.shader, camPosLocSolid, &render_cam.position, SHADER_UNIFORM_VEC3);
        SetShaderValue(world.mat_plants.shader, timeLocPlants, &shaderTime, SHADER_UNIFORM_FLOAT);
        SetShaderValue(world.mat_plants.shader, camPosLocPlants, &render_cam.position, SHADER_UNIFORM_VEC3);
        int pixel_art_mode_u = (Config::PIXEL_ART_ENABLED && !pixel_art_init_failed) ? 1 : 0;
        if (pixelArtModeLocSolid >= 0) SetShaderValue(world.mat_solid.shader, pixelArtModeLocSolid, &pixel_art_mode_u, SHADER_UNIFORM_INT);
        if (pixelArtModeLocPlants >= 0) SetShaderValue(world.mat_plants.shader, pixelArtModeLocPlants, &pixel_art_mode_u, SHADER_UNIFORM_INT);
        if (pixelArtModeLocWater >= 0) SetShaderValue(world.mat_water.shader, pixelArtModeLocWater, &pixel_art_mode_u, SHADER_UNIFORM_INT);
        SetShaderValue(world.mat_water.shader, timeLocWater, &shaderTime, SHADER_UNIFORM_FLOAT);
        SetShaderValue(world.mat_water.shader, camPosLocWater, &render_cam.position, SHADER_UNIFORM_VEC3);
        SetShaderValue(world.mat_water_depth.shader, timeLocWaterDepth, &shaderTime, SHADER_UNIFORM_FLOAT);

        float sun_y = std::sin(gs.day_time);
        // Alinear la claridad del terreno con la del cielo
        float dayFactor = std::clamp(sun_y * 2.0f + 0.2f, 0.0f, 1.0f);
        float light_intensity = std::max(0.05f, dayFactor);

        g_cozy_system.update(dt_frame, world, ui, camera.position, dayFactor, menu.is_paused());
        float rain_k = g_cozy_system.get_rain_intensity();
        AudioManager::get().update_rain_ambient(dt_frame, menu.is_paused() ? 0.0f : rain_k, g_cozy_system.get_rain_shelter());
        if (rain_k > 0.001f) {
            light_intensity = std::max(0.05f, light_intensity * (1.0f - rain_k * 0.34f));
        }

        // Color dinámico de niebla que coincide exactamente con el cielo diurno y nocturno (y atmósfera nublada en lluvia)
        float fogColorVec[3] = {
            (1.0f - dayFactor) * 0.01f + dayFactor * (135.0f / 255.0f),
            (1.0f - dayFactor) * 0.02f + dayFactor * (206.0f / 255.0f),
            (1.0f - dayFactor) * 0.05f + dayFactor * (235.0f / 255.0f)
        };
        if (rain_k > 0.001f) {
            float r_fog[3] = { 0.32f * dayFactor + 0.02f, 0.38f * dayFactor + 0.03f, 0.46f * dayFactor + 0.05f };
            float r_blend = rain_k * 0.85f;
            for (int c = 0; c < 3; ++c) {
                fogColorVec[c] = fogColorVec[c] * (1.0f - r_blend) + r_fog[c] * r_blend;
            }
        }
        for (int c = 0; c < 3; ++c) {
            fogColorVec[c] *= gs.biome_haze[c];
        }
        float fog_start = Config::get_fog_start();
        float fog_end = Config::get_fog_end();
        if (cam_head_in_lava) {
            fogColorVec[0] = 0.78f;
            fogColorVec[1] = 0.18f;
            fogColorVec[2] = 0.02f;
            fog_start = 0.5f;
            fog_end = 7.0f;
        } else if (cam_head_in_water) {
            float uw_r = 0.03f + dayFactor * 0.05f;
            float uw_g = 0.14f + dayFactor * 0.24f;
            float uw_b = 0.26f + dayFactor * 0.44f;
            fogColorVec[0] = fogColorVec[0] * 0.15f + uw_r * 0.85f;
            fogColorVec[1] = fogColorVec[1] * 0.15f + uw_g * 0.85f;
            fogColorVec[2] = fogColorVec[2] * 0.15f + uw_b * 0.85f;
            fog_start = 2.0f;
            fog_end = 24.0f;
        } else if (rain_k > 0.001f) {
            fog_start *= (1.0f - rain_k * 0.58f);
            fog_end   *= (1.0f - rain_k * 0.50f);
        }
        Color sky_color = {
            (unsigned char)(fogColorVec[0] * 255.0f),
            (unsigned char)(fogColorVec[1] * 255.0f),
            (unsigned char)(fogColorVec[2] * 255.0f),
            255
        };
        int sw_rt = GetScreenWidth();
        int sh_rt = GetScreenHeight();
        ensure_scene_rt(sw_rt, sh_rt);
        bool use_post = (Config::POSTPROCESS_ENABLED && scene_rt.id != 0 && scene_rt.depth.id != 0 && postProcessShader.id != 0 && sw_rt > 0 && sh_rt > 0);

        // Pass dynamic fog color to shaders
        SetShaderValue(world.mat_solid.shader, fogLocSolid, fogColorVec, SHADER_UNIFORM_VEC3);
        SetShaderValue(world.mat_plants.shader, fogLocPlants, fogColorVec, SHADER_UNIFORM_VEC3);
        SetShaderValue(world.mat_water.shader, fogLocWater, fogColorVec, SHADER_UNIFORM_VEC3);

        SetShaderValue(world.mat_solid.shader, fogStartLocSolid, &fog_start, SHADER_UNIFORM_FLOAT);
        SetShaderValue(world.mat_solid.shader, fogEndLocSolid, &fog_end, SHADER_UNIFORM_FLOAT);
        SetShaderValue(world.mat_plants.shader, fogStartLocPlants, &fog_start, SHADER_UNIFORM_FLOAT);
        SetShaderValue(world.mat_plants.shader, fogEndLocPlants, &fog_end, SHADER_UNIFORM_FLOAT);
        SetShaderValue(world.mat_water.shader, fogStartLocWater, &fog_start, SHADER_UNIFORM_FLOAT);
        SetShaderValue(world.mat_water.shader, fogEndLocWater, &fog_end, SHADER_UNIFORM_FLOAT);
        if (skyboxRainLoc >= 0) SetShaderValue(skyboxShader, skyboxRainLoc, &rain_k, SHADER_UNIFORM_FLOAT);
        if (terrainSolidRainLoc >= 0) SetShaderValue(world.mat_solid.shader, terrainSolidRainLoc, &rain_k, SHADER_UNIFORM_FLOAT);
        if (terrainPlantsRainLoc >= 0) SetShaderValue(world.mat_plants.shader, terrainPlantsRainLoc, &rain_k, SHADER_UNIFORM_FLOAT);
        if (waterRainLoc >= 0) SetShaderValue(world.mat_water.shader, waterRainLoc, &rain_k, SHADER_UNIFORM_FLOAT);

        // Luz dinamica sostenida en la mano (Antorcha, Lava, Cubeta de Lava, Horno, Pasto con Luciernagas)
        float want_dyn_rad = 0.0f;
        Vector3 want_dyn_col = { 1.0f, 0.86f, 0.58f };
        bool hand_flicker = false;
        if (Config::DYNAMIC_HAND_LIGHT && !gs.is_dead && ui.selected_slot >= 1 && ui.selected_slot <= 9) {
            const InventorySlot& hslot = ui.slots[ui.selected_slot];
            if (hslot.count > 0) {
                if (hslot.id == Config::TORCH) {
                    want_dyn_rad = 10.5f;
                    want_dyn_col = { 1.0f, 0.86f, 0.56f };
                    hand_flicker = true;
                } else if (hslot.id == Config::LAVA || (hslot.id == 254 && ui.resolve_item_id(hslot) == Config::ITEM_BUCKET_LAVA)) {
                    want_dyn_rad = 12.0f;
                    want_dyn_col = { 1.0f, 0.65f, 0.30f };
                    hand_flicker = true;
                } else if (hslot.id == Config::FURNACE) {
                    want_dyn_rad = 7.5f;
                    want_dyn_col = { 1.0f, 0.72f, 0.42f };
                } else if (hslot.id == Config::FIREFLY_GRASS) {
                    want_dyn_rad = 6.5f;
                    want_dyn_col = { 0.82f, 1.0f, 0.52f };
                }
            }
        }
        float dyn_lerp = std::min(1.0f, 11.0f * dt_frame);
        gs.dyn_light_radius = Lerp(gs.dyn_light_radius, want_dyn_rad, dyn_lerp);
        gs.dyn_light_col = Vector3Lerp(gs.dyn_light_col, want_dyn_col, dyn_lerp);
        float eff_dyn_rad = gs.dyn_light_radius;
        if (hand_flicker && eff_dyn_rad > 0.2f) {
            eff_dyn_rad += std::sin(shaderTime * 9.5f) * 0.22f + std::cos(shaderTime * 15.3f) * 0.12f;
        }
        Vector3 hand_right_h = Vector3Normalize(Vector3CrossProduct({ cam_forward.x, 0.0f, cam_forward.z }, { 0.0f, 1.0f, 0.0f }));
        Vector3 dyn_light_pos = Vector3Add(camera.position, Vector3Add(Vector3Scale(cam_forward, 0.48f), Vector3Scale(hand_right_h, 0.28f)));
        dyn_light_pos.y -= 0.18f;
        if (dynLightPosLocSolid >= 0) SetShaderValue(world.mat_solid.shader, dynLightPosLocSolid, &dyn_light_pos, SHADER_UNIFORM_VEC3);
        if (dynLightColLocSolid >= 0) SetShaderValue(world.mat_solid.shader, dynLightColLocSolid, &gs.dyn_light_col, SHADER_UNIFORM_VEC3);
        if (dynLightRadLocSolid >= 0) SetShaderValue(world.mat_solid.shader, dynLightRadLocSolid, &eff_dyn_rad, SHADER_UNIFORM_FLOAT);
        if (dynLightPosLocPlants >= 0) SetShaderValue(world.mat_plants.shader, dynLightPosLocPlants, &dyn_light_pos, SHADER_UNIFORM_VEC3);
        if (dynLightColLocPlants >= 0) SetShaderValue(world.mat_plants.shader, dynLightColLocPlants, &gs.dyn_light_col, SHADER_UNIFORM_VEC3);
        if (dynLightRadLocPlants >= 0) SetShaderValue(world.mat_plants.shader, dynLightRadLocPlants, &eff_dyn_rad, SHADER_UNIFORM_FLOAT);
        if (dynLightPosLocWater >= 0) SetShaderValue(world.mat_water.shader, dynLightPosLocWater, &dyn_light_pos, SHADER_UNIFORM_VEC3);
        if (dynLightColLocWater >= 0) SetShaderValue(world.mat_water.shader, dynLightColLocWater, &gs.dyn_light_col, SHADER_UNIFORM_VEC3);
        if (dynLightRadLocWater >= 0) SetShaderValue(world.mat_water.shader, dynLightRadLocWater, &eff_dyn_rad, SHADER_UNIFORM_FLOAT);

        // Materials remain pure white so the voxel light shader handles night and torch intensity accurately
        world.mat_solid.maps[MATERIAL_MAP_DIFFUSE].color = WHITE;
        world.mat_water.maps[MATERIAL_MAP_DIFFUSE].color = { 255, 255, 255, 200 };
        world.mat_plants.maps[MATERIAL_MAP_DIFFUSE].color = WHITE;

        bool pixel_mode = Config::PIXEL_ART_ENABLED && !pixel_art_init_failed;
        if (pixel_mode && pixel_art.ready() && pixel_art.probe_resolution() != Config::PIXEL_ART_PROBE_RES) {
            pixel_art.shutdown();
            pixel_art_init_failed = false;
        }
        if (pixel_mode && !pixel_art.ready()) {
            if (!pixel_art.init(Config::PIXEL_ART_PROBE_RES)) {
                pixel_art_init_failed = true;
                pixel_mode = false;
                chat.add_message("Pixel art 3D no disponible en este equipo");
            }
        }
        const bool active_pixel_art = pixel_mode && pixel_art.ready();

        if (!IsMouseButtonDown(MOUSE_LEFT_BUTTON)) {
            gs.hammer_flatten_locked = false;
        }
        Vector3 sun_dir_w = Vector3Normalize({ std::cos(gs.day_time), std::sin(gs.day_time), 0.0f });
        ToolSlot* bh_tool = (ui.selected_slot == 0) ? ui.get_active_tool() : nullptr;
        int locked_flat_y = (bh_tool && bh_tool->type == TOOL_HAMMER && ui.hammer_mode == 0 && gs.hammer_flatten_locked)
            ? gs.hammer_flatten_y : -1;
        BlockHighlightParams bh_params = {
            world, ui, render_cam, ray_hit_valid && !aiming_at_mob,
            target_solid, target_empty, hit, spritesheet,
            gs.is_mining ? gs.mining_progress : 0.0f, &plant_aim,
            sun_dir_w, light_intensity, locked_flat_y, active_pixel_art
        };

        auto draw_dynamic_world = [&]() {
            item_drops.draw(spritesheet, light_intensity, partial_ticks);
            mob_system.draw(render_cam, world, light_intensity, partial_ticks, dyn_light_pos, gs.dyn_light_col, eff_dyn_rad);

            if (gs.camera_mode != 0 && !gs.spectator_mode) {
                Vector3 feet_p = { render_pos.x, render_pos.y + render_step - Config::PLAYER_EYE_HEIGHT, render_pos.z };
                int pwx = (int)std::round(feet_p.x);
                int pwy = std::clamp((int)std::round(feet_p.y + 0.9f), 0, Config::GRID_Y - 1);
                int pwz = (int)std::round(feet_p.z);
                uint8_t raw_pl = world.get_light(pwx, pwy, pwz);
                float psun = (static_cast<float>(VoxelLighting::get_sunlight(raw_pl)) / 15.0f) * light_intensity;
                float pblk = static_cast<float>(VoxelLighting::get_blocklight(raw_pl)) / 15.0f;
                float pdyn = (eff_dyn_rad > 0.2f) ? std::min(0.95f, eff_dyn_rad * 0.09f) : 0.0f;
                float plit = std::clamp(std::max({ psun, pblk, pdyn }), 0.16f, 1.0f);

                auto ang_diff_r = [](float a, float b) -> float {
                    float d = a - b;
                    while (d > 180.0f) d -= 360.0f;
                    while (d < -180.0f) d += 360.0f;
                    return d;
                };
                float tp_byaw = gs.prev_body_yaw + ang_diff_r(gs.body_yaw, gs.prev_body_yaw) * partial_ticks;
                float tp_hyaw = std::atan2(cam_forward.x, cam_forward.z) * RAD2DEG;
                float tp_hpitch = std::asin(std::clamp(cam_forward.y, -1.0f, 1.0f)) * RAD2DEG;
                float hurt_u_tp = (gs.hurt_flash_timer > 0.0f) ? (gs.hurt_flash_timer / 0.25f) : 0.0f;

                ThirdPersonPlayerParams tpp = {
                    feet_p, tp_byaw, tp_hyaw, tp_hpitch, render_walk_phase, render_walk_amt,
                    plit, hurt_u_tp, gs.is_dead, gs.is_grounded, render_crouch
                };
                DrawThirdPersonPlayer(tpp, g_viewmodel_state, ui, spritesheet, spritesheet_items);
            }

            // Astillas/partículas 3D (texturizadas para bloques/plantas y flat-shaded para mobs)
            if (!mining_chips.empty()) {
                rlEnableDepthTest();
                rlEnableDepthMask();
                rlDisableBackfaceCulling();
                unsigned int cur_tex = 999999u;
                for (const auto& chip : mining_chips) {
                    unsigned int want_tex = (chip.textured && spritesheet.id != 0) ? spritesheet.id : 0u;
                    if (want_tex != cur_tex) {
                        rlDrawRenderBatchActive();
                        rlSetTexture(want_tex);
                        cur_tex = want_tex;
                    }
                    Vector3 cpos = Vector3Lerp(chip.prev_pos, chip.pos, partial_ticks);
                    float t = chip.age / chip.life;
                    float s = 1.0f - t * 0.55f;
                    float hx = chip.scale.x * s * 0.5f;
                    float hy = chip.scale.y * s * 0.5f;
                    float hz = chip.scale.z * s * 0.5f;
                    unsigned char alpha = (unsigned char)(255.0f * (1.0f - t * t));
                    auto shade = [&](float mul) -> Color {
                        return Color{
                            (unsigned char)std::clamp((int)(chip.col.r * light_intensity * mul), 0, 255),
                            (unsigned char)std::clamp((int)(chip.col.g * light_intensity * mul), 0, 255),
                            (unsigned char)std::clamp((int)(chip.col.b * light_intensity * mul), 0, 255),
                            alpha
                        };
                    };
                    Color c_top = shade(1.08f);
                    Color c_fb  = shade(0.90f);
                    Color c_lr  = shade(0.78f);
                    Color c_bot = shade(0.62f);
                    float u0 = chip.uv0.x, v0 = chip.uv0.y;
                    float u1 = chip.uv1.x, v1 = chip.uv1.y;

                    rlPushMatrix();
                        rlTranslatef(cpos.x, cpos.y, cpos.z);
                        rlRotatef(chip.rot, 0.35f, 1.0f, 0.25f);
                        rlBegin(RL_QUADS);
                            rlColor4ub(c_top.r, c_top.g, c_top.b, c_top.a);
                            rlTexCoord2f(u0, v0); rlVertex3f(-hx,  hy, -hz);
                            rlTexCoord2f(u0, v1); rlVertex3f(-hx,  hy,  hz);
                            rlTexCoord2f(u1, v1); rlVertex3f( hx,  hy,  hz);
                            rlTexCoord2f(u1, v0); rlVertex3f( hx,  hy, -hz);

                            rlColor4ub(c_bot.r, c_bot.g, c_bot.b, c_bot.a);
                            rlTexCoord2f(u0, v1); rlVertex3f(-hx, -hy,  hz);
                            rlTexCoord2f(u0, v0); rlVertex3f(-hx, -hy, -hz);
                            rlTexCoord2f(u1, v0); rlVertex3f( hx, -hy, -hz);
                            rlTexCoord2f(u1, v1); rlVertex3f( hx, -hy,  hz);

                            rlColor4ub(c_fb.r, c_fb.g, c_fb.b, c_fb.a);
                            rlTexCoord2f(u0, v1); rlVertex3f(-hx, -hy,  hz);
                            rlTexCoord2f(u1, v1); rlVertex3f( hx, -hy,  hz);
                            rlTexCoord2f(u1, v0); rlVertex3f( hx,  hy,  hz);
                            rlTexCoord2f(u0, v0); rlVertex3f(-hx,  hy,  hz);

                            rlTexCoord2f(u1, v1); rlVertex3f( hx, -hy, -hz);
                            rlTexCoord2f(u0, v1); rlVertex3f(-hx, -hy, -hz);
                            rlTexCoord2f(u0, v0); rlVertex3f(-hx,  hy, -hz);
                            rlTexCoord2f(u1, v0); rlVertex3f( hx,  hy, -hz);

                            rlColor4ub(c_lr.r, c_lr.g, c_lr.b, c_lr.a);
                            rlTexCoord2f(u1, v1); rlVertex3f( hx, -hy,  hz);
                            rlTexCoord2f(u0, v1); rlVertex3f( hx, -hy, -hz);
                            rlTexCoord2f(u0, v0); rlVertex3f( hx,  hy, -hz);
                            rlTexCoord2f(u1, v0); rlVertex3f( hx,  hy,  hz);

                            rlTexCoord2f(u0, v1); rlVertex3f(-hx, -hy, -hz);
                            rlTexCoord2f(u1, v1); rlVertex3f(-hx, -hy,  hz);
                            rlTexCoord2f(u1, v0); rlVertex3f(-hx,  hy,  hz);
                            rlTexCoord2f(u0, v0); rlVertex3f(-hx,  hy, -hz);
                        rlEnd();
                    rlPopMatrix();
                }
                rlDrawRenderBatchActive();
                rlSetTexture(0);
                rlEnableBackfaceCulling();
            }

            g_cozy_system.draw(render_cam, world, light_intensity, dyn_light_pos, gs.dyn_light_col, eff_dyn_rad);

            // Onda / destello volumetrico breve al romper un bloque
            if (!break_bursts.empty()) {
                rlSetTexture(0);
                rlDisableDepthMask();
                rlEnableColorBlend();
                rlSetLineWidth(active_pixel_art ? 1.0f : 2.0f);
                for (const auto& bb : break_bursts) {
                    float u = std::clamp(bb.age / std::max(0.01f, bb.life), 0.0f, 1.0f);
                    float ease = 1.0f - (1.0f - u) * (1.0f - u);
                    float r = bb.max_radius * (0.35f + 0.65f * ease);
                    float a = (1.0f - u) * (1.0f - u);
                    Color wc = Color{
                        static_cast<unsigned char>(std::min(255, (int)bb.col.r + 55)),
                        static_cast<unsigned char>(std::min(255, (int)bb.col.g + 55)),
                        static_cast<unsigned char>(std::min(255, (int)bb.col.b + 55)),
                        static_cast<unsigned char>(210.0f * a)
                    };
                    rlPushMatrix();
                        rlTranslatef(bb.pos.x, bb.pos.y, bb.pos.z);
                        rlBegin(RL_LINES);
                            rlColor4ub(wc.r, wc.g, wc.b, wc.a);
                            rlVertex3f(-r, -r,  r); rlVertex3f( r, -r,  r);
                            rlVertex3f( r, -r,  r); rlVertex3f( r,  r,  r);
                            rlVertex3f( r,  r,  r); rlVertex3f(-r,  r,  r);
                            rlVertex3f(-r,  r,  r); rlVertex3f(-r, -r,  r);
                            rlVertex3f(-r, -r, -r); rlVertex3f( r, -r, -r);
                            rlVertex3f( r, -r, -r); rlVertex3f( r,  r, -r);
                            rlVertex3f( r,  r, -r); rlVertex3f(-r,  r, -r);
                            rlVertex3f(-r,  r, -r); rlVertex3f(-r, -r, -r);
                            rlVertex3f(-r, -r,  r); rlVertex3f(-r, -r, -r);
                            rlVertex3f( r, -r,  r); rlVertex3f( r, -r, -r);
                            rlVertex3f( r,  r,  r); rlVertex3f( r,  r, -r);
                            rlVertex3f(-r,  r,  r); rlVertex3f(-r,  r, -r);
                        rlEnd();
                    rlPopMatrix();
                }
                rlSetLineWidth(1.0f);
                rlEnableDepthMask();
            }

            if (active_pixel_art) {
                DrawBlockHighlight(bh_params);
            }
        };

        // ==================== PIXEL ART 3D (texel splatting + dinamicos + viewmodel) ====================
        int caps_this_frame = 0;
        if (active_pixel_art) {
            // Radio estable (sin el flicker de la antorcha) para no recapturar cada frame.
            const float light_sig = dayFactor * 4.0f + rain_k * 2.0f + gs.dyn_light_radius * 0.15f +
                                    (cam_head_in_water ? 10.0f : 0.0f) + (cam_head_in_lava ? 20.0f : 0.0f);
            pixel_art.set_sun_dir(sun_dir_w);
            caps_this_frame = pixel_art.update(render_cam,
                                world.edit_serial.load(std::memory_order_relaxed),
                                world.chunk_count(),
                                gs.total_ticks,
                                light_sig,
                                [&](const Camera3D& probe_cam, float probe_aspect) {
                SetShaderValue(world.mat_solid.shader, camPosLocSolid, &probe_cam.position, SHADER_UNIFORM_VEC3);
                SetShaderValue(world.mat_plants.shader, camPosLocPlants, &probe_cam.position, SHADER_UNIFORM_VEC3);
                SetShaderValue(world.mat_water.shader, camPosLocWater, &probe_cam.position, SHADER_UNIFORM_VEC3);
                DrawCelestialScene(probe_cam, gs.day_time, light_intensity, tex_sun, tex_moon, tex_clouds,
                                    sky_side, sky_top, sky_bottom, skyboxShader, skyboxSunDirLoc, skyboxViewRotLoc, skyboxCamPosLoc,
                                    world.mat_solid, terrainSolidSunDirLoc, world.mat_plants, terrainPlantsSunDirLoc,
                                    world.mat_water, waterSunDirLoc, rain_k);
                world.draw(probe_cam, cam_head_in_water || cam_head_in_lava, gs.spectator_mode, probe_aspect);
            }, sky_color, CliTools::make_sanitize_origin(world));

            SetShaderValue(world.mat_solid.shader, camPosLocSolid, &render_cam.position, SHADER_UNIFORM_VEC3);
            SetShaderValue(world.mat_plants.shader, camPosLocPlants, &render_cam.position, SHADER_UNIFORM_VEC3);
            SetShaderValue(world.mat_water.shader, camPosLocWater, &render_cam.position, SHADER_UNIFORM_VEC3);

            // Actualizar/renderizar viewmodel antes de dinamicos (3ra persona lee swing_timer)
            if (!gs.spectator_mode && !ui.is_open && !chat.is_open) {
                if (gs.camera_mode == 0) {
                    pixel_art.render_viewmodel(sw_rt, sh_rt, [&]() {
                        DrawFirstPersonViewmodel(g_viewmodel_state, ui, spritesheet, spritesheet_items, light_intensity,
                                                 gs.is_mining, gs.mining_progress, gs.is_grounded, GetFrameTime(),
                                                 attack_charge, true, render_walk_phase, render_walk_amt, render_crouch);
                    });
                } else {
                    pixel_art.clear_viewmodel();
                    DrawFirstPersonViewmodel(g_viewmodel_state, ui, spritesheet, spritesheet_items, light_intensity,
                                             gs.is_mining, gs.mining_progress, gs.is_grounded, GetFrameTime(),
                                             attack_charge, false, render_walk_phase, render_walk_amt, render_crouch);
                }
            } else {
                pixel_art.clear_viewmodel();
            }

            // Renderizar mobs, items, 3ra persona, astillas, particulas y highlight a baja resolucion
            pixel_art.render_dynamic(render_cam, sw_rt, sh_rt, draw_dynamic_world);

            static double last_face_dump = -1.0;
            if (std::getenv("SVE_PIXELART_DUMP") && GetTime() - last_face_dump > 8.0) {
                last_face_dump = GetTime();
                pixel_art.debug_dump_faces("pixelart_dump");
            }
        }
        static double last_stats_time = -1.0;
        if (std::getenv("SVE_PIXELART_STATS") && GetTime() - last_stats_time >= 1.0) {
            last_stats_time = GetTime();
            TraceLog(LOG_WARNING, "PIXELART t=%.1f fps=%d mode=%d caps=%d capms=%zu eye=%zu fade=%.2f phase=%d",
                     GetTime(), GetFPS(), pixel_mode ? 1 : 0, caps_this_frame,
                     pixel_mode ? pixel_art.last_capture_ms() : 0,
                     pixel_mode ? pixel_art.last_eye_ms() : 0,
                     pixel_mode ? pixel_art.blend_progress() : 0.0f,
                     pixel_mode ? pixel_art.phase_id() : 0);
        }

        if (use_post) {
            BeginTextureMode(scene_rt);
        } else {
            BeginDrawing();
        }
        ClearBackground(sky_color);

        rlSetClipPlanes(0.05, static_cast<double>(Config::get_far_clip()));
        BeginMode3D(render_cam);

        if (active_pixel_art) {
            pixel_art.render(render_cam, sw_rt, sh_rt);
        } else {
            DrawCelestialScene(render_cam, gs.day_time, light_intensity, tex_sun, tex_moon, tex_clouds,
                               sky_side, sky_top, sky_bottom, skyboxShader, skyboxSunDirLoc, skyboxViewRotLoc, skyboxCamPosLoc,
                               world.mat_solid, terrainSolidSunDirLoc, world.mat_plants, terrainPlantsSunDirLoc,
                               world.mat_water, waterSunDirLoc, rain_k);

            world.draw(render_cam, cam_head_in_water || cam_head_in_lava, gs.spectator_mode);
            draw_dynamic_world();
        }

        if (gs.show_chunks) {
            DrawChunkDebug(render_cam);
        }

        EndMode3D(); // Flush and close standard 3D pass

        if (!active_pixel_art) {
            DrawBlockHighlight(bh_params);
        }

        float low_hp_pulse = (!gs.spectator_mode && !gs.creative_mode && !gs.is_dead && gs.health <= 6)
            ? (0.35f + 0.35f * (0.5f + 0.5f * std::sin(shaderTime * 5.0f)))
            : 0.0f;
        float hurt_u = (gs.hurt_flash_timer > 0.0f) ? (gs.hurt_flash_timer / 0.25f) : 0.0f;

        if (use_post) {
            EndTextureMode();
            if (ui.is_open && ui.mode == UI_MODE_INVENTORY && ui.inventory_tab == 1) {
                const int panel_w = 476;
                const int panel_h = 432;
                const int ipx = (sw_rt - panel_w) / 2;
                const int ipy = (sh_rt - panel_h) / 2;
                Rectangle prev_inner = { (float)(ipx + 72), (float)(ipy + 48), 164.0f, 164.0f };
                UpdateInventoryPlayerPreview(prev_inner, GetMousePosition(), ui, spritesheet, spritesheet_items, pixel_art.palette_texture());
            }
            BeginDrawing();
            ClearBackground(BLACK);

            float pp_res[2] = { static_cast<float>(sw_rt), static_cast<float>(sh_rt) };
            int fluid_state = cam_head_in_lava ? 2 : (cam_head_in_water ? 1 : 0);
            float near_p = 0.05f;
            float far_p = static_cast<float>(Config::get_far_clip());

            Vector3 c_fwd = Vector3Normalize(Vector3Subtract(render_cam.target, render_cam.position));
            Vector3 c_right = Vector3Normalize(Vector3CrossProduct(c_fwd, render_cam.up));
            Vector3 c_up = Vector3CrossProduct(c_right, c_fwd);
            float vx = Vector3DotProduct(sun_dir_w, c_right);
            float vy = Vector3DotProduct(sun_dir_w, c_up);
            float vz = Vector3DotProduct(sun_dir_w, c_fwd);
            float sun_uv_arr[2] = { 0.5f, 0.5f };
            float sun_vis = 0.0f;
            if (vz > 0.06f && sun_dir_w.y > -0.10f) {
                float half_h = std::tan(render_cam.fovy * 0.5f * DEG2RAD);
                float half_w = half_h * (static_cast<float>(sw_rt) / static_cast<float>(std::max(1, sh_rt)));
                float eff_vz = std::max(vz, 0.22f);
                float ndc_x = (vx / eff_vz) / half_w;
                float ndc_y = (vy / eff_vz) / half_h;
                float ndc_len = std::sqrt(ndc_x * ndc_x + ndc_y * ndc_y);
                if (ndc_len > 1.38f) {
                    float s_clamp = 1.38f / ndc_len;
                    ndc_x *= s_clamp;
                    ndc_y *= s_clamp;
                }
                sun_uv_arr[0] = ndc_x * 0.5f + 0.5f;
                sun_uv_arr[1] = ndc_y * 0.5f + 0.5f;
                float ang_t = std::clamp((vz - 0.06f) / 0.78f, 0.0f, 1.0f);
                float ang_fade = ang_t * ang_t * (3.0f - 2.0f * ang_t);
                float elev_fade = std::clamp((sun_dir_w.y + 0.10f) * 4.8f, 0.0f, 1.0f);
                sun_vis = ang_fade * elev_fade;
            }
            sun_vis *= (1.0f - rain_k * 0.95f);

            int pixel_art_mode_flag = active_pixel_art ? 1 : 0;
            float eff_ty = std::max(1.0f, static_cast<float>(Config::PIXEL_ART_PROBE_RES) * std::tan(render_cam.fovy * 0.5f * DEG2RAD));
            float px_scale = pixel_art_mode_flag ? std::max(1.0f, static_cast<float>(sh_rt) / eff_ty) : 1.0f;

            if (ppResLoc >= 0) SetShaderValue(postProcessShader, ppResLoc, pp_res, SHADER_UNIFORM_VEC2);
            if (ppTimeLoc >= 0) SetShaderValue(postProcessShader, ppTimeLoc, &shaderTime, SHADER_UNIFORM_FLOAT);
            if (ppFluidLoc >= 0) SetShaderValue(postProcessShader, ppFluidLoc, &fluid_state, SHADER_UNIFORM_INT);
            if (ppDayLoc >= 0) SetShaderValue(postProcessShader, ppDayLoc, &dayFactor, SHADER_UNIFORM_FLOAT);
            if (ppLowHpLoc >= 0) SetShaderValue(postProcessShader, ppLowHpLoc, &low_hp_pulse, SHADER_UNIFORM_FLOAT);
            if (ppHurtLoc >= 0) SetShaderValue(postProcessShader, ppHurtLoc, &hurt_u, SHADER_UNIFORM_FLOAT);
            if (ppNearLoc >= 0) SetShaderValue(postProcessShader, ppNearLoc, &near_p, SHADER_UNIFORM_FLOAT);
            if (ppFarLoc >= 0) SetShaderValue(postProcessShader, ppFarLoc, &far_p, SHADER_UNIFORM_FLOAT);
            if (ppSunUvLoc >= 0) SetShaderValue(postProcessShader, ppSunUvLoc, sun_uv_arr, SHADER_UNIFORM_VEC2);
            if (ppSunVisLoc >= 0) SetShaderValue(postProcessShader, ppSunVisLoc, &sun_vis, SHADER_UNIFORM_FLOAT);
            if (ppRainLoc >= 0) SetShaderValue(postProcessShader, ppRainLoc, &rain_k, SHADER_UNIFORM_FLOAT);
            if (ppVignetteLoc >= 0) {
                float vig_on = 1.0f;
                SetShaderValue(postProcessShader, ppVignetteLoc, &vig_on, SHADER_UNIFORM_FLOAT);
            }
            int has_lut = (active_pixel_art && pixel_art.palette_texture().id != 0) ? 1 : 0;
            if (ppPixelArtLoc >= 0) SetShaderValue(postProcessShader, ppPixelArtLoc, &pixel_art_mode_flag, SHADER_UNIFORM_INT);
            if (ppPixelScaleLoc >= 0) SetShaderValue(postProcessShader, ppPixelScaleLoc, &px_scale, SHADER_UNIFORM_FLOAT);
            if (ppHasPaletteLutLoc >= 0) SetShaderValue(postProcessShader, ppHasPaletteLutLoc, &has_lut, SHADER_UNIFORM_INT);
            SetTextureFilter(scene_rt.texture, pixel_art_mode_flag ? TEXTURE_FILTER_POINT : TEXTURE_FILTER_BILINEAR);

            BeginShaderMode(postProcessShader);
            if (ppDepthTexLoc >= 0) SetShaderValueTexture(postProcessShader, ppDepthTexLoc, scene_rt.depth);
            if (has_lut && ppPaletteLutLoc >= 0) SetShaderValueTexture(postProcessShader, ppPaletteLutLoc, pixel_art.palette_texture());
            DrawTexturePro(
                scene_rt.texture,
                Rectangle{ 0.0f, 0.0f, static_cast<float>(scene_rt.texture.width), -static_cast<float>(scene_rt.texture.height) },
                Rectangle{ 0.0f, 0.0f, static_cast<float>(sw_rt), static_cast<float>(sh_rt) },
                Vector2{ 0.0f, 0.0f },
                0.0f,
                WHITE
            );
            EndShaderMode();
        }

        // === PRIMERA PERSONA: MANO Y OBJETO EN MANO (VIEWMODEL 3D fuera del SSAO/FBO) ===
        rlSetClipPlanes(0.01, 1000.0);
        if (!gs.spectator_mode && !ui.is_open && !chat.is_open) {
            if (pixel_mode && pixel_art.ready()) {
                // En 1ra persona el FBO `vm` ya se renderizo a baja resolucion antes
                // del pase de escena; en 3ra persona solo se actualizo el estado.
                if (gs.camera_mode == 0) {
                    pixel_art.draw_viewmodel_overlay(sw_rt, sh_rt);
                }
            } else {
                DrawFirstPersonViewmodel(g_viewmodel_state, ui, spritesheet, spritesheet_items, light_intensity, gs.is_mining, gs.mining_progress, gs.is_grounded, GetFrameTime(), attack_charge, gs.camera_mode == 0, render_walk_phase, render_walk_amt, render_crouch);
            }
        }

        int cam_x = (int)std::floor(camera.position.x + 0.5f);
        int cam_z = (int)std::floor(camera.position.z + 0.5f);

        if (!use_post) {
            if (cam_head_in_lava) {
                DrawRectangle(0, 0, GetScreenWidth(), GetScreenHeight(), { 220, 62, 10, 145 });
            } else if (cam_head_in_water) {
                DrawRectangle(0, 0, GetScreenWidth(), GetScreenHeight(), { 10, 55, 145, 95 });
            }
            if (gs.hurt_flash_timer > 0.0f) {
                float flash_alpha = hurt_u * 0.30f;
                DrawRectangle(0, 0, GetScreenWidth(), GetScreenHeight(), Fade(RED, flash_alpha));
            }
            if (!gs.spectator_mode && !gs.creative_mode && !gs.is_dead && (gs.health <= 6 || gs.hurt_flash_timer > 0.0f)) {
                int sw_v = GetScreenWidth();
                int sh_v = GetScreenHeight();
                float va = std::min(0.45f, low_hp_pulse * 0.35f + hurt_u * 0.34f);
                Color vcol = Color{ 195, 18, 18, static_cast<unsigned char>(va * 255.0f) };
                Color vzero = Fade(vcol, 0.0f);
                int edge = std::max(48, std::min(sw_v, sh_v) / 7);
                DrawRectangleGradientV(0, 0, sw_v, edge, vcol, vzero);
                DrawRectangleGradientV(0, sh_v - edge, sw_v, edge, vzero, vcol);
                DrawRectangleGradientH(0, 0, edge, sh_v, vcol, vzero);
                DrawRectangleGradientH(sw_v - edge, 0, edge, sh_v, vzero, vcol);
            }
        }

        if (gs.burn_timer > 0.0f && !gs.is_dead && !gs.spectator_mode && !gs.creative_mode) {
            int sw_b = GetScreenWidth();
            int sh_b = GetScreenHeight();
            float pulse = 0.55f + 0.45f * std::sin(GetTime() * 14.0f);
            unsigned char fa = static_cast<unsigned char>(65.0f + 45.0f * pulse);
            DrawRectangleGradientV(0, sh_b - 90, sw_b, 90, Fade(Color{ 255, 95, 10, 255 }, 0.0f), Color{ 255, 85, 12, fa });
        }

        // HUD contextual superior estilo Jade / WTHIT (sin barras flotantes duplicadas sobre mobs)
        if (!ui.is_open && !chat.is_open && !menu.is_paused() && !gs.is_dead && !gs.spectator_mode) {
            int sw_j = GetScreenWidth();
            if (aiming_at_mob) {
                const MobEntity* m_ptr = mob_system.find_mob(mob_aim.mob_id);
                if (m_ptr) {
                    const MobDefinition& mdef = MobRegistry::get(m_ptr->def_idx);
                    std::string title = mdef.name.empty() ? m_ptr->type_id : mdef.name;
                    std::string sub = TextFormat("%d / %d HP%s", m_ptr->health, m_ptr->max_health, mdef.hostile ? "  [Hostil]" : "  [Pasivo]");
                    int tw1 = KenneyUI::measure_text(title.c_str(), 16.0f, true);
                    int tw2 = KenneyUI::measure_text(sub.c_str(), 13.0f, false);
                    int box_w = std::max(188, std::max(tw1, tw2) + 28);
                    int box_h = 48;
                    int bx = sw_j / 2 - box_w / 2;
                    int by = 12;
                    Color border = mdef.hostile ? Color{ 215, 78, 78, 255 } : Color{ 85, 200, 120, 255 };
                    KenneyUI::draw_pixel_box({ (float)bx, (float)by, (float)box_w, (float)box_h },
                                             Color{ 24, 29, 38, 236 }, Color{ 14, 18, 28, 255 },
                                             border, Color{ 16, 20, 28, 255 }, 2, true);
                    KenneyUI::draw_text_shadow(title.c_str(), (float)(bx + 12), (float)(by + 6), 16.0f, WHITE, true, 1);
                    KenneyUI::draw_text(sub.c_str(), (float)(bx + 12), (float)(by + 23), 13.0f, mdef.hostile ? Color{ 255, 155, 145, 255 } : Color{ 160, 235, 180, 255 }, false);
                    float hp_pct = std::clamp((float)m_ptr->health / (float)std::max(1, m_ptr->max_health), 0.0f, 1.0f);
                    KenneyUI::draw_progress_bar({ (float)(bx + 12), (float)(by + 37), (float)(box_w - 24), 7.0f }, hp_pct, mdef.hostile ? 2 : 0);
                }
            } else if (plant_aim.hit && Config::BLOCKS.count(plant_aim.plant_id)) {
                const auto& pb = Config::BLOCKS.at(plant_aim.plant_id);
                bool is_mush = (plant_aim.plant_id == Config::RED_MUSHROOM || plant_aim.plant_id == Config::BROWN_MUSHROOM);
                std::string line2 = is_mush ? "Clic Izq / Der: Recolectar" : "Clic Izq: Cortar";
                int w1 = KenneyUI::measure_text(pb.name.c_str(), 16.0f, true);
                int w2 = KenneyUI::measure_text(line2.c_str(), 13.0f, false);
                int box_w = std::max(182, 52 + std::max(w1, w2) + 18);
                int box_h = 44;
                int bx = sw_j / 2 - box_w / 2;
                int by = 12;
                KenneyUI::draw_pixel_box({ (float)bx, (float)by, (float)box_w, (float)box_h },
                                         Color{ 24, 29, 38, 236 }, Color{ 14, 18, 28, 255 },
                                         Color{ 118, 206, 134, 255 }, Color{ 16, 20, 28, 255 }, 2, true);
                ui.draw_block_icon(plant_aim.plant_id, bx + 10, by + 8, 28);
                KenneyUI::draw_text_shadow(pb.name.c_str(), (float)(bx + 46), (float)(by + 6), 16.0f, WHITE, true, 1);
                KenneyUI::draw_text(line2.c_str(), (float)(bx + 46), (float)(by + 24), 13.0f, Color{ 165, 240, 175, 255 }, false);
            } else if (ray_hit_valid) {
                int lbx = (int)std::round(target_solid.x);
                int lby = (int)std::round(target_solid.y);
                int lbz = (int)std::round(target_solid.z);
                uint8_t look_id = world.get_block(lbx, lby, lbz);
                if (look_id != Config::AIR && !Config::is_fluid_block(look_id) && Config::BLOCKS.count(look_id)) {
                    const auto& lb = Config::BLOCKS.at(look_id);
                    auto tool_label = [](uint8_t tt) -> const char* {
                        switch (tt) {
                            case Config::TOOL_PICKAXE: return "Pico";
                            case Config::TOOL_AXE:     return "Hacha";
                            case Config::TOOL_SHOVEL:  return "Pala";
                            case Config::TOOL_HAMMER:  return "Martillo";
                            case Config::TOOL_SWORD:   return "Espada";
                            default: return "Cualquiera";
                        }
                    };
                    ToolSlot* eq = (ui.selected_slot == 0) ? ui.get_active_tool() : nullptr;
                    bool can_harvest = true;
                    if (lb.require_tool != 255) {
                        can_harvest = (eq != nullptr && (uint8_t)eq->type == lb.require_tool &&
                                       (lb.require_tier == 255 || (uint8_t)eq->tier >= lb.require_tier));
                    } else if (lb.require_tier == 255) {
                        can_harvest = false;
                    }

                    std::string line2;
                    if (lb.require_tool != 255) {
                        if (lb.require_tier > 0 && lb.require_tier < Config::TIER_COUNT) {
                            line2 = std::string("Requiere: ") + tool_label(lb.require_tool) + " (" + Config::TIER_NAMES[lb.require_tier] + "+)";
                        } else {
                            line2 = std::string("Requiere: ") + tool_label(lb.require_tool);
                        }
                    } else if (lb.ideal_tool != 255) {
                        line2 = std::string("Herramienta ideal: ") + tool_label(lb.ideal_tool);
                    } else {
                        line2 = "Recolección: Cualquiera";
                    }

                    std::string line3;
                    float furnace_pct = -1.0f;
                    if (look_id == Config::FURNACE) {
                        auto fkey = std::make_tuple(lbx, lby, lbz);
                        auto fit = ui.world_furnaces.find(fkey);
                        if (fit != ui.world_furnaces.end()) {
                            const auto& f = fit->second;
                            if (f.cook_ticks > 0 && f.input.count > 0) {
                                furnace_pct = std::clamp((float)f.cook_ticks / 200.0f, 0.0f, 1.0f);
                                line3 = TextFormat("Cocinando: %s (%d%%)", f.input.name.c_str(), (int)std::round(furnace_pct * 100.0f));
                            } else if (f.output.count > 0) {
                                line3 = TextFormat("Listo: %s x%d", f.output.name.c_str(), f.output.count);
                            } else if (f.input.count > 0) {
                                line3 = TextFormat("En espera: %s x%d", f.input.name.c_str(), f.input.count);
                            }
                        }
                    } else if (look_id == Config::CHEST) {
                        auto ckey = std::make_tuple(lbx, lby, lbz);
                        auto cit = ui.world_chests.find(ckey);
                        if (cit != ui.world_chests.end()) {
                            int used = 0;
                            for (const auto& cs : cit->second.slots) {
                                if (cs.is_tool || cs.item.count > 0) ++used;
                            }
                            line3 = TextFormat("Espacios usados: %d / %d", used, (int)cit->second.slots.size());
                        }
                    }

                    int w1 = KenneyUI::measure_text(lb.name.c_str(), 16.0f, true);
                    int w2 = KenneyUI::measure_text(line2.c_str(), 13.0f, false);
                    int w3 = line3.empty() ? 0 : KenneyUI::measure_text(line3.c_str(), 12.0f, false);
                    int box_w = std::max(192, 52 + std::max({ w1, w2, w3 }) + 18);
                    int box_h = line3.empty() ? 44 : (furnace_pct >= 0.0f ? 64 : 58);
                    int bx = sw_j / 2 - box_w / 2;
                    int by = 12;

                    KenneyUI::draw_pixel_box({ (float)bx, (float)by, (float)box_w, (float)box_h },
                                             Color{ 24, 29, 38, 236 }, Color{ 14, 18, 28, 255 },
                                             Color{ 86, 106, 132, 255 }, Color{ 16, 20, 28, 255 }, 2, true);
                    ui.draw_block_icon(look_id, bx + 10, by + 8, 28);
                    KenneyUI::draw_text_shadow(lb.name.c_str(), (float)(bx + 46), (float)(by + 6), 16.0f, WHITE, true, 1);
                    KenneyUI::draw_text(line2.c_str(), (float)(bx + 46), (float)(by + 24), 13.0f, can_harvest ? Color{ 130, 235, 150, 255 } : Color{ 255, 140, 110, 255 }, false);
                    if (!line3.empty()) {
                        KenneyUI::draw_text(line3.c_str(), (float)(bx + 12), (float)(by + 40), 12.0f, Color{ 255, 215, 125, 255 }, false);
                        if (furnace_pct >= 0.0f) {
                            KenneyUI::draw_progress_bar({ (float)(bx + 12), (float)(by + 53), (float)(box_w - 24), 7.0f }, furnace_pct, 1);
                        }
                    }
                }
            }
        }

        ui.hide_crosshair = (gs.camera_mode == 2);
        ui.draw();

        // HUD de supervivencia (Corazones puros estilo Beta y burbujas sólo si la cabeza está bajo el agua; oculto en Creativo/Espectador)
        if (!gs.spectator_mode && !gs.creative_mode) {
            bool show_air_bubbles = gs.head_in_water || (gs.air_supply < gs.max_air);
            ui.draw_survival_hud(gs.health, gs.max_health, gs.air_supply, gs.max_air, show_air_bubbles, gs.hurt_flash_timer,
                                 gs.stamina, gs.max_stamina, gs.stamina_exhausted, gs.stamina_hud_alpha);
        }
        ui.update_and_draw_pickup_toasts(menu.is_paused() ? 0.0f : dt_frame);

        // Barra de progreso de minado con marco y degradado cálido
        if (gs.is_mining && gs.mining_progress > 0.0f && gs.mining_progress < 1.0f) {
            int cx = GetScreenWidth() / 2;
            int cy = GetScreenHeight() / 2;
            int bar_w = 54;
            int bar_h = 6;
            int bx = cx - bar_w / 2;
            int by = cy + 24;
            DrawRectangle(bx - 1, by - 1, bar_w + 2, bar_h + 2, Color{ 12, 14, 18, 220 });
            DrawRectangle(bx, by, bar_w, bar_h, Color{ 28, 32, 38, 220 });
            int fill_w = std::max(2, static_cast<int>(bar_w * gs.mining_progress));
            Color fill_left = Color{ 245, 195, 70, 250 };
            Color fill_right = Color{ 255, 130, 45, 250 };
            DrawRectangleGradientH(bx, by, fill_w, bar_h, fill_left, fill_right);
            DrawRectangle(bx, by, fill_w, 1, Color{ 255, 240, 175, 200 });
        }

        // Hitmarker breve en la mira al conectar un golpe
        if (gs.hitmarker_timer > 0.0f && !ui.is_open && !chat.is_open && !menu.is_paused() && !gs.is_dead) {
            int cx = GetScreenWidth() / 2;
            int cy = GetScreenHeight() / 2;
            float hu = gs.hitmarker_timer / 0.14f;
            Color hcol = gs.hitmarker_crit ? Color{ 255, 220, 75, static_cast<unsigned char>(240 * hu) }
                                           : Color{ 255, 255, 255, static_cast<unsigned char>(220 * hu) };
            int g0 = 4, g1 = 9;
            DrawLineEx({ (float)(cx - g1), (float)(cy - g1) }, { (float)(cx - g0), (float)(cy - g0) }, 2.0f, hcol);
            DrawLineEx({ (float)(cx + g1), (float)(cy - g1) }, { (float)(cx + g0), (float)(cy - g0) }, 2.0f, hcol);
            DrawLineEx({ (float)(cx - g1), (float)(cy + g1) }, { (float)(cx - g0), (float)(cy + g0) }, 2.0f, hcol);
            DrawLineEx({ (float)(cx + g1), (float)(cy + g1) }, { (float)(cx + g0), (float)(cy + g0) }, 2.0f, hcol);
        }

        // Indicador de cooldown de ataque o carga de arco debajo de la mira
        if (!ui.is_open && !chat.is_open && !menu.is_paused() && !gs.is_dead && !gs.spectator_mode) {
            int cx = GetScreenWidth() / 2;
            int cy = GetScreenHeight() / 2 + 16;
            if (gs.is_drawing_bow) {
                float pull = std::clamp(gs.bow_charge_time / 0.85f, 0.0f, 1.0f);
                int bar_w = 38;
                int bar_h = 5;
                int x0 = cx - bar_w / 2;
                DrawRectangle(x0 - 1, cy - 1, bar_w + 2, bar_h + 2, Fade(BLACK, 0.78f));
                DrawRectangle(x0, cy, bar_w, bar_h, Color{ 45, 45, 50, 195 });
                Color fill_c = (pull >= 0.96f) ? Color{ 255, 212, 72, 245 } : Color{ 225, 240, 255, 235 };
                DrawRectangle(x0, cy, static_cast<int>(bar_w * pull), bar_h, fill_c);
            } else if (attack_charge < 0.999f) {
                int bar_w = 32;
                int bar_h = 4;
                int x0 = cx - bar_w / 2;
                DrawRectangle(x0 - 1, cy - 1, bar_w + 2, bar_h + 2, Fade(BLACK, 0.72f));
                DrawRectangle(x0, cy, bar_w, bar_h, Color{ 45, 45, 50, 190 });
                DrawRectangle(x0, cy, static_cast<int>(bar_w * attack_charge), bar_h, Color{ 245, 245, 250, 235 });
            } else if (aiming_at_mob) {
                // Marca de golpe cargado listo estilo Minecraft cuando se apunta a un mob
                DrawRectangle(cx - 5, cy, 10, 2, Fade(BLACK, 0.75f));
                DrawRectangle(cx - 1, cy - 3, 2, 9, Fade(BLACK, 0.75f));
                DrawRectangle(cx - 4, cy, 8, 2, Color{ 250, 250, 255, 235 });
                DrawRectangle(cx - 1, cy - 2, 2, 7, Color{ 250, 250, 255, 235 });
            }
        }

        chat.draw();

        // Indicador compacto de día y fase del ciclo solar en la esquina superior derecha
        if (!ui.is_open && !menu.is_paused() && !gs.is_dead) {
            float norm_t = std::fmod(gs.day_time, 6.28318f);
            if (norm_t < 0.0f) norm_t += 6.28318f;
            const char* phase_txt = "Amanecer";
            Color phase_col = Color{ 255, 206, 128, 255 };
            if (norm_t >= 0.78f && norm_t < 2.35f) {
                phase_txt = "Dia";
                phase_col = Color{ 250, 232, 134, 255 };
            } else if (norm_t >= 2.35f && norm_t < 3.92f) {
                phase_txt = "Atardecer";
                phase_col = Color{ 255, 166, 98, 255 };
            } else if (norm_t >= 3.92f && norm_t < 5.49f) {
                phase_txt = "Noche";
                phase_col = Color{ 164, 194, 248, 255 };
            }
            const char* day_label = TextFormat("Dia %d  |  %s", gs.day_count, phase_txt);
            int dtw = KenneyUI::measure_text(day_label, 14.0f, true);
            int pill_w = dtw + 20;
            int pill_h = 26;
            int pill_x = GetScreenWidth() - pill_w - 12;
            int pill_y = 12;
            KenneyUI::draw_pixel_box(
                { (float)pill_x, (float)pill_y, (float)pill_w, (float)pill_h },
                Color{ 24, 30, 42, 224 }, Color{ 10, 13, 20, 255 },
                Color{ 72, 86, 110, 220 }, Color{ 14, 18, 26, 255 }, 2, false
            );
            KenneyUI::draw_text_shadow(day_label, (float)(pill_x + 10), (float)(pill_y + 6), 14.0f, phase_col, true, 1);
        }

        if (gs.show_debug_info) {
            DebugOverlayParams do_params = { camera, world, ui, chat, gs.day_time, gs.show_chunks, gs.spectator_mode, gs.creative_mode, gs.is_flying, ray_hit_valid, target_solid, target_empty, cam_x, cam_z, gpu_label.c_str(), mob_system.active_count(), gs.day_count };
            DrawDebugOverlay(do_params);
        }

        if (menu.is_paused()) {
            menu.draw();
        }

        if (gs.is_sleeping) {
            float u = std::clamp(gs.sleep_timer / 1.35f, 0.0f, 1.0f);
            float fade = std::sin(u * PI);
            unsigned char a = static_cast<unsigned char>(std::clamp((int)(fade * 245.0f), 0, 245));
            DrawRectangle(0, 0, GetScreenWidth(), GetScreenHeight(), Color{ 10, 12, 22, a });
            const char* sleep_msg = "Descansando hasta el amanecer...";
            int sw_s = GetScreenWidth(), sh_s = GetScreenHeight();
            int tw_s = KenneyUI::measure_text(sleep_msg, 24.0f, true);
            KenneyUI::draw_text_shadow(sleep_msg, (float)(sw_s / 2 - tw_s / 2), (float)(sh_s / 2 - 14), 24.0f, Color{ 255, 244, 214, a }, true, 2);
        }

        // Pantalla de Game Over si el jugador ha muerto
        if (gs.is_dead) {
            int sw = GetScreenWidth();
            int sh = GetScreenHeight();
            DrawRectangle(0, 0, sw, sh, Color{ 96, 12, 16, 195 });

            const char* dead_title = "¡HAS MUERTO!";
            float title_fs = 52.0f;
            int tw = KenneyUI::measure_text(dead_title, title_fs, true);
            KenneyUI::draw_text_shadow(dead_title, (float)(sw / 2 - tw / 2), (float)(sh / 2 - 104), title_fs, Color{ 255, 86, 86, 255 }, true, 4);

            if (!gs.death_reason.empty()) {
                int rtw = KenneyUI::measure_text(gs.death_reason.c_str(), 19.0f, false);
                KenneyUI::draw_text_shadow(gs.death_reason.c_str(), (float)(sw / 2 - rtw / 2), (float)(sh / 2 - 38), 19.0f, Color{ 235, 238, 245, 255 }, false, 2);
            }

            int bw = 240;
            int bh = 50;
            int bx = sw / 2 - bw / 2;
            int by = sh / 2 + 24;
            Vector2 m = GetMousePosition();
            bool hover = (m.x >= bx && m.x <= bx + bw && m.y >= by && m.y <= by + bh);

            KenneyUI::draw_button({ (float)bx, (float)by, (float)bw, (float)bh }, hover, true, false, false);

            const char* respawn_txt = "Reaparecer";
            int r_tw = KenneyUI::measure_text(respawn_txt, 20.0f, true);
            KenneyUI::draw_text_shadow(respawn_txt, (float)(bx + (bw - r_tw) / 2), (float)(by + 14), 20.0f, WHITE, true, 2);

            if (hover && IsMouseButtonPressed(MOUSE_LEFT_BUTTON)) {
                // Asegurar inventario vacío al reaparecer (los drops quedan en el sitio de muerte)
                for (auto& s : ui.slots) { s.count = 0; s.id = Config::AIR; s.name = ""; }
                for (auto& s : ui.storage) { s.count = 0; s.id = Config::AIR; s.name = ""; }
                ui.tool_inventory.clear();
                ui.selected_tool_idx = -1;

                // Respawn seguro en cama si existe y esta intacta, sino en la superficie solida
                bool spawned_at_bed = false;
                if (gs.has_bed_spawn) {
                    int bsx = (int)std::round(gs.bed_spawn_x);
                    int bsy = (int)std::round(gs.bed_spawn_y - 0.0625f);
                    int bsz = (int)std::round(gs.bed_spawn_z);
                    if (bsy >= 1 && bsy + 2 < Config::GRID_Y &&
                        world.get_block(bsx, bsy, bsz) == Config::BED &&
                        world.get_block(bsx, bsy + 1, bsz) == Config::AIR &&
                        world.get_block(bsx, bsy + 2, bsz) == Config::AIR) {
                        camera.position = { gs.bed_spawn_x, gs.bed_spawn_y + Config::PLAYER_EYE_HEIGHT, gs.bed_spawn_z };
                        camera.target = { gs.bed_spawn_x, gs.bed_spawn_y + Config::PLAYER_EYE_HEIGHT, gs.bed_spawn_z + 1.0f };
                        spawned_at_bed = true;
                    } else {
                        gs.has_bed_spawn = false;
                    }
                }
                if (!spawned_at_bed) {
                    float safe_y = world.get_spawn_surface_y(0.0f, 0.0f);
                    camera.position = { 0.5f, safe_y + Config::PLAYER_EYE_HEIGHT, 0.5f };
                    camera.target = { 0.5f, safe_y + Config::PLAYER_EYE_HEIGHT, 1.5f };
                }
                gs.prev_player_pos = gs.curr_player_pos = camera.position;
                gs.prev_smooth_step_offset = 0.0f;
                gs.player_vel_y = 0.0f;
                gs.is_grounded = true;
                gs.has_landed_initial = false;
                gs.fall_distance = 0.0f;
                gs.health = gs.max_health;
                gs.air_supply = gs.max_air;
                gs.stamina = gs.max_stamina;
                gs.stamina_regen_delay = 0.0f;
                gs.stamina_exhausted = false;
                gs.stamina_hud_alpha = 0.0f;
                gs.stamina_full_hold = 0.0f;
                gs.hurt_timer = 0.0f;
                gs.hurt_flash_timer = 0.0f;
                gs.burn_timer = 0.0f;
                gs.burn_tick_timer = 0.0f;
                gs.lava_damage_timer = 0.0f;
                gs.is_dead = false;
                pixel_art.reset();
                DisableCursor();
                chat.add_message(spawned_at_bed ? "[Supervivencia] ¡Has reaparecido en tu cama!"
                                                : "[Supervivencia] ¡Has reaparecido en la superficie!");
            }
        }

        EndDrawing();

        // Restore physical camera position
        camera.position = gs.curr_player_pos;
        camera.target = Vector3Add(camera.position, cam_forward);
    }

    close_world();
    MenuMain::unload_panorama();

    g_gpu_mc = nullptr;
    gpu_mc.shutdown();

    ItemModel3D::get().cleanup();
    MobRegistry::unload_textures();
    ReloadPlayerSkinTexture();
    texture_atlas.cleanup();
    pixel_art.shutdown();
    unload_scene_rt();
    if (postProcessShader.id != 0) UnloadShader(postProcessShader);
    if (terrainSolidShader.id != 0) UnloadShader(terrainSolidShader);
    if (terrainPlantsShader.id != 0) UnloadShader(terrainPlantsShader);
    if (waterShader.id != 0) UnloadShader(waterShader);
    if (waterDepthShader.id != 0) UnloadShader(waterDepthShader);
    if (skyboxShader.id != 0) UnloadShader(skyboxShader);

    g_cozy_system.cleanup();
    KenneyUI::cleanup();
    AudioManager::get().cleanup();
    gpu_ctx.shutdown();
    Chunk::flush_gl_delete_queue(0);
    CloseWindow();
    return 0;
}
