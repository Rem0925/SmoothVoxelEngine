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
    bool cli_verify_trees = false;
    bool cli_verify_save = false;
    bool cli_capture_panorama = false;
    std::string cli_panorama_dir = "assets/panorama";
    bool cli_panorama_custom_dir = false;
    bool cli_capture_mobs = false;
    std::string cli_capture_mobs_out = "capture_mobs.png";
    std::string cli_capture_hand_out;
    std::string cli_capture_held_dir;
    bool cli_capture_pixelart = false;
    std::string cli_capture_pixelart_dir = "capture_pixelart";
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
        } else if (arg == "--verify-trees") {
            cli_verify_trees = true;
        } else if (arg == "--verify-save") {
            cli_verify_save = true;
        } else if (arg == "--capture-panorama") {
            cli_capture_panorama = true;
        } else if (arg.rfind("--capture-panorama=", 0) == 0) {
            cli_capture_panorama = true;
            cli_panorama_dir = arg.substr(19);
            cli_panorama_custom_dir = true;
        } else if (arg == "--capture-mobs") {
            cli_capture_mobs = true;
        } else if (arg.rfind("--capture-mobs=", 0) == 0) {
            cli_capture_mobs = true;
            cli_capture_mobs_out = arg.substr(15);
        } else if (arg.rfind("--capture-hand=", 0) == 0) {
            cli_capture_mobs = true;
            cli_capture_hand_out = arg.substr(15);
        } else if (arg.rfind("--capture-held=", 0) == 0) {
            cli_capture_mobs = true;
            cli_capture_held_dir = arg.substr(15);
        } else if (arg == "--capture-pixelart") {
            cli_capture_pixelart = true;
        } else if (arg.rfind("--capture-pixelart=", 0) == 0) {
            cli_capture_pixelart = true;
            cli_capture_pixelart_dir = arg.substr(19);
        } else if (arg.rfind("--backend=", 0) == 0) {
            backend_pref = GpuContext::parse_backend_pref(arg.substr(10));
        }
    }

    if (cli_verify_codec) {
        return ChunkCodec::run_self_test() ? 0 : 1;
    }
    if (cli_verify_save) {
        BlockRegistry::load_all("assets/data");
        namespace fs = std::filesystem;
        fs::path tmp_dir = fs::temp_directory_path() / "sve_verify_save_test";
        std::error_code ec;
        fs::remove_all(tmp_dir, ec);
        fs::create_directories(tmp_dir, ec);

        bool ok = true;
        auto check = [&](bool cond, const char* label) {
            if (!cond) {
                std::cerr << "[VERIFY-SAVE] FAIL: " << label << std::endl;
                ok = false;
            }
        };

        // 1. Escritura atomica (creacion + sobreescritura sin dejar .tmp)
        std::string atomic_path = (tmp_dir / "atomic.json").string();
        check(DatabaseIO::atomic_write_file(atomic_path, "{\"v\":1}\n"), "atomic_write create");
        check(DatabaseIO::atomic_write_file(atomic_path, "{\"v\":2}\n"), "atomic_write overwrite");
        check(!fs::exists(atomic_path + ".tmp"), "atomic_write no leftover .tmp");
        {
            std::ifstream ifs(atomic_path);
            json aj;
            ifs >> aj;
            check(aj.value("v", 0) == 2, "atomic_write content == 2");
        }

        // 2. world.json preserva default_creative al reabrir
        std::string wdir = tmp_dir.string();
        check(MenuWorlds::write_world_metadata(wdir, "Mundo Creativo", 12345, 0, true), "write_world_metadata creative");
        {
            std::string read_name = "Mundo Creativo";
            bool preserved_creative = false;
            {
                std::ifstream ifs(wdir + "/world.json");
                json mj;
                ifs >> mj;
                read_name = mj.value("name", read_name);
                preserved_creative = mj.value("default_creative", false);
            }
            check(preserved_creative, "world.json read default_creative=true");
            check(MenuWorlds::write_world_metadata(wdir, read_name, 12345, 0, preserved_creative),
                  "write_world_metadata reopen");
        }
        {
            std::ifstream ifs(wdir + "/world.json");
            json mj;
            ifs >> mj;
            check(mj.value("default_creative", false), "world.json still creative after reopen");
        }

        // 3. player.json guarda Y >= 85 (120.5), creativo y slots sin teletransportar al recargar
        UI ui_save(Texture2D{}, Texture2D{});
        ui_save.slots[1] = { Config::STONE, "Piedra", 42 };
        ui_save.storage[3] = { Config::DIRT, "Tierra", 16 };
        Camera3D cam_save{};
        cam_save.position = { 12.5f, 120.5f, -7.25f };
        cam_save.target   = { 12.5f, 120.5f, -6.25f };
        cam_save.up       = { 0.0f, 1.0f, 0.0f };
        save_player_data(wdir, cam_save, ui_save, 3.25f, 17, true, 1.5f, 92.0f, -2.5f, true, true);

        UI ui_load(Texture2D{}, Texture2D{});
        Camera3D cam_load{};
        float dt_load = 0.0f;
        int hp_load = 0;
        bool has_bed = false, cre_load = false, fly_load = false;
        float bx = 0.0f, by = 0.0f, bz = 0.0f;
        bool loaded_player = load_player_data(wdir, cam_load, ui_load, dt_load, hp_load,
                                              &has_bed, &bx, &by, &bz, &cre_load, &fly_load);
        check(loaded_player, "load_player_data returned true");
        check(std::abs(cam_load.position.y - 120.5f) < 1e-4f, "player Y=120.5 preserved");
        check(cre_load && fly_load, "player creative & flying preserved");
        check(hp_load == 17 && has_bed && std::abs(by - 92.0f) < 1e-4f, "player health & bed preserved");
        check(ui_load.slots[1].id == Config::STONE && ui_load.slots[1].count == 42, "player hotbar preserved");
        check(ui_load.storage[3].id == Config::DIRT && ui_load.storage[3].count == 16, "player storage preserved");

        // 4. SQLite WAL + busy_timeout + cache en vuelo de DatabaseIO + Chunk::save_to_disk (Bedrock)
        std::string db_path = wdir + "/chunks.db";
        int open_rc = sqlite3_open_v2(db_path.c_str(), &db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX, nullptr);
        check(open_rc == SQLITE_OK && db != nullptr, "sqlite3_open_v2");
        if (db) {
            sqlite3_busy_timeout(db, 3000);
            sqlite3_exec(db, "PRAGMA journal_mode=WAL;", 0, 0, 0);
            sqlite3_exec(db, "PRAGMA synchronous=NORMAL;", 0, 0, 0);
            sqlite3_exec(db, "CREATE TABLE IF NOT EXISTS chunks (cx INTEGER, cz INTEGER, chunk_data BLOB, PRIMARY KEY(cx, cz))", 0, 0, 0);
            sqlite3_exec(db, "CREATE TABLE IF NOT EXISTS chests (x INTEGER, y INTEGER, z INTEGER, data TEXT, PRIMARY KEY(x, y, z))", 0, 0, 0);
            DatabaseIO::get().init_world_index(db_path, db);

            const int total_blocks = (Config::CHUNK_SIZE + 1) * Config::GRID_Y * (Config::CHUNK_SIZE + 1);
            auto ch = std::make_shared<Chunk>(3, -2);
            ch->generating = false;
            ch->is_dirty = true;
            ch->needs_save = false;
            ch->save_to_disk(); // chunk intacto (solo is_dirty) NO debe guardarse (estilo Bedrock)
            check(!DatabaseIO::get().has_saved_chunk(3, -2), "untouched chunk not saved");

            // Editar chunk y guardar: debe limpiar needs_save y ser legible AL INSTANTE antes de wait_idle()
            ch->set_block(4, 60, 5, Config::DIAMOND_ORE, 0);
            check(ch->needs_save.load(), "set_block sets needs_save");
            ch->save_to_disk();
            check(!ch->needs_save.load(), "save_to_disk clears needs_save");

            std::vector<Config::VoxelData> immediate_read(total_blocks);
            bool loaded_inflight = DatabaseIO::get().load_chunk_voxels(3, -2, immediate_read.data(), total_blocks);
            check(loaded_inflight, "in-flight load_chunk_voxels succeeds immediately");
            check(immediate_read[ch->get_idx(4, 60, 5)].block == Config::DIAMOND_ORE, "in-flight voxel v1 matches");

            // Segunda edicion mientras puede seguir en cola + wait_idle() -> lectura desde SQLite
            ch->set_block(4, 60, 5, Config::GOLD_ORE, 0);
            ch->save_to_disk();
            DatabaseIO::get().wait_idle();

            std::vector<Config::VoxelData> disk_read(total_blocks);
            bool loaded_disk = DatabaseIO::get().load_chunk_voxels(3, -2, disk_read.data(), total_blocks);
            check(loaded_disk, "SQLite load_chunk_voxels after wait_idle succeeds");
            check(disk_read[ch->get_idx(4, 60, 5)].block == Config::GOLD_ORE, "SQLite voxel v2 matches");

            // 5. Transaccion SAVEPOINT para multiples cofres
            sqlite3_exec(db, "SAVEPOINT container_batch;", 0, 0, 0);
            for (int c = 0; c < 5; ++c) {
                sqlite3_stmt* st = nullptr;
                if (sqlite3_prepare_v2(db, "INSERT OR REPLACE INTO chests (x, y, z, data) VALUES (?, ?, ?, ?)", -1, &st, 0) == SQLITE_OK) {
                    sqlite3_bind_int(st, 1, c);
                    sqlite3_bind_int(st, 2, 64);
                    sqlite3_bind_int(st, 3, 0);
                    sqlite3_bind_text(st, 4, "{\"slots\":[]}", -1, SQLITE_TRANSIENT);
                    sqlite3_step(st);
                    sqlite3_finalize(st);
                }
            }
            sqlite3_exec(db, "RELEASE SAVEPOINT container_batch;", 0, 0, 0);
            sqlite3_stmt* cnt_st = nullptr;
            int chest_rows = 0;
            if (sqlite3_prepare_v2(db, "SELECT COUNT(*) FROM chests", -1, &cnt_st, 0) == SQLITE_OK) {
                if (sqlite3_step(cnt_st) == SQLITE_ROW) chest_rows = sqlite3_column_int(cnt_st, 0);
                sqlite3_finalize(cnt_st);
            }
            check(chest_rows == 5, "SAVEPOINT container batch wrote 5 chests");

            DatabaseIO::get().close_reader();
            sqlite3_close(db);
            db = nullptr;
        }

        // 6. Validacion de /give (IDs invalidos, cantidades negativas o excesivas)
        {
            Chat test_chat;
            UI test_ui(Texture2D{}, Texture2D{});
            Camera3D test_cam{};
            float dt_cmd = 0.0f, vy_cmd = 0.0f;
            bool spec = false, cre = false, fly = false, chunks_vis = false;
            auto run_cmd = [&](const std::string& c) {
                test_chat.enqueue_command(c);
                CommandHandler::process(test_chat, dt_cmd, test_cam, spec, cre, fly, vy_cmd, test_ui, chunks_vis, nullptr, nullptr);
            };
            auto count_id = [&](uint8_t id) {
                int total = 0;
                for (size_t i = 1; i < test_ui.slots.size(); ++i)
                    if (test_ui.slots[i].id == id && test_ui.slots[i].count > 0) total += test_ui.slots[i].count;
                for (const auto& s : test_ui.storage)
                    if (s.id == id && s.count > 0) total += s.count;
                return total;
            };
            run_cmd("/give 999 5");
            run_cmd("/give 0 5");
            run_cmd("/give item abc");
            run_cmd("/give item 250 5");
            int any_added = 0;
            for (size_t i = 1; i < test_ui.slots.size(); ++i) any_added += test_ui.slots[i].count;
            for (const auto& s : test_ui.storage) any_added += s.count;
            check(any_added == 0, "/give rejects invalid block/item IDs and non-numeric item");

            run_cmd("/give " + std::to_string((int)Config::STONE) + " -10");
            check(count_id(Config::STONE) == 1, "/give clamps negative block count to 1");

            run_cmd("/give " + std::to_string((int)Config::DIRT) + " 50000");
            check(count_id(Config::DIRT) == 999, "/give clamps huge block count to 999");

            auto count_item = [&](uint8_t item_id) {
                if (!Config::ITEMS.count(item_id)) return 0;
                const std::string& iname = Config::ITEMS.at(item_id).name;
                int total = 0;
                for (size_t i = 1; i < test_ui.slots.size(); ++i)
                    if (test_ui.slots[i].id == 254 && test_ui.slots[i].name == iname && test_ui.slots[i].count > 0) total += test_ui.slots[i].count;
                for (const auto& s : test_ui.storage)
                    if (s.id == 254 && s.name == iname && s.count > 0) total += s.count;
                return total;
            };
            run_cmd("/give item 0 -5");
            check(count_item(0) == 1, "/give item clamps negative count to 1");

            run_cmd("/give arrow 5000");
            check(count_item(Config::ITEM_ARROW) == 999, "/give arrow clamps huge count to 999");
        }

        // 7. AudioManager init sin avisos falsos para sonidos procedurales del arco
        AudioManager::get().init();
        AudioManager::get().cleanup();

        fs::remove_all(tmp_dir, ec);
        std::cout << "[VERIFY-SAVE] Status: " << (ok ? "PASS" : "FAIL") << std::endl;
        return ok ? 0 : 1;
    }
    if (cli_verify_mobs) {
        BlockRegistry::load_all("assets/data");
        if (!MobRegistry::run_self_test()) return 1;
        return MobSystem::run_ai_spawn_self_test() ? 0 : 1;
    }
    if (cli_verify_trees) {
        BlockRegistry::load_all("assets/data");
        Config::WORLD_SEED = Config::DEFAULT_WORLD_SEED;
        reseed_global_noise(Config::WORLD_SEED);
        const int gx0 = -2, gx1 = 3, gz0 = -2, gz1 = 3;
        const int gw = gx1 - gx0 + 1;
        std::vector<std::shared_ptr<Chunk>> grid(gw * gw);
        for (int cz = gz0; cz <= gz1; ++cz) {
            for (int cx = gx0; cx <= gx1; ++cx) {
                auto ch = std::make_shared<Chunk>(cx, cz);
                ch->start_generation();
                grid[(cz - gz0) * gw + (cx - gx0)] = ch;
            }
        }
        global_thread_pool.wait_idle();

        int tree_or_density_mismatches = 0;
        int ore_only_diffs = 0;
        int checked_pairs = 0;
        int leaf_seam_nodes = 0;
        auto is_ore_or_stone = [](uint8_t b) {
            return b == Config::STONE || b == Config::COAL_ORE || b == Config::IRON_ORE ||
                   b == Config::SILVER_ORE || b == Config::GOLD_ORE || b == Config::DIAMOND_ORE;
        };
        auto check_seam_node = [&](const char* axis, int cx, int cz, int coord, int y,
                                   const Config::VoxelData& va, const Config::VoxelData& vb) {
            if (va.block == Config::LEAVES && vb.block == Config::LEAVES) ++leaf_seam_nodes;
            bool dens_diff = std::abs(va.density - vb.density) > 1e-5f;
            bool block_diff = (va.block != vb.block);
            if (!dens_diff && !block_diff) return;
            if (!dens_diff && is_ore_or_stone(va.block) && is_ore_or_stone(vb.block)) {
                ++ore_only_diffs;
                return;
            }
            if (tree_or_density_mismatches < 8) {
                std::cout << "  [SEAM MISMATCH " << axis << "] chunk(" << cx << "," << cz << ") c=" << coord << " y=" << y
                          << " A=(" << (int)va.block << "," << va.density << ") B=(" << (int)vb.block << "," << vb.density << ")\n";
            }
            ++tree_or_density_mismatches;
        };
        for (int cz = gz0; cz <= gz1; ++cz) {
            for (int cx = gx0; cx <= gx1; ++cx) {
                const auto& a = grid[(cz - gz0) * gw + (cx - gx0)];
                if (cx < gx1) {
                    const auto& b = grid[(cz - gz0) * gw + (cx + 1 - gx0)];
                    ++checked_pairs;
                    for (int z = 0; z <= Config::CHUNK_SIZE; ++z) {
                        for (int y = 0; y < Config::GRID_Y; ++y) {
                            check_seam_node("X", cx, cz, z, y,
                                            a->voxels[a->get_idx(Config::CHUNK_SIZE, y, z)],
                                            b->voxels[b->get_idx(0, y, z)]);
                        }
                    }
                }
                if (cz < gz1) {
                    const auto& b = grid[(cz + 1 - gz0) * gw + (cx - gx0)];
                    ++checked_pairs;
                    for (int x = 0; x <= Config::CHUNK_SIZE; ++x) {
                        for (int y = 0; y < Config::GRID_Y; ++y) {
                            check_seam_node("Z", cx, cz, x, y,
                                            a->voxels[a->get_idx(x, y, Config::CHUNK_SIZE)],
                                            b->voxels[b->get_idx(x, y, 0)]);
                        }
                    }
                }
            }
        }
        std::cout << "[VERIFY-TREES] pairs=" << checked_pairs
                  << " | leaf_seam_nodes=" << leaf_seam_nodes
                  << " | tree_or_density_mismatches=" << tree_or_density_mismatches
                  << " | ore_only_diffs=" << ore_only_diffs
                  << " | Status: " << (tree_or_density_mismatches == 0 ? "PASS" : "FAIL") << std::endl;
        return tree_or_density_mismatches == 0 ? 0 : 1;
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
    } else if (cli_capture_mobs) {
        SetConfigFlags(FLAG_WINDOW_HIDDEN);
        InitWindow(1280, 720, "Smooth Voxel Engine Mob Capture");
    } else if (cli_capture_pixelart) {
        SetConfigFlags(FLAG_WINDOW_HIDDEN);
        InitWindow(1280, 720, "Smooth Voxel Engine PixelArt Capture");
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
    MobRegistry::load_textures();
    MenuOptions::load_settings();

    TextureAtlasManager texture_atlas;
    texture_atlas.load_all("assets/textures");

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

    Texture2D spritesheet = texture_atlas.get_tiles_atlas();
    Texture2D spritesheet_items = texture_atlas.get_items_atlas();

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

    if (cli_capture_panorama) {
        db = nullptr;
        Config::WORLD_SEED = 774201;
        reseed_global_noise(Config::WORLD_SEED);
        Config::set_render_distance(20);

        World pano_world(mat_solid, mat_plants, mat_water);
        pano_world.mat_water_depth = mat_water_depth;
        g_world = &pano_world;

        Vector3 pano_pos = { 42.0f, 50.0f, 36.0f };
        int pcx = static_cast<int>(std::floor(pano_pos.x / Config::CHUNK_SIZE));
        int pcz = static_cast<int>(std::floor(pano_pos.z / Config::CHUNK_SIZE));

        // Esperar a que todos los chunks alrededor de la camara esten generados, mallados y cargados en VRAM
        const int check_r = 20;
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

        // Buscar un punto despejado (sin hojas ni troncos cerca) y a altura estilo Minecraft (+4.5 sobre el suelo)
        auto is_pano_spot_clear = [&](float px, float py, float pz) -> bool {
            int ix = static_cast<int>(std::round(px));
            int iy = static_cast<int>(std::round(py));
            int iz = static_cast<int>(std::round(pz));
            for (int dx = -5; dx <= 5; ++dx) {
                for (int dz = -5; dz <= 5; ++dz) {
                    for (int dy = -2; dy <= 6; ++dy) {
                        uint8_t b = pano_world.get_block(ix + dx, std::clamp(iy + dy, 0, Config::GRID_Y - 1), iz + dz);
                        if (b == Config::LEAVES || b == Config::WOOD || b == Config::BIRCH_WOOD ||
                            Config::is_fluid_block(b)) {
                            return false;
                        }
                        if (dx >= -2 && dx <= 2 && dz >= -2 && dz <= 2 && dy >= 0 &&
                            pano_world.sample_density_trilinear(px + dx, py + dy, pz + dz) >= Config::ISO_SURFACE) {
                            return false;
                        }
                    }
                }
            }
            return true;
        };

        float surf_y = pano_world.get_spawn_surface_y(pano_pos.x, pano_pos.z);
        pano_pos.y = std::max(surf_y + 4.5f, Config::WATER_LEVEL + 4.5f);
        if (!is_pano_spot_clear(pano_pos.x, pano_pos.y, pano_pos.z)) {
            bool found_clear = false;
            for (int rad = 12; rad <= 120 && !found_clear; rad += 12) {
                for (int k = 0; k < 16 && !found_clear; ++k) {
                    float ang = static_cast<float>(k) * (6.2831853f / 16.0f);
                    float cx = 42.0f + std::cos(ang) * static_cast<float>(rad);
                    float cz = 36.0f + std::sin(ang) * static_cast<float>(rad);
                    float sy = pano_world.get_spawn_surface_y(cx, cz);
                    if (sy <= Config::WATER_LEVEL + 1.0f) continue;
                    float cy = sy + 4.5f;
                    if (is_pano_spot_clear(cx, cy, cz)) {
                        pano_pos = { cx, cy, cz };
                        found_clear = true;
                    }
                }
            }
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

        ensure_scene_rt(1024, 1024);
        RenderTexture2D rt = LoadRenderTexture(1024, 1024);
        SetTextureFilter(rt.texture, TEXTURE_FILTER_POINT);
        bool use_pano_post = (scene_rt.id != 0 && scene_rt.depth.id != 0 && postProcessShader.id != 0);

        PixelArtRenderer pano_pa;
        pano_pa.init(Config::PIXEL_ART_PROBE_RES);
        Vector3 pano_sun_dir = Vector3Normalize({ std::cos(day_time), std::sin(day_time), 0.0f });
        pano_pa.set_sun_dir(pano_sun_dir);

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

        float zero_rain = 0.0f;
        if (skyboxRainLoc >= 0) SetShaderValue(skyboxShader, skyboxRainLoc, &zero_rain, SHADER_UNIFORM_FLOAT);
        if (terrainSolidRainLoc >= 0) SetShaderValue(pano_world.mat_solid.shader, terrainSolidRainLoc, &zero_rain, SHADER_UNIFORM_FLOAT);
        if (terrainPlantsRainLoc >= 0) SetShaderValue(pano_world.mat_plants.shader, terrainPlantsRainLoc, &zero_rain, SHADER_UNIFORM_FLOAT);
        if (waterRainLoc >= 0) SetShaderValue(pano_world.mat_water.shader, waterRainLoc, &zero_rain, SHADER_UNIFORM_FLOAT);

        // Warmup cubemap Pixel Art 3D desde pano_pos
        {
            Camera3D warm_cam = { 0 };
            warm_cam.position = pano_pos;
            warm_cam.target = Vector3Add(pano_pos, dirs[0]);
            warm_cam.up = ups[0];
            warm_cam.fovy = 90.0f;
            warm_cam.projection = CAMERA_PERSPECTIVE;
            auto pano_probe_cb = [&](const Camera3D& probe_cam, float probe_aspect) {
                SetShaderValue(pano_world.mat_solid.shader, camPosLocSolid, &probe_cam.position, SHADER_UNIFORM_VEC3);
                SetShaderValue(pano_world.mat_plants.shader, camPosLocPlants, &probe_cam.position, SHADER_UNIFORM_VEC3);
                SetShaderValue(pano_world.mat_water.shader, camPosLocWater, &probe_cam.position, SHADER_UNIFORM_VEC3);
                DrawCelestialScene(probe_cam, day_time, light_intensity, tex_sun, tex_moon, tex_clouds,
                                   sky_side, sky_top, sky_bottom, skyboxShader, skyboxSunDirLoc, skyboxViewRotLoc, skyboxCamPosLoc,
                                   pano_world.mat_solid, terrainSolidSunDirLoc, pano_world.mat_plants, terrainPlantsSunDirLoc,
                                   pano_world.mat_water, waterSunDirLoc);
                pano_world.draw(probe_cam, false, true, probe_aspect);
            };
            for (int w = 0; w < 2; ++w) {
                pano_pa.update(warm_cam, 0, pano_world.chunk_count(), 0, 1.0f, pano_probe_cb, sky_color);
            }
        }

        for (int face = 0; face < 6; ++face) {
            Camera3D face_cam = { 0 };
            face_cam.position = pano_pos;
            face_cam.target = Vector3Add(pano_pos, dirs[face]);
            face_cam.up = ups[face];
            face_cam.fovy = 90.0f;
            face_cam.projection = CAMERA_PERSPECTIVE;

            BeginTextureMode(use_pano_post ? scene_rt : rt);
            ClearBackground(sky_color);
            rlSetClipPlanes(0.05, static_cast<double>(Config::get_far_clip()));
            BeginMode3D(face_cam);
            if (pano_pa.ready()) {
                pano_pa.render(face_cam, 1024, 1024);
            } else {
                DrawCelestialScene(face_cam, day_time, light_intensity, tex_sun, tex_moon, tex_clouds,
                                   sky_side, sky_top, sky_bottom, skyboxShader, skyboxSunDirLoc, skyboxViewRotLoc, skyboxCamPosLoc,
                                   pano_world.mat_solid, terrainSolidSunDirLoc, pano_world.mat_plants, terrainPlantsSunDirLoc,
                                   pano_world.mat_water, waterSunDirLoc);
                pano_world.draw(face_cam, false, true);
            }
            EndMode3D();
            EndTextureMode();

            if (use_pano_post) {
                BeginTextureMode(rt);
                ClearBackground(BLACK);

                float pp_res[2] = { 1024.0f, 1024.0f };
                int fluid_state = 0;
                float low_hp_z = 0.0f, hurt_z = 0.0f, near_p = 0.05f, far_p = static_cast<float>(Config::get_far_clip());
                float vig_off = 0.0f;

                Vector3 c_fwd = Vector3Normalize(Vector3Subtract(face_cam.target, face_cam.position));
                Vector3 c_right = Vector3Normalize(Vector3CrossProduct(c_fwd, face_cam.up));
                Vector3 c_up = Vector3CrossProduct(c_right, c_fwd);
                float vx = Vector3DotProduct(pano_sun_dir, c_right);
                float vy = Vector3DotProduct(pano_sun_dir, c_up);
                float vz = Vector3DotProduct(pano_sun_dir, c_fwd);
                float sun_uv_arr[2] = { 0.5f, 0.5f };
                float sun_vis = 0.0f;
                if (vz > 0.06f && pano_sun_dir.y > -0.10f) {
                    float half_h = std::tan(face_cam.fovy * 0.5f * DEG2RAD);
                    float eff_vz = std::max(vz, 0.22f);
                    float ndc_x = (vx / eff_vz) / half_h;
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
                    float elev_fade = std::clamp((pano_sun_dir.y + 0.10f) * 4.8f, 0.0f, 1.0f);
                    sun_vis = ang_fade * elev_fade;
                }

                if (ppResLoc >= 0) SetShaderValue(postProcessShader, ppResLoc, pp_res, SHADER_UNIFORM_VEC2);
                if (ppTimeLoc >= 0) SetShaderValue(postProcessShader, ppTimeLoc, &shaderTime, SHADER_UNIFORM_FLOAT);
                if (ppFluidLoc >= 0) SetShaderValue(postProcessShader, ppFluidLoc, &fluid_state, SHADER_UNIFORM_INT);
                if (ppDayLoc >= 0) SetShaderValue(postProcessShader, ppDayLoc, &dayFactor, SHADER_UNIFORM_FLOAT);
                if (ppLowHpLoc >= 0) SetShaderValue(postProcessShader, ppLowHpLoc, &low_hp_z, SHADER_UNIFORM_FLOAT);
                if (ppHurtLoc >= 0) SetShaderValue(postProcessShader, ppHurtLoc, &hurt_z, SHADER_UNIFORM_FLOAT);
                if (ppNearLoc >= 0) SetShaderValue(postProcessShader, ppNearLoc, &near_p, SHADER_UNIFORM_FLOAT);
                if (ppFarLoc >= 0) SetShaderValue(postProcessShader, ppFarLoc, &far_p, SHADER_UNIFORM_FLOAT);
                if (ppSunUvLoc >= 0) SetShaderValue(postProcessShader, ppSunUvLoc, sun_uv_arr, SHADER_UNIFORM_VEC2);
                if (ppSunVisLoc >= 0) SetShaderValue(postProcessShader, ppSunVisLoc, &sun_vis, SHADER_UNIFORM_FLOAT);
                if (ppRainLoc >= 0) SetShaderValue(postProcessShader, ppRainLoc, &zero_rain, SHADER_UNIFORM_FLOAT);
                if (ppVignetteLoc >= 0) SetShaderValue(postProcessShader, ppVignetteLoc, &vig_off, SHADER_UNIFORM_FLOAT);
                int pixel_art_mode_flag = pano_pa.ready() ? 1 : 0;
                int has_lut = (pixel_art_mode_flag && pano_pa.palette_texture().id != 0) ? 1 : 0;
                float eff_ty = std::max(1.0f, static_cast<float>(Config::PIXEL_ART_PROBE_RES) * std::tan(face_cam.fovy * 0.5f * DEG2RAD));
                float px_scale = pixel_art_mode_flag ? std::max(1.0f, 1024.0f / eff_ty) : 1.0f;
                if (ppPixelArtLoc >= 0) SetShaderValue(postProcessShader, ppPixelArtLoc, &pixel_art_mode_flag, SHADER_UNIFORM_INT);
                if (ppPixelScaleLoc >= 0) SetShaderValue(postProcessShader, ppPixelScaleLoc, &px_scale, SHADER_UNIFORM_FLOAT);
                if (ppHasPaletteLutLoc >= 0) SetShaderValue(postProcessShader, ppHasPaletteLutLoc, &has_lut, SHADER_UNIFORM_INT);
                SetTextureFilter(scene_rt.texture, pixel_art_mode_flag ? TEXTURE_FILTER_POINT : TEXTURE_FILTER_BILINEAR);

                BeginShaderMode(postProcessShader);
                if (ppDepthTexLoc >= 0) SetShaderValueTexture(postProcessShader, ppDepthTexLoc, scene_rt.depth);
                if (has_lut && ppPaletteLutLoc >= 0) SetShaderValueTexture(postProcessShader, ppPaletteLutLoc, pano_pa.palette_texture());
                DrawTexturePro(
                    scene_rt.texture,
                    Rectangle{ 0.0f, 0.0f, static_cast<float>(scene_rt.texture.width), -static_cast<float>(scene_rt.texture.height) },
                    Rectangle{ 0.0f, 0.0f, 1024.0f, 1024.0f },
                    Vector2{ 0.0f, 0.0f },
                    0.0f,
                    WHITE
                );
                EndShaderMode();
                EndTextureMode();
            }

            Image img = LoadImageFromTexture(rt.texture);
            ImageFlipVertical(&img);
            std::string out_file = cli_panorama_dir + "/panorama_" + std::to_string(face) + ".png";
            ExportImage(img, out_file.c_str());
            if (also_save_source_assets) {
                std::string src_file = "../assets/panorama/panorama_" + std::to_string(face) + ".png";
                ExportImage(img, src_file.c_str());
            }
            UnloadImage(img);
            std::cout << "[Panorama] Saved " << out_file << (use_pano_post ? " (postprocess)" : "") << std::endl;
        }

        UnloadRenderTexture(rt);
        unload_scene_rt();
        pano_pa.shutdown();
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
        g_cozy_system.cleanup();
    KenneyUI::cleanup();
    AudioManager::get().cleanup();
        gpu_ctx.shutdown();
        Chunk::flush_gl_delete_queue(0);
        CloseWindow();
        return 0;
    }

    if (cli_capture_mobs) {
        db = nullptr;
        Config::WORLD_SEED = Config::DEFAULT_WORLD_SEED;
        reseed_global_noise(Config::WORLD_SEED);
        Config::set_render_distance(6);

        World mob_world(mat_solid, mat_plants, mat_water);
        mob_world.mat_water_depth = mat_water_depth;
        g_world = &mob_world;

        const float stage_cx = 8.0f;
        const float stage_cz = 8.0f;
        int scx = static_cast<int>(std::floor(stage_cx / Config::CHUNK_SIZE));
        int scz = static_cast<int>(std::floor(stage_cz / Config::CHUNK_SIZE));
        auto wait_chunks = [&]() {
            for (int iter = 0; iter < 1200; ++iter) {
                mob_world.update({ stage_cx, 72.0f, stage_cz });
                Chunk::flush_gl_delete_queue(0);
                bool ready = true;
                for (int dx = -4; dx <= 4 && ready; ++dx) {
                    for (int dz = -4; dz <= 4; ++dz) {
                        Chunk* c = mob_world.get_chunk(scx + dx, scz + dz);
                        if (!c || !c->is_ready.load() || c->needs_upload.load() || c->is_dirty.load()) {
                            ready = false;
                            break;
                        }
                    }
                }
                if (ready) break;
                std::this_thread::sleep_for(std::chrono::milliseconds(15));
            }
            global_thread_pool.wait_idle();
            for (int pass = 0; pass < 4; ++pass) {
                mob_world.update({ stage_cx, 72.0f, stage_cz });
            }
        };
        wait_chunks();

        // Scan downward skipping tree/plant blocks so floor_y always hits true terrain surface
        int floor_y = 63;
        const int icx = static_cast<int>(stage_cx);
        const int icz = static_cast<int>(stage_cz);
        for (int y = Config::GRID_Y - 12; y >= 32; --y) {
            uint8_t b = mob_world.get_block(icx, y, icz);
            if (b == Config::GRASS || b == Config::DIRT || b == Config::SAND || b == Config::STONE) {
                floor_y = y;
                break;
            }
        }
        for (int wx = icx - 14; wx <= icx + 14; ++wx) {
            for (int wz = icz - 12; wz <= icz + 12; ++wz) {
                for (int wy = floor_y - 4; wy <= floor_y; ++wy) {
                    uint8_t blk = (wy == floor_y) ? Config::GRASS : Config::DIRT;
                    mob_world.set_block(wx, wy, wz, blk);
                    mob_world.set_density(wx, wy, wz, 1.0f, blk);
                }
                for (int wy = floor_y + 1; wy <= floor_y + 28; ++wy) {
                    mob_world.set_block(wx, wy, wz, Config::AIR);
                    mob_world.set_density(wx, wy, wz, -1.0f, Config::AIR);
                }
            }
        }
        // Flush async chunk rebuild threads and upload edited meshes
        wait_chunks();

        auto find_surface = [&](float mx, float mz) -> float {
            float lo = static_cast<float>(floor_y) - 1.0f;
            float hi = static_cast<float>(floor_y) + 2.0f;
            for (int step = 0; step < 24; ++step) {
                float mid = 0.5f * (lo + hi);
                if (mob_world.sample_density_trilinear(mx, mid, mz) >= Config::ISO_SURFACE) {
                    lo = mid;
                } else {
                    hi = mid;
                }
            }
            return lo;
        };

        MobSystem showcase;
        auto add_mob = [&](const std::string& id, float mx, float mz, float yaw, float phase, int sz = 0) {
            float gy = find_surface(mx, mz);
            if (showcase.spawn_mob(id, { mx, gy, mz }, sz)) {
                auto& m = showcase.mobs.back();
                m.yaw = yaw;
                m.prev_yaw = yaw;
                m.walk_phase = phase;
                m.grounded = true;
            }
        };
        add_mob("boar",     stage_cx - 3.05f, stage_cz + 0.20f,  24.0f, 0.6f);
        add_mob("deer",     stage_cx - 1.55f, stage_cz - 0.12f,  28.0f, 0.9f);
        add_mob("sheep",    stage_cx - 0.05f, stage_cz + 0.12f, -16.0f, 0.5f);
        add_mob("cow",      stage_cx + 1.45f, stage_cz + 0.05f, -22.0f, 0.4f);
        add_mob("slime",    stage_cx + 2.85f, stage_cz + 0.10f, -14.0f, 0.0f, 3);
        add_mob("slime",    stage_cx + 3.55f, stage_cz + 0.72f, -24.0f, 0.0f, 1);
        add_mob("zombie",   stage_cx + 4.55f, stage_cz - 0.10f, -22.0f, 1.1f);
        add_mob("skeleton", stage_cx + 5.75f, stage_cz + 0.05f, -26.0f, 0.8f);

        UI showcase_ui(spritesheet, spritesheet_items);
        showcase_ui.selected_slot = 0;
        ViewmodelState showcase_vm;
        ThirdPersonPlayerParams player_p = { 0 };
        float px = stage_cx - 4.45f;
        float pz = stage_cz + 0.10f;
        player_p.feet_pos = { px, find_surface(px, pz), pz };
        player_p.body_yaw_deg = 24.0f;
        player_p.head_yaw_deg = 16.0f;
        player_p.head_pitch_deg = -4.0f;
        player_p.walk_phase = 0.45f;
        player_p.walk_amount = 0.25f;
        player_p.light = 1.0f;
        player_p.hurt_flash = 0.0f;
        player_p.is_dead = false;
        player_p.is_grounded = true;

        float base_y = static_cast<float>(floor_y) + 0.5f;
        Camera3D mcam = { 0 };
        mcam.position = { stage_cx + 0.65f, base_y + 1.95f, stage_cz + 10.25f };
        mcam.target = { stage_cx + 0.65f, base_y + 1.02f, stage_cz };
        mcam.up = { 0.0f, 1.0f, 0.0f };
        mcam.fovy = 50.0f;
        mcam.projection = CAMERA_PERSPECTIVE;

        float day_time = 1.45f;
        float shaderTime = 12.0f;
        float dayFactor = 1.0f;
        float light_intensity = 1.0f;
        float fogColorVec[3] = { 135.0f / 255.0f, 206.0f / 255.0f, 235.0f / 255.0f };
        float fog_start = Config::get_fog_start();
        float fog_end = Config::get_fog_end();
        Color sky_color = { 186, 235, 252, 255 };

        SetShaderValue(mat_solid.shader, timeLocSolid, &shaderTime, SHADER_UNIFORM_FLOAT);
        SetShaderValue(mat_solid.shader, camPosLocSolid, &mcam.position, SHADER_UNIFORM_VEC3);
        SetShaderValue(mat_plants.shader, timeLocPlants, &shaderTime, SHADER_UNIFORM_FLOAT);
        SetShaderValue(mat_plants.shader, camPosLocPlants, &mcam.position, SHADER_UNIFORM_VEC3);
        SetShaderValue(mat_water.shader, timeLocWater, &shaderTime, SHADER_UNIFORM_FLOAT);
        SetShaderValue(mat_water.shader, camPosLocWater, &mcam.position, SHADER_UNIFORM_VEC3);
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

        float zero_rain = 0.0f;
        if (skyboxRainLoc >= 0) SetShaderValue(skyboxShader, skyboxRainLoc, &zero_rain, SHADER_UNIFORM_FLOAT);
        if (terrainSolidRainLoc >= 0) SetShaderValue(mob_world.mat_solid.shader, terrainSolidRainLoc, &zero_rain, SHADER_UNIFORM_FLOAT);
        if (terrainPlantsRainLoc >= 0) SetShaderValue(mob_world.mat_plants.shader, terrainPlantsRainLoc, &zero_rain, SHADER_UNIFORM_FLOAT);
        if (waterRainLoc >= 0) SetShaderValue(mob_world.mat_water.shader, waterRainLoc, &zero_rain, SHADER_UNIFORM_FLOAT);

        RenderTexture2D rt = LoadRenderTexture(1280, 720);
        SetTextureFilter(rt.texture, TEXTURE_FILTER_BILINEAR);

        BeginTextureMode(rt);
        ClearBackground(sky_color);
        rlSetClipPlanes(0.05, static_cast<double>(Config::get_far_clip()));
        BeginMode3D(mcam);
        DrawCelestialScene(mcam, day_time, light_intensity, tex_sun, tex_moon, tex_clouds,
                           sky_side, sky_top, sky_bottom, skyboxShader, skyboxSunDirLoc, skyboxViewRotLoc, skyboxCamPosLoc,
                           mob_world.mat_solid, terrainSolidSunDirLoc, mob_world.mat_plants, terrainPlantsSunDirLoc,
                           mob_world.mat_water, waterSunDirLoc);
        mob_world.draw(mcam, false, true);
        DrawThirdPersonPlayer(player_p, showcase_vm, showcase_ui, spritesheet, spritesheet_items);
        showcase.draw(mcam, mob_world, light_intensity, 1.0f);
        EndMode3D();
        EndTextureMode();

        Image img = LoadImageFromTexture(rt.texture);
        ImageFlipVertical(&img);
        auto out_parent = std::filesystem::path(cli_capture_mobs_out).parent_path();
        if (!out_parent.empty()) std::filesystem::create_directories(out_parent);
        ExportImage(img, cli_capture_mobs_out.c_str());
        UnloadImage(img);
        std::cout << "[CaptureMobs] Saved " << cli_capture_mobs_out
                  << " (" << showcase.mobs.size() << " mobs)" << std::endl;

        if (!cli_capture_hand_out.empty()) {
            UI hand_ui(spritesheet, spritesheet_items);
            hand_ui.selected_slot = 9;
            ViewmodelState hand_vm;
            hand_vm.prev_slot = 9;
            hand_vm.prev_tool_idx = -2;
            hand_vm.equip_anim = 1.0f;
            BeginTextureMode(rt);
            ClearBackground(sky_color);
            rlSetClipPlanes(0.05, static_cast<double>(Config::get_far_clip()));
            BeginMode3D(mcam);
            DrawCelestialScene(mcam, day_time, light_intensity, tex_sun, tex_moon, tex_clouds,
                               sky_side, sky_top, sky_bottom, skyboxShader, skyboxSunDirLoc, skyboxViewRotLoc, skyboxCamPosLoc,
                               mob_world.mat_solid, terrainSolidSunDirLoc, mob_world.mat_plants, terrainPlantsSunDirLoc,
                               mob_world.mat_water, waterSunDirLoc);
            mob_world.draw(mcam, false, true);
            EndMode3D();
            DrawFirstPersonViewmodel(hand_vm, hand_ui, spritesheet, spritesheet_items, light_intensity,
                                     false, 0.0f, true, 0.016f, 1.0f, true, 0.0f, 0.0f, 0.0f);
            EndTextureMode();

            Image himg = LoadImageFromTexture(rt.texture);
            ImageFlipVertical(&himg);
            auto hout_parent = std::filesystem::path(cli_capture_hand_out).parent_path();
            if (!hout_parent.empty()) std::filesystem::create_directories(hout_parent);
            ExportImage(himg, cli_capture_hand_out.c_str());
            UnloadImage(himg);
            std::cout << "[CaptureHand] Saved " << cli_capture_hand_out << std::endl;
        }

        if (!cli_capture_held_dir.empty()) {
            std::filesystem::create_directories(cli_capture_held_dir);
            auto save_rt_to = [&](const std::string& filename) {
                Image img_c = LoadImageFromTexture(rt.texture);
                ImageFlipVertical(&img_c);
                std::string full = cli_capture_held_dir + "/" + filename;
                ExportImage(img_c, full.c_str());
                UnloadImage(img_c);
                std::cout << "[CaptureHeld] Saved " << full << std::endl;
            };

            auto cap_fp = [&](const std::string& filename, auto setup_ui_fn) {
                UI tui(spritesheet, spritesheet_items);
                ViewmodelState tvm;
                setup_ui_fn(tui, tvm);
                tvm.prev_slot = tui.selected_slot;
                tvm.prev_tool_idx = (tui.selected_slot == 0) ? tui.selected_tool_idx : -2;
                tvm.equip_anim = 1.0f;
                BeginTextureMode(rt);
                ClearBackground(sky_color);
                rlSetClipPlanes(0.05, static_cast<double>(Config::get_far_clip()));
                BeginMode3D(mcam);
                DrawCelestialScene(mcam, day_time, light_intensity, tex_sun, tex_moon, tex_clouds,
                                   sky_side, sky_top, sky_bottom, skyboxShader, skyboxSunDirLoc, skyboxViewRotLoc, skyboxCamPosLoc,
                                   mob_world.mat_solid, terrainSolidSunDirLoc, mob_world.mat_plants, terrainPlantsSunDirLoc,
                                   mob_world.mat_water, waterSunDirLoc);
                mob_world.draw(mcam, false, true);
                EndMode3D();
                DrawFirstPersonViewmodel(tvm, tui, spritesheet, spritesheet_items, light_intensity,
                                         false, 0.0f, true, 0.016f, 1.0f, true, 0.0f, 0.0f, 0.0f);
                EndTextureMode();
                save_rt_to(filename);
            };

            cap_fp("fp_sword.png", [](UI& tui, ViewmodelState&) {
                tui.add_tool(Config::TOOL_SWORD, Config::TIER_WOOD);
                tui.selected_slot = 0;
                tui.selected_tool_idx = 0;
            });
            cap_fp("fp_pickaxe.png", [](UI& tui, ViewmodelState&) {
                tui.add_tool(Config::TOOL_PICKAXE, Config::TIER_WOOD);
                tui.selected_slot = 0;
                tui.selected_tool_idx = 0;
            });
            cap_fp("fp_axe.png", [](UI& tui, ViewmodelState&) {
                tui.add_tool(Config::TOOL_AXE, Config::TIER_WOOD);
                tui.selected_slot = 0;
                tui.selected_tool_idx = 0;
            });
            cap_fp("fp_shovel.png", [](UI& tui, ViewmodelState&) {
                tui.add_tool(Config::TOOL_SHOVEL, Config::TIER_WOOD);
                tui.selected_slot = 0;
                tui.selected_tool_idx = 0;
            });
            cap_fp("fp_hammer.png", [](UI& tui, ViewmodelState&) {
                tui.add_tool(Config::TOOL_HAMMER, Config::TIER_WOOD);
                tui.selected_slot = 0;
                tui.selected_tool_idx = 0;
            });
            cap_fp("fp_swing_windup.png", [](UI& tui, ViewmodelState& tvm) {
                tui.add_tool(Config::TOOL_SWORD, Config::TIER_WOOD);
                tui.selected_slot = 0;
                tui.selected_tool_idx = 0;
                tvm.swing_timer = 0.10f;
            });
            cap_fp("fp_swing_hit.png", [](UI& tui, ViewmodelState& tvm) {
                tui.add_tool(Config::TOOL_SWORD, Config::TIER_WOOD);
                tui.selected_slot = 0;
                tui.selected_tool_idx = 0;
                tvm.swing_timer = 0.38f;
            });
            cap_fp("fp_swing_return.png", [](UI& tui, ViewmodelState& tvm) {
                tui.add_tool(Config::TOOL_SWORD, Config::TIER_WOOD);
                tui.selected_slot = 0;
                tui.selected_tool_idx = 0;
                tvm.swing_timer = 0.70f;
            });
            cap_fp("fp_stick.png", [](UI& tui, ViewmodelState&) {
                tui.add_item(Config::ITEM_STICK, 4);
                tui.selected_slot = 1;
            });
            cap_fp("fp_planks.png", [](UI& tui, ViewmodelState&) {
                tui.add_resource(Config::PLANKS_CUBE, 8);
                tui.selected_slot = 1;
            });
            cap_fp("fp_dirt.png", [](UI& tui, ViewmodelState&) {
                tui.add_resource(Config::DIRT, 8);
                tui.selected_slot = 1;
            });
            cap_fp("fp_plant.png", [](UI& tui, ViewmodelState&) {
                tui.add_resource(Config::FIREFLY_GRASS, 2);
                tui.selected_slot = 1;
            });
            cap_fp("fp_eat.png", [](UI& tui, ViewmodelState& tvm) {
                tui.add_item(Config::ITEM_APPLE, 3);
                tui.selected_slot = 1;
                tvm.is_eating = true;
                tvm.eat_progress = 0.6f;
            });
            cap_fp("fp_bow_idle.png", [](UI& tui, ViewmodelState& tvm) {
                tui.add_tool(Config::TOOL_BOW, Config::TIER_WOOD);
                tui.selected_slot = 0;
                tui.selected_tool_idx = 0;
                tvm.is_drawing_bow = false;
                tvm.bow_draw_progress = 0.0f;
            });
            cap_fp("fp_bow_mid.png", [](UI& tui, ViewmodelState& tvm) {
                tui.add_tool(Config::TOOL_BOW, Config::TIER_WOOD);
                tui.selected_slot = 0;
                tui.selected_tool_idx = 0;
                tvm.is_drawing_bow = true;
                tvm.bow_draw_progress = 0.55f;
            });
            cap_fp("fp_bow_draw.png", [](UI& tui, ViewmodelState& tvm) {
                tui.add_tool(Config::TOOL_BOW, Config::TIER_WOOD);
                tui.selected_slot = 0;
                tui.selected_tool_idx = 0;
                tvm.is_drawing_bow = true;
                tvm.bow_draw_progress = 1.0f;
            });

            // 3rd person showcase: Player holding Sword, Player aiming Bow, Skeleton aiming Bow
            MobSystem tp_mobs;
            if (tp_mobs.spawn_mob("skeleton", { stage_cx + 1.10f, find_surface(stage_cx + 1.10f, stage_cz + 1.2f), stage_cz + 1.2f })) {
                auto& sk = tp_mobs.mobs.back();
                sk.yaw = -16.0f;
                sk.prev_yaw = -16.0f;
                sk.is_aggro = true;
                sk.has_los = true;
                sk.ranged_charge = 0.92f;
                sk.prev_ranged_charge = 0.92f;
                sk.grounded = true;
                tp_mobs.spawn_arrow({ sk.pos.x - 0.15f, sk.pos.y + 1.36f, sk.pos.z + 1.35f },
                                    { -4.0f, 0.5f, 14.0f }, 4, false, true, sk.id);
            }
            UI ui_sword(spritesheet, spritesheet_items);
            ui_sword.add_tool(Config::TOOL_SWORD, Config::TIER_WOOD);
            ui_sword.selected_slot = 0;
            ui_sword.selected_tool_idx = 0;
            ViewmodelState vm_sword;

            UI ui_bow(spritesheet, spritesheet_items);
            ui_bow.add_tool(Config::TOOL_BOW, Config::TIER_WOOD);
            ui_bow.selected_slot = 0;
            ui_bow.selected_tool_idx = 0;
            ViewmodelState vm_bow;
            vm_bow.is_drawing_bow = true;
            vm_bow.bow_draw_progress = 1.0f;

            ThirdPersonPlayerParams p1 = player_p;
            p1.feet_pos = { stage_cx - 1.35f, find_surface(stage_cx - 1.35f, stage_cz + 1.3f), stage_cz + 1.3f };
            p1.body_yaw_deg = 22.0f; p1.head_yaw_deg = 16.0f; p1.walk_amount = 0.0f;
            ThirdPersonPlayerParams p2 = player_p;
            p2.feet_pos = { stage_cx - 0.15f, find_surface(stage_cx - 0.15f, stage_cz + 1.4f), stage_cz + 1.4f };
            p2.body_yaw_deg = 18.0f; p2.head_yaw_deg = 18.0f; p2.head_pitch_deg = -4.0f; p2.walk_amount = 0.0f;

            Camera3D tp_cam = mcam;
            tp_cam.position = { stage_cx - 0.10f, base_y + 1.45f, stage_cz + 5.20f };
            tp_cam.target = { stage_cx - 0.10f, base_y + 1.05f, stage_cz + 1.25f };
            BeginTextureMode(rt);
            ClearBackground(sky_color);
            rlSetClipPlanes(0.05, static_cast<double>(Config::get_far_clip()));
            BeginMode3D(tp_cam);
            DrawCelestialScene(tp_cam, day_time, light_intensity, tex_sun, tex_moon, tex_clouds,
                               sky_side, sky_top, sky_bottom, skyboxShader, skyboxSunDirLoc, skyboxViewRotLoc, skyboxCamPosLoc,
                               mob_world.mat_solid, terrainSolidSunDirLoc, mob_world.mat_plants, terrainPlantsSunDirLoc,
                               mob_world.mat_water, waterSunDirLoc);
            mob_world.draw(tp_cam, false, true);
            DrawThirdPersonPlayer(p1, vm_sword, ui_sword, spritesheet, spritesheet_items);
            DrawThirdPersonPlayer(p2, vm_bow, ui_bow, spritesheet, spritesheet_items);
            tp_mobs.draw(tp_cam, mob_world, light_intensity, 1.0f);
            EndMode3D();
            EndTextureMode();
            save_rt_to("tp_held_and_bow.png");
        }

        UnloadRenderTexture(rt);
        mob_world.stop_simulation();
        global_thread_pool.clear_queue();
        global_thread_pool.wait_idle();
        g_gpu_mc = nullptr;
        gpu_mc.shutdown();
        MobRegistry::unload_textures();
        ReloadPlayerSkinTexture();
        texture_atlas.cleanup();
        g_cozy_system.cleanup();
        KenneyUI::cleanup();
        AudioManager::get().cleanup();
        gpu_ctx.shutdown();
        Chunk::flush_gl_delete_queue(0);
        CloseWindow();
        return 0;
    }

    auto make_sanitize_origin = [](World& w) -> PixelArtRenderer::SanitizeOriginFn {
        return [&w](Vector3 raw, Vector3 cam_p) -> Vector3 {
            auto is_solid_pt = [&w](Vector3 pt) -> bool {
                if (w.sample_density_trilinear(pt.x, pt.y, pt.z) > Config::ISO_SURFACE - 0.08f) return true;
                const float m = 0.14f;
                int x0 = static_cast<int>(std::floor(pt.x - m + 0.5f));
                int x1 = static_cast<int>(std::floor(pt.x + m + 0.5f));
                int y0 = static_cast<int>(std::floor(pt.y - m + 0.5f));
                int y1 = static_cast<int>(std::floor(pt.y + m + 0.5f));
                int z0 = static_cast<int>(std::floor(pt.z - m + 0.5f));
                int z1 = static_cast<int>(std::floor(pt.z + m + 0.5f));
                for (int y = y0; y <= y1; ++y) {
                    for (int z = z0; z <= z1; ++z) {
                        for (int x = x0; x <= x1; ++x) {
                            uint8_t b = w.get_block(x, y, z);
                            if (b != Config::AIR && !Config::is_fluid_block(b) && !Config::is_plant_block(b) &&
                                Config::BLOCKS.count(b) && Config::BLOCKS.at(b).shape != Config::SHAPE_TERRAIN) {
                                return true;
                            }
                        }
                    }
                }
                return false;
            };
            if (!is_solid_pt(raw)) return raw;
            const float ts[3] = { 0.35f, 0.68f, 1.0f };
            for (float t : ts) {
                Vector3 cand = Vector3Lerp(raw, cam_p, t);
                if (!is_solid_pt(cand)) return cand;
            }
            return cam_p;
        };
    };

    if (cli_capture_pixelart) {
        db = nullptr;
        Config::WORLD_SEED = Config::DEFAULT_WORLD_SEED;
        reseed_global_noise(Config::WORLD_SEED);
        Config::set_render_distance(6);
        Config::FOV = 90.0f;
        Config::PIXEL_ART_ENABLED = true;
        Config::POSTPROCESS_ENABLED = true;
        Config::DYNAMIC_HAND_LIGHT = true;

        World cap_world(mat_solid, mat_plants, mat_water);
        cap_world.mat_water_depth = mat_water_depth;
        g_world = &cap_world;

        const float stage_cx = -528.0f;
        const float stage_cz = -92.0f;
        const int scx = static_cast<int>(std::floor(stage_cx / Config::CHUNK_SIZE));
        const int scz = static_cast<int>(std::floor(stage_cz / Config::CHUNK_SIZE));
        auto wait_chunks = [&]() {
            for (int iter = 0; iter < 1200; ++iter) {
                cap_world.update({ stage_cx, 72.0f, stage_cz });
                Chunk::flush_gl_delete_queue(0);
                bool ready = true;
                for (int dx = -5; dx <= 5 && ready; ++dx) {
                    for (int dz = -5; dz <= 5; ++dz) {
                        Chunk* c = cap_world.get_chunk(scx + dx, scz + dz);
                        if (!c || !c->is_ready.load() || c->needs_upload.load() || c->is_dirty.load()) {
                            ready = false;
                            break;
                        }
                    }
                }
                if (ready) break;
                std::this_thread::sleep_for(std::chrono::milliseconds(15));
            }
            global_thread_pool.wait_idle();
            for (int pass = 0; pass < 4; ++pass) {
                cap_world.update({ stage_cx, 72.0f, stage_cz });
            }
        };
        wait_chunks();

        auto find_ground_y = [&](float wx, float wz) -> float {
            int ix = static_cast<int>(std::floor(wx));
            int iz = static_cast<int>(std::floor(wz));
            int top_block = 62;
            for (int y = Config::GRID_Y - 12; y >= 24; --y) {
                uint8_t b = cap_world.get_block(ix, y, iz);
                if (b == Config::GRASS || b == Config::DIRT || b == Config::SAND || b == Config::STONE || b == Config::GRAVEL) {
                    top_block = y;
                    break;
                }
            }
            float lo = static_cast<float>(top_block) - 1.0f;
            float hi = static_cast<float>(top_block) + 2.5f;
            for (int step = 0; step < 24; ++step) {
                float mid = 0.5f * (lo + hi);
                if (cap_world.sample_density_trilinear(wx, mid, wz) >= Config::ISO_SURFACE) lo = mid;
                else hi = mid;
            }
            return lo;
        };

        // Despejar una pequena zona frente a la camara y colocar bloques, agua y antorcha para prueba completa
        const int icx = static_cast<int>(std::floor(stage_cx));
        const int icz = static_cast<int>(std::floor(stage_cz));
        float center_g = find_ground_y(stage_cx, stage_cz);
        int floor_y = static_cast<int>(std::floor(center_g));

        // Limpiar troncos/hojas justo sobre el corredor de camara (-534..-525, -99..-90)
        for (int wx = icx - 6; wx <= icx + 3; ++wx) {
            for (int wz = icz - 7; wz <= icz + 2; ++wz) {
                for (int wy = floor_y + 1; wy <= floor_y + 14; ++wy) {
                    uint8_t b = cap_world.get_block(wx, wy, wz);
                    if (b == Config::WOOD || b == Config::BIRCH_WOOD || b == Config::LEAVES) {
                        cap_world.set_block(wx, wy, wz, Config::AIR);
                        cap_world.set_density(wx, wy, wz, -1.0f, Config::AIR);
                    }
                }
            }
        }

        // Pequena plataforma/esquina de bloques (ladrillo de piedra, madera, escalera, antorcha) a la izquierda
        int struct_y = static_cast<int>(std::round(find_ground_y(static_cast<float>(icx - 3), static_cast<float>(icz - 3))));
        for (int wx = icx - 4; wx <= icx - 2; ++wx) {
            for (int wz = icz - 4; wz <= icz - 2; ++wz) {
                cap_world.set_block(wx, struct_y - 1, wz, Config::STONE);
                cap_world.set_density(wx, struct_y - 1, wz, 1.0f, Config::STONE);
                cap_world.set_block(wx, struct_y, wz, Config::STONE_BRICK);
            }
        }
        cap_world.set_block(icx - 4, struct_y + 1, icz - 4, Config::PLANKS_CUBE);
        cap_world.set_block(icx - 4, struct_y + 2, icz - 4, Config::PLANKS_CUBE);
        cap_world.set_block(icx - 3, struct_y + 1, icz - 4, Config::STAIRS_WOOD, 2);
        cap_world.set_block(icx - 3, struct_y + 1, icz - 3, Config::TORCH);
        cap_world.set_block(icx - 2, struct_y + 1, icz - 2, Config::TALL_GRASS);

        // Pequena poza de agua cerca de la camara para probar espuma/orilla/profundidad
        int pool_y = static_cast<int>(std::round(find_ground_y(static_cast<float>(icx - 2), static_cast<float>(icz - 6))));
        for (int wx = icx - 3; wx <= icx - 1; ++wx) {
            for (int wz = icz - 7; wz <= icz - 5; ++wz) {
                cap_world.set_block(wx, pool_y - 2, wz, Config::SAND);
                cap_world.set_density(wx, pool_y - 2, wz, 1.0f, Config::SAND);
                cap_world.set_block(wx, pool_y - 1, wz, Config::WATER);
                cap_world.set_density(wx, pool_y - 1, wz, -1.0f, Config::AIR);
                cap_world.set_block(wx, pool_y, wz, Config::AIR);
                cap_world.set_density(wx, pool_y, wz, -1.0f, Config::AIR);
            }
        }
        wait_chunks();

        MobSystem cap_mobs;
        auto add_cap_mob = [&](const std::string& id, float mx, float mz, float yaw, float phase, int sz = 0) {
            float gy = find_ground_y(mx, mz);
            if (cap_mobs.spawn_mob(id, { mx, gy, mz }, sz)) {
                auto& m = cap_mobs.mobs.back();
                m.yaw = yaw;
                m.prev_yaw = yaw;
                m.walk_phase = phase;
                m.grounded = true;
            }
        };
        add_cap_mob("sheep",  stage_cx - 4.8f, stage_cz - 5.8f,  35.0f, 0.5f);
        add_cap_mob("deer",   stage_cx - 6.8f, stage_cz - 7.5f,  25.0f, 0.9f);
        add_cap_mob("zombie", stage_cx - 2.6f, stage_cz - 8.2f,  15.0f, 1.1f);
        add_cap_mob("slime",  stage_cx - 1.2f, stage_cz - 5.2f,  10.0f, 0.0f, 2);

        UI cap_ui(spritesheet, spritesheet_items);
        cap_ui.add_tool(Config::TOOL_SWORD, Config::TIER_DIAMOND);
        cap_ui.selected_slot = 0;
        cap_ui.selected_tool_idx = 0;

        ViewmodelState cap_vm;
        cap_vm.prev_slot = 0;
        cap_vm.prev_tool_idx = 0;
        cap_vm.equip_anim = 1.0f;

        ItemDropManager cap_drops;
        float drop_y = find_ground_y(stage_cx - 2.4f, stage_cz - 4.0f) + 0.35f;
        cap_drops.spawn({ stage_cx - 2.4f, drop_y, stage_cz - 4.0f }, Config::PLANKS_CUBE, false, 1, { 0, 0, 0 }, 0.0f);

        PixelArtRenderer cap_pa;
        if (!cap_pa.init(Config::PIXEL_ART_PROBE_RES)) {
            std::cerr << "[CapturePixelArt] Failed to initialize PixelArtRenderer" << std::endl;
            return 1;
        }

        const int sw_rt = 1280;
        const int sh_rt = 720;
        ensure_scene_rt(sw_rt, sh_rt);
        RenderTexture2D final_rt = LoadRenderTexture(sw_rt, sh_rt);
        SetTextureFilter(final_rt.texture, TEXTURE_FILTER_POINT);

        std::filesystem::create_directories(cli_capture_pixelart_dir);

        const float base_eye_y = find_ground_y(stage_cx, stage_cz) + Config::PLAYER_EYE_HEIGHT + 0.55f;
        const Vector3 base_pos = { stage_cx + 0.35f, base_eye_y, stage_cz + 0.35f };
        const float base_yaw_deg = -132.0f;  // Mira hacia -X, -Z (colinas, agua, estructura y mobs)
        const float base_pitch_deg = -10.5f; // Incluye primer plano, highlight y cielo/sol

        auto make_cam = [&](Vector3 pos, float yaw_deg, float pitch_deg, float fovy) -> Camera3D {
            float yr = yaw_deg * DEG2RAD;
            float pr = pitch_deg * DEG2RAD;
            Vector3 fwd = Vector3Normalize({
                std::cos(pr) * std::cos(yr),
                std::sin(pr),
                std::cos(pr) * std::sin(yr)
            });
            Camera3D c = { 0 };
            c.position = pos;
            c.target = Vector3Add(pos, fwd);
            c.up = { 0.0f, 1.0f, 0.0f };
            c.fovy = fovy;
            c.projection = CAMERA_PERSPECTIVE;
            return c;
        };

        uint64_t cap_ticks = 1;
        float cap_time = 4.0f;

        auto render_and_save = [&](const std::string& filename, const Camera3D& rcam, float day_time, bool use_pixel_mode, float walk_phase, float walk_amt, bool save_png) {
            Config::PIXEL_ART_ENABLED = use_pixel_mode;
            cap_time += 0.05f;
            ++cap_ticks;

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
            float zero_rain = 0.0f;
            float zero_rad = 0.0f;
            Vector3 zero_v = { 0.0f, 0.0f, 0.0f };
            Vector3 warm_c = { 1.0f, 0.86f, 0.58f };

            SetShaderValue(cap_world.mat_solid.shader, timeLocSolid, &cap_time, SHADER_UNIFORM_FLOAT);
            SetShaderValue(cap_world.mat_solid.shader, camPosLocSolid, &rcam.position, SHADER_UNIFORM_VEC3);
            SetShaderValue(cap_world.mat_plants.shader, timeLocPlants, &cap_time, SHADER_UNIFORM_FLOAT);
            SetShaderValue(cap_world.mat_plants.shader, camPosLocPlants, &rcam.position, SHADER_UNIFORM_VEC3);
            const bool active_pa = use_pixel_mode && cap_pa.ready();
            int pa_u = active_pa ? 1 : 0;
            if (pixelArtModeLocSolid >= 0) SetShaderValue(cap_world.mat_solid.shader, pixelArtModeLocSolid, &pa_u, SHADER_UNIFORM_INT);
            if (pixelArtModeLocPlants >= 0) SetShaderValue(cap_world.mat_plants.shader, pixelArtModeLocPlants, &pa_u, SHADER_UNIFORM_INT);
            if (pixelArtModeLocWater >= 0) SetShaderValue(cap_world.mat_water.shader, pixelArtModeLocWater, &pa_u, SHADER_UNIFORM_INT);
            SetShaderValue(cap_world.mat_water.shader, timeLocWater, &cap_time, SHADER_UNIFORM_FLOAT);
            SetShaderValue(cap_world.mat_water.shader, camPosLocWater, &rcam.position, SHADER_UNIFORM_VEC3);
            SetShaderValue(cap_world.mat_water_depth.shader, timeLocWaterDepth, &cap_time, SHADER_UNIFORM_FLOAT);
            SetShaderValue(cap_world.mat_solid.shader, fogLocSolid, fogColorVec, SHADER_UNIFORM_VEC3);
            SetShaderValue(cap_world.mat_plants.shader, fogLocPlants, fogColorVec, SHADER_UNIFORM_VEC3);
            SetShaderValue(cap_world.mat_water.shader, fogLocWater, fogColorVec, SHADER_UNIFORM_VEC3);
            SetShaderValue(cap_world.mat_solid.shader, fogStartLocSolid, &fog_start, SHADER_UNIFORM_FLOAT);
            SetShaderValue(cap_world.mat_solid.shader, fogEndLocSolid, &fog_end, SHADER_UNIFORM_FLOAT);
            SetShaderValue(cap_world.mat_plants.shader, fogStartLocPlants, &fog_start, SHADER_UNIFORM_FLOAT);
            SetShaderValue(cap_world.mat_plants.shader, fogEndLocPlants, &fog_end, SHADER_UNIFORM_FLOAT);
            SetShaderValue(cap_world.mat_water.shader, fogStartLocWater, &fog_start, SHADER_UNIFORM_FLOAT);
            SetShaderValue(cap_world.mat_water.shader, fogEndLocWater, &fog_end, SHADER_UNIFORM_FLOAT);
            if (skyboxRainLoc >= 0) SetShaderValue(skyboxShader, skyboxRainLoc, &zero_rain, SHADER_UNIFORM_FLOAT);
            if (terrainSolidRainLoc >= 0) SetShaderValue(cap_world.mat_solid.shader, terrainSolidRainLoc, &zero_rain, SHADER_UNIFORM_FLOAT);
            if (terrainPlantsRainLoc >= 0) SetShaderValue(cap_world.mat_plants.shader, terrainPlantsRainLoc, &zero_rain, SHADER_UNIFORM_FLOAT);
            if (waterRainLoc >= 0) SetShaderValue(cap_world.mat_water.shader, waterRainLoc, &zero_rain, SHADER_UNIFORM_FLOAT);
            if (dynLightPosLocSolid >= 0) SetShaderValue(cap_world.mat_solid.shader, dynLightPosLocSolid, &zero_v, SHADER_UNIFORM_VEC3);
            if (dynLightColLocSolid >= 0) SetShaderValue(cap_world.mat_solid.shader, dynLightColLocSolid, &warm_c, SHADER_UNIFORM_VEC3);
            if (dynLightRadLocSolid >= 0) SetShaderValue(cap_world.mat_solid.shader, dynLightRadLocSolid, &zero_rad, SHADER_UNIFORM_FLOAT);
            if (dynLightPosLocPlants >= 0) SetShaderValue(cap_world.mat_plants.shader, dynLightPosLocPlants, &zero_v, SHADER_UNIFORM_VEC3);
            if (dynLightColLocPlants >= 0) SetShaderValue(cap_world.mat_plants.shader, dynLightColLocPlants, &warm_c, SHADER_UNIFORM_VEC3);
            if (dynLightRadLocPlants >= 0) SetShaderValue(cap_world.mat_plants.shader, dynLightRadLocPlants, &zero_rad, SHADER_UNIFORM_FLOAT);
            if (dynLightPosLocWater >= 0) SetShaderValue(cap_world.mat_water.shader, dynLightPosLocWater, &zero_v, SHADER_UNIFORM_VEC3);
            if (dynLightColLocWater >= 0) SetShaderValue(cap_world.mat_water.shader, dynLightColLocWater, &warm_c, SHADER_UNIFORM_VEC3);
            if (dynLightRadLocWater >= 0) SetShaderValue(cap_world.mat_water.shader, dynLightRadLocWater, &zero_rad, SHADER_UNIFORM_FLOAT);

            cap_world.mat_solid.maps[MATERIAL_MAP_DIFFUSE].color = WHITE;
            cap_world.mat_water.maps[MATERIAL_MAP_DIFFUSE].color = { 255, 255, 255, 200 };
            cap_world.mat_plants.maps[MATERIAL_MAP_DIFFUSE].color = WHITE;

            Vector3 fwd = Vector3Normalize(Vector3Subtract(rcam.target, rcam.position));
            Vector3 hit_pt = {0}, sol_pt = {0}, emp_pt = {0};
            PlantHitResult plant_res;
            bool hit_ok = VoxelRaycastSmooth(cap_world, rcam.position, fwd, 6.5f, hit_pt, sol_pt, emp_pt, true, &plant_res);
            Vector3 sun_dir_w = Vector3Normalize({ std::cos(day_time), std::sin(day_time), 0.0f });
            BlockHighlightParams bhp = { cap_world, cap_ui, rcam, hit_ok, sol_pt, emp_pt, hit_pt, spritesheet, 0.0f, &plant_res, sun_dir_w, light_intensity, -1, active_pa };

            auto draw_dyn = [&]() {
                cap_drops.draw(spritesheet, light_intensity, 1.0f);
                cap_mobs.draw(rcam, cap_world, light_intensity, 1.0f, zero_v, warm_c, 0.0f);
                if (active_pa) {
                    DrawBlockHighlight(bhp);
                }
            };

            if (active_pa) {
                cap_pa.set_sun_dir(sun_dir_w);
                const float light_sig = dayFactor * 4.0f;
                cap_pa.update(rcam, cap_world.edit_serial.load(std::memory_order_relaxed),
                              cap_world.chunk_count(), cap_ticks, light_sig,
                              [&](const Camera3D& probe_cam, float probe_aspect) {
                    SetShaderValue(cap_world.mat_solid.shader, camPosLocSolid, &probe_cam.position, SHADER_UNIFORM_VEC3);
                    SetShaderValue(cap_world.mat_plants.shader, camPosLocPlants, &probe_cam.position, SHADER_UNIFORM_VEC3);
                    SetShaderValue(cap_world.mat_water.shader, camPosLocWater, &probe_cam.position, SHADER_UNIFORM_VEC3);
                    DrawCelestialScene(probe_cam, day_time, light_intensity, tex_sun, tex_moon, tex_clouds,
                                       sky_side, sky_top, sky_bottom, skyboxShader, skyboxSunDirLoc, skyboxViewRotLoc, skyboxCamPosLoc,
                                       cap_world.mat_solid, terrainSolidSunDirLoc, cap_world.mat_plants, terrainPlantsSunDirLoc,
                                       cap_world.mat_water, waterSunDirLoc, zero_rain);
                    cap_world.draw(probe_cam, false, false, probe_aspect);
                }, sky_color, make_sanitize_origin(cap_world));

                SetShaderValue(cap_world.mat_solid.shader, camPosLocSolid, &rcam.position, SHADER_UNIFORM_VEC3);
                SetShaderValue(cap_world.mat_plants.shader, camPosLocPlants, &rcam.position, SHADER_UNIFORM_VEC3);
                SetShaderValue(cap_world.mat_water.shader, camPosLocWater, &rcam.position, SHADER_UNIFORM_VEC3);

                cap_pa.render_viewmodel(sw_rt, sh_rt, [&]() {
                    DrawFirstPersonViewmodel(cap_vm, cap_ui, spritesheet, spritesheet_items, light_intensity,
                                             false, 0.0f, true, 0.05f, 1.0f, true, walk_phase, walk_amt, 0.0f);
                });
                cap_pa.render_dynamic(rcam, sw_rt, sh_rt, draw_dyn);
            }

            BeginTextureMode(scene_rt);
            ClearBackground(sky_color);
            rlSetClipPlanes(0.05, static_cast<double>(Config::get_far_clip()));
            BeginMode3D(rcam);
            if (active_pa) {
                cap_pa.render(rcam, sw_rt, sh_rt);
            } else {
                DrawCelestialScene(rcam, day_time, light_intensity, tex_sun, tex_moon, tex_clouds,
                                   sky_side, sky_top, sky_bottom, skyboxShader, skyboxSunDirLoc, skyboxViewRotLoc, skyboxCamPosLoc,
                                   cap_world.mat_solid, terrainSolidSunDirLoc, cap_world.mat_plants, terrainPlantsSunDirLoc,
                                   cap_world.mat_water, waterSunDirLoc, zero_rain);
                cap_world.draw(rcam, false, false);
                draw_dyn();
            }
            EndMode3D();

            if (!active_pa) {
                DrawBlockHighlight(bhp);
            }
            EndTextureMode();

            BeginTextureMode(final_rt);
            ClearBackground(BLACK);
            float pp_res[2] = { static_cast<float>(sw_rt), static_cast<float>(sh_rt) };
            int fluid_state = 0;
            float zero_f = 0.0f;
            float near_p = 0.05f;
            float far_p = static_cast<float>(Config::get_far_clip());
            float vig_on = 1.0f;
            Vector3 c_right = Vector3Normalize(Vector3CrossProduct(fwd, rcam.up));
            Vector3 c_up = Vector3CrossProduct(c_right, fwd);
            float vx = Vector3DotProduct(sun_dir_w, c_right);
            float vy = Vector3DotProduct(sun_dir_w, c_up);
            float vz = Vector3DotProduct(sun_dir_w, fwd);
            float sun_uv_arr[2] = { 0.5f, 0.5f };
            float sun_vis = 0.0f;
            if (vz > 0.06f && sun_dir_w.y > -0.10f) {
                float half_h = std::tan(rcam.fovy * 0.5f * DEG2RAD);
                float half_w = half_h * (static_cast<float>(sw_rt) / static_cast<float>(sh_rt));
                float eff_vz = std::max(vz, 0.22f);
                float ndc_x = (vx / eff_vz) / half_w;
                float ndc_y = (vy / eff_vz) / half_h;
                float ndc_len = std::sqrt(ndc_x * ndc_x + ndc_y * ndc_y);
                if (ndc_len > 1.38f) {
                    ndc_x *= 1.38f / ndc_len;
                    ndc_y *= 1.38f / ndc_len;
                }
                sun_uv_arr[0] = ndc_x * 0.5f + 0.5f;
                sun_uv_arr[1] = ndc_y * 0.5f + 0.5f;
                float ang_t = std::clamp((vz - 0.06f) / 0.78f, 0.0f, 1.0f);
                float ang_fade = ang_t * ang_t * (3.0f - 2.0f * ang_t);
                float elev_fade = std::clamp((sun_dir_w.y + 0.10f) * 4.8f, 0.0f, 1.0f);
                sun_vis = ang_fade * elev_fade;
            }
            float eff_ty = std::max(1.0f, static_cast<float>(Config::PIXEL_ART_PROBE_RES) * std::tan(rcam.fovy * 0.5f * DEG2RAD));
            float px_scale = active_pa ? std::max(1.0f, static_cast<float>(sh_rt) / eff_ty) : 1.0f;
            if (ppResLoc >= 0) SetShaderValue(postProcessShader, ppResLoc, pp_res, SHADER_UNIFORM_VEC2);
            if (ppTimeLoc >= 0) SetShaderValue(postProcessShader, ppTimeLoc, &cap_time, SHADER_UNIFORM_FLOAT);
            if (ppFluidLoc >= 0) SetShaderValue(postProcessShader, ppFluidLoc, &fluid_state, SHADER_UNIFORM_INT);
            if (ppDayLoc >= 0) SetShaderValue(postProcessShader, ppDayLoc, &dayFactor, SHADER_UNIFORM_FLOAT);
            if (ppLowHpLoc >= 0) SetShaderValue(postProcessShader, ppLowHpLoc, &zero_f, SHADER_UNIFORM_FLOAT);
            if (ppHurtLoc >= 0) SetShaderValue(postProcessShader, ppHurtLoc, &zero_f, SHADER_UNIFORM_FLOAT);
            if (ppNearLoc >= 0) SetShaderValue(postProcessShader, ppNearLoc, &near_p, SHADER_UNIFORM_FLOAT);
            if (ppFarLoc >= 0) SetShaderValue(postProcessShader, ppFarLoc, &far_p, SHADER_UNIFORM_FLOAT);
            if (ppSunUvLoc >= 0) SetShaderValue(postProcessShader, ppSunUvLoc, sun_uv_arr, SHADER_UNIFORM_VEC2);
            if (ppSunVisLoc >= 0) SetShaderValue(postProcessShader, ppSunVisLoc, &sun_vis, SHADER_UNIFORM_FLOAT);
            if (ppRainLoc >= 0) SetShaderValue(postProcessShader, ppRainLoc, &zero_rain, SHADER_UNIFORM_FLOAT);
            if (ppVignetteLoc >= 0) SetShaderValue(postProcessShader, ppVignetteLoc, &vig_on, SHADER_UNIFORM_FLOAT);
            int has_lut = (active_pa && cap_pa.palette_texture().id != 0) ? 1 : 0;
            if (ppPixelArtLoc >= 0) SetShaderValue(postProcessShader, ppPixelArtLoc, &pa_u, SHADER_UNIFORM_INT);
            if (ppPixelScaleLoc >= 0) SetShaderValue(postProcessShader, ppPixelScaleLoc, &px_scale, SHADER_UNIFORM_FLOAT);
            if (ppHasPaletteLutLoc >= 0) SetShaderValue(postProcessShader, ppHasPaletteLutLoc, &has_lut, SHADER_UNIFORM_INT);
            SetTextureFilter(scene_rt.texture, active_pa ? TEXTURE_FILTER_POINT : TEXTURE_FILTER_BILINEAR);

            BeginShaderMode(postProcessShader);
            if (ppDepthTexLoc >= 0) SetShaderValueTexture(postProcessShader, ppDepthTexLoc, scene_rt.depth);
            if (has_lut && ppPaletteLutLoc >= 0) SetShaderValueTexture(postProcessShader, ppPaletteLutLoc, cap_pa.palette_texture());
            DrawTexturePro(
                scene_rt.texture,
                Rectangle{ 0.0f, 0.0f, static_cast<float>(scene_rt.texture.width), -static_cast<float>(scene_rt.texture.height) },
                Rectangle{ 0.0f, 0.0f, static_cast<float>(sw_rt), static_cast<float>(sh_rt) },
                Vector2{ 0.0f, 0.0f }, 0.0f, WHITE);
            EndShaderMode();

            rlSetClipPlanes(0.01, 1000.0);
            if (active_pa) {
                cap_pa.draw_viewmodel_overlay(sw_rt, sh_rt);
            } else {
                DrawFirstPersonViewmodel(cap_vm, cap_ui, spritesheet, spritesheet_items, light_intensity,
                                         false, 0.0f, true, 0.05f, 1.0f, true, walk_phase, walk_amt, 0.0f);
            }
            EndTextureMode();

            if (save_png) {
                Image img = LoadImageFromTexture(final_rt.texture);
                ImageFlipVertical(&img);
                std::string full = cli_capture_pixelart_dir + "/" + filename;
                ExportImage(img, full.c_str());
                UnloadImage(img);
            }
        };

        auto render_with_ui = [&](const std::string& filename, const Camera3D& rcam) {
            render_and_save("", rcam, 2.38f, true, 0.0f, 0.0f, false);
            BeginTextureMode(final_rt);
            cap_ui.draw();
            EndTextureMode();
            Image img = LoadImageFromTexture(final_rt.texture);
            ImageFlipVertical(&img);
            std::string full = cli_capture_pixelart_dir + "/" + filename;
            ExportImage(img, full.c_str());
            UnloadImage(img);
        };

        const float noon_time = 2.38f;
        const float sunset_time = 2.98f;
        Camera3D cam0 = make_cam(base_pos, base_yaw_deg, base_pitch_deg, 90.0f);

        // Warmup inicial para estabilizar sondas
        render_and_save("", cam0, noon_time, true, 0.0f, 0.0f, false);
        render_and_save("", cam0, noon_time, true, 0.0f, 0.0f, false);

        // Secuencia 4: A/B directo en la misma pose
        render_and_save("ab_standard.png", cam0, noon_time, false, 0.0f, 0.0f, true);
        render_and_save("ab_pixelart.png", cam0, noon_time, true, 0.0f, 0.0f, true);

        // Secuencia 1: Rotacion pura de camara (12 frames)
        for (int f = 0; f < 12; ++f) {
            std::this_thread::sleep_for(std::chrono::milliseconds(35));
            float yaw = base_yaw_deg + static_cast<float>(f) * 0.75f;
            float pitch = base_pitch_deg + static_cast<float>(f) * 0.25f;
            Camera3D rcam = make_cam(base_pos, yaw, pitch, 90.0f);
            char name[64];
            std::snprintf(name, sizeof(name), "rot_%02d.png", f);
            render_and_save(name, rcam, noon_time, true, 0.0f, 0.0f, true);
        }

        // Secuencia 2: Desplazamiento diagonal cruzando celdas de rejilla (16 frames)
        cap_pa.reset();
        render_and_save("", cam0, noon_time, true, 0.0f, 0.0f, false);
        for (int f = 0; f < 16; ++f) {
            std::this_thread::sleep_for(std::chrono::milliseconds(40));
            Vector3 p = {
                base_pos.x - static_cast<float>(f) * 0.11f,
                base_pos.y + std::sin(static_cast<float>(f) * 0.65f) * 0.025f,
                base_pos.z - static_cast<float>(f) * 0.07f
            };
            Camera3D mcam = make_cam(p, base_yaw_deg, base_pitch_deg, 90.0f);
            char name[64];
            std::snprintf(name, sizeof(name), "move_%02d.png", f);
            render_and_save(name, mcam, noon_time, true, static_cast<float>(f) * 0.45f, 1.0f, true);
        }

        // Secuencia 3a: Atardecer (4 frames) y Noche (A/B estandar vs pixel art)
        cap_pa.reset();
        render_and_save("", cam0, sunset_time, true, 0.0f, 0.0f, false);
        for (int f = 0; f < 4; ++f) {
            std::this_thread::sleep_for(std::chrono::milliseconds(35));
            Camera3D scam = make_cam(base_pos, base_yaw_deg + static_cast<float>(f) * 1.2f, base_pitch_deg + 4.0f, 90.0f);
            char name[64];
            std::snprintf(name, sizeof(name), "sunset_%02d.png", f);
            render_and_save(name, scam, sunset_time, true, 0.0f, 0.0f, true);
        }
        const float night_time = 4.65f;
        cap_pa.reset();
        render_and_save("", cam0, night_time, true, 0.0f, 0.0f, false);
        render_and_save("night_standard.png", cam0, night_time, false, 0.0f, 0.0f, true);
        render_and_save("night_pixelart.png", cam0, night_time, true, 0.0f, 0.0f, true);
        Camera3D night_sky_cam = make_cam(base_pos, base_yaw_deg, 48.0f, 90.0f);
        cap_pa.reset();
        render_and_save("", night_sky_cam, night_time, true, 0.0f, 0.0f, false);
        render_and_save("night_clouds_standard.png", night_sky_cam, night_time, false, 0.0f, 0.0f, true);
        render_and_save("night_clouds_pixelart.png", night_sky_cam, night_time, true, 0.0f, 0.0f, true);

        // Secuencia 3b: Zoom (fovy 26) (4 frames)
        cap_pa.reset();
        Camera3D zcam0 = make_cam(base_pos, base_yaw_deg, base_pitch_deg + 1.5f, 26.0f);
        render_and_save("", zcam0, noon_time, true, 0.0f, 0.0f, false);
        for (int f = 0; f < 4; ++f) {
            std::this_thread::sleep_for(std::chrono::milliseconds(35));
            Camera3D zcam = make_cam(base_pos, base_yaw_deg + static_cast<float>(f) * 0.8f, base_pitch_deg + 1.5f, 26.0f);
            char name[64];
            std::snprintf(name, sizeof(name), "zoom_%02d.png", f);
            render_and_save(name, zcam, noon_time, true, 0.0f, 0.0f, true);
        }

        // Secuencia 4b: Escenario de sombras basicas de mobs (claro soleado cercano)
        {
            const int mcx = icx - 10;
            const int mcz = icz + 8;
            float base_gy = find_ground_y(static_cast<float>(mcx), static_cast<float>(mcz));
            int mfloor_y = static_cast<int>(std::floor(base_gy));
            for (int wx = mcx - 7; wx <= mcx + 7; ++wx) {
                for (int wz = mcz - 7; wz <= mcz + 7; ++wz) {
                    for (int wy = mfloor_y - 2; wy <= mfloor_y + 14; ++wy) {
                        uint8_t b = cap_world.get_block(wx, wy, wz);
                        if (b == Config::WOOD || b == Config::BIRCH_WOOD || b == Config::LEAVES || Config::is_plant_block(b)) {
                            cap_world.set_block(wx, wy, wz, Config::AIR);
                            cap_world.set_density(wx, wy, wz, -1.0f, Config::AIR);
                        }
                    }
                }
            }
            wait_chunks();

            MobSystem shadow_mobs;
            auto add_shadow_mob = [&](const std::string& id, float mx, float mz, float yaw, float y_off = 0.0f, int sz = 0) {
                float gy = find_ground_y(mx, mz);
                if (shadow_mobs.spawn_mob(id, { mx, gy + y_off, mz }, sz)) {
                    auto& m = shadow_mobs.mobs.back();
                    m.yaw = yaw;
                    m.prev_yaw = yaw;
                    m.walk_phase = 0.25f;
                    m.grounded = (y_off <= 0.01f);
                }
            };
            const float mx0 = static_cast<float>(mcx);
            const float mz0 = static_cast<float>(mcz);
            add_shadow_mob("sheep",  mx0 - 2.6f, mz0 - 0.6f, 20.0f);
            add_shadow_mob("deer",   mx0 - 0.9f, mz0 - 1.3f, 12.0f);
            add_shadow_mob("zombie", mx0 + 0.9f, mz0 - 1.1f, -8.0f);
            add_shadow_mob("boar",   mx0 + 2.5f, mz0 - 0.4f, -24.0f);
            add_shadow_mob("slime",  mx0 - 1.5f, mz0 + 1.2f, 8.0f, 0.0f, 2);
            add_shadow_mob("slime",  mx0 + 1.4f, mz0 + 1.1f, -10.0f, 0.50f, 2);

            float cam_g = find_ground_y(mx0, mz0 + 5.6f);
            Camera3D mcam = make_cam({ mx0, cam_g + Config::PLAYER_EYE_HEIGHT + 0.65f, mz0 + 5.6f }, -90.0f, -16.0f, 90.0f);

            std::swap(cap_mobs.mobs, shadow_mobs.mobs);
            cap_pa.reset();
            render_and_save("", mcam, noon_time, true, 0.0f, 0.0f, false);
            render_and_save("", mcam, noon_time, true, 0.0f, 0.0f, false);
            render_and_save("mobs_standard.png", mcam, noon_time, false, 0.0f, 0.0f, true);
            render_and_save("mobs_pixelart.png", mcam, noon_time, true, 0.0f, 0.0f, true);
            std::swap(cap_mobs.mobs, shadow_mobs.mobs);
        }

        // Secuencia 5: Caminata por colina suave de pasto (18 frames)
        {
            const int hcx = icx + 14;
            const int hcz = icz + 6;
            const float hx0 = static_cast<float>(hcx);
            const float hz0 = static_cast<float>(hcz);
            float hill_base_y = find_ground_y(hx0, hz0);
            int hbase_i = static_cast<int>(std::floor(hill_base_y));

            // Despejar arboles/plantas y esculpir una colina suave de pasto (~2.4 bloques de alto)
            for (int wx = hcx - 10; wx <= hcx + 10; ++wx) {
                for (int wz = hcz - 10; wz <= hcz + 10; ++wz) {
                    float dx = static_cast<float>(wx) - hx0;
                    float dz = static_cast<float>(wz) - hz0;
                    float dist = std::sqrt(dx * dx + dz * dz);
                    float mound = (dist < 7.0f) ? (2.4f * 0.5f * (1.0f + std::cos(PI * dist / 7.0f))) : 0.0f;
                    float target_h = hill_base_y + mound;

                    for (int wy = hbase_i - 4; wy <= hbase_i + 16; ++wy) {
                        uint8_t cur_b = cap_world.get_block(wx, wy, wz);
                        if (cur_b == Config::WOOD || cur_b == Config::BIRCH_WOOD || cur_b == Config::LEAVES || Config::is_plant_block(cur_b)) {
                            cap_world.set_block(wx, wy, wz, Config::AIR);
                            cap_world.set_density(wx, wy, wz, -1.0f, Config::AIR);
                        }
                        if (dist <= 8.5f && wy <= hbase_i + 6) {
                            float d_val = std::clamp(target_h - static_cast<float>(wy), -1.0f, 1.0f);
                            uint8_t blk = (d_val >= 0.0f) ? ((static_cast<float>(wy) >= target_h - 1.5f) ? Config::GRASS : Config::DIRT) : Config::AIR;
                            cap_world.set_block(wx, wy, wz, blk);
                            cap_world.set_density(wx, wy, wz, d_val, blk);
                        }
                    }
                }
            }
            wait_chunks();

            const float start_z = hz0 - 5.4f;
            float start_g = find_ground_y(hx0, start_z);
            Camera3D hcam0 = make_cam({ hx0, start_g + Config::PLAYER_EYE_HEIGHT + 0.15f, start_z }, 90.0f, -13.0f, 90.0f);
            cap_pa.reset();
            render_and_save("", hcam0, noon_time, true, 0.0f, 0.0f, false);
            render_and_save("", hcam0, noon_time, true, 0.0f, 0.0f, false);

            for (int f = 0; f < 18; ++f) {
                std::this_thread::sleep_for(std::chrono::milliseconds(35));
                float pz = start_z + static_cast<float>(f) * 0.32f;
                float py = find_ground_y(hx0, pz) + Config::PLAYER_EYE_HEIGHT + 0.15f;
                Camera3D hcam = make_cam({ hx0, py, pz }, 90.0f, -13.0f, 90.0f);
                char name[64];
                std::snprintf(name, sizeof(name), "hill_%02d.png", f);
                render_and_save(name, hcam, noon_time, true, static_cast<float>(f) * 0.45f, 1.0f, true);
            }
        }

        // Secuencia 6: Captura de HUD y Menu Creativo (Bloques, Items, Herramientas, Mobs)
        {
            cap_pa.reset();
            cap_ui.creative_mode = true;
            cap_ui.add_resource(Config::STONE_BRICK, 1);
            cap_ui.add_item(Config::ITEM_DIAMOND_INGOT, 1);
            cap_ui.add_mob_spawn(0, 1);
            if ((int)MobRegistry::all().size() > 6) cap_ui.add_mob_spawn(6, 1); // Zombie spawn egg
            cap_ui.selected_slot = 4; // Sostiene el huevo generador de Zombie en la mano
            cap_vm.prev_slot = 4;
            cap_vm.equip_anim = 1.0f;
            cap_ui.is_open = false;
            render_with_ui("creative_hud_egg.png", cam0);

            // Verificar HUD 2D con Pixel Art activo y Postprocesado DESACTIVADO (mismo depth buffer 3D + 2D)
            {
                BeginTextureMode(scene_rt);
                ClearBackground(Color{ 140, 200, 255, 255 });
                rlSetClipPlanes(0.05, static_cast<double>(Config::get_far_clip()));
                BeginMode3D(cam0);
                cap_pa.render(cam0, sw_rt, sh_rt);
                EndMode3D();
                rlSetClipPlanes(0.01, 1000.0);
                cap_pa.draw_viewmodel_overlay(sw_rt, sh_rt);
                cap_ui.draw();
                cap_ui.draw_survival_hud(20, 20, 10.0f, 10.0f, false, 0.0f, 100.0f, 100.0f, false, 0.0f);
                EndTextureMode();
                Image np_img = LoadImageFromTexture(scene_rt.texture);
                ImageFlipVertical(&np_img);
                std::string np_full = cli_capture_pixelart_dir + "/pixelart_nopost_ui.png";
                ExportImage(np_img, np_full.c_str());
                UnloadImage(np_img);
            }

            cap_ui.is_open = true;
            cap_ui.mode = UI_MODE_INVENTORY;
            cap_ui.creative_catalog_open = false;
            render_with_ui("creative_inv_closed.png", cam0);

            cap_ui.creative_catalog_open = true;
            const char* tab_files[4] = {
                "creative_tab0_blocks.png",
                "creative_tab1_items.png",
                "creative_tab2_tools.png",
                "creative_tab3_mobs.png"
            };
            for (int t = 0; t < 4; ++t) {
                cap_ui.creative_tab = t;
                cap_ui.creative_scroll_offset = 0;
                render_with_ui(tab_files[t], cam0);
            }

            // Secuencia 7: Captura de menús completos con la nueva UI Pixel Art + Pixelify Sans
            {
                MenuMain::load_panorama();
                MenuWorlds::scan_worlds();
                MenuManager cap_menu;
                auto save_menu_rt = [&](const char* fname, std::function<void()> draw_fn) {
                    BeginTextureMode(final_rt);
                    ClearBackground(Color{ 14, 18, 28, 255 });
                    draw_fn();
                    EndTextureMode();
                    Image mi = LoadImageFromTexture(final_rt.texture);
                    ImageFlipVertical(&mi);
                    std::string full = cli_capture_pixelart_dir + "/" + fname;
                    ExportImage(mi, full.c_str());
                    UnloadImage(mi);
                };

                save_menu_rt("ui_main_menu.png", [&]() {
                    MenuMain::draw_panorama_background();
                    cap_menu.state = MENU_MAIN;
                    cap_menu.draw();
                });
                save_menu_rt("ui_options_graphics.png", [&]() {
                    MenuMain::draw_panorama_background();
                    cap_menu.state = MENU_OPTIONS;
                    cap_menu.draw();
                });
                save_menu_rt("ui_worlds.png", [&]() {
                    MenuMain::draw_panorama_background();
                    cap_menu.state = MENU_WORLD_SELECT;
                    cap_menu.draw();
                });
                save_menu_rt("ui_world_create.png", [&]() {
                    MenuMain::draw_panorama_background();
                    cap_menu.state = MENU_WORLD_CREATE;
                    cap_menu.draw();
                });
                // Renderizar mundo pixel art detrás del menú de pausa antes de abrir final_rt
                BeginTextureMode(scene_rt);
                ClearBackground(Color{ 140, 200, 255, 255 });
                rlSetClipPlanes(0.05, static_cast<double>(Config::get_far_clip()));
                BeginMode3D(cam0);
                cap_pa.render(cam0, sw_rt, sh_rt);
                EndMode3D();
                rlSetClipPlanes(0.01, 1000.0);
                EndTextureMode();
                save_menu_rt("ui_pause.png", [&]() {
                    DrawTextureRec(scene_rt.texture, { 0, 0, (float)sw_rt, -(float)sh_rt }, { 0, 0 }, WHITE);
                    cap_menu.state = MENU_PAUSED;
                    cap_menu.draw();
                });
                MenuMain::unload_panorama();
            }
        }

        std::cout << "[CapturePixelArt] Saved sequences to " << cli_capture_pixelart_dir << std::endl;

        UnloadRenderTexture(final_rt);
        unload_scene_rt();
        cap_pa.shutdown();
        cap_world.stop_simulation();
        global_thread_pool.clear_queue();
        global_thread_pool.wait_idle();
        g_gpu_mc = nullptr;
        gpu_mc.shutdown();
        MobRegistry::unload_textures();
        ReloadPlayerSkinTexture();
        texture_atlas.cleanup();
        g_cozy_system.cleanup();
        KenneyUI::cleanup();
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
            case Config::DIRT:           return Color{134, 96, 67, 255};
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
        if (!db || rows.empty()) return;
        bool use_tx = (rows.size() > 1);
        if (use_tx) sqlite3_exec(db, "SAVEPOINT container_batch;", 0, 0, 0);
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
        if (use_tx) sqlite3_exec(db, "RELEASE SAVEPOINT container_batch;", 0, 0, 0);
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
            save_player_data(save_dir, camera, ui, gs.day_time, gs.health,
                             gs.has_bed_spawn, gs.bed_spawn_x, gs.bed_spawn_y, gs.bed_spawn_z,
                             gs.creative_mode, gs.is_flying);
            active_world_ptr->stop_simulation();
            global_thread_pool.clear_queue();
            global_thread_pool.wait_idle();
            active_world_ptr->save_all();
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
        load_containers_from_db();

        active_world_ptr = std::make_unique<World>(mat_solid, mat_plants, mat_water);
        active_world_ptr->mat_water_depth = mat_water_depth;
        g_world = active_world_ptr.get();

        camera.position = { 0.0f, 100.0f, 0.0f };
        camera.target = { 0.0f, 100.0f, 1.0f };
        camera.up = { 0.0f, 1.0f, 0.0f };
        bool has_player_file = load_player_data(save_dir, camera, ui, gs.day_time, gs.health,
                                                &gs.has_bed_spawn, &gs.bed_spawn_x, &gs.bed_spawn_y, &gs.bed_spawn_z,
                                                &gs.creative_mode, &gs.is_flying);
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
            ui.tool_inventory.clear();
            ui.selected_tool_idx = -1;
            ui.slots[0].count = 0; ui.slots[0].id = Config::AIR; ui.slots[0].name = "";
        };

        auto apply_damage = [&](int amount, const std::string& reason) {
            if (gs.spectator_mode || gs.creative_mode || gs.is_dead || gs.hurt_timer > 0.0f || amount <= 0) return;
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
            if (IsKeyPressed(KEY_SPACE)) {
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
            if (IsKeyPressed(KEY_Q)) {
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
                    bool toggle = IsKeyPressed(KEY_R);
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
                bool is_mushroom = (plant_aim.plant_id == Config::RED_MUSHROOM || plant_aim.plant_id == Config::BROWN_MUSHROOM);
                bool left_break = (ui.selected_slot == 0 && IsMouseButtonPressed(MOUSE_LEFT_BUTTON));
                bool right_pick = (is_mushroom && IsMouseButtonPressed(MOUSE_RIGHT_BUTTON));
                if (left_break || right_pick) {
                    harvested_plant = true;
                    gs.mining_progress = 0.0f;
                    gs.is_mining = false;
                    g_viewmodel_state.swing_timer = 0.01f;
                    AudioManager::get().play_break_at(plant_aim.plant_id, plant_aim.base);
                    Vector3 p_center = { plant_aim.base.x, plant_aim.base.y + plant_aim.height * 0.45f, plant_aim.base.z };
                    spawn_mining_chips(p_center, plant_aim.plant_id, 12, 0.95f, true);
                    if (!gs.creative_mode && Config::BLOCKS.count(plant_aim.plant_id)) {
                        const auto& pbt = Config::BLOCKS.at(plant_aim.plant_id);
                        if (pbt.drop_id != 255) {
                            item_drops.spawn(
                                { plant_aim.base.x, plant_aim.base.y + 0.25f, plant_aim.base.z },
                                pbt.drop_id, pbt.drop_is_item, 1,
                                { Config::rand_float(-0.8f, 0.8f), 2.4f, Config::rand_float(-0.8f, 0.8f) },
                                0.08f
                            );
                        }
                    }
                    world.set_block(plant_aim.vx, plant_aim.vy, plant_aim.vz, Config::AIR, 0x80);
                    gs.cam_trauma = std::min(1.0f, gs.cam_trauma + 0.035f);
                    plant_aim.hit = false;
                    ray_hit_valid = false;
                }
            }

            bool rclick_interacted = false;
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
            if (IsKeyPressed(KEY_T)) {
                chat.toggle();
            } else if (IsKeyPressed(KEY_SLASH)) {
                chat.toggle();
                chat.current_input = "/";
            } else if (IsKeyDown(KEY_F3) && IsKeyPressed(KEY_G)) {
                gs.show_chunks = !gs.show_chunks;
                chat.add_message(gs.show_chunks ? "Límites de chunks visibles" : "Límites de chunks ocultos");
            } else if (IsKeyPressed(KEY_F9)) {
                gs.show_chunks = !gs.show_chunks;
                chat.add_message(gs.show_chunks ? "Límites de chunks visibles" : "Límites de chunks ocultos");
            } else if (IsKeyPressed(KEY_F5)) {
                gs.camera_mode = (gs.camera_mode + 1) % 3;
            } else if (IsKeyPressed(KEY_F3)) {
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
        bool moving_horiz = can_move_cam && (IsKeyDown(KEY_W) || IsKeyDown(KEY_A) || IsKeyDown(KEY_S) || IsKeyDown(KEY_D));
        bool sprinting_now = can_move_cam && !gs.spectator_mode && !gs.is_crouching && !IsKeyDown(KEY_LEFT_CONTROL)
                          && IsKeyDown(KEY_LEFT_SHIFT) && moving_horiz && !gs.head_in_water && !gs.head_in_lava
                          && (gs.creative_mode || (!gs.stamina_exhausted && gs.stamina > 0.0f))
                          && !gs.is_drawing_bow && !gs.is_eating;
        gs.is_zooming = can_move_cam && IsKeyDown(KEY_Z);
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
            if (IsKeyDown(KEY_D)) strafe_dir += 1.0f;
            if (IsKeyDown(KEY_A)) strafe_dir -= 1.0f;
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
                enqueue_containers_autosave();
                save_player_data(save_dir, camera, ui, gs.day_time, gs.health,
                                 gs.has_bed_spawn, gs.bed_spawn_x, gs.bed_spawn_y, gs.bed_spawn_z,
                                 gs.creative_mode, gs.is_flying);
            }

            // Movimiento y físicas del jugador (2 sub-pasos deterministas de 25 ms por tick)
            bool tick_sprinted = false;
            float tick_horiz_speed = 0.0f;
            if (!ui.is_open && !chat.is_open && !gs.is_dead) {
                constexpr float SUB_DT = TICK_TIME * 0.5f;
                Vector3 tick_start_pos = camera.position;
                bool want_move_horiz = IsKeyDown(KEY_W) || IsKeyDown(KEY_A) || IsKeyDown(KEY_S) || IsKeyDown(KEY_D);
                bool crouch_key_tick = IsKeyDown(KEY_LEFT_CONTROL);
                bool can_sprint_tick = !gs.spectator_mode && !gs.is_sleeping && !gs.is_crouching && !crouch_key_tick
                                    && IsKeyDown(KEY_LEFT_SHIFT) && want_move_horiz
                                    && !gs.head_in_water && !gs.head_in_lava
                                    && (gs.creative_mode || (!gs.stamina_exhausted && gs.stamina > 0.0f))
                                    && !gs.is_drawing_bow && !gs.is_eating;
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
                    } else if (gs.creative_mode && gs.is_flying) {
                        float fly_speed = (IsKeyDown(KEY_LEFT_SHIFT) ? 19.5f : 10.8f) * SUB_DT;
                        Vector3 movement = { 0.0f, 0.0f, 0.0f };
                        if (IsKeyDown(KEY_W)) movement.x += fly_speed;
                        if (IsKeyDown(KEY_S)) movement.x -= fly_speed;
                        if (IsKeyDown(KEY_D)) movement.y += fly_speed;
                        if (IsKeyDown(KEY_A)) movement.y -= fly_speed;
                        UpdateCameraPro(&camera, movement, Vector3{ 0.0f, 0.0f, 0.0f }, 0.0f);
                        float v_fly = 0.0f;
                        if (IsKeyDown(KEY_SPACE)) v_fly += 8.2f;
                        if (IsKeyDown(KEY_LEFT_CONTROL)) v_fly -= 8.2f;
                        gs.player_vel_y = v_fly;
                    } else {
                        bool crouch_key = crouch_key_tick;
                        bool is_sprinting = can_sprint_tick;
                        float walk_speed = ((gs.is_crouching || crouch_key || gs.is_drawing_bow) ? 1.65f : (is_sprinting ? 8.5f : 4.5f)) * SUB_DT;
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
                    PlayerPhysicsState pp_state;
                    pp_state.player_vel_y = gs.player_vel_y;
                    pp_state.is_grounded = gs.is_grounded;
                    pp_state.smooth_step_offset = gs.smooth_step_offset;
                    pp_state.spectator_mode = gs.spectator_mode;
                    pp_state.creative_mode = gs.creative_mode;
                    pp_state.is_flying = gs.is_flying;
                    pp_state.fall_distance = gs.fall_distance;
                    pp_state.is_crouching = gs.is_crouching;
                    bool crouch_in = !gs.spectator_mode && !(gs.creative_mode && gs.is_flying) && IsKeyDown(KEY_LEFT_CONTROL);
                    UpdatePlayerPhysics(world, camera, pp_state, old_pos, post_update_pos, SUB_DT, sub_jump, IsKeyDown(KEY_SPACE), crouch_in);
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
            if (gs.day_time >= 2.0f * PI) gs.day_time -= 2.0f * PI;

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
            mob_system.update(TICK_TIME, world, camera.position, !gs.is_dead, gs.spectator_mode || gs.creative_mode, gs.day_time,
                              item_drops, apply_damage, &death_poofs, &ui, on_arrow_hit_mob);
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
                                uint8_t target_rot_pre = world.get_rotation((int)gs.mining_block.x, (int)gs.mining_block.y, (int)gs.mining_block.z);
                                world.set_block((int)gs.mining_block.x, (int)gs.mining_block.y, (int)gs.mining_block.z, AIR);
                                int mx = (int)gs.mining_block.x;
                                int my = (int)gs.mining_block.y;
                                int mz = (int)gs.mining_block.z;
                                if (my + 1 < Config::GRID_Y) {
                                    uint8_t above_b = world.get_block(mx, my + 1, mz);
                                    if (Config::is_plant_block(above_b) && Config::BLOCKS.count(above_b)) {
                                        const auto& abt = Config::BLOCKS.at(above_b);
                                        if (!gs.creative_mode && abt.drop_id != 255) {
                                            item_drops.spawn({ (float)mx, (float)my + 0.75f, (float)mz }, abt.drop_id, abt.drop_is_item, 1,
                                                             { Config::rand_float(-0.6f, 0.6f), 2.1f, Config::rand_float(-0.6f, 0.6f) }, 0.08f);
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
            }, sky_color, make_sanitize_origin(world));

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

        if (gs.show_debug_info) {
            DebugOverlayParams do_params = { camera, world, ui, chat, gs.day_time, gs.show_chunks, gs.spectator_mode, gs.creative_mode, gs.is_flying, ray_hit_valid, target_solid, target_empty, cam_x, cam_z, gpu_label.c_str(), mob_system.active_count() };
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
