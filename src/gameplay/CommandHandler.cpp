#include "gameplay/CommandHandler.hpp"
#include "gameplay/MobSystem.hpp"
#include "ui/MenuOptions.hpp"
#include <cstdio>

namespace CommandHandler {
    void process(Chat& chat, float& day_time, Camera3D& camera, bool& spectator_mode, float& player_vel_y, UI& ui, bool& show_chunks, MobSystem* mobs) {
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
            // /give tool <type> <tier> — dar herramienta
            if (arg.find("tool ") == 0) {
                int ttype, ttier;
                if (sscanf(arg.c_str(), "tool %d %d", &ttype, &ttier) == 2) {
                    if (ttype >= 0 && ttype < (int)Config::TOOL_COUNT && ttier >= 0 && ttier < (int)Config::TIER_COUNT) {
                        ui.add_tool((Config::ToolType)ttype, (Config::ToolTier)ttier);
                        chat.add_message("Herramienta anadida");
                    } else {
                        chat.add_message("Valores fuera de rango");
                    }
                } else {
                    chat.add_message("Uso: /give tool <tipo> <tier>  (tipos: 0-5, tiers: 0-5)");
                }
            }
            // /give item <id> [cantidad] — dar item (stick=0, coal=1, planks=2, etc.)
            else if (arg.find("item ") == 0) {
                int item_id = 0, count = 1;
                sscanf(arg.c_str(), "item %d %d", &item_id, &count);
                if (item_id >= 0 && item_id < (int)Config::ITEM_COUNT) {
                    ui.add_item((uint8_t)item_id, count);
                    chat.add_message("Item anadido x" + std::to_string(count));
                } else {
                    chat.add_message("ID de item invalido (0-" + std::to_string((int)Config::ITEM_COUNT - 1) + ")");
                }
            }
            // /give <block_id> [cantidad] — dar bloque
            else {
                int block_id = 0, count = 1;
                int n = sscanf(arg.c_str(), "%d %d", &block_id, &count);
                if (n >= 1) {
                    ui.add_resource((uint8_t)block_id, count);
                    chat.add_message("Bloque " + std::to_string(block_id) + " anadido x" + std::to_string(count));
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
        else if (cmd.find("/summon ") == 0) {
            std::string arg = cmd.substr(8);
            if (!mobs) {
                chat.add_message("Sistema de mobs no disponible.");
            } else {
                Vector3 fwd = { camera.target.x - camera.position.x, 0.0f, camera.target.z - camera.position.z };
                float fl = std::sqrt(fwd.x * fwd.x + fwd.z * fwd.z);
                if (fl > 1e-4f) { fwd.x /= fl; fwd.z /= fl; } else { fwd = { 0.0f, 0.0f, 1.0f }; }
                Vector3 spawn_pos = { camera.position.x + fwd.x * 3.5f, camera.position.y - 0.5f, camera.position.z + fwd.z * 3.5f };
                if (arg == "zombie") {
                    mobs->spawn_mob(MobType::ZOMBIE, spawn_pos);
                    chat.add_message("Zombie invocado.");
                } else if (arg == "slime" || arg == "slime 1" || arg == "slime 2" || arg == "slime 3") {
                    int sz = (arg == "slime 1") ? 1 : (arg == "slime 2") ? 2 : 3;
                    mobs->spawn_mob(MobType::SLIME, spawn_pos, sz);
                    chat.add_message("Slime (tamano " + std::to_string(sz) + ") invocado.");
                } else if (arg == "deer" || arg == "ciervo") {
                    mobs->spawn_mob(MobType::DEER, spawn_pos);
                    chat.add_message("Ciervo invocado.");
                } else if (arg == "sheep" || arg == "oveja") {
                    mobs->spawn_mob(MobType::SHEEP, spawn_pos);
                    chat.add_message("Oveja invocada.");
                } else if (arg == "boar" || arg == "jabali" || arg == "pig") {
                    mobs->spawn_mob(MobType::BOAR, spawn_pos);
                    chat.add_message("Jabali invocado.");
                } else {
                    chat.add_message("Uso: /summon <zombie|slime [1-3]|deer|sheep|boar>");
                }
            }
        }
        else if (cmd == "/killmobs") {
            if (mobs) {
                int removed = mobs->clear_all();
                chat.add_message("Mobs eliminados: " + std::to_string(removed));
            }
        }
        else if (cmd == "/help") {
            chat.add_message("Comandos: /time set <day|night>, /tp <x> <y> <z>, /give <id>, /give item <id> [cant], /give tool <tipo> <tier>, /summon <zombie|slime|deer|sheep|boar>, /killmobs, /spectator, /chunks, /rd <2-24>");
        }
        else {
            chat.add_message("Comando desconocido: " + cmd);
        }
    }
}
