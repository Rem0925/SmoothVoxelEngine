#pragma once
#include <raylib.h>
#include <cstdint>
#include <chrono>
#include <mutex>
#include <string>
#include <vector>
#include "core/Config.hpp"

class GpuContext;

struct WGPUShaderModuleImpl;
struct WGPUBindGroupLayoutImpl;
struct WGPUPipelineLayoutImpl;
struct WGPUComputePipelineImpl;
struct WGPUBindGroupImpl;
struct WGPUBufferImpl;

class GpuMarchingCubes {
public:
    static constexpr uint32_t MAX_GPU_VERTICES = 196608;

    GpuMarchingCubes() = default;
    ~GpuMarchingCubes();

    GpuMarchingCubes(const GpuMarchingCubes&) = delete;
    GpuMarchingCubes& operator=(const GpuMarchingCubes&) = delete;

    bool init(GpuContext& ctx, const std::string& shader_path = "assets/shaders/compute_marching_cubes.wgsl");
    void shutdown();

    void refresh_block_meta();
    bool is_enabled() const { return enabled_; }

    bool generate(
        const Config::VoxelData* voxels,
        int size_x, int size_y, int size_z,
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
        int lod,
        const Color* grass_tint_cache,
        const Color* foliage_tint_cache,
        const uint8_t* light_grid,
        int min_y = 0, int max_y = -1, bool force_blocking = false);

private:
    bool dispatch_pass(
        int size_x, int size_y, int size_z,
        int start_y, int end_y, int lod,
        uint32_t pass_mode, uint8_t default_block, float iso,
        std::vector<Vector3>& out_v,
        std::vector<Vector3>& out_n,
        std::vector<Vector2>& out_uv1,
        std::vector<Vector2>& out_uv2,
        std::vector<Color>& out_col);

    GpuContext* ctx_ = nullptr;
    bool enabled_ = false;
    std::mutex dispatch_mutex_;
    std::chrono::steady_clock::time_point last_dispatch_end_{};

    WGPUShaderModuleImpl* shader_ = nullptr;
    WGPUBindGroupLayoutImpl* bgl_ = nullptr;
    WGPUPipelineLayoutImpl* pl_ = nullptr;
    WGPUComputePipelineImpl* pipeline_ = nullptr;
    WGPUBindGroupImpl* bg_ = nullptr;

    WGPUBufferImpl* params_buf_ = nullptr;
    WGPUBufferImpl* voxels_buf_ = nullptr;
    WGPUBufferImpl* light_buf_ = nullptr;
    WGPUBufferImpl* edge_table_buf_ = nullptr;
    WGPUBufferImpl* tri_table_buf_ = nullptr;
    WGPUBufferImpl* block_meta_buf_ = nullptr;
    WGPUBufferImpl* tint_buf_ = nullptr;
    WGPUBufferImpl* out_vertices_buf_ = nullptr;
    WGPUBufferImpl* counter_buf_ = nullptr;
    WGPUBufferImpl* counter_readback_buf_ = nullptr;
    WGPUBufferImpl* vertex_readback_buf_ = nullptr;
};

extern GpuMarchingCubes* g_gpu_mc;
