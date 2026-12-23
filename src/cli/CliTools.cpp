#include "cli/CliTools.hpp"
#include <raylib.h>
#include <raymath.h>
#include <rlgl.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <thread>
#include <vector>
#include "core/Config.hpp"
#include "core/AudioManager.hpp"
#include "core/json.hpp"
#include "core/sqlite3.h"
#include "data/BlockRegistry.hpp"
#include "data/ChunkCodec.hpp"
#include "data/DatabaseIO.hpp"
#include "data/MobRegistry.hpp"
#include "data/TextureAtlasManager.hpp"
#include "gameplay/CommandHandler.hpp"
#include "gameplay/ItemDrop.hpp"
#include "gameplay/ItemModel3D.hpp"
#include "gameplay/MobSystem.hpp"
#include "gameplay/PlayerSaveData.hpp"
#include "generation/Biome.hpp"
#include "generation/Noise.hpp"
#include "generation/StructureSystem.hpp"
#include "gpu/GpuContext.hpp"
#include "gpu/GpuMarchingCubes.hpp"
#include "rendering/BlockHighlight.hpp"
#include "rendering/CelestialRenderer.hpp"
#include "rendering/CozyParticles.hpp"
#include "rendering/PixelArtRenderer.hpp"
#include "rendering/Raycast.hpp"
#include "rendering/Skybox.hpp"
#include "rendering/Viewmodel.hpp"
#include "ui/Chat.hpp"
#include "ui/KenneyUI.hpp"
#include "ui/MenuMain.hpp"
#include "ui/MenuManager.hpp"
#include "ui/MenuOptions.hpp"
#include "ui/MenuWorlds.hpp"
#include "ui/UI.hpp"
#include "world/MarchingCubes.hpp"
#include "world/VoxelLighting.hpp"
#include "world/World.hpp"

using json = nlohmann::json;
using namespace Config;

extern World* g_world;

namespace CliTools {

CliOptions parse_args(int argc, char** argv) {
    CliOptions opts;
    if (const char* env_backend = std::getenv("SVE_GPU_BACKEND")) {
        opts.backend_pref = GpuContext::parse_backend_pref(env_backend);
    }
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--gpu-info") {
            opts.gpu_info = true;
        } else if (arg == "--gpu-test") {
            opts.gpu_test = true;
        } else if (arg == "--cpu-meshing") {
            opts.cpu_meshing = true;
        } else if (arg == "--verify-gpu-mc") {
            opts.verify_gpu_mc = true;
        } else if (arg == "--verify-codec") {
            opts.verify_codec = true;
        } else if (arg == "--verify-save") {
            opts.verify_save = true;
        } else if (arg == "--verify-mobs") {
            opts.verify_mobs = true;
        } else if (arg == "--verify-trees") {
            opts.verify_trees = true;
        } else if (arg == "--verify-structures") {
            opts.verify_structures = true;
        } else if (arg == "--verify-farming") {
            opts.verify_farming = true;
        } else if (arg == "--capture-panorama") {
            opts.capture_panorama = true;
        } else if (arg.rfind("--capture-panorama=", 0) == 0) {
            opts.capture_panorama = true;
            opts.panorama_dir = arg.substr(19);
            opts.panorama_custom_dir = true;
        } else if (arg == "--capture-mobs") {
            opts.capture_mobs = true;
        } else if (arg.rfind("--capture-mobs=", 0) == 0) {
            opts.capture_mobs = true;
            opts.capture_mobs_out = arg.substr(15);
        } else if (arg.rfind("--capture-hand=", 0) == 0) {
            opts.capture_mobs = true;
            opts.capture_hand_out = arg.substr(15);
        } else if (arg.rfind("--capture-held=", 0) == 0) {
            opts.capture_mobs = true;
            opts.capture_held_dir = arg.substr(15);
        } else if (arg == "--capture-pixelart") {
            opts.capture_pixelart = true;
        } else if (arg.rfind("--capture-pixelart=", 0) == 0) {
            opts.capture_pixelart = true;
            opts.capture_pixelart_dir = arg.substr(19);
        } else if (arg == "--capture-armor") {
            opts.capture_armor = true;
        } else if (arg.rfind("--capture-armor=", 0) == 0) {
            opts.capture_armor = true;
            opts.capture_armor_dir = arg.substr(16);
        } else if (arg == "--capture-structures") {
            opts.capture_structures = true;
        } else if (arg.rfind("--capture-structures=", 0) == 0) {
            opts.capture_structures = true;
            opts.capture_structures_dir = arg.substr(21);
        } else if (arg.rfind("--backend=", 0) == 0) {
            opts.backend_pref = GpuContext::parse_backend_pref(arg.substr(10));
        }
    }
    return opts;
}

PixelArtRenderer::SanitizeOriginFn make_sanitize_origin(World& w) {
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
}

int run_headless(const CliOptions& opts, GpuContext& gpu_ctx, bool& gpu_ok) {
    if (opts.verify_codec) {
        return ChunkCodec::run_self_test() ? 0 : 1;
    }
    if (opts.verify_save) {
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
        // Verificar armaduras: equipar casco de cuero (+1) + pechera de diamante (+8) = 9 def
        // y guardar botas de hierro con durabilidad custom (120) en storage
        ui_save.armor_slots[Config::ARMOR_HELMET] = { true, Config::ARMOR_HELMET, Config::ARMOR_LEATHER, 55, 55 };
        ui_save.armor_slots[Config::ARMOR_CHESTPLATE] = { true, Config::ARMOR_CHESTPLATE, Config::ARMOR_DIAMOND, 528, 528 };
        check(ui_save.get_total_armor_defense() == 9, "armor defense total == 9 (leather helmet + diamond chestplate)");
        auto broken_test = ui_save.damage_equipped_armor(8);
        check(broken_test.empty(), "armor did not break on 8 raw dmg");
        check(ui_save.armor_slots[Config::ARMOR_HELMET].durability_current == 53, "leather helmet wear -2");
        check(ui_save.armor_slots[Config::ARMOR_CHESTPLATE].durability_current == 526, "diamond chestplate wear -2");
        ui_save.storage[4] = { 254, "Botas de Hierro", 1, 120 };
        Camera3D cam_save{};
        cam_save.position = { 12.5f, 120.5f, -7.25f };
        cam_save.target   = { 12.5f, 120.5f, -6.25f };
        cam_save.up       = { 0.0f, 1.0f, 0.0f };
        save_player_data(wdir, cam_save, ui_save, 3.25f, 17, true, 1.5f, 92.0f, -2.5f, true, true, 7);

        UI ui_load(Texture2D{}, Texture2D{});
        Camera3D cam_load{};
        float dt_load = 0.0f;
        int hp_load = 0;
        int day_load = 0;
        bool has_bed = false, cre_load = false, fly_load = false;
        float bx = 0.0f, by = 0.0f, bz = 0.0f;
        bool loaded_player = load_player_data(wdir, cam_load, ui_load, dt_load, hp_load,
                                              &has_bed, &bx, &by, &bz, &cre_load, &fly_load, &day_load);
        check(loaded_player, "load_player_data returned true");
        check(day_load == 7, "player day_count=7 preserved");
        check(std::abs(cam_load.position.y - 120.5f) < 1e-4f, "player Y=120.5 preserved");
        check(cre_load && fly_load, "player creative & flying preserved");
        check(hp_load == 17 && has_bed && std::abs(by - 92.0f) < 1e-4f, "player health & bed preserved");
        check(ui_load.slots[1].id == Config::STONE && ui_load.slots[1].count == 42, "player hotbar preserved");
        check(ui_load.storage[3].id == Config::DIRT && ui_load.storage[3].count == 16, "player storage preserved");
        check(ui_load.armor_slots[Config::ARMOR_HELMET].equipped &&
              ui_load.armor_slots[Config::ARMOR_HELMET].tier == Config::ARMOR_LEATHER &&
              ui_load.armor_slots[Config::ARMOR_HELMET].durability_current == 53, "armor helmet round-trip");
        check(ui_load.armor_slots[Config::ARMOR_CHESTPLATE].equipped &&
              ui_load.armor_slots[Config::ARMOR_CHESTPLATE].tier == Config::ARMOR_DIAMOND &&
              ui_load.armor_slots[Config::ARMOR_CHESTPLATE].durability_current == 526, "armor chestplate round-trip");
        check(ui_load.get_total_armor_defense() == 9, "reloaded armor defense == 9");
        check(ui_load.storage[4].id == 254 && ui_load.storage[4].durability == 120, "unequipped armor durability round-trip");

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
            sqlite3_exec(db, "CREATE TABLE IF NOT EXISTS mobs (id INTEGER PRIMARY KEY, data TEXT)", 0, 0, 0);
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

            // 5b. Persistencia de mobs en SQLite (guardar, recargar y vaciar)
            MobRegistry::load_all("assets/data/mobs");
            MobSystem mobs_save;
            check(mobs_save.restore_mob("cow", { 10.5f, 64.0f, -4.25f }, 45.0f, 8, 1), "restore_mob cow");
            check(mobs_save.restore_mob("slime", { -3.0f, 62.5f, 7.0f }, -90.0f, 5, 2), "restore_mob slime");
            save_mobs_to_db(mobs_save);

            MobSystem mobs_load;
            load_mobs_from_db(mobs_load);
            check(mobs_load.mobs.size() == 2, "load_mobs_from_db restored 2 mobs");
            if (mobs_load.mobs.size() == 2) {
                const auto& m0 = mobs_load.mobs[0];
                const auto& m1 = mobs_load.mobs[1];
                check(m0.type_id == "cow" && std::abs(m0.pos.x - 10.5f) < 1e-3f && std::abs(m0.yaw - 45.0f) < 1e-3f && m0.health == 8,
                      "restored cow matches pos/yaw/hp");
                check(m1.type_id == "slime" && m1.slime_size == 2 && std::abs(m1.yaw + 90.0f) < 1e-3f && m1.health == 5,
                      "restored slime matches size/yaw/hp");
            }

            mobs_save.clear();
            save_mobs_to_db(mobs_save);
            MobSystem mobs_empty;
            load_mobs_from_db(mobs_empty);
            check(mobs_empty.mobs.empty(), "empty save_mobs_to_db clears mobs table");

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

        // 8. Fluido natural (mark_save=false) en chunk intacto no debe marcar needs_save (Bedrock puro)
        {
            auto nat_ch = std::make_shared<Chunk>(99, -99);
            nat_ch->generating = false;
            nat_ch->needs_save = false;
            nat_ch->set_fluid_node(5, 40, 5, 6, Config::WATER, false);
            check(!nat_ch->needs_save.load(), "natural fluid settle leaves untouched chunk unsaved");
            nat_ch->set_fluid_node(6, 40, 5, 8, Config::WATER, true);
            check(nat_ch->needs_save.load(), "user fluid edit marks chunk dirty for save");
        }

        // 9. Reconstruccion parcial de sub-chunks: cero cache en intacto + paridad exacta con rebuild 0xFF
        {
            Config::WORLD_SEED = Config::DEFAULT_WORLD_SEED;
            reseed_global_noise(Config::WORLD_SEED);
            auto part_ch = std::make_shared<Chunk>(0, 0);
            part_ch->start_generation();
            global_thread_pool.wait_idle();
            check(part_ch->cached_solid_vertex_count() == 0, "untouched chunk keeps zero subchunk cache");

            // Primera edicion llena el cache completo
            part_ch->set_block(8, 50, 8, Config::PLANKS_CUBE, 0);
            part_ch->rebuild_mesh(false);
            global_thread_pool.wait_idle();
            check(part_ch->cached_solid_vertex_count() > 0, "edited chunk populates subchunk cache");

            // Segunda edicion solo en sub-chunk 3 (y=50) -> rebuild parcial
            part_ch->set_block(9, 50, 8, Config::COBBLESTONE, 0);
            part_ch->rebuild_mesh(false);
            global_thread_pool.wait_idle();

            // Comparar contra reconstruccion completa 0xFF sobre copia identica
            auto ref_ch = std::make_shared<Chunk>(0, 0);
            ref_ch->generating = false;
            ref_ch->voxels = part_ch->voxels;
            ref_ch->rebuild_mesh(false, 0xFF);
            global_thread_pool.wait_idle();

            auto ranges_eq = [](const std::array<SubChunkRange, Config::NUM_SUBCHUNKS>& a,
                                const std::array<SubChunkRange, Config::NUM_SUBCHUNKS>& b) {
                for (int s = 0; s < Config::NUM_SUBCHUNKS; ++s) {
                    if (a[s].first != b[s].first || a[s].count != b[s].count) return false;
                }
                return true;
            };
            check(part_ch->next_gpu_solid.verts.size() == ref_ch->next_gpu_solid.verts.size(),
                  "partial rebuild solid vert count matches full 0xFF");
            check(part_ch->next_gpu_solid.indices.size() == ref_ch->next_gpu_solid.indices.size(),
                  "partial rebuild solid index count matches full 0xFF");
            check(ranges_eq(part_ch->next_gpu_solid.sub_ranges, ref_ch->next_gpu_solid.sub_ranges),
                  "partial rebuild solid sub_ranges match full 0xFF");
            check(part_ch->next_gpu_water.verts.size() == ref_ch->next_gpu_water.verts.size(),
                  "partial rebuild water vert count matches full 0xFF");
            check(ranges_eq(part_ch->next_gpu_water.sub_ranges, ref_ch->next_gpu_water.sub_ranges),
                  "partial rebuild water sub_ranges match full 0xFF");
        }

        // 10. Nombres de teclas para rebind (sin sobrescribir build/settings.json)
        check(std::string(Config::get_key_name(KEY_W)) == "W", "get_key_name W");
        check(std::string(Config::get_key_name(KEY_LEFT_SHIFT)) == "SHIFT", "get_key_name SHIFT");
        check(std::string(Config::get_key_name(KEY_F9)) == "F9", "get_key_name F9");

        fs::remove_all(tmp_dir, ec);
        std::cout << "[VERIFY-SAVE] Status: " << (ok ? "PASS" : "FAIL") << std::endl;
        return ok ? 0 : 1;
    }
    if (opts.verify_mobs) {
        BlockRegistry::load_all("assets/data");
        if (!MobRegistry::run_self_test()) return 1;
        return MobSystem::run_ai_spawn_self_test() ? 0 : 1;
    }
    if (opts.verify_trees) {
        BlockRegistry::load_all("assets/data");
        StructureSystem::get().load_all("assets/data/structures");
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

    if (opts.verify_structures) {
        BlockRegistry::load_all("assets/data");
        bool loaded_ok = StructureSystem::get().load_all("assets/data/structures");
        if (!loaded_ok || StructureSystem::get().blueprints().size() < 6 || StructureSystem::get().loot_tables().size() < 6) {
            std::cerr << "[VERIFY-STRUCTURES] FAIL: expected >=6 blueprints and >=6 loot tables, got "
                      << StructureSystem::get().blueprints().size() << " / "
                      << StructureSystem::get().loot_tables().size() << std::endl;
            return 1;
        }

        Config::WORLD_SEED = Config::DEFAULT_WORLD_SEED;
        reseed_global_noise(Config::WORLD_SEED);

        // Localizar las 6 estructuras (superficie, hibridas con sotano/piramide y subsuelo)
        const char* targets[] = { "abandoned_camp", "echo_monolith", "ruined_watchtower", "desert_shrine", "desert_pyramid", "underground_vault" };
        int found_count = 0;
        int seam_mismatches = 0;
        int chest_checks = 0;
        bool loot_ok = true;

        for (const char* tid : targets) {
            StructurePlacement p;
            if (!StructureSystem::get().find_nearest_structure(0, 0, Config::WORLD_SEED, tid, p, 14)) {
                std::cout << "  [WARN] Not found within 14 regions: " << tid << "\n";
                continue;
            }
            ++found_count;
            std::cout << "  [FOUND] " << p.bp->id << " at (" << p.origin_x << "," << p.origin_y << "," << p.origin_z
                      << ") size=(" << p.size_x << "," << p.size_y << "," << p.size_z << ") rot=" << (int)p.rot << "\n";

            // Verificar determinismo de bordes en todos los chunks que toca la estructura
            int cx0 = static_cast<int>(std::floor(static_cast<float>(p.min_x - 2) / Config::CHUNK_SIZE));
            int cx1 = static_cast<int>(std::floor(static_cast<float>(p.max_x + 2) / Config::CHUNK_SIZE));
            int cz0 = static_cast<int>(std::floor(static_cast<float>(p.min_z - 2) / Config::CHUNK_SIZE));
            int cz1 = static_cast<int>(std::floor(static_cast<float>(p.max_z + 2) / Config::CHUNK_SIZE));
            int gw = cx1 - cx0 + 1;
            int gh = cz1 - cz0 + 1;
            std::vector<std::shared_ptr<Chunk>> grid(gw * gh);
            for (int cz = cz0; cz <= cz1; ++cz) {
                for (int cx = cx0; cx <= cx1; ++cx) {
                    auto ch = std::make_shared<Chunk>(cx, cz);
                    ch->start_generation();
                    grid[(cz - cz0) * gw + (cx - cx0)] = ch;
                }
            }
            global_thread_pool.wait_idle();

            auto is_ore_or_stone = [](uint8_t b) {
                return b == Config::STONE || b == Config::COAL_ORE || b == Config::IRON_ORE ||
                       b == Config::SILVER_ORE || b == Config::GOLD_ORE || b == Config::DIAMOND_ORE;
            };
            auto chk = [&](const Config::VoxelData& va, const Config::VoxelData& vb, const char* ax, int cx, int cz, int c, int y) {
                bool dd = std::abs(va.density - vb.density) > 1e-5f;
                bool bd = (va.block != vb.block);
                bool rd = (va.rotation != vb.rotation);
                if (!dd && !bd && !rd) return;
                if (!dd && !rd && is_ore_or_stone(va.block) && is_ore_or_stone(vb.block)) return;
                if (seam_mismatches < 10) {
                    std::cout << "  [STRUCT SEAM " << tid << " " << ax << "] c(" << cx << "," << cz << ") c=" << c << " y=" << y
                              << " A=(" << (int)va.block << "," << va.density << "," << (int)va.rotation
                              << ") B=(" << (int)vb.block << "," << vb.density << "," << (int)vb.rotation << ")\n";
                }
                ++seam_mismatches;
            };
            for (int cz = cz0; cz <= cz1; ++cz) {
                for (int cx = cx0; cx <= cx1; ++cx) {
                    const auto& a = grid[(cz - cz0) * gw + (cx - cx0)];
                    if (cx < cx1) {
                        const auto& b = grid[(cz - cz0) * gw + (cx + 1 - cx0)];
                        for (int z = 0; z <= Config::CHUNK_SIZE; ++z) {
                            for (int y = 0; y < Config::GRID_Y; ++y) {
                                chk(a->voxels[a->get_idx(Config::CHUNK_SIZE, y, z)],
                                    b->voxels[b->get_idx(0, y, z)], "X", cx, cz, z, y);
                            }
                        }
                    }
                    if (cz < cz1) {
                        const auto& b = grid[(cz + 1 - cz0) * gw + (cx - cx0)];
                        for (int x = 0; x <= Config::CHUNK_SIZE; ++x) {
                            for (int y = 0; y < Config::GRID_Y; ++y) {
                                chk(a->voxels[a->get_idx(x, y, Config::CHUNK_SIZE)],
                                    b->voxels[b->get_idx(x, y, 0)], "Z", cx, cz, x, y);
                            }
                        }
                    }
                }
            }

            // Verificar cofre y determinismo del botín
            int cwx = 0, cwy = 0, cwz = 0;
            std::string lt;
            if (StructureSystem::get().find_chest_world_pos(p, cwx, cwy, cwz, lt)) {
                ++chest_checks;
                ChestData c1, c2;
                bool ok1 = StructureSystem::get().populate_chest_loot(cwx, cwy, cwz, Config::WORLD_SEED, c1);
                bool ok2 = StructureSystem::get().populate_chest_loot(cwx, cwy, cwz, Config::WORLD_SEED, c2);
                int filled = 0;
                bool same = (ok1 && ok2);
                for (size_t s = 0; s < c1.slots.size(); ++s) {
                    if (c1.slots[s].is_tool != c2.slots[s].is_tool ||
                        c1.slots[s].item.id != c2.slots[s].item.id ||
                        c1.slots[s].item.count != c2.slots[s].item.count ||
                        c1.slots[s].item.name != c2.slots[s].item.name) {
                        same = false;
                    }
                    if (c1.slots[s].is_tool || c1.slots[s].item.count > 0) ++filled;
                }
                if (!same || filled == 0) {
                    std::cout << "  [LOOT FAIL] " << tid << " ok=" << ok1 << "/" << ok2 << " filled=" << filled << "\n";
                    loot_ok = false;
                } else {
                    std::cout << "  [LOOT OK] " << tid << " table=" << lt << " filled_slots=" << filled << "\n";
                }
            }
        }

        bool pass = (found_count >= 5 && seam_mismatches == 0 && chest_checks >= 5 && loot_ok);
        std::cout << "[VERIFY-STRUCTURES] found=" << found_count << "/6"
                  << " | seam_mismatches=" << seam_mismatches
                  << " | chest_checks=" << chest_checks
                  << " | loot_ok=" << (loot_ok ? "true" : "false")
                  << " | Status: " << (pass ? "PASS" : "FAIL") << std::endl;
        return pass ? 0 : 1;
    }

    if (opts.verify_farming) {
        BlockRegistry::load_all("assets/data");
        MobRegistry::load_all("assets/data/mobs");
        StructureSystem::get().load_all("assets/data/structures");

        auto check = [](bool cond, const char* msg) {
            std::cout << "  [" << (cond ? "OK" : "FAIL") << "] " << msg << "\n";
            return cond;
        };

        bool ok = true;
        ok &= check(Config::BLOCKS.size() == 55, "BLOCKS.size() == 55 (incl. farmland + 4 wheat stages)");
        ok &= check(Config::ITEMS.size() == 41, "ITEMS.size() == 41 (incl. seeds, wheat, bread, bone meal)");
        ok &= check(Config::TOOLS.size() == 37, "TOOLS.size() == 37 (incl. 6 hoes)");
        ok &= check(Config::RECIPES.size() == 86, "RECIPES.size() == 86 (incl. 6 hoes, bread, bone meal)");
        ok &= check(Config::BLOCKS.at(Config::WHEAT_STAGE_3).drop_id == Config::ITEM_WHEAT, "WHEAT_STAGE_3 drops ITEM_WHEAT");

        Texture2D dummy_tex = { 0 };
        UI tui(dummy_tex, dummy_tex);
        tui.add_item(Config::ITEM_BREAD, 1);
        int bread_slot = -1;
        for (int s = 1; s < (int)tui.slots.size(); ++s) {
            if (tui.slots[s].count > 0 && tui.resolve_item_id(tui.slots[s]) == Config::ITEM_BREAD) {
                bread_slot = s;
                break;
            }
        }
        ok &= check(bread_slot >= 1 && tui.get_slot_heal_amount(tui.slots[bread_slot]) == 5, "ITEM_BREAD heals 5");
        ok &= check(UI::get_tool_melee_damage(Config::TOOL_HOE, Config::TIER_DIAMOND) == 1, "diamond hoe melee damage == 1");
        ok &= check(tui.get_tool_mining_speed(Config::TOOL_HOE, Config::TIER_DIAMOND) == 1.0f, "diamond hoe mining speed == 1.0f");

        // Headless World con 1 chunk listo lleno de luz solar para simular hidratacion, crecimiento, pop y secado
        Material empty_mat = { 0 };
        World fw(empty_mat, empty_mat, empty_mat);
        auto ch = std::make_shared<Chunk>(0, 0);
        ch->is_ready.store(true);
        ch->farm_scanned.store(true);
        ch->voxels.assign(Config::GRID_Y * (Config::CHUNK_SIZE + 1) * (Config::CHUNK_SIZE + 1), { -1.0f, Config::AIR, 0, 0 });
        ch->light_grid.assign(Config::GRID_Y * (Config::CHUNK_SIZE + 1) * (Config::CHUNK_SIZE + 1), VoxelLighting::pack_light(15, 0));
        fw.insert_chunk_for_test(0, 0, ch);

        ItemDropManager drops;
        Vector3 ppos = { 4.0f, 41.0f, 4.0f };

        // 1. Hidratacion cerca de agua
        fw.set_block(4, 40, 4, Config::WATER, 8);
        fw.set_block(6, 40, 4, Config::FARMLAND, 0);
        fw.set_block(6, 41, 4, Config::WHEAT_STAGE_0, 0);
        ok &= check(fw.has_water_near_farmland(6, 40, 4), "water detected within 4 blocks of farmland");
        for (int k = 0; k < 20; ++k) fw.tick_farming(0.25f, ppos, false, drops);
        ok &= check(fw.get_block(6, 40, 4) == Config::FARMLAND_MOIST, "dry farmland hydrates to FARMLAND_MOIST");

        // 2. Crecimiento 0 -> 1 -> 2 -> 3 con agua + luz
        for (int k = 0; k < 600; ++k) fw.tick_farming(0.25f, ppos, false, drops);
        ok &= check(fw.get_block(6, 41, 4) == Config::WHEAT_STAGE_3, "hydrated lit wheat grows 0 -> 3");

        // 3. Pop si desaparece la tierra arada debajo
        fw.set_block(6, 40, 4, Config::AIR, 0);
        fw.tick_farming(0.30f, ppos, false, drops);
        ok &= check(fw.get_block(6, 41, 4) == Config::AIR, "wheat pops when farmland below is removed");

        // 4. Tierra arada seca sin cultivo vuelve a DIRT tras ~45s
        fw.set_block(4, 40, 4, Config::AIR, 0);
        fw.set_block(10, 40, 10, Config::FARMLAND, 0);
        for (int k = 0; k < 220; ++k) fw.tick_farming(0.25f, ppos, false, drops);
        ok &= check(fw.get_block(10, 40, 10) == Config::DIRT, "dry bare farmland reverts to DIRT");

        // 5. Try feed passive mob (cow)
        MobSystem ms;
        ms.spawn_mob("cow", { 5.0f, 40.5f, 5.0f });
        Vector3 fx{};
        bool fed = !ms.mobs.empty() && ms.try_feed_mob(ms.mobs[0].id, fx);
        bool fed_again = !ms.mobs.empty() && ms.try_feed_mob(ms.mobs[0].id, fx);
        ok &= check(fed && !fed_again, "passive mob accepts wheat once and enters love mode");

        std::cout << "[VERIFY-FARMING] Status: " << (ok ? "PASS" : "FAIL") << std::endl;
        return ok ? 0 : 1;
    }


    gpu_ok = gpu_ctx.init(opts.backend_pref);
    if (opts.gpu_info || opts.gpu_test) {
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
        if (opts.gpu_test) {
            std::string report;
            bool passed = gpu_ctx.run_compute_selftest(report);
            std::cout << report << std::endl;
            gpu_ctx.shutdown();
            return passed ? 0 : 1;
        }
        gpu_ctx.shutdown();
        return 0;
    }

    if (opts.verify_gpu_mc) {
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

    return -1;
}

int run_captures(const CliOptions& opts, const CaptureContext& ctx) {
    if (!opts.capture_panorama && !opts.capture_mobs && !opts.capture_pixelart && !opts.capture_armor && !opts.capture_structures) return -1;

    TextureAtlasManager& texture_atlas = ctx.texture_atlas;
    Texture2D spritesheet = texture_atlas.get_tiles_atlas();
    Texture2D spritesheet_items = texture_atlas.get_items_atlas();
    Texture2D tex_sun = texture_atlas.get_sun();
    Texture2D tex_moon = texture_atlas.get_moon();
    Texture2D tex_clouds = texture_atlas.get_clouds();
    Texture2D sky_side = texture_atlas.get_sky_side();
    Texture2D sky_top = texture_atlas.get_sky_top();
    Texture2D sky_bottom = texture_atlas.get_sky_bottom();

    Shader terrainSolidShader = ctx.terrain_solid_shader;
    Shader terrainPlantsShader = ctx.terrain_plants_shader;
    Shader waterShader = ctx.water_shader;
    Shader waterDepthShader = ctx.water_depth_shader;
    Shader skyboxShader = ctx.skybox_shader;
    Shader postProcessShader = ctx.postprocess_shader;

    Material mat_solid = ctx.mat_solid;
    Material mat_plants = ctx.mat_plants;
    Material mat_water = ctx.mat_water;
    Material mat_water_depth = ctx.mat_water_depth;
    GpuContext& gpu_ctx = ctx.gpu_ctx;
    GpuMarchingCubes& gpu_mc = ctx.gpu_mc;
    CozySystem& g_cozy_system = ctx.cozy_system;
    RenderTexture2D& scene_rt = ctx.scene_rt;
    const auto& ensure_scene_rt = ctx.ensure_scene_rt;
    const auto& unload_scene_rt = ctx.unload_scene_rt;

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

    int timeLocSolid = GetShaderLocation(terrainSolidShader, "time");
    int camPosLocSolid = GetShaderLocation(terrainSolidShader, "cameraPos");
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

    if (opts.capture_panorama) {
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

        std::filesystem::create_directories(opts.panorama_dir);
        bool also_save_source_assets = (!opts.panorama_custom_dir && std::filesystem::exists("../assets"));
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
            std::string out_file = opts.panorama_dir + "/panorama_" + std::to_string(face) + ".png";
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

    if (opts.capture_mobs) {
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
        auto out_parent = std::filesystem::path(opts.capture_mobs_out).parent_path();
        if (!out_parent.empty()) std::filesystem::create_directories(out_parent);
        ExportImage(img, opts.capture_mobs_out.c_str());
        UnloadImage(img);
        std::cout << "[CaptureMobs] Saved " << opts.capture_mobs_out
                  << " (" << showcase.mobs.size() << " mobs)" << std::endl;

        if (!opts.capture_hand_out.empty()) {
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
            auto hout_parent = std::filesystem::path(opts.capture_hand_out).parent_path();
            if (!hout_parent.empty()) std::filesystem::create_directories(hout_parent);
            ExportImage(himg, opts.capture_hand_out.c_str());
            UnloadImage(himg);
            std::cout << "[CaptureHand] Saved " << opts.capture_hand_out << std::endl;
        }

        if (!opts.capture_held_dir.empty()) {
            std::filesystem::create_directories(opts.capture_held_dir);
            auto save_rt_to = [&](const std::string& filename) {
                Image img_c = LoadImageFromTexture(rt.texture);
                ImageFlipVertical(&img_c);
                std::string full = opts.capture_held_dir + "/" + filename;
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

    if (opts.capture_pixelart) {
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

        std::filesystem::create_directories(opts.capture_pixelart_dir);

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
                std::string full = opts.capture_pixelart_dir + "/" + filename;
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
            std::string full = opts.capture_pixelart_dir + "/" + filename;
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
                std::string np_full = opts.capture_pixelart_dir + "/pixelart_nopost_ui.png";
                ExportImage(np_img, np_full.c_str());
                UnloadImage(np_img);
            }

            cap_ui.is_open = true;
            cap_ui.mode = UI_MODE_INVENTORY;
            cap_ui.inventory_tab = 0;
            render_with_ui("creative_inv_closed.png", cam0);

            cap_ui.inventory_tab = 2;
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
                    std::string full = opts.capture_pixelart_dir + "/" + fname;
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

        std::cout << "[CapturePixelArt] Saved sequences to " << opts.capture_pixelart_dir << std::endl;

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


    if (opts.capture_armor) {
        std::filesystem::create_directories(opts.capture_armor_dir);
        db = nullptr;
        const int sw_rt = GetScreenWidth();
        const int sh_rt = GetScreenHeight();
        RenderTexture2D final_rt = LoadRenderTexture(sw_rt, sh_rt);
        SetTextureFilter(final_rt.texture, TEXTURE_FILTER_POINT);

        auto save_rt = [&](RenderTexture2D& target_rt, const char* fname) {
            Image img = LoadImageFromTexture(target_rt.texture);
            ImageFlipVertical(&img);
            std::string full = opts.capture_armor_dir + "/" + fname;
            ExportImage(img, full.c_str());
            UnloadImage(img);
            std::cout << "[CaptureArmor] Saved " << full << std::endl;
        };

        auto equip_full_tier = [](UI& u, Config::ArmorTier t) {
            for (int a = 0; a < (int)Config::ARMOR_SLOT_COUNT; ++a) {
                auto st = static_cast<Config::ArmorSlotType>(a);
                if (const auto* info = Config::get_armor_info(st, t)) {
                    u.armor_slots[a] = { true, st, t, (int)(info->durability * 0.85f), info->durability };
                }
            }
        };

        // 1 & 2. Lineup 3D de las 5 armaduras esculpidas en Blender (frente 3/4 y espalda/perfil)
        auto draw_armor_lineup = [&](Camera3D cam, const char* fname) {
            BeginTextureMode(final_rt);
            ClearBackground(Color{ 146, 200, 232, 255 });
            BeginMode3D(cam);
                // Suelo verde plano iluminado estilo pixel art
                rlSetTexture(0);
                rlBegin(RL_QUADS);
                    rlColor4ub(94, 178, 86, 255);
                    rlVertex3f(-12.0f, 0.0f, -10.0f);
                    rlVertex3f(-12.0f, 0.0f,  10.0f);
                    rlVertex3f( 12.0f, 0.0f,  10.0f);
                    rlVertex3f( 12.0f, 0.0f, -10.0f);
                rlEnd();
                static const Config::ToolTier kWeaponTier[5] = {
                    Config::TIER_WOOD, Config::TIER_IRON, Config::TIER_SILVER, Config::TIER_GOLD, Config::TIER_DIAMOND
                };
                for (int t = 0; t < 5; ++t) {
                    float px = (t - 2) * 1.45f;
                    // Sombra circular/cuadrada bajo cada personaje
                    rlDisableDepthMask();
                    rlBegin(RL_QUADS);
                        rlColor4ub(36, 78, 36, 170);
                        rlVertex3f(px - 0.42f, 0.008f, -0.42f);
                        rlVertex3f(px - 0.42f, 0.008f,  0.42f);
                        rlVertex3f(px + 0.42f, 0.008f,  0.42f);
                        rlVertex3f(px + 0.42f, 0.008f, -0.42f);
                    rlEnd();
                    rlEnableDepthMask();

                    UI u(spritesheet, spritesheet_items);
                    equip_full_tier(u, static_cast<Config::ArmorTier>(t));
                    u.add_tool(Config::TOOL_SWORD, kWeaponTier[t]);
                    u.selected_slot = 0;
                    u.selected_tool_idx = 0;

                    ThirdPersonPlayerParams tp{};
                    tp.feet_pos = { px, 0.0f, 0.0f };
                    tp.body_yaw_deg = 12.0f;
                    tp.head_yaw_deg = 0.0f;
                    tp.head_pitch_deg = 0.0f;
                    tp.walk_phase = 0.0f;
                    tp.walk_amount = 0.0f;
                    tp.light = 1.0f;
                    tp.is_grounded = true;
                    ViewmodelState vm{};
                    DrawThirdPersonPlayer(tp, vm, u, spritesheet, spritesheet_items);
                }
            EndMode3D();
            // Etiquetas debajo de cada tier
            static const char* kLabels[5] = { "Cuero", "Hierro", "Plata", "Oro", "Diamante" };
            for (int t = 0; t < 5; ++t) {
                float px = (t - 2) * 1.45f;
                Vector2 sp = GetWorldToScreenEx({ px, -0.18f, 0.0f }, cam, sw_rt, sh_rt);
                if (sp.x > 0 && sp.x < sw_rt && sp.y > 0 && sp.y < sh_rt) {
                    int tw = KenneyUI::measure_text(kLabels[t], 18.0f, true);
                    KenneyUI::draw_text_shadow(kLabels[t], sp.x - tw * 0.5f, sp.y - 10.0f, 18.0f, WHITE, true, 2);
                }
            }
            EndTextureMode();
            save_rt(final_rt, fname);
        };

        Camera3D cam_front{};
        cam_front.position = { 0.4f, 1.55f, 6.2f };
        cam_front.target   = { 0.0f, 0.88f, 0.0f };
        cam_front.up       = { 0.0f, 1.0f, 0.0f };
        cam_front.fovy     = 34.0f;
        cam_front.projection = CAMERA_PERSPECTIVE;
        draw_armor_lineup(cam_front, "armor_3d_lineup.png");

        Camera3D cam_back{};
        cam_back.position = { -1.1f, 1.85f, -7.2f };
        cam_back.target   = { 0.0f, 0.90f, 0.0f };
        cam_back.up       = { 0.0f, 1.0f, 0.0f };
        cam_back.fovy     = 36.0f;
        cam_back.projection = CAMERA_PERSPECTIVE;
        draw_armor_lineup(cam_back, "armor_3d_back_closeup.png");

        // 3, 4, 5. Capturas de las 3 pestañas uniformes del inventario (476x432) + HUD en juego
        UI cap_ui(spritesheet, spritesheet_items);
        cap_ui.creative_mode = false;
        cap_ui.is_open = true;
        cap_ui.mode = UI_MODE_INVENTORY;
        cap_ui.add_tool(Config::TOOL_SWORD, Config::TIER_DIAMOND, 1400);
        cap_ui.add_tool(Config::TOOL_PICKAXE, Config::TIER_IRON, 190);
        cap_ui.add_resource(Config::GRASS, 16);
        cap_ui.add_resource(Config::DIRT, 12);
        cap_ui.add_resource(Config::WOOD, 24);
        cap_ui.add_resource(Config::DIAMOND_ORE, 8);
        cap_ui.add_resource(Config::PLANKS_CUBE, 32);
        cap_ui.add_resource(Config::STONE_BRICK, 20);
        cap_ui.add_resource(Config::GLASS, 16);
        cap_ui.add_resource(Config::TORCH, 12);
        cap_ui.add_item(Config::ITEM_IRON_INGOT, 10);
        cap_ui.add_item(Config::ITEM_GOLD_INGOT, 8);
        cap_ui.add_item(Config::ITEM_DIAMOND_INGOT, 6);
        cap_ui.add_item(Config::ITEM_LEATHER, 12);
        cap_ui.add_item(Config::ITEM_LEATHER_HELMET, 1);
        cap_ui.add_item(Config::ITEM_GOLD_CHESTPLATE, 1);
        cap_ui.add_item(Config::ITEM_SILVER_LEGGINGS, 1);
        cap_ui.add_item(Config::ITEM_IRON_BOOTS, 1);
        equip_full_tier(cap_ui, Config::ARMOR_DIAMOND);
        cap_ui.armor_slots[Config::ARMOR_CHESTPLATE].durability_current = 410;
        cap_ui.armor_slots[Config::ARMOR_BOOTS].durability_current = 180;

        PixelArtRenderer armor_pa;
        armor_pa.init(Config::PIXEL_ART_PROBE_RES);

        auto render_ui_cap = [&](const char* fname, bool draw_hud_only = false) {
            if (!draw_hud_only && cap_ui.is_open && cap_ui.mode == UI_MODE_INVENTORY && cap_ui.inventory_tab == 1) {
                const int panel_w = 476, panel_h = 432;
                const int ipx = (sw_rt - panel_w) / 2;
                const int ipy = (sh_rt - panel_h) / 2;
                Rectangle prev_inner = { (float)(ipx + 72), (float)(ipy + 48), 164.0f, 164.0f };
                Vector2 fake_mouse = { prev_inner.x + prev_inner.width * 0.72f, prev_inner.y + prev_inner.height * 0.30f };
                UpdateInventoryPlayerPreview(prev_inner, fake_mouse, cap_ui, spritesheet, spritesheet_items, armor_pa.palette_texture());
            }
            BeginTextureMode(final_rt);
            ClearBackground(Color{ 118, 174, 212, 255 });
            if (draw_hud_only) {
                Camera3D hcam{};
                hcam.position = { 1.4f, 1.85f, 3.6f };
                hcam.target   = { 0.0f, 0.95f, 0.0f };
                hcam.up       = { 0.0f, 1.0f, 0.0f };
                hcam.fovy     = 45.0f;
                hcam.projection = CAMERA_PERSPECTIVE;
                BeginMode3D(hcam);
                    rlSetTexture(0);
                    rlBegin(RL_QUADS);
                        rlColor4ub(94, 178, 86, 255);
                        rlVertex3f(-14.0f, 0.0f, -14.0f);
                        rlVertex3f(-14.0f, 0.0f,  14.0f);
                        rlVertex3f( 14.0f, 0.0f,  14.0f);
                        rlVertex3f( 14.0f, 0.0f, -14.0f);
                    rlEnd();
                    ThirdPersonPlayerParams tp{};
                    tp.feet_pos = { 0.0f, 0.0f, 0.0f };
                    tp.body_yaw_deg = 16.0f;
                    tp.light = 1.0f;
                    tp.is_grounded = true;
                    ViewmodelState vm{};
                    DrawThirdPersonPlayer(tp, vm, cap_ui, spritesheet, spritesheet_items);
                EndMode3D();
                cap_ui.is_open = false;
                cap_ui.draw();
                cap_ui.draw_survival_hud(16, 20, 10.0f, 10.0f, false, 0.0f, 100.0f, 100.0f, false, 0.0f);
                cap_ui.is_open = true;
            } else {
                // Fondo desenfocado simulado oscuro
                DrawRectangle(0, 0, sw_rt, sh_rt, Color{ 42, 68, 52, 255 });
                DrawRectangle(0, 0, sw_rt, sh_rt / 2, Color{ 102, 152, 188, 255 });
                DrawRectangle(0, 0, sw_rt, sh_rt, Color{ 14, 18, 28, 120 });
                cap_ui.draw();
            }
            EndTextureMode();
            save_rt(final_rt, fname);
        };

        cap_ui.inventory_tab = 0;
        render_ui_cap("armor_ui_tab_inventory.png");

        cap_ui.inventory_tab = 1;
        render_ui_cap("armor_ui_tab_armor.png");

        // Captura de la pestaña Armadura con las 4 ranuras vacías (siluetas reales + personaje base pixel-art)
        for (int a = 0; a < (int)Config::ARMOR_SLOT_COUNT; ++a) {
            cap_ui.armor_slots[a] = { false, static_cast<Config::ArmorSlotType>(a), Config::ARMOR_LEATHER, 0, 0 };
        }
        render_ui_cap("armor_ui_tab_armor_empty.png");
        equip_full_tier(cap_ui, Config::ARMOR_DIAMOND);
        cap_ui.armor_slots[Config::ARMOR_CHESTPLATE].durability_current = 410;
        cap_ui.armor_slots[Config::ARMOR_BOOTS].durability_current = 180;

        cap_ui.creative_mode = true;
        cap_ui.inventory_tab = 2;
        cap_ui.creative_tab = 0; // Bloques (incluye los 16 bloques naturales pre-horneados)
        cap_ui.creative_scroll_offset = 0;
        render_ui_cap("armor_ui_tab_creative_blocks.png");

        cap_ui.creative_tab = 2; // Equipo (Herramientas + 20 Armaduras)
        cap_ui.creative_scroll_offset = 3; // Mostrar la sección de armaduras
        render_ui_cap("armor_ui_tab_creative.png");

        cap_ui.creative_mode = false;
        render_ui_cap("armor_hud_ingame.png", true);

        // Limpieza
        armor_pa.shutdown();
        UnloadRenderTexture(final_rt);
        unload_scene_rt();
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

    if (opts.capture_structures) {
        std::filesystem::create_directories(opts.capture_structures_dir);
        db = nullptr;
        Config::WORLD_SEED = Config::DEFAULT_WORLD_SEED;
        reseed_global_noise(Config::WORLD_SEED);
        Config::set_render_distance(6);
        const int sw_rt = GetScreenWidth();
        const int sh_rt = GetScreenHeight();
        RenderTexture2D cap_rt = LoadRenderTexture(sw_rt, sh_rt);

        auto save_cap = [&](const char* fname) {
            Image img = LoadImageFromTexture(cap_rt.texture);
            ImageFlipVertical(&img);
            std::string full = opts.capture_structures_dir + "/" + fname;
            ExportImage(img, full.c_str());
            UnloadImage(img);
            std::cout << "[CaptureStructures] Saved " << full << std::endl;
        };

        auto render_structure_shot = [&](const char* struct_id, const char* fname, int shot_mode) {
            // shot_mode: 0 = exterior (mejor diagonal sin arboles), 1 = interior subterraneo/cripta
            StructurePlacement p;
            if (!StructureSystem::get().find_nearest_structure(0, 0, Config::WORLD_SEED, struct_id, p, 18)) {
                std::cout << "[CaptureStructures] Not found: " << struct_id << std::endl;
                return;
            }
            const bool is_interior = (shot_mode == 1);
            const float center_x = (p.min_x + p.max_x + 1) * 0.5f;
            const float center_z = (p.min_z + p.max_z + 1) * 0.5f;
            const float focus_y = is_interior ? (p.origin_y + 1.8f) : (p.ground_y + (p.origin_y + p.size_y - p.ground_y) * 0.42f);

            World sworld(mat_solid, mat_plants, mat_water);
            sworld.mat_water_depth = mat_water_depth;
            g_world = &sworld;

            Vector3 load_pos = { center_x, focus_y, center_z };
            int pcx = static_cast<int>(std::floor(load_pos.x / Config::CHUNK_SIZE));
            int pcz = static_cast<int>(std::floor(load_pos.z / Config::CHUNK_SIZE));
            const int check_r = 4;
            for (int it = 0; it < 600; ++it) {
                sworld.update(load_pos);
                Chunk::flush_gl_delete_queue(0);
                bool all_done = true;
                for (int dx = -check_r; dx <= check_r && all_done; ++dx) {
                    for (int dz = -check_r; dz <= check_r; ++dz) {
                        if (dx * dx + dz * dz > check_r * check_r) continue;
                        Chunk* c = sworld.get_chunk(pcx + dx, pcz + dz);
                        if (!c || !c->is_ready.load() || c->needs_upload.load() || c->is_dirty.load()) {
                            all_done = false;
                            break;
                        }
                    }
                }
                if (all_done) break;
                std::this_thread::sleep_for(std::chrono::milliseconds(15));
            }
            for (int k = 0; k < 20; ++k) {
                sworld.update(load_pos);
                Chunk::flush_gl_delete_queue(0);
            }

            Camera3D cam{};
            cam.up = { 0.0f, 1.0f, 0.0f };
            cam.projection = CAMERA_PERSPECTIVE;
            if (is_interior) {
                if (std::string(struct_id) == "underground_vault") {
                    cam.position = { center_x, p.origin_y + 3.4f, center_z + 3.4f };
                    cam.target   = { center_x, p.origin_y + 1.8f, center_z - 0.5f };
                    cam.fovy     = 78.0f;
                } else if (std::string(struct_id) == "desert_pyramid") {
                    cam.position = { center_x + 2.4f, p.origin_y + 3.2f, center_z + 2.8f };
                    cam.target   = { center_x - 0.3f, p.origin_y + 1.8f, center_z - 0.2f };
                    cam.fovy     = 78.0f;
                } else {
                    cam.position = { center_x - 1.6f, p.origin_y + 2.45f, center_z + 2.2f };
                    cam.target   = { center_x, p.origin_y + 1.1f, center_z - 0.4f };
                    cam.fovy     = 78.0f;
                }
            } else {
                const float above_h = static_cast<float>(std::max(4, p.origin_y + p.size_y - p.ground_y));
                const float dist = std::max(p.size_x, p.size_z) * 1.40f + 5.0f;
                const float elev = above_h * 0.65f + 4.0f;
                const Vector2 diags[4] = { { 1, 1 }, { -1, 1 }, { 1, -1 }, { -1, -1 } };
                int best_d = 0;
                int best_hits = 999999;
                for (int d = 0; d < 4; ++d) {
                    Vector3 cp = { center_x + diags[d].x * dist * 0.72f, p.ground_y + elev, center_z + diags[d].y * dist * 0.72f };
                    int hits = 0;
                    for (int s = 1; s <= 12; ++s) {
                        float t = s / 13.0f;
                        int sx = (int)std::floor(cp.x + (center_x - cp.x) * t);
                        int sy = (int)std::floor(cp.y + (focus_y - cp.y) * t);
                        int sz = (int)std::floor(cp.z + (center_z - cp.z) * t);
                        uint8_t b = sworld.get_block(sx, sy, sz);
                        if (b == Config::LEAVES || b == Config::WOOD || b == Config::BIRCH_WOOD) ++hits;
                    }
                    if (hits < best_hits) { best_hits = hits; best_d = d; }
                }
                cam.position = { center_x + diags[best_d].x * dist * 0.72f, p.ground_y + elev, center_z + diags[best_d].y * dist * 0.72f };
                cam.target   = { center_x, p.ground_y + above_h * 0.35f, center_z };
                cam.fovy     = 60.0f;
            }

            float day_time = 1.35f;
            float light_intensity = is_interior ? 0.25f : 1.0f;
            Vector3 sun_dir = Vector3Normalize({ std::cos(day_time), std::sin(day_time), 0.25f });
            float zero_rain = 0.0f;
            float shader_time = 1.0f;
            float fog_start = is_interior ? 14.0f : 70.0f;
            float fog_end = is_interior ? 42.0f : 160.0f;
            float fog_col[3] = {
                is_interior ? 0.05f : 0.53f,
                is_interior ? 0.06f : 0.75f,
                is_interior ? 0.08f : 0.93f
            };
            if (skyboxRainLoc >= 0) SetShaderValue(skyboxShader, skyboxRainLoc, &zero_rain, SHADER_UNIFORM_FLOAT);
            if (terrainSolidRainLoc >= 0) SetShaderValue(sworld.mat_solid.shader, terrainSolidRainLoc, &zero_rain, SHADER_UNIFORM_FLOAT);
            if (terrainPlantsRainLoc >= 0) SetShaderValue(sworld.mat_plants.shader, terrainPlantsRainLoc, &zero_rain, SHADER_UNIFORM_FLOAT);
            if (waterRainLoc >= 0) SetShaderValue(sworld.mat_water.shader, waterRainLoc, &zero_rain, SHADER_UNIFORM_FLOAT);

            SetShaderValue(sworld.mat_solid.shader, timeLocSolid, &shader_time, SHADER_UNIFORM_FLOAT);
            SetShaderValue(sworld.mat_solid.shader, camPosLocSolid, &cam.position, SHADER_UNIFORM_VEC3);
            SetShaderValue(sworld.mat_solid.shader, fogLocSolid, fog_col, SHADER_UNIFORM_VEC3);
            SetShaderValue(sworld.mat_solid.shader, fogStartLocSolid, &fog_start, SHADER_UNIFORM_FLOAT);
            SetShaderValue(sworld.mat_solid.shader, fogEndLocSolid, &fog_end, SHADER_UNIFORM_FLOAT);
            SetShaderValue(sworld.mat_plants.shader, timeLocPlants, &shader_time, SHADER_UNIFORM_FLOAT);
            SetShaderValue(sworld.mat_plants.shader, camPosLocPlants, &cam.position, SHADER_UNIFORM_VEC3);
            SetShaderValue(sworld.mat_plants.shader, fogLocPlants, fog_col, SHADER_UNIFORM_VEC3);
            SetShaderValue(sworld.mat_plants.shader, fogStartLocPlants, &fog_start, SHADER_UNIFORM_FLOAT);
            SetShaderValue(sworld.mat_plants.shader, fogEndLocPlants, &fog_end, SHADER_UNIFORM_FLOAT);
            SetShaderValue(sworld.mat_water.shader, timeLocWater, &shader_time, SHADER_UNIFORM_FLOAT);
            SetShaderValue(sworld.mat_water.shader, camPosLocWater, &cam.position, SHADER_UNIFORM_VEC3);
            SetShaderValue(sworld.mat_water.shader, fogLocWater, fog_col, SHADER_UNIFORM_VEC3);
            SetShaderValue(sworld.mat_water.shader, fogStartLocWater, &fog_start, SHADER_UNIFORM_FLOAT);
            SetShaderValue(sworld.mat_water.shader, fogEndLocWater, &fog_end, SHADER_UNIFORM_FLOAT);
            sworld.mat_solid.maps[MATERIAL_MAP_DIFFUSE].color = WHITE;
            sworld.mat_plants.maps[MATERIAL_MAP_DIFFUSE].color = WHITE;
            sworld.mat_water.maps[MATERIAL_MAP_DIFFUSE].color = { 255, 255, 255, 200 };

            BeginTextureMode(cap_rt);
                ClearBackground(is_interior ? Color{ 12, 14, 20, 255 } : Color{ 135, 192, 238, 255 });
                if (!is_interior) {
                    DrawCelestialScene(cam, day_time, light_intensity, tex_sun, tex_moon, tex_clouds,
                                       sky_side, sky_top, sky_bottom, skyboxShader, skyboxSunDirLoc, skyboxViewRotLoc, skyboxCamPosLoc,
                                       sworld.mat_solid, terrainSolidSunDirLoc, sworld.mat_plants, terrainPlantsSunDirLoc,
                                       sworld.mat_water, waterSunDirLoc);
                } else {
                    if (terrainSolidSunDirLoc >= 0) SetShaderValue(sworld.mat_solid.shader, terrainSolidSunDirLoc, &sun_dir, SHADER_UNIFORM_VEC3);
                }
                BeginMode3D(cam);
                    sworld.draw(cam, false, false, (float)sw_rt / (float)sh_rt);
                EndMode3D();
                DrawText(TextFormat("%s%s  (%d, %d, %d)", p.bp->name.c_str(), is_interior ? " [Interior]" : "",
                                    p.origin_x, is_interior ? p.origin_y : p.ground_y, p.origin_z),
                         16, 16, 20, WHITE);
            EndTextureMode();
            save_cap(fname);
            global_thread_pool.wait_idle();
            g_world = nullptr;
        };

        render_structure_shot("abandoned_camp", "struct_abandoned_camp.png", 0);
        render_structure_shot("echo_monolith", "struct_echo_monolith.png", 0);
        render_structure_shot("echo_monolith", "struct_echo_monolith_crypt.png", 1);
        render_structure_shot("ruined_watchtower", "struct_ruined_watchtower.png", 0);
        render_structure_shot("desert_shrine", "struct_desert_shrine.png", 0);
        render_structure_shot("desert_pyramid", "struct_desert_pyramid.png", 0);
        render_structure_shot("desert_pyramid", "struct_desert_pyramid_tomb.png", 1);
        render_structure_shot("underground_vault", "struct_underground_vault.png", 1);

        UnloadRenderTexture(cap_rt);
        unload_scene_rt();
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

    return -1;
}

} // namespace CliTools
