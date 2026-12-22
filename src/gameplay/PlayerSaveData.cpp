#include "gameplay/PlayerSaveData.hpp"
#include "core/Config.hpp"
#include "data/DatabaseIO.hpp"
#include "gameplay/MobSystem.hpp"
#include "ui/UI.hpp"
#include <raylib.h>
#include <fstream>
#include <iostream>
#include "core/json.hpp"

using json = nlohmann::json;

bool load_player_data(const std::string& save_dir, Camera3D& camera, UI& ui, float& day_time, int& health,
                      bool* has_bed_spawn, float* bed_x, float* bed_y, float* bed_z,
                      bool* creative_mode, bool* is_flying, int* day_count) {
    std::ifstream file(save_dir + "/player.json");
    if (!file.is_open()) return false;
    try {
            json pj = json::parse(file);
            camera.position.x = pj.value("pos_x", 0.0f);
            camera.position.y = pj.value("pos_y", 100.0f);
            camera.position.z = pj.value("pos_z", 0.0f);

            camera.target.x = pj.value("target_x", camera.position.x);
            camera.target.y = pj.value("target_y", camera.position.y);
            camera.target.z = pj.value("target_z", camera.position.z + 1.0f);

            day_time = pj.value("day_time", 1.5f);
            if (day_count) *day_count = std::max(1, pj.value("day_count", 1));
            health = pj.value("health", 20);
            if (has_bed_spawn) *has_bed_spawn = pj.value("has_bed_spawn", false);
            if (bed_x) *bed_x = pj.value("bed_spawn_x", 0.5f);
            if (bed_y) *bed_y = pj.value("bed_spawn_y", 80.0f);
            if (bed_z) *bed_z = pj.value("bed_spawn_z", 0.5f);
            if (creative_mode && pj.contains("creative_mode")) *creative_mode = pj.value("creative_mode", false);
            if (is_flying && pj.contains("is_flying")) *is_flying = pj.value("is_flying", false);

            for (size_t i = 0; i < ui.slots.size(); i++) {
                std::string k_id = "slot_" + std::to_string(i) + "_id";
                std::string k_cnt = "slot_" + std::to_string(i) + "_count";
                std::string k_nm = "slot_" + std::to_string(i) + "_name";
                std::string k_dur = "slot_" + std::to_string(i) + "_dur";
                if (pj.contains(k_id)) {
                    ui.slots[i].id = (uint8_t)pj[k_id].get<int>();
                    ui.slots[i].count = pj.value(k_cnt, 0);
                    ui.slots[i].durability = pj.value(k_dur, -1);
                    if (pj.contains(k_nm)) {
                        ui.slots[i].name = pj[k_nm].get<std::string>();
                    } else if (Config::BLOCKS.count(ui.slots[i].id)) {
                        ui.slots[i].name = Config::BLOCKS.at(ui.slots[i].id).name;
                    }
                }
            }

            ui.tool_inventory.clear();
            int num_tools = pj.value("tool_count", 0);
            for (int t = 0; t < num_tools && t < 18; t++) {
                std::string k_type = "tool_" + std::to_string(t) + "_type";
                std::string k_tier = "tool_" + std::to_string(t) + "_tier";
                std::string k_dur = "tool_" + std::to_string(t) + "_dur";
                if (pj.contains(k_type) && pj.contains(k_tier)) {
                    int ttype = pj[k_type].get<int>();
                    int ttier = pj[k_tier].get<int>();
                    int tdur = pj.value(k_dur, 100);
                    if (ttype >= 0 && ttype < (int)Config::TOOL_COUNT && ttier >= 0 && ttier < (int)Config::TIER_COUNT) {
                        Config::ToolType type = (Config::ToolType)ttype;
                        Config::ToolTier tier = (Config::ToolTier)ttier;
                        int max_dur = 100;
                        for (auto& ti : Config::TOOLS) {
                            if (ti.type == type && ti.tier == tier) { max_dur = ti.durability; break; }
                        }
                        ui.tool_inventory.push_back({type, tier, tdur, max_dur, false});
                    }
                }
            }
            ui.selected_tool_idx = pj.value("selected_tool", 0);

            ui.clear_armor_slots();
            for (int a = 0; a < (int)Config::ARMOR_SLOT_COUNT; ++a) {
                std::string pfx = "armor_" + std::to_string(a) + "_";
                bool eq = pj.value(pfx + "equipped", false);
                int tier_i = pj.value(pfx + "tier", 0);
                int dur_i = pj.value(pfx + "dur", 0);
                if (eq && tier_i >= 0 && tier_i < (int)Config::ARMOR_TIER_COUNT && dur_i > 0) {
                    auto slot_t = static_cast<Config::ArmorSlotType>(a);
                    auto tier_t = static_cast<Config::ArmorTier>(tier_i);
                    if (const auto* info = Config::get_armor_info(slot_t, tier_t)) {
                        ui.armor_slots[a] = { true, slot_t, tier_t, std::min(dur_i, info->durability), info->durability };
                    }
                }
            }

            for (size_t i = 0; i < ui.storage.size(); i++) {
                std::string k_id = "storage_" + std::to_string(i) + "_id";
                std::string k_cnt = "storage_" + std::to_string(i) + "_count";
                std::string k_nm = "storage_" + std::to_string(i) + "_name";
                std::string k_dur = "storage_" + std::to_string(i) + "_dur";
                if (pj.contains(k_id)) {
                    ui.storage[i].id = (uint8_t)pj[k_id].get<int>();
                    ui.storage[i].count = pj.value(k_cnt, 0);
                    ui.storage[i].durability = pj.value(k_dur, -1);
                    if (pj.contains(k_nm)) {
                        ui.storage[i].name = pj[k_nm].get<std::string>();
                    } else if (Config::BLOCKS.count(ui.storage[i].id)) {
                        ui.storage[i].name = Config::BLOCKS.at(ui.storage[i].id).name;
                    }
                }
            }
            return true;
        } catch (const std::exception& e) {
            std::cerr << "[SaveSystem] Error parsing player.json: " << e.what() << std::endl;
            return false;
        }
}

static std::string serialize_player_json(const Camera3D& camera, const UI& ui, float day_time, int health,
                                        bool has_bed_spawn, float bed_x, float bed_y, float bed_z,
                                        bool creative_mode, bool is_flying, int day_count) {
    json pj;
    pj["pos_x"] = camera.position.x;
    pj["pos_y"] = camera.position.y;
    pj["pos_z"] = camera.position.z;
    pj["target_x"] = camera.target.x;
    pj["target_y"] = camera.target.y;
    pj["target_z"] = camera.target.z;
    pj["day_time"] = day_time;
    pj["day_count"] = std::max(1, day_count);
    pj["health"] = health;
    pj["has_bed_spawn"] = has_bed_spawn;
    pj["bed_spawn_x"] = bed_x;
    pj["bed_spawn_y"] = bed_y;
    pj["bed_spawn_z"] = bed_z;
    pj["creative_mode"] = creative_mode;
    pj["is_flying"] = is_flying;

    for (size_t i = 0; i < ui.slots.size(); i++) {
        pj["slot_" + std::to_string(i) + "_id"] = (int)ui.slots[i].id;
        pj["slot_" + std::to_string(i) + "_count"] = ui.slots[i].count;
        pj["slot_" + std::to_string(i) + "_name"] = ui.slots[i].name;
        if (ui.slots[i].durability >= 0) {
            pj["slot_" + std::to_string(i) + "_dur"] = ui.slots[i].durability;
        }
    }

    pj["tool_count"] = ui.tool_inventory.size();
    for (size_t t = 0; t < ui.tool_inventory.size(); t++) {
        pj["tool_" + std::to_string(t) + "_type"] = (int)ui.tool_inventory[t].type;
        pj["tool_" + std::to_string(t) + "_tier"] = (int)ui.tool_inventory[t].tier;
        pj["tool_" + std::to_string(t) + "_dur"] = ui.tool_inventory[t].durability_current;
    }
    pj["selected_tool"] = ui.selected_tool_idx;

    for (int a = 0; a < (int)Config::ARMOR_SLOT_COUNT; ++a) {
        std::string pfx = "armor_" + std::to_string(a) + "_";
        pj[pfx + "equipped"] = ui.armor_slots[a].equipped;
        pj[pfx + "tier"] = (int)ui.armor_slots[a].tier;
        pj[pfx + "dur"] = ui.armor_slots[a].durability_current;
    }

    for (size_t i = 0; i < ui.storage.size(); i++) {
        pj["storage_" + std::to_string(i) + "_id"] = (int)ui.storage[i].id;
        pj["storage_" + std::to_string(i) + "_count"] = ui.storage[i].count;
        pj["storage_" + std::to_string(i) + "_name"] = ui.storage[i].name;
        if (ui.storage[i].durability >= 0) {
            pj["storage_" + std::to_string(i) + "_dur"] = ui.storage[i].durability;
        }
    }

    return pj.dump(2) + "\n";
}

void save_player_data(const std::string& save_dir, Camera3D& camera, UI& ui, float day_time, int health,
                      bool has_bed_spawn, float bed_x, float bed_y, float bed_z,
                      bool creative_mode, bool is_flying, int day_count) {
    std::string payload = serialize_player_json(camera, ui, day_time, health,
                                                has_bed_spawn, bed_x, bed_y, bed_z,
                                                creative_mode, is_flying, day_count);
    if (!DatabaseIO::atomic_write_file(save_dir + "/player.json", payload)) {
        std::cerr << "[SaveSystem] Error writing player.json atomically" << std::endl;
    }
}

void enqueue_player_autosave(const std::string& save_dir, const Camera3D& camera, const UI& ui, float day_time, int health,
                             bool has_bed_spawn, float bed_x, float bed_y, float bed_z,
                             bool creative_mode, bool is_flying, int day_count) {
    std::string payload = serialize_player_json(camera, ui, day_time, health,
                                                has_bed_spawn, bed_x, bed_y, bed_z,
                                                creative_mode, is_flying, day_count);
    std::string path = save_dir + "/player.json";
    DatabaseIO::get().enqueue([path = std::move(path), payload = std::move(payload)]() {
        DatabaseIO::atomic_write_file(path, payload);
    });
}

namespace {

struct ContainerSnapshot {
    bool is_furnace = false;
    int x = 0, y = 0, z = 0;
    std::string json_str;
};

json serialize_inv_slot(const InventorySlot& s) {
    json sj;
    sj["id"] = s.id;
    sj["count"] = s.count;
    sj["name"] = s.name;
    if (s.durability >= 0) sj["dur"] = s.durability;
    return sj;
}

void deserialize_inv_slot(const json& sj, InventorySlot& s) {
    s.id = sj.value("id", (uint8_t)Config::AIR);
    s.count = sj.value("count", 0);
    s.name = sj.value("name", "");
    s.durability = sj.value("dur", -1);
}

std::vector<ContainerSnapshot> collect_container_snapshots(const UI& ui) {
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
                if (cs.item.durability >= 0) sj["dur"] = cs.item.durability;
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
}

void write_container_snapshots_sync(const std::vector<ContainerSnapshot>& rows) {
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
}

} // namespace

void save_containers_to_db(const UI& ui) {
    write_container_snapshots_sync(collect_container_snapshots(ui));
}

void enqueue_containers_autosave(const UI& ui) {
    auto rows = collect_container_snapshots(ui);
    if (rows.empty()) return;
    DatabaseIO::get().enqueue([rows = std::move(rows)]() {
        write_container_snapshots_sync(rows);
    });
}

void load_containers_from_db(UI& ui) {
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
}

namespace {

std::vector<std::string> collect_mob_snapshots(const MobSystem& mobs) {
    std::vector<std::string> rows;
    rows.reserve(mobs.mobs.size());
    for (const auto& m : mobs.mobs) {
        if (m.is_dying || m.health <= 0) continue;
        json j;
        j["type_id"] = m.type_id;
        j["x"] = m.pos.x;
        j["y"] = m.pos.y;
        j["z"] = m.pos.z;
        j["yaw"] = m.yaw;
        j["health"] = m.health;
        j["slime_size"] = m.slime_size;
        rows.push_back(j.dump());
    }
    return rows;
}

void write_mob_snapshots_sync(const std::vector<std::string>& rows) {
    if (!db) return;
    sqlite3_exec(db, "SAVEPOINT mob_batch;", 0, 0, 0);
    sqlite3_exec(db, "DELETE FROM mobs;", 0, 0, 0);
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db, "INSERT INTO mobs (id, data) VALUES (?, ?)", -1, &stmt, 0) == SQLITE_OK) {
        for (size_t i = 0; i < rows.size(); ++i) {
            sqlite3_reset(stmt);
            sqlite3_bind_int(stmt, 1, static_cast<int>(i + 1));
            sqlite3_bind_text(stmt, 2, rows[i].c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_step(stmt);
        }
        sqlite3_finalize(stmt);
    }
    sqlite3_exec(db, "RELEASE SAVEPOINT mob_batch;", 0, 0, 0);
}

} // namespace

void save_mobs_to_db(const MobSystem& mobs) {
    write_mob_snapshots_sync(collect_mob_snapshots(mobs));
}

void enqueue_mobs_autosave(const MobSystem& mobs) {
    auto rows = collect_mob_snapshots(mobs);
    DatabaseIO::get().enqueue([rows = std::move(rows)]() {
        write_mob_snapshots_sync(rows);
    });
}

void load_mobs_from_db(MobSystem& mobs) {
    if (!db) return;
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db, "SELECT data FROM mobs", -1, &stmt, 0) == SQLITE_OK) {
        while (sqlite3_step(stmt) == SQLITE_ROW) {
            const char* data_str = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 0));
            if (!data_str) continue;
            try {
                auto j = json::parse(data_str);
                std::string type_id = j.value("type_id", std::string{});
                Vector3 pos = {
                    j.value("x", 0.0f),
                    j.value("y", 0.0f),
                    j.value("z", 0.0f)
                };
                float yaw = j.value("yaw", 0.0f);
                int health = j.value("health", 10);
                int slime_size = j.value("slime_size", 3);
                if (!type_id.empty()) {
                    mobs.restore_mob(type_id, pos, yaw, health, slime_size);
                }
            } catch (...) {}
        }
        sqlite3_finalize(stmt);
    }
}
