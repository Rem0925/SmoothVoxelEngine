#pragma once
#include <vector>
#include <raylib.h>
#include <cstdint>

#include "core/Config.hpp"

namespace mc {
    const int* get_edge_table();
    const int* get_triangle_table_flat();

    void generate(const Config::VoxelData* voxels, const float* custom_density, int size_x, int size_y, int size_z, 
                  float isovalue, uint8_t default_block,
                  std::vector<Vector3>& vertices, 
                  std::vector<Vector3>& normals,
                  std::vector<Vector2>& uvs,
                  std::vector<Vector2>& uvs2,
                  std::vector<Color>& colors,
                  std::vector<Vector3>& t_vertices,
                  std::vector<Vector3>& t_normals,
                  std::vector<Vector2>& t_uvs,
                  std::vector<Vector2>& t_uvs2,
                  std::vector<Color>& t_colors,
                  float origin_x = 0.0f, float origin_z = 0.0f, int seed_offset = 0, int lod = 1,
                  const Color* grass_tint_cache = nullptr, const Color* foliage_tint_cache = nullptr,
                  const uint8_t* light_grid = nullptr,
                  int min_y = 0, int max_y = -1);
}
