#pragma once
#include <functional>
#include <string>
#include <raylib.h>
#include "gpu/GpuContext.hpp"
#include "rendering/PixelArtRenderer.hpp"

class GpuMarchingCubes;
class TextureAtlasManager;
class CozySystem;
class World;

struct CliOptions {
    GpuBackendPref backend_pref = GpuBackendPref::Auto;
    bool gpu_info = false;
    bool gpu_test = false;
    bool cpu_meshing = false;
    bool verify_gpu_mc = false;
    bool verify_codec = false;
    bool verify_save = false;
    bool verify_mobs = false;
    bool verify_trees = false;
    bool verify_structures = false;
    bool verify_farming = false;
    bool capture_panorama = false;
    std::string panorama_dir = "assets/panorama";
    bool panorama_custom_dir = false;
    bool capture_mobs = false;
    std::string capture_mobs_out = "capture_mobs.png";
    std::string capture_hand_out;
    std::string capture_held_dir;
    bool capture_pixelart = false;
    std::string capture_pixelart_dir = "capture_pixelart";
    bool capture_armor = false;
    std::string capture_armor_dir = "capture_armor";
    bool capture_structures = false;
    std::string capture_structures_dir = "capture_structures";
};

struct CaptureContext {
    TextureAtlasManager& texture_atlas;
    Shader terrain_solid_shader;
    Shader terrain_plants_shader;
    Shader water_shader;
    Shader water_depth_shader;
    Shader skybox_shader;
    Shader postprocess_shader;
    Material mat_solid;
    Material mat_plants;
    Material mat_water;
    Material mat_water_depth;
    GpuContext& gpu_ctx;
    GpuMarchingCubes& gpu_mc;
    CozySystem& cozy_system;
    RenderTexture2D& scene_rt;
    std::function<void(int, int)> ensure_scene_rt;
    std::function<void()> unload_scene_rt;
};

namespace CliTools {
    CliOptions parse_args(int argc, char** argv);
    PixelArtRenderer::SanitizeOriginFn make_sanitize_origin(World& w);
    // Devuelve -1 si no se invoco ningun comando CLI headless; >= 0 con el codigo de salida en caso contrario.
    int run_headless(const CliOptions& opts, GpuContext& gpu_ctx, bool& gpu_ok);
    // Devuelve -1 si no se invoco ninguna captura CLI; >= 0 con el codigo de salida en caso contrario.
    int run_captures(const CliOptions& opts, const CaptureContext& ctx);
}
