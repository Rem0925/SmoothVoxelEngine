#pragma once
#include <raylib.h>
#include <string>
#include <unordered_map>
#include <utility>

class TextureAtlasManager {
public:
    void load_all(const std::string& textures_root = "assets/textures");
    void cleanup();

    std::pair<int, int> get_tile_coord(const std::string& tex_name) const;
    std::pair<int, int> get_item_coord(const std::string& tex_name) const;

    Texture2D get_tiles_atlas() const { return tiles_atlas; }
    Texture2D get_items_atlas() const { return items_atlas; }

    Texture2D get_sun() const { return tex_sun; }
    Texture2D get_moon() const { return tex_moon; }
    Texture2D get_clouds() const { return tex_clouds; }
    Texture2D get_sky_side() const { return tex_sky_side; }
    Texture2D get_sky_top() const { return tex_sky_top; }
    Texture2D get_sky_bottom() const { return tex_sky_bottom; }

private:
    Image build_block_atlas(const std::string& block_dir, int& out_cols, int& out_rows);
    Image build_item_atlas(const std::string& item_dir, int& out_cols, int& out_rows);
    void apply_block_texture_mapping();
    void apply_item_texture_mapping();

    std::unordered_map<std::string, std::pair<int, int>> tile_map;
    std::unordered_map<std::string, std::pair<int, int>> item_map;

    Texture2D tiles_atlas = { 0 };
    Texture2D items_atlas = { 0 };

    Texture2D tex_sun = { 0 };
    Texture2D tex_moon = { 0 };
    Texture2D tex_clouds = { 0 };
    Texture2D tex_sky_side = { 0 };
    Texture2D tex_sky_top = { 0 };
    Texture2D tex_sky_bottom = { 0 };
};
