#include "gpu/GpuMarchingCubes.hpp"
#include "gpu/GpuContext.hpp"
#include "world/MarchingCubes.hpp"

#include <webgpu/webgpu.h>
#include <webgpu/wgpu.h>

#include <algorithm>
#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>

GpuMarchingCubes* g_gpu_mc = nullptr;

namespace {

inline WGPUStringView to_wgpu_str(const char* s) {
    WGPUStringView sv;
    sv.data = s;
    sv.length = s ? WGPU_STRLEN : 0;
    return sv;
}

struct alignas(16) GpuMcParams {
    int32_t size_x;
    int32_t size_y;
    int32_t size_z;
    int32_t start_y;
    int32_t end_y;
    int32_t lod;
    uint32_t pass_mode;
    uint32_t default_block;
    uint32_t atlas_cols;
    uint32_t atlas_rows;
    uint32_t max_vertices;
    float iso_surface;
};
static_assert(sizeof(GpuMcParams) == 48, "GpuMcParams must be 48 bytes");

struct alignas(16) GpuBlockMeta {
    int32_t tex_x;
    int32_t tex_y;
    uint32_t flags;
    uint32_t _pad;
};
static_assert(sizeof(GpuBlockMeta) == 16, "GpuBlockMeta must be 16 bytes");

struct alignas(16) GpuMcVertex {
    float pos[3];
    float _pad0;
    float ao_light[3];
    uint32_t color_rgba;
    float uv1[2];
    float uv2[2];
};
static_assert(sizeof(GpuMcVertex) == 48, "GpuMcVertex must be 48 bytes");
static_assert(sizeof(Config::VoxelData) == 8, "VoxelData must be 8 bytes");
static_assert(sizeof(Color) == 4, "Color must be 4 bytes");

constexpr size_t MAX_VOXELS_BYTES = 17ULL * 128ULL * 17ULL * sizeof(Config::VoxelData);
constexpr size_t MAX_LIGHT_BYTES  = 17ULL * 128ULL * 17ULL; // 36,992 bytes (multiple of 4)
constexpr size_t TINT_CACHE_BYTES = 17ULL * 17ULL * 2ULL * sizeof(uint32_t); // 578 * 4

struct MapState {
    bool done = false;
    WGPUMapAsyncStatus status = WGPUMapAsyncStatus_Error;
};

void on_map_done(WGPUMapAsyncStatus status, WGPUStringView /*msg*/, void* u1, void* /*u2*/) {
    auto* st = static_cast<MapState*>(u1);
    st->status = status;
    st->done = true;
}

bool map_and_wait(GpuContext* ctx, WGPUBuffer buf, size_t bytes) {
    MapState st;
    WGPUBufferMapCallbackInfo cb = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
    cb.mode = WGPUCallbackMode_AllowProcessEvents;
    cb.callback = on_map_done;
    cb.userdata1 = &st;
    wgpuBufferMapAsync(buf, WGPUMapMode_Read, 0, bytes, cb);
    while (!st.done) {
        wgpuDevicePoll(ctx->device(), WGPU_TRUE, nullptr);
        wgpuInstanceProcessEvents(ctx->instance());
    }
    return st.status == WGPUMapAsyncStatus_Success;
}

} // namespace

GpuMarchingCubes::~GpuMarchingCubes() {
    shutdown();
}

bool GpuMarchingCubes::init(GpuContext& ctx, const std::string& shader_path) {
    shutdown();
    if (!ctx.is_ready()) return false;
    ctx_ = &ctx;

    std::ifstream ifs(shader_path);
    if (!ifs.is_open()) {
        std::cerr << "[GPU MC] Cannot open shader: " << shader_path << std::endl;
        return false;
    }
    std::ostringstream ss;
    ss << ifs.rdbuf();
    std::string wgsl_src_str = ss.str();

    WGPUDevice dev = ctx_->device();
    WGPUQueue q = ctx_->queue();

    WGPUShaderSourceWGSL wgsl_src = WGPU_SHADER_SOURCE_WGSL_INIT;
    wgsl_src.code = to_wgpu_str(wgsl_src_str.c_str());

    WGPUShaderModuleDescriptor sm_desc = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
    sm_desc.nextInChain = &wgsl_src.chain;
    sm_desc.label = to_wgpu_str("compute_marching_cubes.wgsl");
    shader_ = wgpuDeviceCreateShaderModule(dev, &sm_desc);
    if (!shader_) {
        std::cerr << "[GPU MC] Failed to compile compute_marching_cubes.wgsl" << std::endl;
        shutdown();
        return false;
    }

    WGPUBindGroupLayoutEntry entries[9];
    for (int i = 0; i < 9; ++i) {
        entries[i] = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
        entries[i].binding = static_cast<uint32_t>(i);
        entries[i].visibility = WGPUShaderStage_Compute;
    }
    entries[0].buffer.type = WGPUBufferBindingType_Uniform;
    entries[1].buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
    entries[2].buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
    entries[3].buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
    entries[4].buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
    entries[5].buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
    entries[6].buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
    entries[7].buffer.type = WGPUBufferBindingType_Storage;
    entries[8].buffer.type = WGPUBufferBindingType_Storage;

    WGPUBindGroupLayoutDescriptor bgl_desc = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    bgl_desc.label = to_wgpu_str("GPU MC BGL");
    bgl_desc.entryCount = 9;
    bgl_desc.entries = entries;
    bgl_ = wgpuDeviceCreateBindGroupLayout(dev, &bgl_desc);

    WGPUPipelineLayoutDescriptor pl_desc = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    pl_desc.label = to_wgpu_str("GPU MC PL");
    pl_desc.bindGroupLayoutCount = 1;
    pl_desc.bindGroupLayouts = &bgl_;
    pl_ = wgpuDeviceCreatePipelineLayout(dev, &pl_desc);

    WGPUComputePipelineDescriptor cp_desc = WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
    cp_desc.label = to_wgpu_str("GPU MC Pipeline");
    cp_desc.layout = pl_;
    cp_desc.compute.module = shader_;
    cp_desc.compute.entryPoint = to_wgpu_str("cs_main");
    pipeline_ = wgpuDeviceCreateComputePipeline(dev, &cp_desc);
    if (!pipeline_) {
        std::cerr << "[GPU MC] Failed to create compute pipeline" << std::endl;
        shutdown();
        return false;
    }

    auto make_buf = [&](const char* label, uint64_t size, WGPUBufferUsage usage) -> WGPUBuffer {
        WGPUBufferDescriptor bd = WGPU_BUFFER_DESCRIPTOR_INIT;
        bd.label = to_wgpu_str(label);
        bd.size = size;
        bd.usage = usage;
        return wgpuDeviceCreateBuffer(dev, &bd);
    };

    params_buf_           = make_buf("MC Params", sizeof(GpuMcParams), WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst);
    voxels_buf_           = make_buf("MC Voxels", MAX_VOXELS_BYTES, WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst);
    light_buf_            = make_buf("MC Light", MAX_LIGHT_BYTES, WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst);
    edge_table_buf_       = make_buf("MC EdgeTable", 256ULL * sizeof(int32_t), WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst);
    tri_table_buf_        = make_buf("MC TriTable", 4096ULL * sizeof(int32_t), WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst);
    block_meta_buf_       = make_buf("MC BlockMeta", 256ULL * sizeof(GpuBlockMeta), WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst);
    tint_buf_             = make_buf("MC TintCache", TINT_CACHE_BYTES, WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst);
    out_vertices_buf_     = make_buf("MC OutVertices", static_cast<uint64_t>(MAX_GPU_VERTICES) * sizeof(GpuMcVertex), WGPUBufferUsage_Storage | WGPUBufferUsage_CopySrc);
    counter_buf_          = make_buf("MC Counter", 4ULL, WGPUBufferUsage_Storage | WGPUBufferUsage_CopySrc | WGPUBufferUsage_CopyDst);
    counter_readback_buf_ = make_buf("MC CounterReadback", 4ULL, WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst);
    vertex_readback_buf_  = make_buf("MC VertexReadback", static_cast<uint64_t>(MAX_GPU_VERTICES) * sizeof(GpuMcVertex), WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst);

    wgpuQueueWriteBuffer(q, edge_table_buf_, 0, mc::get_edge_table(), 256ULL * sizeof(int32_t));
    wgpuQueueWriteBuffer(q, tri_table_buf_, 0, mc::get_triangle_table_flat(), 4096ULL * sizeof(int32_t));
    refresh_block_meta();

    WGPUBindGroupEntry bg_entries[9];
    WGPUBuffer bufs[9] = {
        params_buf_, voxels_buf_, light_buf_, edge_table_buf_, tri_table_buf_,
        block_meta_buf_, tint_buf_, out_vertices_buf_, counter_buf_
    };
    uint64_t sizes[9] = {
        sizeof(GpuMcParams), MAX_VOXELS_BYTES, MAX_LIGHT_BYTES,
        256ULL * sizeof(int32_t), 4096ULL * sizeof(int32_t),
        256ULL * sizeof(GpuBlockMeta), TINT_CACHE_BYTES,
        static_cast<uint64_t>(MAX_GPU_VERTICES) * sizeof(GpuMcVertex), 4ULL
    };
    for (int i = 0; i < 9; ++i) {
        bg_entries[i] = WGPU_BIND_GROUP_ENTRY_INIT;
        bg_entries[i].binding = static_cast<uint32_t>(i);
        bg_entries[i].buffer = bufs[i];
        bg_entries[i].offset = 0;
        bg_entries[i].size = sizes[i];
    }

    WGPUBindGroupDescriptor bg_desc = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
    bg_desc.label = to_wgpu_str("GPU MC BG");
    bg_desc.layout = bgl_;
    bg_desc.entryCount = 9;
    bg_desc.entries = bg_entries;
    bg_ = wgpuDeviceCreateBindGroup(dev, &bg_desc);

    enabled_ = (bg_ != nullptr);
    if (enabled_) {
        std::cout << "[GPU MC] Compute Marching Cubes initialized on "
                  << ctx_->summary().name << " (" << ctx_->summary().backend_name << ")" << std::endl;
    }
    return enabled_;
}

void GpuMarchingCubes::refresh_block_meta() {
    if (!ctx_ || !ctx_->is_ready() || !block_meta_buf_) return;

    GpuBlockMeta meta[256];
    int32_t fallback_tex_x = 0;
    int32_t fallback_tex_y = 0;
    auto grass_it = Config::BLOCKS.find(Config::GRASS);
    if (grass_it != Config::BLOCKS.end()) {
        fallback_tex_x = grass_it->second.tex_x;
        fallback_tex_y = grass_it->second.tex_y;
    }
    for (int id = 0; id < 256; ++id) {
        meta[id] = { fallback_tex_x, fallback_tex_y, 0u, 0u };
    }
    meta[Config::LEAVES].flags |= 2u | 8u;
    meta[Config::GRASS].flags |= 8u;

    for (const auto& [id, bt] : Config::BLOCKS) {
        uint32_t f = 16u; // exists
        if (bt.is_waving) f |= 4u;
        if (bt.is_foliage || bt.is_grass || id == Config::GRASS || id == Config::LEAVES) f |= 8u;
        if (!Config::is_fluid_block(id) && bt.shape == Config::SHAPE_TERRAIN) {
            f |= 1u;
            if (bt.transparent || bt.is_foliage) f |= 2u;
        }
        if (id == Config::LEAVES) f |= 2u;
        meta[id].tex_x = bt.tex_x;
        meta[id].tex_y = bt.tex_y;
        meta[id].flags = f;
    }
    meta[Config::WATER].flags &= ~(1u | 2u);
    meta[Config::LAVA].flags &= ~(1u | 2u);

    wgpuQueueWriteBuffer(ctx_->queue(), block_meta_buf_, 0, meta, sizeof(meta));
}

void GpuMarchingCubes::shutdown() {
    std::lock_guard<std::mutex> lock(dispatch_mutex_);
    enabled_ = false;
    auto rel_buf = [](WGPUBuffer& b) {
        if (b) { wgpuBufferRelease(b); b = nullptr; }
    };
    rel_buf(vertex_readback_buf_);
    rel_buf(counter_readback_buf_);
    rel_buf(counter_buf_);
    rel_buf(out_vertices_buf_);
    rel_buf(tint_buf_);
    rel_buf(block_meta_buf_);
    rel_buf(tri_table_buf_);
    rel_buf(edge_table_buf_);
    rel_buf(light_buf_);
    rel_buf(voxels_buf_);
    rel_buf(params_buf_);

    if (bg_)       { wgpuBindGroupRelease(bg_); bg_ = nullptr; }
    if (pipeline_) { wgpuComputePipelineRelease(pipeline_); pipeline_ = nullptr; }
    if (pl_)       { wgpuPipelineLayoutRelease(pl_); pl_ = nullptr; }
    if (bgl_)      { wgpuBindGroupLayoutRelease(bgl_); bgl_ = nullptr; }
    if (shader_)   { wgpuShaderModuleRelease(shader_); shader_ = nullptr; }
    ctx_ = nullptr;
}

bool GpuMarchingCubes::dispatch_pass(
    int size_x, int size_y, int size_z,
    int start_y, int end_y, int lod,
    uint32_t pass_mode, uint8_t default_block, float iso,
    std::vector<Vector3>& out_v,
    std::vector<Vector3>& out_n,
    std::vector<Vector2>& out_uv1,
    std::vector<Vector2>& out_uv2,
    std::vector<Color>& out_col)
{
    if (start_y >= end_y) return true;

    GpuMcParams params{};
    params.size_x = size_x;
    params.size_y = size_y;
    params.size_z = size_z;
    params.start_y = start_y;
    params.end_y = end_y;
    params.lod = lod;
    params.pass_mode = pass_mode;
    params.default_block = default_block;
    params.atlas_cols = static_cast<uint32_t>(std::max(1, Config::TILES_ATLAS_COLS));
    params.atlas_rows = static_cast<uint32_t>(std::max(1, Config::TILES_ATLAS_ROWS));
    params.max_vertices = MAX_GPU_VERTICES;
    params.iso_surface = iso;

    uint32_t zero_cnt = 0;
    wgpuQueueWriteBuffer(ctx_->queue(), params_buf_, 0, &params, sizeof(params));
    wgpuQueueWriteBuffer(ctx_->queue(), counter_buf_, 0, &zero_cnt, sizeof(zero_cnt));

    uint32_t cells_x = static_cast<uint32_t>((size_x - lod + lod - 1) / lod);
    uint32_t cells_y = static_cast<uint32_t>((end_y - start_y + lod - 1) / lod);
    uint32_t cells_z = static_cast<uint32_t>((size_z - lod + lod - 1) / lod);
    uint32_t wg_x = (cells_x + 3u) / 4u;
    uint32_t wg_y = (cells_y + 3u) / 4u;
    uint32_t wg_z = (cells_z + 3u) / 4u;

    WGPUCommandEncoderDescriptor enc_desc = WGPU_COMMAND_ENCODER_DESCRIPTOR_INIT;
    WGPUCommandEncoder enc = wgpuDeviceCreateCommandEncoder(ctx_->device(), &enc_desc);
    WGPUComputePassDescriptor cp_desc = WGPU_COMPUTE_PASS_DESCRIPTOR_INIT;
    WGPUComputePassEncoder cpass = wgpuCommandEncoderBeginComputePass(enc, &cp_desc);
    wgpuComputePassEncoderSetPipeline(cpass, pipeline_);
    wgpuComputePassEncoderSetBindGroup(cpass, 0, bg_, 0, nullptr);
    wgpuComputePassEncoderDispatchWorkgroups(cpass, wg_x, wg_y, wg_z);
    wgpuComputePassEncoderEnd(cpass);
    wgpuComputePassEncoderRelease(cpass);

    constexpr uint32_t FAST_READBACK_VERTS = 24576;
    wgpuCommandEncoderCopyBufferToBuffer(enc, counter_buf_, 0, counter_readback_buf_, 0, 4);
    wgpuCommandEncoderCopyBufferToBuffer(
        enc, out_vertices_buf_, 0, vertex_readback_buf_, 0,
        static_cast<uint64_t>(FAST_READBACK_VERTS) * sizeof(GpuMcVertex));
    WGPUCommandBufferDescriptor cb_desc = WGPU_COMMAND_BUFFER_DESCRIPTOR_INIT;
    WGPUCommandBuffer cmd = wgpuCommandEncoderFinish(enc, &cb_desc);
    wgpuCommandEncoderRelease(enc);
    wgpuQueueSubmit(ctx_->queue(), 1, &cmd);
    wgpuCommandBufferRelease(cmd);

    if (!map_and_wait(ctx_, counter_readback_buf_, 4)) {
        return false;
    }
    const auto* cnt_ptr = static_cast<const uint32_t*>(wgpuBufferGetConstMappedRange(counter_readback_buf_, 0, 4));
    uint32_t vert_count = cnt_ptr ? *cnt_ptr : 0;
    wgpuBufferUnmap(counter_readback_buf_);

    if (vert_count == 0) return true;
    if (vert_count > MAX_GPU_VERTICES) {
        return false;
    }

    size_t copy_bytes = static_cast<size_t>(vert_count) * sizeof(GpuMcVertex);
    if (vert_count > FAST_READBACK_VERTS) {
        WGPUCommandEncoder enc2 = wgpuDeviceCreateCommandEncoder(ctx_->device(), &enc_desc);
        wgpuCommandEncoderCopyBufferToBuffer(enc2, out_vertices_buf_, 0, vertex_readback_buf_, 0, copy_bytes);
        WGPUCommandBuffer cmd2 = wgpuCommandEncoderFinish(enc2, &cb_desc);
        wgpuCommandEncoderRelease(enc2);
        wgpuQueueSubmit(ctx_->queue(), 1, &cmd2);
        wgpuCommandBufferRelease(cmd2);
    }

    if (!map_and_wait(ctx_, vertex_readback_buf_, copy_bytes)) {
        return false;
    }
    const auto* v_ptr = static_cast<const GpuMcVertex*>(wgpuBufferGetConstMappedRange(vertex_readback_buf_, 0, copy_bytes));
    if (!v_ptr) {
        wgpuBufferUnmap(vertex_readback_buf_);
        return false;
    }

    out_v.reserve(out_v.size() + vert_count);
    out_n.reserve(out_n.size() + vert_count);
    out_uv1.reserve(out_uv1.size() + vert_count);
    out_uv2.reserve(out_uv2.size() + vert_count);
    out_col.reserve(out_col.size() + vert_count);

    for (uint32_t i = 0; i < vert_count; ++i) {
        const GpuMcVertex& gv = v_ptr[i];
        out_v.push_back({ gv.pos[0], gv.pos[1], gv.pos[2] });
        out_n.push_back({ gv.ao_light[0], gv.ao_light[1], gv.ao_light[2] });
        out_uv1.push_back({ gv.uv1[0], gv.uv1[1] });
        out_uv2.push_back({ gv.uv2[0], gv.uv2[1] });
        uint32_t c = gv.color_rgba;
        out_col.push_back({
            static_cast<unsigned char>(c & 0xFFu),
            static_cast<unsigned char>((c >> 8u) & 0xFFu),
            static_cast<unsigned char>((c >> 16u) & 0xFFu),
            static_cast<unsigned char>((c >> 24u) & 0xFFu)
        });
    }

    wgpuBufferUnmap(vertex_readback_buf_);
    return true;
}

bool GpuMarchingCubes::generate(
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
    int min_y, int max_y, bool force_blocking)
{
    if (!enabled_ || !ctx_ || !voxels || !light_grid || !grass_tint_cache || !foliage_tint_cache) {
        return false;
    }

    std::unique_lock<std::mutex> lock(dispatch_mutex_, std::defer_lock);
    if (force_blocking) {
        lock.lock();
    } else {
        if (!lock.try_lock()) {
            return false; // GPU busy -> worker immediately runs verified 1:1 CPU mc::generate in parallel
        }
        auto now = std::chrono::steady_clock::now();
        if (last_dispatch_end_.time_since_epoch().count() != 0 &&
            std::chrono::duration_cast<std::chrono::microseconds>(now - last_dispatch_end_).count() < 1500) {
            return false; // Give OpenGL render queue breathing room on WDDM; CPU handles this chunk in parallel
        }
    }
    if (!enabled_) return false;

    size_t vox_count = static_cast<size_t>(size_x) * size_y * size_z;
    size_t vox_bytes = vox_count * sizeof(Config::VoxelData);
    size_t col_count = static_cast<size_t>(size_x) * size_z;
    if (vox_bytes > MAX_VOXELS_BYTES || vox_count > MAX_LIGHT_BYTES || col_count * 2 * sizeof(uint32_t) > TINT_CACHE_BYTES) {
        return false;
    }

    // Check trans blocks presence (matches CPU pre-check)
    bool is_trans_lut[256] = { false };
    is_trans_lut[Config::LEAVES] = true;
    for (const auto& [id, bt] : Config::BLOCKS) {
        if (id != Config::WATER && bt.shape == Config::SHAPE_TERRAIN && (bt.transparent || bt.is_foliage)) {
            is_trans_lut[id] = true;
        }
    }
    is_trans_lut[Config::WATER] = false;

    bool has_trans_blocks = false;
    int slice = size_x * size_z;
    int start_y_chk = std::max(0, min_y);
    int end_y_chk = (max_y > 0) ? std::min(size_y, max_y + lod) : size_y;
    for (int y = start_y_chk; y < end_y_chk && !has_trans_blocks; ++y) {
        for (int z = 0; z < size_z && !has_trans_blocks; ++z) {
            for (int x = 0; x < size_x && !has_trans_blocks; ++x) {
                int idx = y * slice + z * size_x + x;
                if (voxels[idx].density >= isovalue && is_trans_lut[voxels[idx].block]) {
                    has_trans_blocks = true;
                }
            }
        }
    }

    int start_y = std::max(0, min_y);
    int end_y = (max_y > 0) ? std::min(size_y - lod, max_y) : (size_y - lod);
    if (start_y >= end_y) return true;

    WGPUQueue q = ctx_->queue();
    wgpuQueueWriteBuffer(q, voxels_buf_, 0, voxels, vox_bytes);
    size_t light_bytes_aligned = (vox_count + 3u) & ~size_t(3u);
    wgpuQueueWriteBuffer(q, light_buf_, 0, light_grid, light_bytes_aligned);

    std::vector<Color> packed_tints(col_count * 2);
    std::memcpy(packed_tints.data(), grass_tint_cache, col_count * sizeof(Color));
    std::memcpy(packed_tints.data() + col_count, foliage_tint_cache, col_count * sizeof(Color));
    wgpuQueueWriteBuffer(q, tint_buf_, 0, packed_tints.data(), packed_tints.size() * sizeof(Color));

    size_t base_v = vertices.size();
    size_t base_tv = t_vertices.size();

    if (!dispatch_pass(size_x, size_y, size_z, start_y, end_y, lod, 0u, default_block, isovalue,
                       vertices, normals, uvs, uvs2, colors)) {
        vertices.resize(base_v); normals.resize(base_v); uvs.resize(base_v); uvs2.resize(base_v); colors.resize(base_v);
        return false;
    }

    if (has_trans_blocks) {
        if (!dispatch_pass(size_x, size_y, size_z, start_y, end_y, lod, 1u, default_block, isovalue,
                           t_vertices, t_normals, t_uvs, t_uvs2, t_colors)) {
            vertices.resize(base_v); normals.resize(base_v); uvs.resize(base_v); uvs2.resize(base_v); colors.resize(base_v);
            t_vertices.resize(base_tv); t_normals.resize(base_tv); t_uvs.resize(base_tv); t_uvs2.resize(base_tv); t_colors.resize(base_tv);
            return false;
        }
    }

    last_dispatch_end_ = std::chrono::steady_clock::now();
    return true;
}
