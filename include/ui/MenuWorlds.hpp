#pragma once
#include <string>
#include <cstdint>

class MenuManager;

struct WorldEntry {
    std::string folder_name;
    std::string dir_path;
    std::string display_name;
    int seed = 414432;
    int64_t last_played = 0;
    bool has_metadata = false;
    bool default_creative = false;
};

namespace MenuWorlds {
    void scan_worlds();
    int parse_seed_string(const std::string& text);
    bool write_world_metadata(const std::string& world_dir, const std::string& display_name, int seed, int64_t last_played = 0, bool default_creative = false);

    void update_select(MenuManager& manager);
    void draw_select(MenuManager& manager);

    void update_create(MenuManager& manager);
    void draw_create(MenuManager& manager);
}
