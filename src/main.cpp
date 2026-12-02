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
#include "ui/MenuResourcePacks.hpp"
#include "data/ResourcePackManager.hpp"
#include "rendering/Raycast.hpp"
#include "rendering/Skybox.hpp"
#include "rendering/Viewmodel.hpp"
#include "rendering/BlockHighlight.hpp"
#include "rendering/CelestialRenderer.hpp"
#include "rendering/ChunkDebugDraw.hpp"
#include "ui/DebugOverlay.hpp"
#include "gameplay/PlayerSaveData.hpp"
#include "gameplay/PlayerPhysics.hpp"
#include "core/AudioManager.hpp"
#include "gpu/GpuContext.hpp"
#include "gpu/GpuMarchingCubes.hpp"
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

int main(int argc, char** argv) {
    GpuBackendPref backend_pref = GpuBackendPref::Auto;
    if (const char* env_backend = std::getenv("SVE_GPU_BACKEND")) {
        backend_pref = GpuContext::parse_backend_pref(env_backend);
    }
    bool cli_gpu_info = false;
    bool cli_gpu_test = false;
    bool cli_cpu_meshing = false;
    bool cli_verify_gpu_mc = false;
    bool cli_verify_codec = false;
    bool cli_verify_mobs = false;
    bool cli_capture_panorama = false;
    std::string cli_panorama_dir = "assets/panorama";
    bool cli_panorama_custom_dir = false;
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--gpu-info") {
            cli_gpu_info = true;
        } else if (arg == "--gpu-test") {
            cli_gpu_test = true;
        } else if (arg == "--cpu-meshing") {
            cli_cpu_meshing = true;
        } else if (arg == "--verify-gpu-mc") {
            cli_verify_gpu_mc = true;
        } else if (arg == "--verify-codec") {
            cli_verify_codec = true;
        } else if (arg == "--verify-mobs") {
            cli_verify_mobs = true;
        } else if (arg == "--capture-panorama") {
            cli_capture_panorama = true;
        } else if (arg.rfind("--capture-panorama=", 0) == 0) {
            cli_capture_panorama = true;
            cli_panorama_dir = arg.substr(19);
            cli_panorama_custom_dir = true;
        } else if (arg.rfind("--backend=", 0) == 0) {
            backend_pref = GpuContext::parse_backend_pref(arg.substr(10));
        }
    }

    if (cli_verify_codec) {
        return ChunkCodec::run_self_test() ? 0 : 1;
    }
    if (cli_verify_mobs) {
        return MobRegistry::run_self_test() ? 0 : 1;
    }

    GpuContext gpu_ctx;
    bool gpu_ok = gpu_ctx.init(backend_pref);
    if (cli_gpu_info || cli_gpu_test) {
        if (!gpu_ok) {
            std::cerr << "[GPU] Could not initialize wgpu-native GPU context." << std::endl;
            return 1;
        }
        const auto& s = gpu_ctx.summary();
        std::cout << "Adapter: " << s.name << "\n"
                  << "Vendor: " << (s.vendor.empty() ? "N/A" : s.vendor) << "\n"
                  << "Backend: " << s.backend_name << "\n"
                  << "DeviceType: " << s.device_type_name << "\n"
                  << "Tier: " << GpuContext::tier_name(s.tier) << "\n"
                  << "MaxBufferSize: " << s.max_buffer_size << "\n"
                  << "MaxStorageBindingSize: " << s.max_storage_buffer_binding_size << "\n"
                  << "MaxComputeWorkgroupsPerDim: " << s.max_compute_workgroups_per_dim << "\n"
                  << "MaxComputeInvocationsPerWorkgroup: " << s.max_compute_invocations_per_workgroup << std::endl;
        if (cli_gpu_test) {
            std::string report;
            bool passed = gpu_ctx.run_compute_selftest(report);
            std::cout << report << std::endl;
            gpu_ctx.shutdown();
            return passed ? 0 : 1;
        }
        gpu_ctx.shutdown();
        return 0;
    }

    if (cli_verify_gpu_mc) {
        if (!gpu_ok) {
            std::cerr << "[VERIFY GPU MC] Could not initialize wgpu-native GPU context." << std::endl;
            return 1;
        }
        BlockRegistry::load_all("assets/data");
    MobRegistry::load_textures();
    MenuOptions::load_settings();
        GpuMarchingCubes gpu_mc_test;
        if (!gpu_mc_test.init(gpu_ctx, "assets/shaders/compute_marching_cubes.wgsl")) {
            std::cerr << "[VERIFY GPU MC] Failed to initialize GpuMarchingCubes on "
                      << gpu_ctx.summary().backend_name << std::endl;
            gpu_ctx.shutdown();
            return 1;
        }

        const int sx = CHUNK_SIZE + 1;
        const int sy = GRID_Y;
        const int sz = CHUNK_SIZE + 1;
        std::vector<Config::VoxelData> test_vox(sx * sy * sz);
        std::vector<uint8_t> test_light(sx * sy * sz, 0);
        std::vector<Color> test_grass_tint(sx * sz, Color{ 102, 187, 68, 255 });
        std::vector<Color> test_foliage_tint(sx * sz, Color{ 51, 153, 34, 255 });

        for (int x = 0; x < sx; ++x) {
            for (int z = 0; z < sz; ++z) {
                test_grass_tint[z * sx + x] = Color{
                    (unsigned char)(50 + ((x + z) & 15)),
                    (unsigned char)(160 + z * 3),
                    (unsigned char)(60 + x * 4),
                    255
                };
                test_foliage_tint[z * sx + x] = Color{
                    (unsigned char)(30 + ((x * z) & 15)),
                    (unsigned char)(140 + x * 4),
                    (unsigned char)(40 + z * 3),
                    255
                };
                float h = 62.0f + std::sin(x * 0.45f) * 2.2f + std::cos(z * 0.4f) * 1.8f;
                for (int y = 0; y < sy; ++y) {
                    size_t idx = (size_t)y * (size_t)(sx * sz) + (size_t)z * (size_t)sx + (size_t)x;
                    float d = h - (float)y;
                    uint8_t blk = Config::AIR;
                    if (d > 0.0f) {
                        if (y < 59) blk = Config::STONE;
                        else if (y < 61) blk = Config::DIRT;
                        else blk = Config::GRASS;
                    }
                    // Add a transparent foliage cluster and a water corner for transparent pass coverage
                    if (x >= 10 && x <= 14 && z >= 10 && z <= 14 && y >= 66 && y <= 70) {
                        d = 0.75f - (float)(std::abs(x - 12) + std::abs(y - 68) + std::abs(z - 12)) * 0.25f;
                        if (d > 0.0f) blk = Config::LEAVES;
                    }
                    uint8_t water = (y <= 60 && d <= 0.0f) ? 8 : 0;
                    test_vox[idx] = Config::VoxelData{ d, blk, water, 0 };
                    uint8_t sky = (uint8_t)((x + y * 3 + z * 5) & 0x0F);
                    uint8_t block_l = (uint8_t)((x * 2 + z) & 0x0F);
                    test_light[idx] = (uint8_t)((block_l << 4) | sky);
                }
            }
        }

        std::vector<Vector3> cpu_sv, cpu_sn, gpu_sv, gpu_sn;
        std::vector<Vector2> cpu_su1, cpu_su2, gpu_su1, gpu_su2;
        std::vector<Color> cpu_sc, gpu_sc;
        std::vector<Vector3> cpu_tv, cpu_tn, gpu_tv, gpu_tn;
        std::vector<Vector2> cpu_tu1, cpu_tu2, gpu_tu1, gpu_tu2;
        std::vector<Color> cpu_tc, gpu_tc;

        mc::generate(test_vox.data(), nullptr, sx, sy, sz, ISO_SURFACE, Config::GRASS,
                     cpu_sv, cpu_sn, cpu_su1, cpu_su2, cpu_sc,
                     cpu_tv, cpu_tn, cpu_tu1, cpu_tu2, cpu_tc,
                     0.0f, 0.0f, 0, 1, test_grass_tint.data(), test_foliage_tint.data(), test_light.data(),
                     48, 80);

        bool gpu_ran = gpu_mc_test.generate(
            test_vox.data(), sx, sy, sz, ISO_SURFACE, Config::GRASS,
            gpu_sv, gpu_sn, gpu_su1, gpu_su2, gpu_sc,
            gpu_tv, gpu_tn, gpu_tu1, gpu_tu2, gpu_tc,
            1, test_grass_tint.data(), test_foliage_tint.data(), test_light.data(),
            48, 80, true);

        bool pass = gpu_ran &&
                    cpu_sv.size() == gpu_sv.size() &&
                    cpu_sn.size() == gpu_sn.size() &&
                    cpu_su1.size() == gpu_su1.size() &&
                    cpu_su2.size() == gpu_su2.size() &&
                    cpu_sc.size() == gpu_sc.size() &&
                    cpu_tv.size() == gpu_tv.size() &&
                    cpu_tn.size() == gpu_tn.size() &&
                    cpu_tu1.size() == gpu_tu1.size() &&
                    cpu_tu2.size() == gpu_tu2.size() &&
                    cpu_tc.size() == gpu_tc.size();

        struct TriVert {
            Vector3 p;
            Vector3 n;
            Vector2 u1;
            Vector2 u2;
            Color c;
        };
        struct TriRecord {
            TriVert v[3];
            long long qk[3][5];
            uint32_t col_key[3];
        };
        auto pack_col = [](Color c) -> uint32_t {
            return (uint32_t)c.r | ((uint32_t)c.g << 8) | ((uint32_t)c.b << 16) | ((uint32_t)c.a << 24);
        };
        auto build_sorted_tris = [&](const std::vector<Vector3>& p, const std::vector<Vector3>& n,
                                     const std::vector<Vector2>& u1, const std::vector<Vector2>& u2,
                                     const std::vector<Color>& c) {
            std::vector<TriRecord> tris;
            size_t nt = p.size() / 3;
            tris.reserve(nt);
            for (size_t t = 0; t < nt; ++t) {
                TriRecord tr;
                for (int k = 0; k < 3; ++k) {
                    size_t idx = t * 3 + k;
                    tr.v[k] = { p[idx], n[idx], u1[idx], u2[idx], c[idx] };
                    tr.qk[k][0] = std::llround(p[idx].x * 1000.0);
                    tr.qk[k][1] = std::llround(p[idx].y * 1000.0);
                    tr.qk[k][2] = std::llround(p[idx].z * 1000.0);
                    tr.qk[k][3] = std::llround(u1[idx].x * 1000.0);
                    tr.qk[k][4] = std::llround(u1[idx].y * 1000.0);
                    tr.col_key[k] = pack_col(c[idx]);
                }
                tris.push_back(tr);
            }
            std::sort(tris.begin(), tris.end(), [](const TriRecord& a, const TriRecord& b) {
                for (int k = 0; k < 3; ++k) {
                    for (int f = 0; f < 5; ++f) {
                        if (a.qk[k][f] != b.qk[k][f]) return a.qk[k][f] < b.qk[k][f];
                    }
                }
                for (int k = 0; k < 3; ++k) {
                    if (a.col_key[k] != b.col_key[k]) return a.col_key[k] < b.col_key[k];
                }
                return false;
            });
            return tris;
        };

        float max_delta_pos = 0.0f;
        float max_delta_norm = 0.0f;
        float max_delta_uv = 0.0f;
        int max_color_rgb_delta = 0;
        int alpha_mismatches = 0;
        int color_mismatches = 0;
        int first_mismatch_tri = -1;
        auto check_pass = [&](const std::vector<Vector3>& cv, const std::vector<Vector3>& gv,
                              const std::vector<Vector3>& cn, const std::vector<Vector3>& gn,
                              const std::vector<Vector2>& cu1, const std::vector<Vector2>& gu1,
                              const std::vector<Vector2>& cu2, const std::vector<Vector2>& gu2,
                              const std::vector<Color>& cc, const std::vector<Color>& gc) {
            if (!pass) return;
            auto ca = build_sorted_tris(cv, cn, cu1, cu2, cc);
            auto ga = build_sorted_tris(gv, gn, gu1, gu2, gc);
            for (size_t t = 0; t < ca.size(); ++t) {
                for (int k = 0; k < 3; ++k) {
                    const auto& A = ca[t].v[k];
                    const auto& B = ga[t].v[k];
                    float dp = std::max({ std::fabs(A.p.x - B.p.x), std::fabs(A.p.y - B.p.y), std::fabs(A.p.z - B.p.z) });
                    float dn = std::max({ std::fabs(A.n.x - B.n.x), std::fabs(A.n.y - B.n.y), std::fabs(A.n.z - B.n.z) });
                    float du = std::max({ std::fabs(A.u1.x - B.u1.x), std::fabs(A.u1.y - B.u1.y),
                                          std::fabs(A.u2.x - B.u2.x), std::fabs(A.u2.y - B.u2.y) });
                    if (dp > max_delta_pos) max_delta_pos = dp;
                    if (dn > max_delta_norm) max_delta_norm = dn;
                    if (du > max_delta_uv) max_delta_uv = du;
                    int dr = std::abs((int)A.c.r - (int)B.c.r);
                    int dg = std::abs((int)A.c.g - (int)B.c.g);
                    int db = std::abs((int)A.c.b - (int)B.c.b);
                    int drgb = std::max({ dr, dg, db });
                    if (drgb > max_color_rgb_delta) max_color_rgb_delta = drgb;
                    bool alpha_bad = (A.c.a != B.c.a);
                    if (alpha_bad) alpha_mismatches++;
                    if (drgb > 0 || alpha_bad) {
                        if (color_mismatches == 0) {
                            std::cout << "  [FIRST COLOR DELTA tri " << t << " v" << k << "] "
                                      << "col=(" << (int)A.c.r << "," << (int)A.c.g << "," << (int)A.c.b << "," << (int)A.c.a << ") vs ("
                                      << (int)B.c.r << "," << (int)B.c.g << "," << (int)B.c.b << "," << (int)B.c.a << ")\n";
                        }
                        color_mismatches++;
                    }
                    bool hard_fail = (dp > 1e-4f || dn > 1e-3f || du > 1e-4f || alpha_bad || drgb > 1);
                    if (hard_fail && first_mismatch_tri < 0) {
                        first_mismatch_tri = (int)t;
                        std::cout << "  [MISMATCH tri " << t << " v" << k << "] "
                                  << "pos=(" << A.p.x << "," << A.p.y << "," << A.p.z << ") vs (" << B.p.x << "," << B.p.y << "," << B.p.z << ") "
                                  << "n=(" << A.n.x << "," << A.n.y << "," << A.n.z << ") vs (" << B.n.x << "," << B.n.y << "," << B.n.z << ") "
                                  << "uv1=(" << A.u1.x << "," << A.u1.y << ") vs (" << B.u1.x << "," << B.u1.y << ") "
                                  << "uv2=(" << A.u2.x << "," << A.u2.y << ") vs (" << B.u2.x << "," << B.u2.y << ") "
                                  << "col=(" << (int)A.c.r << "," << (int)A.c.g << "," << (int)A.c.b << "," << (int)A.c.a << ") vs ("
                                  << (int)B.c.r << "," << (int)B.c.g << "," << (int)B.c.b << "," << (int)B.c.a << ")\n";
                        pass = false;
                    }
                    if (hard_fail) pass = false;
                }
            }
        };
        check_pass(cpu_sv, gpu_sv, cpu_sn, gpu_sn, cpu_su1, gpu_su1, cpu_su2, gpu_su2, cpu_sc, gpu_sc);
        check_pass(cpu_tv, gpu_tv, cpu_tn, gpu_tn, cpu_tu1, gpu_tu1, cpu_tu2, gpu_tu2, cpu_tc, gpu_tc);

        std::cout << "[VERIFY GPU MC] Backend: " << gpu_ctx.summary().backend_name
                  << " | Adapter: " << gpu_ctx.summary().name << "\n"
                  << "  gpu_ran=" << (gpu_ran ? "true" : "false") << "\n"
                  << "  solid verts CPU=" << cpu_sv.size() << " GPU=" << gpu_sv.size() << "\n"
                  << "  trans verts CPU=" << cpu_tv.size() << " GPU=" << gpu_tv.size() << "\n"
                  << "  max_delta_pos=" << max_delta_pos
                  << " | max_delta_ao_light=" << max_delta_norm
                  << " | max_delta_uv=" << max_delta_uv
                  << " | max_color_rgb_delta=" << max_color_rgb_delta
                  << " | alpha_mismatches=" << alpha_mismatches
                  << " | color_diff_verts=" << color_mismatches << "\n"
                  << "  Status: " << (pass ? "PASS" : "FAIL") << std::endl;

        gpu_mc_test.shutdown();
        gpu_ctx.shutdown();
        return pass ? 0 : 1;
    }

    SetTraceLogLevel(LOG_WARNING);
    if (cli_capture_panorama) {
        SetConfigFlags(FLAG_WINDOW_HIDDEN);
        InitWindow(1024, 1024, "Smooth Voxel Engine Panorama Capture");
    } else {
        InitWindow(1280, 720, "Smooth Voxel Engine C++");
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

    BlockRegistry::load_all("assets/data");
    MobRegistry::load_textures();
    MenuOptions::load_settings();
    
    ResourcePackManager res_pack;
    res_pack.build_defaults(".");

    GpuMarchingCubes gpu_mc;
    if (gpu_ok && gpu_ctx.summary().tier == GpuTier::FullGpuCompute && !cli_cpu_meshing) {
        if (gpu_mc.init(gpu_ctx, "assets/shaders/compute_marching_cubes.wgsl")) {
            g_gpu_mc = &gpu_mc;
            gpu_label += " | MC: GPU";
        } else {
            gpu_label += " | MC: CPU (fallback)";
        }
    } else {
        gpu_label += " | MC: CPU";
    }
    
    Texture2D spritesheet = res_pack.get_tiles_atlas();
    Texture2D spritesheet_items = res_pack.get_items_atlas();
    
    Texture2D tex_sun = res_pack.get_sun();
    Texture2D tex_moon = res_pack.get_moon();
    Texture2D tex_clouds = res_pack.get_clouds();
    Texture2D sky_side = res_pack.get_sky_side();
    Texture2D sky_top = res_pack.get_sky_top();
    Texture2D sky_bottom = res_pack.get_sky_bottom();
    

    Shader terrainSolidShader = LoadShader("assets/shaders/terrain.vs", "assets/shaders/terrain_solid.fs");
    Shader terrainPlantsShader = LoadShader("assets/shaders/terrain.vs", "assets/shaders/terrain.fs");
    Shader waterShader = LoadShader("assets/shaders/water.vs", "assets/shaders/water.fs");
    Shader waterDepthShader = LoadShader("assets/shaders/water_depth.vs", "assets/shaders/water_depth.fs");
    Shader skyboxShader = LoadShader("assets/shaders/skybox.vs", "assets/shaders/skybox.fs");
    
    int skyboxSunDirLoc = GetShaderLocation(skyboxShader, "sunDir");
    int skyboxViewRotLoc = GetShaderLocation(skyboxShader, "viewRotation");
    int skyboxCamPosLoc = GetShaderLocation(skyboxShader, "cameraPos");
    int terrainSolidSunDirLoc = GetShaderLocation(terrainSolidShader, "sunDir");
    int terrainPlantsSunDirLoc = GetShaderLocation(terrainPlantsShader, "sunDir");
    int waterSunDirLoc = GetShaderLocation(waterShader, "sunDir");
    
    int timeLocSolid = GetShaderLocation(terrainSolidShader, "time");
    int camPosLocSolid = GetShaderLocation(terrainSolidShader, "cameraPos");
    int timeLocPlants = GetShaderLocation(terrainPlantsShader, "time");
    int camPosLocPlants = GetShaderLocation(terrainPlantsShader, "cameraPos");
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
    
    Material mat_plants = LoadMaterialDefault();
    mat_plants.shader = terrainPlantsShader;
    mat_plants.maps[MATERIAL_MAP_DIFFUSE].texture = spritesheet;
    
    Material mat_water = LoadMaterialDefault();
    mat_water.shader = waterShader;
    mat_water.maps[MATERIAL_MAP_DIFFUSE].texture = spritesheet;
    mat_water.maps[MATERIAL_MAP_DIFFUSE].color = { 255, 255, 255, 200 };

    Material mat_water_depth = LoadMaterialDefault();
    mat_water_depth.shader = waterDepthShader;

    if (cli_capture_panorama) {
        db = nullptr;
        Config::WORLD_SEED = Config::DEFAULT_WORLD_SEED;
        reseed_global_noise(Config::WORLD_SEED);
        Config::set_render_distance(12);

        World pano_world(mat_solid, mat_plants, mat_water);
        pano_world.mat_water_depth = mat_water_depth;
        g_world = &pano_world;

        Vector3 pano_pos = { -528.0f, 66.0f, -92.0f };
        int pcx = static_cast<int>(std::floor(pano_pos.x / Config::CHUNK_SIZE));
        int pcz = static_cast<int>(std::floor(pano_pos.z / Config::CHUNK_SIZE));

        // Esperar a que todos los chunks alrededor de la camara esten generados, mallados y cargados en VRAM
        const int check_r = 12;
        const int check_r2 = check_r * check_r;
        int waited_iters = 0;
        for (; waited_iters < 1200; ++waited_iters) {
            pano_world.update(pano_pos);
            Chunk::flush_gl_delete_queue(0);
            bool all_done = true;
            for (int dx = -check_r; dx <= check_r && all_done; ++dx) {
                for (int dz = -check_r; dz <= check_r; ++dz) {
                    if (dx * dx + dz * dz > check_r2) continue;
                    Chunk* c = pano_world.get_chunk(pcx + dx, pcz + dz);
                    if (!c || !c->is_ready.load() || c->needs_upload.load() || c->is_dirty.load()) {
                        all_done = false;
                        break;
                    }
                }
            }
            if (all_done) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
        }

        // Asegurar posicion segura sobre la superficie si el terreno fuera alto en el punto elegido
        float surf_y = pano_world.get_spawn_surface_y(pano_pos.x, pano_pos.z);
        if (pano_pos.y < surf_y + 12.0f) {
            pano_pos.y = surf_y + 14.0f;
        }

        std::cout << "[Panorama] Chunks in RAM: " << pano_world.chunk_count()
                  << " | waited iters: " << waited_iters
                  << " | cam: (" << pano_pos.x << ", " << pano_pos.y << ", " << pano_pos.z << ")" << std::endl;

        float day_time = 1.35f;
        float shaderTime = 12.0f;
        float sun_y = std::sin(day_time);
        float dayFactor = std::clamp(sun_y * 2.0f + 0.2f, 0.0f, 1.0f);
        float light_intensity = std::max(0.05f, dayFactor);
        float fogColorVec[3] = {
            (1.0f - dayFactor) * 0.01f + dayFactor * (135.0f / 255.0f),
            (1.0f - dayFactor) * 0.02f + dayFactor * (206.0f / 255.0f),
            (1.0f - dayFactor) * 0.05f + dayFactor * (235.0f / 255.0f)
        };
        float fog_start = Config::get_fog_start();
        float fog_end = Config::get_fog_end();
        Color sky_color = {
            static_cast<unsigned char>(fogColorVec[0] * 255.0f),
            static_cast<unsigned char>(fogColorVec[1] * 255.0f),
            static_cast<unsigned char>(fogColorVec[2] * 255.0f),
            255
        };

        SetShaderValue(mat_solid.shader, timeLocSolid, &shaderTime, SHADER_UNIFORM_FLOAT);
        SetShaderValue(mat_solid.shader, camPosLocSolid, &pano_pos, SHADER_UNIFORM_VEC3);
        SetShaderValue(mat_plants.shader, timeLocPlants, &shaderTime, SHADER_UNIFORM_FLOAT);
        SetShaderValue(mat_plants.shader, camPosLocPlants, &pano_pos, SHADER_UNIFORM_VEC3);
        SetShaderValue(mat_water.shader, timeLocWater, &shaderTime, SHADER_UNIFORM_FLOAT);
        SetShaderValue(mat_water.shader, camPosLocWater, &pano_pos, SHADER_UNIFORM_VEC3);
        SetShaderValue(mat_water_depth.shader, timeLocWaterDepth, &shaderTime, SHADER_UNIFORM_FLOAT);

        SetShaderValue(mat_solid.shader, fogLocSolid, fogColorVec, SHADER_UNIFORM_VEC3);
        SetShaderValue(mat_plants.shader, fogLocPlants, fogColorVec, SHADER_UNIFORM_VEC3);
        SetShaderValue(mat_water.shader, fogLocWater, fogColorVec, SHADER_UNIFORM_VEC3);
        SetShaderValue(mat_solid.shader, fogStartLocSolid, &fog_start, SHADER_UNIFORM_FLOAT);
        SetShaderValue(mat_solid.shader, fogEndLocSolid, &fog_end, SHADER_UNIFORM_FLOAT);
        SetShaderValue(mat_plants.shader, fogStartLocPlants, &fog_start, SHADER_UNIFORM_FLOAT);
        SetShaderValue(mat_plants.shader, fogEndLocPlants, &fog_end, SHADER_UNIFORM_FLOAT);
        SetShaderValue(mat_water.shader, fogStartLocWater, &fog_start, SHADER_UNIFORM_FLOAT);
        SetShaderValue(mat_water.shader, fogEndLocWater, &fog_end, SHADER_UNIFORM_FLOAT);

        mat_solid.maps[MATERIAL_MAP_DIFFUSE].color = WHITE;
        mat_water.maps[MATERIAL_MAP_DIFFUSE].color = { 255, 255, 255, 200 };
        mat_plants.maps[MATERIAL_MAP_DIFFUSE].color = WHITE;

        RenderTexture2D rt = LoadRenderTexture(1024, 1024);
        SetTextureFilter(rt.texture, TEXTURE_FILTER_BILINEAR);

        const Vector3 dirs[6] = {
            {  0.0f,  0.0f,  1.0f }, // 0: +Z
            {  1.0f,  0.0f,  0.0f }, // 1: +X
            {  0.0f,  0.0f, -1.0f }, // 2: -Z
            { -1.0f,  0.0f,  0.0f }, // 3: -X
            {  0.0f,  1.0f,  0.0f }, // 4: +Y
            {  0.0f, -1.0f,  0.0f }  // 5: -Y
        };
        const Vector3 ups[6] = {
            { 0.0f, 1.0f,  0.0f },
            { 0.0f, 1.0f,  0.0f },
            { 0.0f, 1.0f,  0.0f },
            { 0.0f, 1.0f,  0.0f },
            { 0.0f, 0.0f,  1.0f },
            { 0.0f, 0.0f, -1.0f }
        };

        std::filesystem::create_directories(cli_panorama_dir);
        bool also_save_source_assets = (!cli_panorama_custom_dir && std::filesystem::exists("../assets"));
        if (also_save_source_assets) {
            std::filesystem::create_directories("../assets/panorama");
        }

        for (int face = 0; face < 6; ++face) {
            Camera3D face_cam = { 0 };
            face_cam.position = pano_pos;
            face_cam.target = Vector3Add(pano_pos, dirs[face]);
            face_cam.up = ups[face];
            face_cam.fovy = 90.0f;
            face_cam.projection = CAMERA_PERSPECTIVE;

            BeginTextureMode(rt);
            ClearBackground(sky_color);
            rlSetClipPlanes(0.05, static_cast<double>(Config::get_far_clip()));
            BeginMode3D(face_cam);
            DrawCelestialScene(face_cam, day_time, light_intensity, tex_sun, tex_moon, tex_clouds,
                               sky_side, sky_top, sky_bottom, skyboxShader, skyboxSunDirLoc, skyboxViewRotLoc, skyboxCamPosLoc,
                               pano_world.mat_solid, terrainSolidSunDirLoc, pano_world.mat_plants, terrainPlantsSunDirLoc,
                               pano_world.mat_water, waterSunDirLoc);
            pano_world.draw(face_cam, false, true);
            EndMode3D();
            EndTextureMode();

            Image img = LoadImageFromTexture(rt.texture);
            ImageFlipVertical(&img);
            std::string out_file = cli_panorama_dir + "/panorama_" + std::to_string(face) + ".png";
            ExportImage(img, out_file.c_str());
            if (also_save_source_assets) {
                std::string src_file = "../assets/panorama/panorama_" + std::to_string(face) + ".png";
                ExportImage(img, src_file.c_str());
            }
            UnloadImage(img);
            std::cout << "[Panorama] Saved " << out_file << std::endl;
        }

        UnloadRenderTexture(rt);
        pano_world.stop_simulation();
        global_thread_pool.clear_queue();
        global_thread_pool.wait_idle();
        g_gpu_mc = nullptr;
        gpu_mc.shutdown();
        UnloadTexture(spritesheet);
        UnloadTexture(spritesheet_items);
        UnloadTexture(tex_sun);
        UnloadTexture(tex_moon);
        UnloadTexture(tex_clouds);
        UnloadTexture(sky_side);
        UnloadTexture(sky_top);
        UnloadTexture(sky_bottom);
        AudioManager::get().cleanup();
        gpu_ctx.shutdown();
        Chunk::flush_gl_delete_queue(0);
        CloseWindow();
        return 0;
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
        bool spectator_mode = false;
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
    };
    GameState gs;
    std::string active_pack_path = MenuResourcePacks::get_active_pack_path();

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
    };
    std::vector<MiningChip> mining_chips;

    auto block_chip_color = [](uint8_t b) -> Color {
        switch (b) {
            case Config::GRASS:
            case Config::TALL_GRASS:     return Color{76, 158, 52, 255};
            case Config::LEAVES:         return Color{52, 126, 44, 255};
            case Config::DIRT:           return Color{134, 96, 67, 255};
            case Config::SAND:           return Color{219, 207, 163, 255};
            case Config::GRAVEL:         return Color{136, 130, 127, 255};
            case Config::RED_CLAY:       return Color{162, 92, 66, 255};
            case Config::WOOD:
            case Config::PLANKS_CUBE:
            case Config::STAIRS_WOOD:
            case Config::FENCE_WOOD:
            case Config::DOOR_WOOD:
            case Config::CHEST:
            case Config::CRAFTING_TABLE: return Color{156, 122, 74, 255};
            case Config::BIRCH_WOOD:     return Color{216, 212, 200, 255};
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

    auto spawn_mining_chips = [&](Vector3 center, uint8_t block_id, int count, float speed_scale) {
        if (!active_world_ptr || block_id == Config::AIR || Config::is_fluid_block(block_id)) return;
        Color base = block_chip_color(block_id);
        Vector3 to_cam = Vector3Subtract(camera.position, center);
        to_cam = (Vector3LengthSqr(to_cam) > 1e-4f) ? Vector3Normalize(to_cam) : Vector3{0.0f, 1.0f, 0.0f};
        Vector3 origin = {
            center.x + to_cam.x * 0.20f,
            center.y + to_cam.y * 0.20f + 0.08f,
            center.z + to_cam.z * 0.20f
        };
        float spread = 0.16f * speed_scale;
        for (int i = 0; i < count; ++i) {
            float shade = Config::rand_float(0.80f, 1.15f);
            Color c = {
                (unsigned char)std::clamp((int)(base.r * shade), 0, 255),
                (unsigned char)std::clamp((int)(base.g * shade), 0, 255),
                (unsigned char)std::clamp((int)(base.b * shade), 0, 255),
                255
            };
            MiningChip chip;
            chip.pos = {
                origin.x + Config::rand_float(-spread, spread),
                origin.y + Config::rand_float(-spread * 0.6f, spread),
                origin.z + Config::rand_float(-spread, spread)
            };
            if (active_world_ptr->sample_density_trilinear(chip.pos.x, chip.pos.y, chip.pos.z) >= Config::ISO_SURFACE - 0.02f) {
                chip.pos.x += to_cam.x * 0.22f;
                chip.pos.y += to_cam.y * 0.22f + 0.14f;
                chip.pos.z += to_cam.z * 0.22f;
            }
            chip.prev_pos = chip.pos;
            chip.vel = {
                to_cam.x * Config::rand_float(0.8f, 2.1f) * speed_scale + Config::rand_float(-1.5f, 1.5f) * speed_scale,
                Config::rand_float(1.9f, 3.8f) * speed_scale + std::max(0.0f, to_cam.y) * 1.1f,
                to_cam.z * Config::rand_float(0.8f, 2.1f) * speed_scale + Config::rand_float(-1.5f, 1.5f) * speed_scale
            };
            float base_s = Config::rand_float(0.055f, 0.095f) * (speed_scale > 1.0f ? 1.18f : 1.0f);
            chip.scale = {
                base_s * Config::rand_float(0.65f, 1.35f),
                base_s * Config::rand_float(0.55f, 1.15f),
                base_s * Config::rand_float(0.65f, 1.35f)
            };
            chip.rot = Config::rand_float(0.0f, 360.0f);
            chip.rot_speed = Config::rand_float(-260.0f, 260.0f);
            chip.age = 0.0f;
            chip.life = Config::rand_float(0.36f, 0.64f) * (speed_scale > 1.0f ? 1.2f : 1.0f);
            chip.col = c;
            mining_chips.push_back(chip);
        }
        if (mining_chips.size() > 160) {
            mining_chips.erase(mining_chips.begin(), mining_chips.begin() + (mining_chips.size() - 160));
        }
    };

    auto serialize_inv_slot = [](const InventorySlot& s) -> json {
        json sj;
        sj["id"] = s.id;
        sj["count"] = s.count;
        sj["name"] = s.name;
        return sj;
    };

    auto deserialize_inv_slot = [](const json& sj, InventorySlot& s) {
        s.id = sj.value("id", (uint8_t)Config::AIR);
        s.count = sj.value("count", 0);
        s.name = sj.value("name", "");
    };

    struct ContainerSnapshot {
        bool is_furnace = false;
        int x = 0, y = 0, z = 0;
        std::string json_str;
    };

    auto collect_container_snapshots = [&]() -> std::vector<ContainerSnapshot> {
        std::vector<ContainerSnapshot> rows;
        rows.reserve(ui.world_chests.size() + ui.world_furnaces.size());
        for (const auto& [pos, cd] : ui.world_chests) {
            json j;
            j["slots"] = json::array();
            for (const auto& cs : cd.slots) {
                json sj;
                sj["is_tool"] = cs.is_tool;
                if (cs.is_tool) {
                    sj["tool_type"] = (int)cs.tool.type;
                    sj["tool_tier"] = (int)cs.tool.tier;
                    sj["dur_cur"] = cs.tool.durability_current;
                    sj["dur_max"] = cs.tool.durability_max;
                    sj["active"] = cs.tool.active;
                } else {
                    sj["id"] = cs.item.id;
                    sj["count"] = cs.item.count;
                    sj["name"] = cs.item.name;
                }
                j["slots"].push_back(sj);
            }
            auto [cx, cy, cz] = pos;
            rows.push_back({ false, cx, cy, cz, j.dump() });
        }
        for (const auto& [pos, fd] : ui.world_furnaces) {
            json j;
            j["input"] = serialize_inv_slot(fd.input);
            j["fuel"] = serialize_inv_slot(fd.fuel);
            j["output"] = serialize_inv_slot(fd.output);
            j["burn_ticks"] = fd.burn_ticks;
            j["max_burn_ticks"] = fd.max_burn_ticks;
            j["cook_ticks"] = fd.cook_ticks;
            auto [fx, fy, fz] = pos;
            rows.push_back({ true, fx, fy, fz, j.dump() });
        }
        return rows;
    };

    auto write_container_snapshots_sync = [](const std::vector<ContainerSnapshot>& rows) {
        if (!db) return;
        for (const auto& r : rows) {
            const char* sql = r.is_furnace
                ? "INSERT OR REPLACE INTO furnaces (x, y, z, data) VALUES (?, ?, ?, ?)"
                : "INSERT OR REPLACE INTO chests (x, y, z, data) VALUES (?, ?, ?, ?)";
            sqlite3_stmt* stmt = nullptr;
            if (sqlite3_prepare_v2(db, sql, -1, &stmt, 0) == SQLITE_OK) {
                sqlite3_bind_int(stmt, 1, r.x);
                sqlite3_bind_int(stmt, 2, r.y);
                sqlite3_bind_int(stmt, 3, r.z);
                sqlite3_bind_text(stmt, 4, r.json_str.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_step(stmt);
                sqlite3_finalize(stmt);
            }
        }
    };

    auto save_containers_to_db = [&]() {
        write_container_snapshots_sync(collect_container_snapshots());
    };

    auto enqueue_containers_autosave = [&]() {
        auto rows = collect_container_snapshots();
        if (rows.empty()) return;
        DatabaseIO::get().enqueue([rows = std::move(rows), write_container_snapshots_sync]() {
            write_container_snapshots_sync(rows);
        });
    };

    auto load_containers_from_db = [&]() {
        if (!db) return;
        sqlite3_stmt* stmt = nullptr;
        if (sqlite3_prepare_v2(db, "SELECT x, y, z, data FROM chests", -1, &stmt, 0) == SQLITE_OK) {
            while (sqlite3_step(stmt) == SQLITE_ROW) {
                int cx = sqlite3_column_int(stmt, 0);
                int cy = sqlite3_column_int(stmt, 1);
                int cz = sqlite3_column_int(stmt, 2);
                const char* data_str = (const char*)sqlite3_column_text(stmt, 3);
                if (data_str) {
                    try {
                        auto j = json::parse(data_str);
                        ChestData cd;
                        if (j.contains("slots") && j["slots"].is_array()) {
                            int idx = 0;
                            for (const auto& sj : j["slots"]) {
                                if (idx >= 27) break;
                                bool is_tool = sj.value("is_tool", false);
                                cd.slots[idx].is_tool = is_tool;
                                if (is_tool) {
                                    cd.slots[idx].tool.type = (Config::ToolType)sj.value("tool_type", 0);
                                    cd.slots[idx].tool.tier = (Config::ToolTier)sj.value("tool_tier", 0);
                                    cd.slots[idx].tool.durability_current = sj.value("dur_cur", 100);
                                    cd.slots[idx].tool.durability_max = sj.value("dur_max", 100);
                                    cd.slots[idx].tool.active = sj.value("active", true);
                                } else {
                                    deserialize_inv_slot(sj, cd.slots[idx].item);
                                }
                                idx++;
                            }
                        }
                        ui.world_chests[std::make_tuple(cx, cy, cz)] = cd;
                    } catch (...) {}
                }
            }
            sqlite3_finalize(stmt);
        }

        if (sqlite3_prepare_v2(db, "SELECT x, y, z, data FROM furnaces", -1, &stmt, 0) == SQLITE_OK) {
            while (sqlite3_step(stmt) == SQLITE_ROW) {
                int fx = sqlite3_column_int(stmt, 0);
                int fy = sqlite3_column_int(stmt, 1);
                int fz = sqlite3_column_int(stmt, 2);
                const char* data_str = (const char*)sqlite3_column_text(stmt, 3);
                if (data_str) {
                    try {
                        auto j = json::parse(data_str);
                        FurnaceData fd;
                        if (j.contains("input")) deserialize_inv_slot(j["input"], fd.input);
                        if (j.contains("fuel")) deserialize_inv_slot(j["fuel"], fd.fuel);
                        if (j.contains("output")) deserialize_inv_slot(j["output"], fd.output);
                        fd.burn_ticks = j.value("burn_ticks", 0);
                        fd.max_burn_ticks = j.value("max_burn_ticks", 0);
                        fd.cook_ticks = j.value("cook_ticks", 0);
                        ui.world_furnaces[std::make_tuple(fx, fy, fz)] = fd;
                    } catch (...) {}
                }
            }
            sqlite3_finalize(stmt);
        }
    };

    auto close_world = [&]() {
        if (active_world_ptr) {
            save_player_data(save_dir, camera, ui, gs.day_time, gs.health);
            active_world_ptr->stop_simulation();
            global_thread_pool.clear_queue();
            active_world_ptr->save_all();
            global_thread_pool.wait_idle();
            DatabaseIO::get().wait_idle();
            save_containers_to_db();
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
        std::string meta_path = save_dir + "/world.json";
        if (std::filesystem::exists(meta_path)) {
            std::ifstream ifs(meta_path);
            if (ifs.is_open()) {
                try {
                    json mj;
                    ifs >> mj;
                    display_name = mj.value("name", display_name);
                } catch (...) {}
            }
        }
        MenuWorlds::write_world_metadata(save_dir, display_name, world_seed);

        Config::WORLD_SEED = world_seed;
        reseed_global_noise(world_seed);

        if (sqlite3_open_v2((save_dir + "/chunks.db").c_str(), &db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX, nullptr) == SQLITE_OK) {
            sqlite3_exec(db, "PRAGMA journal_mode=WAL;", 0, 0, 0);
            sqlite3_exec(db, "PRAGMA synchronous=NORMAL;", 0, 0, 0);
            sqlite3_exec(db, "CREATE TABLE IF NOT EXISTS chunks (cx INTEGER, cz INTEGER, chunk_data BLOB, PRIMARY KEY(cx, cz))", 0, 0, 0);
            sqlite3_exec(db, "CREATE TABLE IF NOT EXISTS chests (x INTEGER, y INTEGER, z INTEGER, data TEXT, PRIMARY KEY(x, y, z))", 0, 0, 0);
            sqlite3_exec(db, "CREATE TABLE IF NOT EXISTS furnaces (x INTEGER, y INTEGER, z INTEGER, data TEXT, PRIMARY KEY(x, y, z))", 0, 0, 0);
            DatabaseIO::get().init_world_index(save_dir + "/chunks.db", db);
        }

        ui.reset_for_world();
        chat.clear();
        item_drops.clear();
        mining_chips.clear();
        mob_system.clear();
        gs = GameState{};
        load_containers_from_db();

        active_world_ptr = std::make_unique<World>(mat_solid, mat_plants, mat_water);
        active_world_ptr->mat_water_depth = mat_water_depth;
        g_world = active_world_ptr.get();

        camera.position = { 0.0f, 100.0f, 0.0f };
        camera.target = { 0.0f, 100.0f, 1.0f };
        camera.up = { 0.0f, 1.0f, 0.0f };
        load_player_data(save_dir, camera, ui, gs.day_time, gs.health);

        active_world_ptr->update(camera.position);
        if (camera.position.y >= 85.0f) {
            float surface_y = active_world_ptr->get_spawn_surface_y(camera.position.x, camera.position.z);
            camera.position.y = surface_y + Config::PLAYER_EYE_HEIGHT;
            camera.target.y = camera.position.y;
        }
        gs.player_vel_y = 0.0f;
        gs.is_grounded = true;
        gs.has_landed_initial = false;
        gs.prev_player_pos = camera.position;
        gs.curr_player_pos = camera.position;
        gs.prev_smooth_step_offset = 0.0f;

        menu.in_world = true;
        menu.root_menu = MENU_PAUSED;
        menu.wants_play_world = false;
        menu.close();
    };

    MenuWorlds::scan_worlds();
    menu.open_main();

    while (!WindowShouldClose()) {
        float dt_frame = std::min(GetFrameTime(), 0.25f);
        bool ray_hit_valid = false;
        bool aiming_at_mob = false;
        float attack_charge = 1.0f;
        Vector3 hit = {0}, target_solid = {0}, target_empty = {0};

        if (IsKeyPressed(KEY_ESCAPE)) {
            if (menu.is_paused()) {
                if (menu.state != MENU_MAIN) {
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
        
        std::string current_pack = MenuResourcePacks::get_active_pack_path();
        if (current_pack != active_pack_path || (current_pack.empty() && res_pack.get_is_active()) || (!current_pack.empty() && !res_pack.get_is_active() && current_pack != res_pack.get_active_pack_path())) {
            active_pack_path = current_pack;
            auto reload_textures = [&]() {
                spritesheet = res_pack.get_tiles_atlas();
                spritesheet_items = res_pack.get_items_atlas();
                tex_sun = res_pack.get_sun();
                tex_moon = res_pack.get_moon();
                tex_clouds = res_pack.get_clouds();
                sky_side = res_pack.get_sky_side();
                sky_top = res_pack.get_sky_top();
                sky_bottom = res_pack.get_sky_bottom();
                mat_solid.maps[MATERIAL_MAP_DIFFUSE].texture = spritesheet;
                mat_plants.maps[MATERIAL_MAP_DIFFUSE].texture = spritesheet;
                mat_water.maps[MATERIAL_MAP_DIFFUSE].texture = spritesheet;
                ui.spritesheet = spritesheet;
                ui.spritesheet_items = spritesheet_items;
                if (g_gpu_mc && g_gpu_mc->is_enabled()) {
                    g_gpu_mc->refresh_block_meta();
                }
                if (active_world_ptr) {
                    active_world_ptr->mat_solid.maps[MATERIAL_MAP_DIFFUSE].texture = spritesheet;
                    active_world_ptr->mat_plants.maps[MATERIAL_MAP_DIFFUSE].texture = spritesheet;
                    active_world_ptr->mat_water.maps[MATERIAL_MAP_DIFFUSE].texture = spritesheet;
                    active_world_ptr->invalidate_all_meshes();
                }
            };
            if (!current_pack.empty()) {
                if (res_pack.apply_pack(current_pack)) {
                    reload_textures();
                    if (active_world_ptr) chat.add_message("Paquete de recursos aplicado!");
                }
            } else {
                res_pack.clear_pack();
                reload_textures();
                if (active_world_ptr) chat.add_message("Texturas por defecto restauradas");
            }
        }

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
            ui.tool_inventory.clear();
            ui.selected_tool_idx = -1;
            ui.slots[0].count = 0; ui.slots[0].id = Config::AIR; ui.slots[0].name = "";
        };

        auto apply_damage = [&](int amount, const std::string& reason) {
            if (gs.spectator_mode || gs.is_dead || gs.hurt_timer > 0.0f || amount <= 0) return;
            gs.health -= amount;
            gs.hurt_timer = 0.4f;
            gs.hurt_flash_timer = 0.25f;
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
            if (IsKeyPressed(KEY_SPACE)) {
                gs.jump_queued = true;
            }
            if (IsKeyPressed(KEY_Q)) {
                Vector3 forward_dir = Vector3Normalize(Vector3Subtract(camera.target, camera.position));
                Vector3 throw_pos = Vector3Add(camera.position, Vector3Scale(forward_dir, 0.6f));
                Vector3 throw_vel = Vector3Add(Vector3Scale(forward_dir, 5.0f), Vector3{ 0.0f, 2.0f, 0.0f });

                if (ui.selected_slot == 0) {
                    ToolSlot* tool = ui.get_active_tool();
                    if (tool && tool->durability_current > 0) {
                        item_drops.spawn_tool(throw_pos, tool->type, tool->tier, tool->durability_current, throw_vel, 0.8f);
                        ui.remove_active_tool();
                    }
                } else if (ui.selected_slot > 0 && ui.selected_slot < (int)ui.slots.size()) {
                    if (ui.slots[ui.selected_slot].count > 0 && ui.slots[ui.selected_slot].id != Config::AIR) {
                        bool is_item = (ui.slots[ui.selected_slot].id == 254);
                        int actual_id = is_item ? ui.resolve_item_id(ui.slots[ui.selected_slot]) : (int)ui.slots[ui.selected_slot].id;
                        ui.consume_held_item();
                        if (actual_id >= 0) {
                            item_drops.spawn(throw_pos, (uint8_t)actual_id, is_item, 1, throw_vel, 0.8f);
                        }
                    }
                }
            }

            // Rotacion de camara libre por frame (independiente de los 20 TPS para punteria fluida)
            Vector2 mouse_delta = GetMouseDelta();
            float mouse_sensitivity = 0.15f;
            Vector3 rotation = { mouse_delta.x * mouse_sensitivity, mouse_delta.y * mouse_sensitivity, 0.0f };
            UpdateCameraPro(&camera, Vector3{ 0.0f, 0.0f, 0.0f }, rotation, 0.0f);

            Vector3 forward = Vector3Normalize(Vector3Subtract(camera.target, camera.position));
            ray_hit_valid = VoxelRaycastSmooth(world, camera.position, forward, 4.5f, hit, target_solid, target_empty);
            MobHitResult mob_aim = mob_system.raycast(camera.position, forward, 4.2f);
            float block_dist = ray_hit_valid ? Vector3Distance(camera.position, hit) : 999.0f;
            aiming_at_mob = mob_aim.hit && mob_aim.dist <= block_dist + 0.15f;

            // === MARTILLO: alternar modo Aplanar / Densidad con R o Click Derecho ===
            if (ui.selected_slot == 0) {
                ToolSlot* ht = ui.get_active_tool();
                if (ht && ht->type == TOOL_HAMMER) {
                    bool toggle = IsKeyPressed(KEY_R);
                    if (!toggle && IsMouseButtonPressed(MOUSE_RIGHT_BUTTON)) {
                        uint8_t lb = ray_hit_valid ? world.get_block((int)std::round(target_solid.x), (int)std::round(target_solid.y), (int)std::round(target_solid.z)) : (uint8_t)Config::AIR;
                        bool is_interactive = (lb == Config::CHEST || lb == Config::CRAFTING_TABLE ||
                                               lb == Config::FURNACE || lb == Config::DOOR_WOOD);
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

            // === CUBO DE AGUA: Click derecho recoge agua fuente o la vierte a cualquier altura ===
            if (IsMouseButtonPressed(MOUSE_RIGHT_BUTTON) && ui.selected_slot > 0 &&
                ui.selected_slot < (int)ui.slots.size() && ui.slots[ui.selected_slot].count > 0 &&
                ui.slots[ui.selected_slot].id == 254) {
                int held_item = ui.resolve_item_id(ui.slots[ui.selected_slot]);
                auto swap_held_bucket = [&](uint8_t new_item) {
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
                                           look_b == Config::FURNACE || look_b == Config::DOOR_WOOD);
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
                        if (held_tool->type == TOOL_SWORD) {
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
                        if (held_tool) {
                            held_tool->durability_current--;
                            if (held_tool->durability_current <= 0) ui.remove_active_tool();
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
            if (ray_hit_valid) {
                // === SLOT 0: HERRAMIENTAS ===
                if (ui.selected_slot == 0) {
                    // Iniciar o continuar minado al presionar o mantener click (con cooldown estilo Minecraft)
                    if (!attacked_mob && !aiming_at_mob && IsMouseButtonDown(MOUSE_LEFT_BUTTON) && !gs.is_mining && (IsMouseButtonPressed(MOUSE_LEFT_BUTTON) || gs.mining_cooldown <= 0)) {
                        uint8_t target_block = world.get_block(target_solid.x, target_solid.y, target_solid.z);
                        if (target_block != AIR && !Config::is_fluid_block(target_block)) {
                            gs.mining_progress = 0.0f;
                            gs.mining_target = hit;
                            // Guardar coordenadas enteras del bloque para comparar
                            gs.mining_block.x = (float)(int)target_solid.x;
                            gs.mining_block.y = (float)(int)target_solid.y;
                            gs.mining_block.z = (float)(int)target_solid.z;
                            gs.is_mining = true;
                            gs.mining_hit_timer = 0.0f;
                            AudioManager::get().play_hit(target_block);
                            spawn_mining_chips(hit, target_block, 4, 0.85f);
                        }
                    }
                    
                    // Cancelar minado si apunta a otro bloque (comparar coordenadas enteras)
                    if (gs.is_mining) {
                        int bx = (int)target_solid.x;
                        int by = (int)target_solid.y;
                        int bz = (int)target_solid.z;
                        if (bx != (int)gs.mining_block.x || by != (int)gs.mining_block.y || bz != (int)gs.mining_block.z) {
                            gs.mining_progress = 0.0f;
                            gs.is_mining = false;
                        } else {
                            gs.mining_target = hit;
                        }
                    }
                    
                    // Reset al soltar click
                    if (IsMouseButtonReleased(MOUSE_LEFT_BUTTON)) {
                        gs.mining_progress = 0.0f;
                        gs.is_mining = false;
                        gs.mining_cooldown = 0;
                    }
                }
                // === SLOTS 1-9: COLOCAR BLOQUES O INTERACTUAR ===
                else if (ui.selected_slot != 0) {
                    if (!attacked_mob && IsMouseButtonPressed(MOUSE_LEFT_BUTTON)) {
                        uint8_t held_id = ui.slots[ui.selected_slot].id;
                        if (ui.slots[ui.selected_slot].count > 0 && held_id != 254 && held_id != Config::AIR && Config::BLOCKS.find(held_id) != Config::BLOCKS.end()) {
                            uint8_t rot = 0;
                            if (std::abs(forward.z) >= std::abs(forward.x)) {
                                rot = (forward.z > 0.0f) ? 2 : 0; // Si el player mira al Sur (+Z), el bloque mira al Norte (2) hacia el player. Si mira al Norte (-Z), el bloque mira al Sur (0).
                            } else {
                                rot = (forward.x > 0.0f) ? 1 : 3; // Si el player mira al Este (+X), el bloque mira al Oeste (1) hacia el player. Si mira al Oeste (-X), el bloque mira al Este (3).
                            }
                            if (ui.slots[ui.selected_slot].id == Config::DOOR_WOOD) {
                                if (target_empty.y + 1 < Config::GRID_Y && world.get_block(target_empty.x, target_empty.y + 1, target_empty.z) == Config::AIR) {
                                    world.set_block(target_empty.x, target_empty.y, target_empty.z, Config::DOOR_WOOD, rot);
                                    world.set_block(target_empty.x, target_empty.y + 1, target_empty.z, Config::DOOR_WOOD, rot | 8);
                                    AudioManager::get().play_place(Config::DOOR_WOOD);
                                    ui.consume_held_item();
                                } else {
                                    chat.add_message("[Puerta] Requiere 2 bloques de altura libre para colocarse.");
                                }
                            } else {
                                uint8_t place_id = ui.slots[ui.selected_slot].id;
                                uint8_t place_rot = rot;
                                if (place_id == Config::LEAVES) {
                                    place_rot |= 0x10; // Persistente: hojas colocadas por el jugador no desaparecen
                                }
                                world.set_block(target_empty.x, target_empty.y, target_empty.z, place_id, place_rot);
                                AudioManager::get().play_place(place_id);
                                ui.consume_held_item();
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
                    if (look_b == Config::CHEST) {
                        interacted = true;
                        AudioManager::get().play(SoundType::CHEST_OPEN);
                        ui.open_chest({ (float)bx, (float)by, (float)bz });
                    } else if (look_b == Config::CRAFTING_TABLE) {
                        interacted = true;
                        AudioManager::get().play(SoundType::STEP_WOOD);
                        ui.open_crafting_table({ (float)bx, (float)by, (float)bz });
                    } else if (look_b == Config::FURNACE) {
                        interacted = true;
                        AudioManager::get().play(SoundType::STEP_STONE);
                        ui.open_furnace({ (float)bx, (float)by, (float)bz });
                    } else if (look_b == Config::DOOR_WOOD) {
                        interacted = true;
                        uint8_t rot = world.get_rotation(bx, by, bz);
                        uint8_t new_rot = rot ^ 4; // Toggle open/close bit
                        world.set_block(bx, by, bz, Config::DOOR_WOOD, new_rot);
                        bool is_opening = !(new_rot & 4);
                        if (is_opening) AudioManager::get().play(SoundType::DOOR_OPEN);
                        else AudioManager::get().play(SoundType::DOOR_CLOSE);

                        if (by + 1 < Config::GRID_Y && world.get_block(bx, by + 1, bz) == Config::DOOR_WOOD) {
                            uint8_t top_rot = world.get_rotation(bx, by + 1, bz);
                            world.set_block(bx, by + 1, bz, Config::DOOR_WOOD, (top_rot & ~4) | (new_rot & 4));
                        } else if (by > 0 && world.get_block(bx, by - 1, bz) == Config::DOOR_WOOD) {
                            uint8_t bot_rot = world.get_rotation(bx, by - 1, bz);
                            world.set_block(bx, by - 1, bz, Config::DOOR_WOOD, (bot_rot & ~4) | (new_rot & 4));
                        }
                    }

                    // Comer comida (clic derecho) estilo Minecraft Beta (sin hambre, cura vida directa)
                    if (!interacted && ui.selected_slot != 0 && ui.slots[ui.selected_slot].count > 0) {
                        uint8_t held_id = ui.slots[ui.selected_slot].id;
                        int resolved_item = (held_id == 254) ? ui.resolve_item_id(ui.slots[ui.selected_slot]) : -1;
                        const std::string& held_name = ui.slots[ui.selected_slot].name;
                        int heal_val = 0;
                        if (held_id == Config::RED_MUSHROOM || held_id == Config::BROWN_MUSHROOM) heal_val = 2;
                        else if (resolved_item == Config::ITEM_APPLE || held_name == "Manzana" || held_name == "Apple") heal_val = 4;
                        else if (resolved_item == Config::ITEM_RAW_MEAT || held_name == "Carne Cruda") heal_val = 3;
                        else if (resolved_item == Config::ITEM_COOKED_MEAT || held_name == "Carne Asada") heal_val = 8;

                        if (heal_val > 0 && gs.health < gs.max_health) {
                            gs.health = std::min(gs.max_health, gs.health + heal_val);
                            ui.consume_held_item();
                            AudioManager::get().play(SoundType::PLAYER_EAT);
                        }
                    }
                }
            } else if (!ray_hit_valid && IsMouseButtonPressed(MOUSE_RIGHT_BUTTON) && ui.selected_slot != 0 && ui.slots[ui.selected_slot].count > 0) {
                uint8_t held_id = ui.slots[ui.selected_slot].id;
                int resolved_item = (held_id == 254) ? ui.resolve_item_id(ui.slots[ui.selected_slot]) : -1;
                const std::string& held_name = ui.slots[ui.selected_slot].name;
                int heal_val = 0;
                if (held_id == Config::RED_MUSHROOM || held_id == Config::BROWN_MUSHROOM) heal_val = 2;
                else if (resolved_item == Config::ITEM_APPLE || held_name == "Manzana" || held_name == "Apple") heal_val = 4;
                else if (resolved_item == Config::ITEM_RAW_MEAT || held_name == "Carne Cruda") heal_val = 3;
                else if (resolved_item == Config::ITEM_COOKED_MEAT || held_name == "Carne Asada") heal_val = 8;

                if (heal_val > 0 && gs.health < gs.max_health) {
                    gs.health = std::min(gs.max_health, gs.health + heal_val);
                    ui.consume_held_item();
                    AudioManager::get().play(SoundType::PLAYER_EAT);
                }
            }
            if (!ray_hit_valid || aiming_at_mob || ui.selected_slot != 0 || IsMouseButtonReleased(MOUSE_LEFT_BUTTON)) {
                gs.mining_progress = 0.0f;
                gs.is_mining = false;
                if (IsMouseButtonReleased(MOUSE_LEFT_BUTTON) || ui.selected_slot != 0) {
                    gs.mining_cooldown = 0;
                }
            }
        }
        
        if (!chat.is_open && !ui.is_open && !menu.is_paused()) {
            if (IsKeyPressed(KEY_T)) {
                chat.toggle();
            } else if (IsKeyPressed(KEY_SLASH)) {
                chat.toggle();
                chat.current_input = "/";
            } else if (IsKeyDown(KEY_F3) && IsKeyPressed(KEY_G)) {
                gs.show_chunks = !gs.show_chunks;
                chat.add_message(gs.show_chunks ? "Limites de chunks visibles" : "Limites de chunks ocultos");
            } else if (IsKeyPressed(KEY_F9)) {
                gs.show_chunks = !gs.show_chunks;
                chat.add_message(gs.show_chunks ? "Limites de chunks visibles" : "Limites de chunks ocultos");
            } else if (IsKeyPressed(KEY_F3)) {
                gs.show_debug_info = !gs.show_debug_info;
            }
        }
        
        chat.update();
        if (!chat.is_open) ui.update();
        
        CommandHandler::process(chat, gs.day_time, camera, gs.spectator_mode, gs.player_vel_y, ui, gs.show_chunks, &mob_system);
        if (Vector3DistanceSqr(camera.position, gs.curr_player_pos) > 1e-4f) {
            gs.prev_player_pos = camera.position;
            gs.curr_player_pos = camera.position;
        }
        world.update(camera.position);

        // ==================== 20 TPS FIXED TIMESTEP (Estilo Minecraft) ====================
        constexpr float TICK_TIME = 1.0f / 20.0f; // 0.05s por tick (20 TPS)
        gs.tick_accumulator += dt_frame;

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

            if (gs.hurt_timer > 0.0f) gs.hurt_timer = std::max(0.0f, gs.hurt_timer - TICK_TIME);
            if (gs.hurt_flash_timer > 0.0f) gs.hurt_flash_timer = std::max(0.0f, gs.hurt_flash_timer - TICK_TIME);
            chat.tick(TICK_TIME);

            // Auto-guardado periódico cada 5 segundos (100 ticks)
            gs.autosave_timer += TICK_TIME;
            if (gs.autosave_timer >= 5.0f) {
                gs.autosave_timer = 0.0f;
                world.save_all();
                enqueue_containers_autosave();
                save_player_data(save_dir, camera, ui, gs.day_time, gs.health);
            }

            // Movimiento y físicas del jugador (2 sub-pasos deterministas de 25 ms por tick)
            if (!ui.is_open && !chat.is_open && !gs.is_dead) {
                constexpr float SUB_DT = TICK_TIME * 0.5f;
                Vector3 tick_start_pos = camera.position;
                for (int sub = 0; sub < 2; ++sub) {
                    Vector3 old_pos = camera.position;
                    if (gs.spectator_mode) {
                        float spec_speed = (IsKeyDown(KEY_LEFT_SHIFT) ? 40.0f : 15.0f) * SUB_DT;
                        Vector3 movement = { 0.0f, 0.0f, 0.0f };
                        if (IsKeyDown(KEY_W)) movement.x += spec_speed;
                        if (IsKeyDown(KEY_S)) movement.x -= spec_speed;
                        if (IsKeyDown(KEY_D)) movement.y += spec_speed;
                        if (IsKeyDown(KEY_A)) movement.y -= spec_speed;
                        if (IsKeyDown(KEY_SPACE)) movement.z += spec_speed;
                        if (IsKeyDown(KEY_LEFT_CONTROL)) movement.z -= spec_speed;
                        UpdateCameraPro(&camera, movement, Vector3{ 0.0f, 0.0f, 0.0f }, 0.0f);
                    } else {
                        bool is_sprinting = IsKeyDown(KEY_LEFT_SHIFT);
                        float walk_speed = (is_sprinting ? 8.5f : 4.5f) * SUB_DT;
                        Vector3 movement = { 0.0f, 0.0f, 0.0f };
                        if (IsKeyDown(KEY_W)) movement.x += walk_speed;
                        if (IsKeyDown(KEY_S)) movement.x -= walk_speed;
                        if (IsKeyDown(KEY_D)) movement.y += walk_speed;
                        if (IsKeyDown(KEY_A)) movement.y -= walk_speed;
                        UpdateCameraPro(&camera, movement, Vector3{ 0.0f, 0.0f, 0.0f }, 0.0f);
                    }

                    Vector3 post_update_pos = camera.position;
                    bool sub_jump = (sub == 0) ? gs.jump_queued : false;
                    gs.jump_queued = false;
                    PlayerPhysicsState pp_state = { gs.player_vel_y, gs.is_grounded, gs.smooth_step_offset, gs.spectator_mode, gs.fall_distance };
                    UpdatePlayerPhysics(world, camera, pp_state, old_pos, post_update_pos, SUB_DT, sub_jump, IsKeyDown(KEY_SPACE));
                    gs.player_vel_y = pp_state.player_vel_y;
                    gs.is_grounded = pp_state.is_grounded;
                    gs.smooth_step_offset = pp_state.smooth_step_offset;
                    gs.fall_distance = pp_state.fall_distance;

                    if (pp_state.just_landed && !gs.spectator_mode) {
                        if (!gs.has_landed_initial) {
                            gs.has_landed_initial = true;
                        } else if (pp_state.landed_fall_distance > 3.0f) {
                            int fall_dmg = (int)std::floor(pp_state.landed_fall_distance - 3.0f);
                            apply_damage(fall_dmg, "Caída desde gran altura");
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

                    int cam_x = (int)std::floor(camera.position.x + 0.5f);
                    int cam_z = (int)std::floor(camera.position.z + 0.5f);
                    float feet_bottom = camera.position.y - Config::PLAYER_EYE_HEIGHT;

                    uint8_t block_below = world.get_block(cam_x, (int)std::floor(feet_bottom - 0.1f + 0.5f), cam_z);
                    if (block_below == Config::AIR) {
                        block_below = world.get_block(cam_x, (int)std::floor(feet_bottom - 0.5f + 0.5f), cam_z);
                    }

                    AudioManager::get().update_footsteps(TICK_TIME, gs.is_grounded, gs.feet_in_water, horiz_speed, block_below);

                    if (gs.head_in_water && !gs.is_dead) {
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

                    if (gs.in_lava && !gs.is_dead) {
                        gs.burn_timer = 3.0f;
                        gs.lava_damage_timer += TICK_TIME;
                        if (gs.lava_damage_timer >= 0.45f) {
                            gs.lava_damage_timer = 0.0f;
                            apply_damage(4, "Nadaste en lava");
                        }
                    } else {
                        gs.lava_damage_timer = 0.45f;
                    }

                    if (gs.feet_in_water || gs.body_in_water) {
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
                if (chip.vel.y < 0.0f &&
                    world.sample_density_trilinear(next_pos.x, next_pos.y - chip.scale.y * 0.5f, next_pos.z) >= Config::ISO_SURFACE) {
                    chip.vel.y = std::abs(chip.vel.y) * 0.42f;
                    chip.vel.x *= 0.72f;
                    chip.vel.z *= 0.72f;
                } else {
                    chip.pos = next_pos;
                }
                ++i;
            }

            if (gs.mining_cooldown > 0) gs.mining_cooldown--;

            // 1. Progresión del ciclo día/noche en ticks (24000 ticks = 20 minutos de día completo)
            gs.day_time += (PI / 12000.0f);
            if (gs.day_time >= 2.0f * PI) gs.day_time -= 2.0f * PI;

            // 2. Físicas y recolección de Item Drops (si está muerto, no se magnetizan ni se recogen)
            Vector3 collect_pos = gs.is_dead ? Vector3{ -99999.0f, -99999.0f, -99999.0f } : camera.position;
            item_drops.update(TICK_TIME, world, collect_pos, ui);

            // 3. Procesamiento de hornos en tiempo real, mobs y peligro por contacto con cactus
            ui.tick_furnaces();
            std::vector<Vector3> death_poofs;
            mob_system.update(TICK_TIME, world, camera.position, !gs.is_dead, gs.spectator_mode, gs.day_time, item_drops, apply_damage, &death_poofs);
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
            if (gs.is_mining && IsMouseButtonDown(MOUSE_LEFT_BUTTON) && ui.selected_slot == 0) {
                uint8_t target_block = world.get_block((int)gs.mining_block.x, (int)gs.mining_block.y, (int)gs.mining_block.z);
                if (target_block != AIR && !Config::is_fluid_block(target_block)) {
                    gs.mining_hit_timer += TICK_TIME;
                    if (gs.mining_hit_timer >= 0.22f) {
                        gs.mining_hit_timer = 0.0f;
                        AudioManager::get().play_hit(target_block);
                        spawn_mining_chips(gs.mining_target, target_block, 5, 0.90f);
                    }

                    const BlockType& bt = BLOCKS.at(target_block);
                    ToolSlot* tool = ui.get_active_tool();
                    bool can_break = (bt.require_tier != 255);
                    bool can_harvest = true;
                    if (can_break && bt.require_tool != 255) {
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
                        if (tool) {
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
                        if (hardness > 0.0f) {
                            float divisor = can_harvest ? 30.0f : 100.0f;
                            damage_per_tick = (tool_speed / hardness) / divisor;
                        }

                        gs.mining_progress += damage_per_tick;

                        if (gs.mining_progress >= 1.0f) {
                            AudioManager::get().play_break(target_block);
                            Vector3 break_origin = gs.mining_target;
                            if (tool && tool->type == TOOL_HAMMER) {
                                int broken = (ui.hammer_mode == 1)
                                    ? world.smooth_terrain_density((int)gs.mining_block.x, (int)gs.mining_block.y, (int)gs.mining_block.z, hammer_area, (int)tool->tier, &item_drops)
                                    : world.flatten_terrain((int)gs.mining_block.x, (int)gs.mining_block.y, (int)gs.mining_block.z, hammer_area, (int)tool->tier, &item_drops);
                                if (hardness > 0.0f) {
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
                                if (target_block == Config::LEAVES) {
                                    if (Config::rand_float(0.0f, 1.0f) < 0.25f) {
                                        Vector3 apple_pos = { (float)gs.mining_block.x + 0.5f, (float)gs.mining_block.y + 0.5f, (float)gs.mining_block.z + 0.5f };
                                        Vector3 apple_vel = { Config::rand_float(-0.6f, 0.6f), 2.5f, Config::rand_float(-0.6f, 0.6f) };
                                        item_drops.spawn(apple_pos, Config::ITEM_APPLE, true, 1, apple_vel, 0.1f);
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
                                world.set_block((int)gs.mining_block.x, (int)gs.mining_block.y, (int)gs.mining_block.z, AIR);
                                if (target_block == Config::DOOR_WOOD) {
                                    int mx = (int)gs.mining_block.x;
                                    int my = (int)gs.mining_block.y;
                                    int mz = (int)gs.mining_block.z;
                                    if (my + 1 < Config::GRID_Y && world.get_block(mx, my + 1, mz) == Config::DOOR_WOOD) {
                                        world.set_block(mx, my + 1, mz, AIR);
                                    } else if (my > 0 && world.get_block(mx, my - 1, mz) == Config::DOOR_WOOD) {
                                        world.set_block(mx, my - 1, mz, AIR);
                                    }
                                }
                                if (tool && hardness > 0.0f) {
                                    tool->durability_current--;
                                    if (tool->durability_current <= 0) ui.remove_active_tool();
                                }
                            }
                            spawn_mining_chips(break_origin, target_block, 16, 1.30f);
                            gs.mining_progress = 0.0f;
                            gs.is_mining = false;
                            gs.mining_cooldown = (hardness <= 0.0f) ? 1 : 5;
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
        camera.position = { render_pos.x, render_pos.y + render_step, render_pos.z };
        camera.target = Vector3Add(camera.position, cam_forward);

        float shaderTime = GetTime();
        SetShaderValue(world.mat_solid.shader, timeLocSolid, &shaderTime, SHADER_UNIFORM_FLOAT);
        SetShaderValue(world.mat_solid.shader, camPosLocSolid, &camera.position, SHADER_UNIFORM_VEC3);
        SetShaderValue(world.mat_plants.shader, timeLocPlants, &shaderTime, SHADER_UNIFORM_FLOAT);
        SetShaderValue(world.mat_plants.shader, camPosLocPlants, &camera.position, SHADER_UNIFORM_VEC3);
        SetShaderValue(world.mat_water.shader, timeLocWater, &shaderTime, SHADER_UNIFORM_FLOAT);
        SetShaderValue(world.mat_water.shader, camPosLocWater, &camera.position, SHADER_UNIFORM_VEC3);
        SetShaderValue(world.mat_water_depth.shader, timeLocWaterDepth, &shaderTime, SHADER_UNIFORM_FLOAT);

        BeginDrawing();
        
        float sun_y = std::sin(gs.day_time);
        // Alinear la claridad del terreno con la del cielo
        float dayFactor = std::clamp(sun_y * 2.0f + 0.2f, 0.0f, 1.0f);
        float light_intensity = std::max(0.05f, dayFactor);
        
        // Color dinámico de niebla que coincide exactamente con el cielo diurno y nocturno (evita niebla brillante en la noche)
        float fogColorVec[3] = {
            (1.0f - dayFactor) * 0.01f + dayFactor * (135.0f / 255.0f),
            (1.0f - dayFactor) * 0.02f + dayFactor * (206.0f / 255.0f),
            (1.0f - dayFactor) * 0.05f + dayFactor * (235.0f / 255.0f)
        };
        for (int c = 0; c < 3; ++c) {
            fogColorVec[c] *= gs.biome_haze[c];
        }
        float fog_start = Config::get_fog_start();
        float fog_end = Config::get_fog_end();
        if (gs.head_in_lava) {
            fogColorVec[0] = 0.78f;
            fogColorVec[1] = 0.18f;
            fogColorVec[2] = 0.02f;
            fog_start = 0.5f;
            fog_end = 7.0f;
        } else if (gs.head_in_water) {
            float uw_r = 0.03f + dayFactor * 0.05f;
            float uw_g = 0.14f + dayFactor * 0.24f;
            float uw_b = 0.26f + dayFactor * 0.44f;
            fogColorVec[0] = fogColorVec[0] * 0.15f + uw_r * 0.85f;
            fogColorVec[1] = fogColorVec[1] * 0.15f + uw_g * 0.85f;
            fogColorVec[2] = fogColorVec[2] * 0.15f + uw_b * 0.85f;
            fog_start = 2.0f;
            fog_end = 24.0f;
        }
        Color sky_color = { 
            (unsigned char)(fogColorVec[0] * 255.0f), 
            (unsigned char)(fogColorVec[1] * 255.0f), 
            (unsigned char)(fogColorVec[2] * 255.0f), 
            255 
        };
        ClearBackground(sky_color);
        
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
        
        // Materials remain pure white so the voxel light shader handles night and torch intensity accurately
        world.mat_solid.maps[MATERIAL_MAP_DIFFUSE].color = WHITE;
        world.mat_water.maps[MATERIAL_MAP_DIFFUSE].color = { 255, 255, 255, 200 };
        world.mat_plants.maps[MATERIAL_MAP_DIFFUSE].color = WHITE;

        rlSetClipPlanes(0.05, static_cast<double>(Config::get_far_clip()));
        BeginMode3D(camera);
        
        DrawCelestialScene(camera, gs.day_time, light_intensity, tex_sun, tex_moon, tex_clouds,
                           sky_side, sky_top, sky_bottom, skyboxShader, skyboxSunDirLoc, skyboxViewRotLoc, skyboxCamPosLoc,
                           world.mat_solid, terrainSolidSunDirLoc, world.mat_plants, terrainPlantsSunDirLoc,
                           world.mat_water, waterSunDirLoc);

        world.draw(camera, gs.head_in_water || gs.head_in_lava, gs.spectator_mode);
        item_drops.draw(spritesheet, light_intensity, partial_ticks);
        mob_system.draw(camera, world, light_intensity, partial_ticks);

        // Astillas/partículas 3D flat-shaded al picar o romper bloques
        if (!mining_chips.empty()) {
            rlSetTexture(0);
            rlEnableDepthTest();
            rlEnableDepthMask();
            rlDisableBackfaceCulling();
            for (const auto& chip : mining_chips) {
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

                rlPushMatrix();
                    rlTranslatef(cpos.x, cpos.y, cpos.z);
                    rlRotatef(chip.rot, 0.35f, 1.0f, 0.25f);
                    rlBegin(RL_QUADS);
                        rlColor4ub(c_top.r, c_top.g, c_top.b, c_top.a);
                        rlVertex3f(-hx,  hy, -hz); rlVertex3f(-hx,  hy,  hz); rlVertex3f( hx,  hy,  hz); rlVertex3f( hx,  hy, -hz);
                        rlColor4ub(c_bot.r, c_bot.g, c_bot.b, c_bot.a);
                        rlVertex3f(-hx, -hy,  hz); rlVertex3f(-hx, -hy, -hz); rlVertex3f( hx, -hy, -hz); rlVertex3f( hx, -hy,  hz);
                        rlColor4ub(c_fb.r, c_fb.g, c_fb.b, c_fb.a);
                        rlVertex3f(-hx, -hy,  hz); rlVertex3f( hx, -hy,  hz); rlVertex3f( hx,  hy,  hz); rlVertex3f(-hx,  hy,  hz);
                        rlVertex3f( hx, -hy, -hz); rlVertex3f(-hx, -hy, -hz); rlVertex3f(-hx,  hy, -hz); rlVertex3f( hx,  hy, -hz);
                        rlColor4ub(c_lr.r, c_lr.g, c_lr.b, c_lr.a);
                        rlVertex3f( hx, -hy,  hz); rlVertex3f( hx, -hy, -hz); rlVertex3f( hx,  hy, -hz); rlVertex3f( hx,  hy,  hz);
                        rlVertex3f(-hx, -hy, -hz); rlVertex3f(-hx, -hy,  hz); rlVertex3f(-hx,  hy,  hz); rlVertex3f(-hx,  hy, -hz);
                    rlEnd();
                rlPopMatrix();
            }
            rlEnableBackfaceCulling();
        }
        
        if (gs.show_chunks) {
            DrawChunkDebug(camera);
        }
        
        EndMode3D(); // Flush and close standard 3D pass
        
        {
            BlockHighlightParams bh_params = { world, ui, camera, ray_hit_valid && !aiming_at_mob, target_solid, target_empty, hit, spritesheet, gs.is_mining ? gs.mining_progress : 0.0f };
            DrawBlockHighlight(bh_params);
        }

        // === PRIMERA PERSONA: MANO Y OBJETO EN MANO (VIEWMODEL 3D) ===
        rlSetClipPlanes(0.01, 1000.0);
        if (!gs.spectator_mode && !ui.is_open && !chat.is_open) {
            DrawFirstPersonViewmodel(g_viewmodel_state, ui, spritesheet, spritesheet_items, light_intensity, gs.is_mining, gs.mining_progress, gs.is_grounded, GetFrameTime(), attack_charge);
        }

        int cam_x = (int)std::floor(camera.position.x + 0.5f);
        int cam_z = (int)std::floor(camera.position.z + 0.5f);
        if (gs.head_in_lava) {
            DrawRectangle(0, 0, GetScreenWidth(), GetScreenHeight(), { 220, 62, 10, 145 });
        } else if (gs.head_in_water) {
            DrawRectangle(0, 0, GetScreenWidth(), GetScreenHeight(), { 10, 55, 145, 95 });
        }

        if (gs.burn_timer > 0.0f && !gs.is_dead && !gs.spectator_mode) {
            int sw_b = GetScreenWidth();
            int sh_b = GetScreenHeight();
            float pulse = 0.55f + 0.45f * std::sin(GetTime() * 14.0f);
            unsigned char fa = static_cast<unsigned char>(65.0f + 45.0f * pulse);
            DrawRectangleGradientV(0, sh_b - 90, sw_b, 90, Fade(Color{ 255, 95, 10, 255 }, 0.0f), Color{ 255, 85, 12, fa });
        }

        // Destello rojo de daño en pantalla
        if (gs.hurt_flash_timer > 0.0f) {
            float flash_alpha = (gs.hurt_flash_timer / 0.25f) * 0.35f;
            DrawRectangle(0, 0, GetScreenWidth(), GetScreenHeight(), Fade(RED, flash_alpha));
        }

        if (!menu.is_paused()) {
            mob_system.draw_health_bars(camera);
        }

        ui.draw();

        // HUD de supervivencia (Corazones puros estilo Beta y burbujas sólo si la cabeza está bajo el agua)
        if (!gs.spectator_mode) {
            bool show_air_bubbles = gs.head_in_water || (gs.air_supply < gs.max_air);
            ui.draw_survival_hud(gs.health, gs.max_health, gs.air_supply, gs.max_air, show_air_bubbles, gs.hurt_flash_timer);
        }
        
        // Barra de progreso de minado
        if (gs.is_mining && gs.mining_progress > 0.0f && gs.mining_progress < 1.0f) {
            int cx = GetScreenWidth() / 2;
            int cy = GetScreenHeight() / 2;
            int bar_w = 60;
            int bar_h = 5;
            DrawRectangle(cx - bar_w/2, cy + 25, bar_w, bar_h, Fade(BLACK, 0.6f));
            DrawRectangle(cx - bar_w/2, cy + 25, (int)(bar_w * gs.mining_progress), bar_h, WHITE);
        }

        // Indicador de cooldown de ataque estilo Minecraft 1.9+ debajo de la mira
        if (!ui.is_open && !chat.is_open && !menu.is_paused() && !gs.is_dead && !gs.spectator_mode) {
            int cx = GetScreenWidth() / 2;
            int cy = GetScreenHeight() / 2 + 16;
            if (attack_charge < 0.999f) {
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
        
        if (gs.show_debug_info) {
            DebugOverlayParams do_params = { camera, world, ui, chat, gs.day_time, gs.show_chunks, gs.spectator_mode, ray_hit_valid, target_solid, target_empty, cam_x, cam_z, gpu_label.c_str(), mob_system.active_count() };
            DrawDebugOverlay(do_params);
        }

        if (menu.is_paused()) {
            menu.draw();
        }

        // Pantalla de Game Over si el jugador ha muerto
        if (gs.is_dead) {
            int sw = GetScreenWidth();
            int sh = GetScreenHeight();
            DrawRectangle(0, 0, sw, sh, Color{ 110, 0, 0, 190 });

            const char* dead_title = "¡HAS MUERTO!";
            int title_fs = 44;
            int tw = MeasureText(dead_title, title_fs);
            DrawText(dead_title, sw / 2 - tw / 2 + 2, sh / 2 - 98, title_fs, BLACK);
            DrawText(dead_title, sw / 2 - tw / 2, sh / 2 - 100, title_fs, Color{ 255, 60, 60, 255 });

            if (!gs.death_reason.empty()) {
                int rtw = MeasureText(gs.death_reason.c_str(), 18);
                DrawText(gs.death_reason.c_str(), sw / 2 - rtw / 2, sh / 2 - 40, 18, Color{ 220, 220, 220, 255 });
            }

            int bw = 220;
            int bh = 48;
            int bx = sw / 2 - bw / 2;
            int by = sh / 2 + 25;
            Vector2 m = GetMousePosition();
            bool hover = (m.x >= bx && m.x <= bx + bw && m.y >= by && m.y <= by + bh);

            DrawRectangle(bx, by, bw, bh, hover ? Color{ 70, 85, 105, 255 } : Color{ 35, 42, 54, 255 });
            DrawRectangleLines(bx, by, bw, bh, hover ? GOLD : Color{ 110, 130, 160, 255 });

            const char* respawn_txt = "Reaparecer";
            int r_tw = MeasureText(respawn_txt, 20);
            DrawText(respawn_txt, bx + (bw - r_tw) / 2, by + 14, 20, WHITE);

            if (hover && IsMouseButtonPressed(MOUSE_LEFT_BUTTON)) {
                // Asegurar inventario vacío al reaparecer (los drops quedan en el sitio de muerte)
                for (auto& s : ui.slots) { s.count = 0; s.id = Config::AIR; s.name = ""; }
                for (auto& s : ui.storage) { s.count = 0; s.id = Config::AIR; s.name = ""; }
                ui.tool_inventory.clear();
                ui.selected_tool_idx = -1;

                // Respawn seguro exactamente en la superficie sólida
                float safe_y = world.get_spawn_surface_y(0.0f, 0.0f);
                camera.position = { 0.5f, safe_y + Config::PLAYER_EYE_HEIGHT, 0.5f };
                camera.target = { 0.5f, safe_y + Config::PLAYER_EYE_HEIGHT, 1.5f };
                gs.prev_player_pos = gs.curr_player_pos = camera.position;
                gs.prev_smooth_step_offset = 0.0f;
                gs.player_vel_y = 0.0f;
                gs.is_grounded = true;
                gs.has_landed_initial = false;
                gs.fall_distance = 0.0f;
                gs.health = gs.max_health;
                gs.air_supply = gs.max_air;
                gs.hurt_timer = 0.0f;
                gs.hurt_flash_timer = 0.0f;
                gs.burn_timer = 0.0f;
                gs.burn_tick_timer = 0.0f;
                gs.lava_damage_timer = 0.0f;
                gs.is_dead = false;
                DisableCursor();
                chat.add_message("[Supervivencia] ¡Has reaparecido en la superficie!");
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
    UnloadTexture(spritesheet);
    UnloadTexture(spritesheet_items);
    UnloadTexture(tex_sun);
    UnloadTexture(tex_moon);
    UnloadTexture(tex_clouds);
    UnloadTexture(sky_side);
    UnloadTexture(sky_top);
    UnloadTexture(sky_bottom);
    
    AudioManager::get().cleanup();
    gpu_ctx.shutdown();
    Chunk::flush_gl_delete_queue(0);
    CloseWindow();
    return 0;
}
