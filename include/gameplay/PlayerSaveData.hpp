#pragma once
#include <string>

class Camera3D;
class UI;

bool load_player_data(const std::string& save_dir, Camera3D& camera, UI& ui, float& day_time, int& health,
                      bool* has_bed_spawn = nullptr, float* bed_x = nullptr, float* bed_y = nullptr, float* bed_z = nullptr,
                      bool* creative_mode = nullptr, bool* is_flying = nullptr);
void save_player_data(const std::string& save_dir, Camera3D& camera, UI& ui, float day_time, int health,
                      bool has_bed_spawn = false, float bed_x = 0.0f, float bed_y = 0.0f, float bed_z = 0.0f,
                      bool creative_mode = false, bool is_flying = false);

void save_containers_to_db(const UI& ui);
void enqueue_containers_autosave(const UI& ui);
void load_containers_from_db(UI& ui);
