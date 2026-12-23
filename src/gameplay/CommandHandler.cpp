#include "gameplay/CommandHandler.hpp"
#include "gameplay/MobSystem.hpp"
#include "rendering/CozyParticles.hpp"
#include "data/MobRegistry.hpp"
#include "ui/MenuOptions.hpp"
#include "generation/StructureSystem.hpp"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <sstream>

namespace CommandHandler {
    static std::string to_lower_copy(const std::string& s) {
        std::string out = s;
        std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) { return (char)std::tolower(c); });
        return out;
    }

    static bool starts_with_ci(const std::string& cand, const std::string& prefix) {
        if (prefix.size() > cand.size()) return false;
        for (size_t i = 0; i < prefix.size(); ++i) {
            if (std::tolower((unsigned char)cand[i]) != std::tolower((unsigned char)prefix[i])) return false;
        }
        return true;
    }

    CompletionResult get_completions(const std::string& input) {
        CompletionResult res;
        if (input.empty() || input[0] != '/') return res;

        // Separar tokens recordando si hay espacio al final (nuevo argumento vacio)
        std::vector<std::string> tokens;
        size_t i = 0;
        const size_t n = input.size();
        size_t last_token_start = 0;
        while (i < n) {
            while (i < n && input[i] == ' ') ++i;
            if (i >= n) break;
            size_t start = i;
            while (i < n && input[i] != ' ') ++i;
            tokens.push_back(input.substr(start, i - start));
            last_token_start = start;
        }

        const bool trailing_space = (!input.empty() && input.back() == ' ');
        size_t token_idx = trailing_space ? tokens.size() : (tokens.empty() ? 0 : tokens.size() - 1);
        std::string typed = trailing_space ? "" : (tokens.empty() ? "" : tokens.back());
        res.prefix = trailing_space ? input : input.substr(0, last_token_start);

        std::vector<std::string> pool;
        if (token_idx == 0) {
            pool = {
                "/chunks", "/creative", "/fly", "/gamemode", "/give", "/gm",
                "/help", "/killmobs", "/locate", "/music", "/rd", "/reloadmobs",
                "/sim", "/spectator", "/summon", "/survival", "/time", "/tp", "/weather"
            };
        } else {
            const std::string cmd = to_lower_copy(tokens[0]);
            if (cmd == "/time") {
                if (token_idx == 1) pool = { "set" };
                else if (token_idx == 2 && to_lower_copy(tokens[1]) == "set") {
                    pool = { "day", "night", "sunrise", "sunset" };
                }
            } else if (cmd == "/gamemode") {
                if (token_idx == 1) pool = { "creative", "survival", "1", "0" };
            } else if (cmd == "/gm") {
                if (token_idx == 1) pool = { "1", "0" };
            } else if (cmd == "/weather") {
                if (token_idx == 1) pool = { "clear", "rain", "toggle" };
            } else if (cmd == "/music") {
                if (token_idx == 1) pool = { "skip", "next", "rescan" };
            } else if (cmd == "/locate") {
                if (token_idx == 1) {
                    for (const auto& bp : StructureSystem::get().blueprints()) {
                        pool.push_back(bp.id);
                    }
                    std::sort(pool.begin(), pool.end());
                }
            } else if (cmd == "/summon") {
                if (token_idx == 1) {
                    for (const auto& d : MobRegistry::all()) {
                        pool.push_back(d.id);
                    }
                    std::sort(pool.begin(), pool.end());
                }
            } else if (cmd == "/give") {
                if (token_idx == 1) pool = { "bow", "arrow", "bone", "bonemeal", "seeds", "wheat", "bread", "tool", "item" };
                else if (token_idx == 2 && to_lower_copy(tokens[1]) == "tool") {
                    pool = { "0", "1", "2", "3", "4", "5", "6" };
                }
            } else if (cmd == "/rd" || cmd == "/renderdistance") {
                if (token_idx == 1) pool = { "4", "8", "12", "16", "20", "24" };
            } else if (cmd == "/sim" || cmd == "/simdistance") {
                if (token_idx == 1) pool = { "4", "6", "8", "10", "12" };
            }
        }

        for (const auto& cand : pool) {
            if (starts_with_ci(cand, typed)) {
                res.candidates.push_back(cand);
            }
        }
        return res;
    }

    void process(Chat& chat, float& day_time, Camera3D& camera, bool& spectator_mode, bool& creative_mode, bool& is_flying, float& player_vel_y, UI& ui, bool& show_chunks, MobSystem* mobs, CozySystem* cozy) {
        std::string cmd = chat.get_pending_command();
        if (cmd.empty()) return;

        if (cmd.find("/time set ") == 0) {
            std::string arg = cmd.substr(10);
            if (arg == "day") day_time = 1.57f;
            else if (arg == "night") day_time = 4.71f;
            else if (arg == "sunrise") day_time = 0.0f;
            else if (arg == "sunset") day_time = 3.14f;
            else {
                try { day_time = std::stof(arg); } catch (...) {}
            }
            chat.add_message("Tiempo cambiado a " + arg);
        }
        else if (cmd.find("/tp ") == 0) {
            float tx, ty, tz;
            if (sscanf(cmd.c_str(), "/tp %f %f %f", &tx, &ty, &tz) == 3) {
                Vector3 forward = { camera.target.x - camera.position.x, camera.target.y - camera.position.y, camera.target.z - camera.position.z };
                camera.position = {tx, ty, tz};
                camera.target = {tx + forward.x, ty + forward.y, tz + forward.z};
                chat.add_message("Teletransportado a " + std::to_string((int)tx) + ", " + std::to_string((int)ty) + ", " + std::to_string((int)tz));
            } else {
                chat.add_message("Uso: /tp <x> <y> <z>");
            }
        }
        else if (cmd.find("/give ") == 0) {
            std::string arg = cmd.substr(6);
            auto clamp_count = [](int c) { return std::clamp(c, 1, 999); };
            // /give bow [arrows] — dar arco (y flechas opcionales)
            if (arg == "bow" || arg.find("bow ") == 0 || arg == "arco" || arg.find("arco ") == 0) {
                int arrow_cnt = 16;
                if (arg.find(' ') != std::string::npos) {
                    if (sscanf(arg.c_str(), "%*s %d", &arrow_cnt) == 1) {
                        arrow_cnt = std::clamp(arrow_cnt, 0, 999);
                    }
                }
                ui.add_tool(Config::TOOL_BOW, Config::TIER_WOOD);
                if (arrow_cnt > 0) ui.add_item(Config::ITEM_ARROW, arrow_cnt);
                chat.add_message("Arco anadido" + (arrow_cnt > 0 ? (" + x" + std::to_string(arrow_cnt) + " Flechas") : ""));
            }
            // /give arrow [cantidad]
            else if (arg == "arrow" || arg.find("arrow ") == 0 || arg == "flecha" || arg.find("flecha ") == 0) {
                int cnt = 16;
                if (arg.find(' ') != std::string::npos) sscanf(arg.c_str(), "%*s %d", &cnt);
                cnt = clamp_count(cnt);
                ui.add_item(Config::ITEM_ARROW, cnt);
                chat.add_message("Flechas anadidas x" + std::to_string(cnt));
            }
            // /give bone [cantidad]
            else if (arg == "bone" || arg.find("bone ") == 0 || arg == "hueso" || arg.find("hueso ") == 0) {
                int cnt = 4;
                if (arg.find(' ') != std::string::npos) sscanf(arg.c_str(), "%*s %d", &cnt);
                cnt = clamp_count(cnt);
                ui.add_item(Config::ITEM_BONE, cnt);
                chat.add_message("Huesos anadidos x" + std::to_string(cnt));
            }
            // /give bonemeal|bone_meal|polvo [cantidad]
            else if (arg == "bonemeal" || arg.find("bonemeal ") == 0 ||
                     arg == "bone_meal" || arg.find("bone_meal ") == 0 ||
                     arg == "polvo" || arg.find("polvo ") == 0) {
                int cnt = 8;
                if (arg.find(' ') != std::string::npos) sscanf(arg.c_str(), "%*s %d", &cnt);
                cnt = clamp_count(cnt);
                ui.add_item(Config::ITEM_BONE_MEAL, cnt);
                chat.add_message("Polvo de hueso anadido x" + std::to_string(cnt));
            }
            // /give seeds [cantidad]
            else if (arg == "seeds" || arg.find("seeds ") == 0 || arg == "semillas" || arg.find("semillas ") == 0) {
                int cnt = 8;
                if (arg.find(' ') != std::string::npos) sscanf(arg.c_str(), "%*s %d", &cnt);
                cnt = clamp_count(cnt);
                ui.add_item(Config::ITEM_WHEAT_SEEDS, cnt);
                chat.add_message("Semillas de trigo anadidas x" + std::to_string(cnt));
            }
            // /give wheat [cantidad]
            else if (arg == "wheat" || arg.find("wheat ") == 0 || arg == "trigo" || arg.find("trigo ") == 0) {
                int cnt = 8;
                if (arg.find(' ') != std::string::npos) sscanf(arg.c_str(), "%*s %d", &cnt);
                cnt = clamp_count(cnt);
                ui.add_item(Config::ITEM_WHEAT, cnt);
                chat.add_message("Trigo anadido x" + std::to_string(cnt));
            }
            // /give bread [cantidad]
            else if (arg == "bread" || arg.find("bread ") == 0 || arg == "pan" || arg.find("pan ") == 0) {
                int cnt = 4;
                if (arg.find(' ') != std::string::npos) sscanf(arg.c_str(), "%*s %d", &cnt);
                cnt = clamp_count(cnt);
                ui.add_item(Config::ITEM_BREAD, cnt);
                chat.add_message("Pan anadido x" + std::to_string(cnt));
            }
            // /give tool <type> <tier> — dar herramienta
            else if (arg.find("tool ") == 0) {
                int ttype, ttier;
                if (sscanf(arg.c_str(), "tool %d %d", &ttype, &ttier) == 2) {
                    if (ttype >= 0 && ttype < (int)Config::TOOL_COUNT && ttier >= 0 && ttier < (int)Config::TIER_COUNT) {
                        ui.add_tool((Config::ToolType)ttype, (Config::ToolTier)ttier);
                        chat.add_message("Herramienta anadida");
                    } else {
                        chat.add_message("Valores fuera de rango");
                    }
                } else {
                    chat.add_message("Uso: /give tool <tipo> <tier>  (0=Pico 1=Hacha 2=Pala 3=Martillo 4=Espada 5=Arco 6=Azada)");
                }
            }
            // /give item <id> [cantidad] — dar item (stick=0, coal=1, planks=2, etc.)
            else if (arg.find("item ") == 0) {
                int item_id = -1, count = 1;
                int n = sscanf(arg.c_str(), "item %d %d", &item_id, &count);
                if (n < 1) {
                    chat.add_message("Uso: /give item <id> [cant]");
                } else if (item_id >= 0 && item_id < (int)Config::ITEM_COUNT) {
                    count = clamp_count(count);
                    ui.add_item((uint8_t)item_id, count);
                    chat.add_message("Item anadido x" + std::to_string(count));
                } else {
                    chat.add_message("ID de item invalido (0-" + std::to_string((int)Config::ITEM_COUNT - 1) + ")");
                }
            }
            // /give <block_id> [cantidad] — dar bloque
            else {
                int block_id = -1, count = 1;
                int n = sscanf(arg.c_str(), "%d %d", &block_id, &count);
                if (n >= 1) {
                    if (block_id > 0 && block_id <= 255 && Config::BLOCKS.count((uint8_t)block_id)) {
                        count = clamp_count(count);
                        ui.add_resource((uint8_t)block_id, count);
                        chat.add_message("Bloque " + std::to_string(block_id) + " anadido x" + std::to_string(count));
                    } else {
                        chat.add_message("ID de bloque invalido: " + std::to_string(block_id));
                    }
                } else {
                    chat.add_message("Uso: /give <id> [cant] | /give item <id> [cant] | /give tool <tipo> <tier>");
                }
            }
        }
        else if (cmd == "/spectator") {
            spectator_mode = !spectator_mode;
            player_vel_y = 0.0f; // Resetear gravedad al cambiar de modo
            chat.add_message(spectator_mode ? "Modo espectador activado" : "Modo espectador desactivado");
        }
        else if (cmd == "/creative" || cmd == "/gm 1" || cmd == "/gamemode 1" || cmd == "/gamemode c" || cmd == "/gamemode creative" || cmd == "/gamemode creativo") {
            creative_mode = true;
            spectator_mode = false;
            ui.creative_mode = true;
            chat.add_message("Modo Creativo activado (Doble Espacio: volar | E: catalogo | Clic Central: clonar)");
        }
        else if (cmd == "/survival" || cmd == "/gm 0" || cmd == "/gamemode 0" || cmd == "/gamemode s" || cmd == "/gamemode survival" || cmd == "/gamemode supervivencia") {
            creative_mode = false;
            is_flying = false;
            ui.creative_mode = false;
            ui.inventory_tab = 0;
            player_vel_y = 0.0f;
            chat.add_message("Modo Supervivencia activado");
        }
        else if (cmd.find("/gamemode") == 0 || cmd.find("/gm") == 0) {
            chat.add_message("Uso: /gamemode <creative|survival|1|0>");
        }
        else if (cmd == "/fly") {
            if (!creative_mode) {
                creative_mode = true;
                ui.creative_mode = true;
            }
            is_flying = !is_flying;
            player_vel_y = 0.0f;
            chat.add_message(is_flying ? "Vuelo creativo activado" : "Vuelo creativo desactivado");
        }
        else if (cmd == "/chunks") {
            show_chunks = !show_chunks;
            chat.add_message(show_chunks ? "Limites de chunks visibles" : "Limites de chunks ocultos");
        }
        else if (cmd.find("/rd ") == 0 || cmd.find("/renderdistance ") == 0) {
            int rd = Config::RENDER_DISTANCE;
            int parsed = (cmd.find("/rd ") == 0)
                ? sscanf(cmd.c_str(), "/rd %d", &rd)
                : sscanf(cmd.c_str(), "/renderdistance %d", &rd);
            if (parsed == 1) {
                Config::set_render_distance(rd);
                MenuOptions::save_settings();
                chat.add_message("Distancia de renderizado: " + std::to_string(Config::RENDER_DISTANCE) +
                                 " chunks (" + std::to_string(Config::RENDER_DISTANCE * Config::CHUNK_SIZE) + " bloques)");
            } else {
                chat.add_message("Uso: /rd <" + std::to_string(Config::MIN_RENDER_DISTANCE) + "-" + std::to_string(Config::MAX_RENDER_DISTANCE) + ">");
            }
        }
        else if (cmd.find("/sim ") == 0 || cmd.find("/simdistance ") == 0) {
            int sd = Config::SIMULATION_DISTANCE;
            int parsed = (cmd.find("/sim ") == 0)
                ? sscanf(cmd.c_str(), "/sim %d", &sd)
                : sscanf(cmd.c_str(), "/simdistance %d", &sd);
            if (parsed == 1) {
                Config::set_simulation_distance(sd);
                MenuOptions::save_settings();
                chat.add_message("Distancia de simulacion: " + std::to_string(Config::SIMULATION_DISTANCE) +
                                 " chunks (efectiva: " + std::to_string(Config::get_simulation_distance()) + ")");
            } else {
                chat.add_message("Uso: /sim <" + std::to_string(Config::MIN_SIMULATION_DISTANCE) + "-" + std::to_string(Config::MAX_SIMULATION_DISTANCE) + ">");
            }
        }
        else if (cmd.find("/music ") == 0 || cmd == "/music") {
            std::string arg = (cmd.size() > 7) ? cmd.substr(7) : "";
            if (arg == "skip" || arg == "next") {
                if (AudioManager::get().skip_music_track()) {
                    chat.add_message("Cambiando a la siguiente pista ambiental...");
                } else {
                    chat.add_message("No hay pistas de musica disponibles.");
                }
            } else if (arg == "rescan") {
                AudioManager::get().rescan_music_tracks();
                chat.add_message("Pistas de musica detectadas: " + std::to_string(AudioManager::get().get_music_track_count()));
            } else {
                std::string cur = AudioManager::get().get_current_track_name();
                chat.add_message(cur.empty()
                    ? ("Pistas de musica disponibles: " + std::to_string(AudioManager::get().get_music_track_count()) + " (uso: /music <skip|rescan>)")
                    : ("Reproduciendo: " + cur));
            }
        }
        else if (cmd.find("/summon ") == 0) {
            std::string arg = cmd.substr(8);
            if (!mobs) {
                chat.add_message("Sistema de mobs no disponible.");
            } else {
                std::istringstream iss(arg);
                std::string mob_name;
                int sz = 0;
                iss >> mob_name;
                if (!(iss >> sz)) sz = 0;

                Vector3 fwd = { camera.target.x - camera.position.x, 0.0f, camera.target.z - camera.position.z };
                float fl = std::sqrt(fwd.x * fwd.x + fwd.z * fwd.z);
                if (fl > 1e-4f) { fwd.x /= fl; fwd.z /= fl; } else { fwd = { 0.0f, 0.0f, 1.0f }; }
                Vector3 spawn_pos = { camera.position.x + fwd.x * 3.5f, camera.position.y - 0.5f, camera.position.z + fwd.z * 3.5f };

                if (!mob_name.empty() && mobs->spawn_mob(mob_name, spawn_pos, sz)) {
                    int didx = MobRegistry::find(mob_name);
                    std::string disp = (didx >= 0) ? MobRegistry::get(didx).name : mob_name;
                    if (sz > 0) disp += " (tamano " + std::to_string(sz) + ")";
                    chat.add_message(disp + " invocado.");
                } else {
                    std::string list;
                    for (const auto& d : MobRegistry::all()) {
                        if (!list.empty()) list += "|";
                        list += d.id;
                    }
                    chat.add_message("Uso: /summon <" + (list.empty() ? std::string("mob") : list) + "> [tam]");
                }
            }
        }
        else if (cmd == "/reloadmobs") {
            MobRegistry::unload_textures();
            bool ok = MobRegistry::load_all("assets/data/mobs");
            MobRegistry::load_textures();
            if (mobs) mobs->on_definitions_reloaded();
            if (ok) {
                chat.add_message("Mobs recargados (" + std::to_string(MobRegistry::all().size()) + " definiciones).");
            } else {
                chat.add_message("Error al recargar definiciones de mobs.");
            }
        }
        else if (cmd == "/killmobs") {
            if (mobs) {
                int removed = mobs->clear_all();
                chat.add_message("Mobs eliminados: " + std::to_string(removed));
            }
        }
        else if (cmd.find("/weather ") == 0 || cmd == "/weather") {
            if (!cozy) {
                chat.add_message("Sistema de clima no disponible.");
            } else {
                std::string arg = (cmd.size() > 9) ? cmd.substr(9) : "";
                if (arg == "rain") {
                    cozy->set_raining(true);
                    chat.add_message("Clima cambiado a lluvia.");
                } else if (arg == "clear") {
                    cozy->set_raining(false);
                    chat.add_message("Clima cambiado a despejado.");
                } else if (arg == "toggle" || arg.empty()) {
                    cozy->toggle_weather();
                    chat.add_message(cozy->get_is_raining() ? "Clima cambiado a lluvia." : "Clima cambiado a despejado.");
                } else {
                    chat.add_message("Uso: /weather <clear|rain|toggle>");
                }
            }
        }
        else if (cmd == "/locate" || cmd.find("/locate ") == 0) {
            std::string filter_id = (cmd.size() > 8) ? cmd.substr(8) : "";
            while (!filter_id.empty() && filter_id.back() == ' ') filter_id.pop_back();
            while (!filter_id.empty() && filter_id.front() == ' ') filter_id.erase(filter_id.begin());
            StructurePlacement found;
            int px = static_cast<int>(std::floor(camera.position.x));
            int pz = static_cast<int>(std::floor(camera.position.z));
            if (StructureSystem::get().find_nearest_structure(px, pz, Config::WORLD_SEED, filter_id, found, 10)) {
                int tx = (found.min_x + found.max_x) / 2;
                int ty = (found.bp->placement == StructurePlacementType::Underground) ? found.origin_y : found.ground_y;
                int tz = (found.min_z + found.max_z) / 2;
                int dist = static_cast<int>(std::round(std::hypot(static_cast<double>(tx - px), static_cast<double>(tz - pz))));
                std::string kind = (found.bp->placement == StructurePlacementType::Underground) ? "subsuelo" : "superficie";
                chat.add_message(found.bp->name + " (" + kind + ") en " + std::to_string(tx) + ", " +
                                 std::to_string(ty) + ", " + std::to_string(tz) + " (" + std::to_string(dist) + " m)");
            } else {
                chat.add_message(filter_id.empty() ? "No se encontro ninguna estructura cercana."
                                                   : ("Estructura no encontrada: " + filter_id));
            }
        }
        else if (cmd == "/help") {
            chat.add_message("Comandos: /gamemode <creative|survival>, /fly, /time set <day|night>, /weather <clear|rain|toggle>, /locate [id], /tp <x> <y> <z>, /give <id>, /summon <mob> [tam], /killmobs, /spectator, /chunks, /rd <2-24>");
        }
        else {
            chat.add_message("Comando desconocido: " + cmd);
        }
    }
}
