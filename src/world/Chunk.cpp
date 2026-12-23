#include "world/Chunk.hpp"
#include "generation/Noise.hpp"
#include "world/MarchingCubes.hpp"
#include "generation/Biome.hpp"
#include "generation/Caves.hpp"
#include "generation/StructureSystem.hpp"
#include "world/VoxelLighting.hpp"
#include "gpu/GpuMarchingCubes.hpp"
#include <rlgl.h>
#include <raymath.h>
#include <cmath>
#include <algorithm>
#include <iostream>
#include <cstring>
#include "core/sqlite3.h"
#include "world/World.hpp"
#include "data/DatabaseIO.hpp"
#include "data/ChunkCodec.hpp"

using namespace Config;

namespace {

constexpr int GL_TYPE_BYTE   = 0x1400;
constexpr int GL_TYPE_UBYTE  = 0x1401;
constexpr int GL_TYPE_USHORT = 0x1403;
constexpr int GL_TYPE_FLOAT  = 0x1406;

void free_raycast_mesh(Mesh& m) {
    if (m.vertices) { MemFree(m.vertices); m.vertices = nullptr; }
    if (m.normals) { MemFree(m.normals); m.normals = nullptr; }
    if (m.texcoords) { MemFree(m.texcoords); m.texcoords = nullptr; }
    if (m.texcoords2) { MemFree(m.texcoords2); m.texcoords2 = nullptr; }
    if (m.colors) { MemFree(m.colors); m.colors = nullptr; }
    if (m.indices) { MemFree(m.indices); m.indices = nullptr; }
    m = { 0 };
}

void enqueue_gpu_buf_delete(GpuChunkBuf& b, std::mutex& q_mutex, std::vector<GpuChunkBuf>& q) {
    if (b.vao || b.vbo || b.ebo) {
        Chunk::total_gpu_mesh_bytes.fetch_sub(b.byte_size, std::memory_order_relaxed);
        std::lock_guard<std::mutex> lock(q_mutex);
        q.push_back(b);
    }
    b = GpuChunkBuf{};
}

uint16_t quantize_u16(float val) {
    float c = std::clamp(val, 0.0f, 1.0f);
    return static_cast<uint16_t>(c * 65535.0f + 0.5f);
}

uint8_t quantize_u8(float val) {
    float c = std::clamp(val, 0.0f, 1.0f);
    return static_cast<uint8_t>(c * 255.0f + 0.5f);
}

int8_t quantize_i8(float val) {
    float c = std::clamp(val, -1.0f, 1.0f);
    return static_cast<int8_t>(std::lround(c * 127.0f));
}

PackedTerrainVertex make_terrain_vert(Vector3 p, Vector3 n, Vector2 uv1, Vector2 uv2, Color c) {
    uint8_t flags = 0;
    if (uv1.y > 55.0f) { flags |= 64u; uv1.y -= 60.0f; }
    if (uv1.x > 25.0f) { flags |= 16u; uv1.x -= 30.0f; }
    if (uv1.y > 25.0f) { flags |= 32u; uv1.y -= 30.0f; }
    if (uv1.x > 5.0f) { flags |= 1u; uv1.x -= 10.0f; }
    if (uv2.x > 5.0f) { flags |= 2u; uv2.x -= 10.0f; }
    if (uv1.y > 5.0f) { flags |= 4u; uv1.y -= 10.0f; }
    if (uv2.y > 5.0f) { flags |= 8u; uv2.y -= 10.0f; }
    return PackedTerrainVertex{
        p.x, p.y, p.z,
        quantize_u16(uv1.x), quantize_u16(uv1.y),
        quantize_u8(n.x), quantize_u8(n.y), quantize_u8(n.z), flags,
        c.r, c.g, c.b, c.a,
        quantize_u16(uv2.x), quantize_u16(uv2.y)
    };
}

void clamp_tri_uv_axis(float& a, float& b, float& c, float dim) {
    float t0 = a * dim;
    float t1 = b * dim;
    float t2 = c * dim;
    float lo = std::min(t0, std::min(t1, t2));
    float hi = std::max(t0, std::max(t1, t2));
    if (hi - lo > 1e-4f) {
        float cell = std::clamp(std::floor(0.5f * (lo + hi)), 0.0f, dim - 1.0f);
        float u_min = (cell + 0.005f) / dim;
        float u_max = (cell + 0.995f) / dim;
        a = std::clamp(a, u_min, u_max);
        b = std::clamp(b, u_min, u_max);
        c = std::clamp(c, u_min, u_max);
    }
}

void append_packed_terrain_tris(
    std::vector<PackedTerrainVertex>& dst,
    const std::vector<Vector3>& pos,
    const std::vector<Vector3>& nrm,
    const std::vector<Vector2>& uv1_src,
    const std::vector<Vector2>& uv2_src,
    const std::vector<Color>& col)
{
    const float cols = static_cast<float>(Config::TILES_ATLAS_COLS);
    const float rows = static_cast<float>(Config::TILES_ATLAS_ROWS);
    size_t n = pos.size();
    size_t tri_end = (n / 3) * 3;

    for (size_t i = 0; i < tri_end; i += 3) {
        Vector2 u1[3] = { uv1_src[i], uv1_src[i + 1], uv1_src[i + 2] };
        Vector2 u2[3] = { uv2_src[i], uv2_src[i + 1], uv2_src[i + 2] };
        uint8_t flags[3] = { 0, 0, 0 };
        for (int k = 0; k < 3; ++k) {
            if (u1[k].y > 55.0f) { flags[k] |= 64u; u1[k].y -= 60.0f; }
            if (u1[k].x > 25.0f) { flags[k] |= 16u; u1[k].x -= 30.0f; }
            if (u1[k].y > 25.0f) { flags[k] |= 32u; u1[k].y -= 30.0f; }
            if (u1[k].x > 5.0f) { flags[k] |= 1u; u1[k].x -= 10.0f; }
            if (u2[k].x > 5.0f) { flags[k] |= 2u; u2[k].x -= 10.0f; }
            if (u1[k].y > 5.0f) { flags[k] |= 4u; u1[k].y -= 10.0f; }
            if (u2[k].y > 5.0f) { flags[k] |= 8u; u2[k].y -= 10.0f; }
        }

        clamp_tri_uv_axis(u1[0].x, u1[1].x, u1[2].x, cols);
        clamp_tri_uv_axis(u1[0].y, u1[1].y, u1[2].y, rows);
        clamp_tri_uv_axis(u2[0].x, u2[1].x, u2[2].x, cols);
        clamp_tri_uv_axis(u2[0].y, u2[1].y, u2[2].y, rows);

        for (int k = 0; k < 3; ++k) {
            const Vector3& p = pos[i + k];
            const Vector3& nv = nrm[i + k];
            const Color& c = col[i + k];
            dst.push_back(PackedTerrainVertex{
                p.x, p.y, p.z,
                quantize_u16(u1[k].x), quantize_u16(u1[k].y),
                quantize_u8(nv.x), quantize_u8(nv.y), quantize_u8(nv.z), flags[k],
                c.r, c.g, c.b, c.a,
                quantize_u16(u2[k].x), quantize_u16(u2[k].y)
            });
        }
    }

    for (size_t i = tri_end; i < n; ++i) {
        dst.push_back(make_terrain_vert(pos[i], nrm[i], uv1_src[i], uv2_src[i], col[i]));
    }
}

PackedWaterVertex make_water_vert(Vector3 p, Vector3 n, Vector2 uv, Vector4 light_depth, Color c, uint8_t is_lava = 0) {
    return PackedWaterVertex{
        p.x, p.y, p.z,
        quantize_u16(uv.x), quantize_u16(uv.y),
        quantize_i8(n.x), quantize_i8(n.y), quantize_i8(n.z), is_lava ? static_cast<int8_t>(127) : static_cast<int8_t>(0),
        c.r, c.g, c.b, c.a,
        quantize_u8(light_depth.x), quantize_u8(light_depth.y), quantize_u8(light_depth.z), quantize_u8(light_depth.w)
    };
}

inline uint64_t fnv1a_bytes(const void* data, size_t len) {
    const auto* p = static_cast<const uint8_t*>(data);
    uint64_t h = 14695981039346656037ULL;
    for (size_t i = 0; i < len; ++i) {
        h ^= p[i];
        h *= 1099511628211ULL;
    }
    h ^= (h >> 30);
    h *= 0xbf58476d1ce4e5b9ULL;
    h ^= (h >> 27);
    return h;
}

template <typename VertT>
void dedup_into_staged(const std::vector<VertT>& raw, StagedGpuMesh<VertT>& out, float y_pad) {
    out.verts.clear();
    out.indices.clear();
    if (raw.empty()) {
        out.min_y = 0.0f;
        out.max_y = 0.0f;
        return;
    }

    float min_y = raw[0].py;
    float max_y = raw[0].py;
    for (size_t i = 1; i < raw.size(); ++i) {
        if (raw[i].py < min_y) min_y = raw[i].py;
        if (raw[i].py > max_y) max_y = raw[i].py;
    }
    out.min_y = std::max(0.0f, min_y - y_pad);
    out.max_y = std::min(static_cast<float>(Config::GRID_Y), max_y + y_pad);

    size_t cap = 64;
    size_t target = raw.size() * 2;
    while (cap < target) cap <<= 1;
    std::vector<int32_t> table(cap, -1);
    size_t mask = cap - 1;

    out.verts.reserve(raw.size() / 2 + 16);
    out.indices.reserve(raw.size());

    bool overflowed = false;
    for (size_t i = 0; i < raw.size(); ++i) {
        const VertT& v = raw[i];
        uint64_t h = fnv1a_bytes(&v, sizeof(VertT));
        size_t pos = static_cast<size_t>(h) & mask;
        int32_t found = -1;
        while (table[pos] != -1) {
            int32_t idx = table[pos];
            if (std::memcmp(&out.verts[static_cast<size_t>(idx)], &v, sizeof(VertT)) == 0) {
                found = idx;
                break;
            }
            pos = (pos + 1) & mask;
        }
        if (found == -1) {
            if (out.verts.size() >= 65535) {
                overflowed = true;
                break;
            }
            found = static_cast<int32_t>(out.verts.size());
            out.verts.push_back(v);
            table[pos] = found;
        }
        out.indices.push_back(static_cast<uint16_t>(found));
    }

    if (overflowed) {
        out.verts = raw;
        std::vector<uint16_t>().swap(out.indices);
    }
}

void pack_raycast_mesh(const std::vector<Vector3>& src, Mesh& dst) {
    free_raycast_mesh(dst);
    if (src.empty()) return;

    size_t cap = 64;
    size_t target = src.size() * 2;
    while (cap < target) cap <<= 1;
    std::vector<int32_t> table(cap, -1);
    size_t mask = cap - 1;

    std::vector<Vector3> unique_verts;
    unique_verts.reserve(src.size() / 2 + 8);
    std::vector<uint16_t> indices;
    indices.reserve(src.size());

    bool overflowed = false;
    for (size_t i = 0; i < src.size(); ++i) {
        const Vector3& v = src[i];
        uint64_t h = fnv1a_bytes(&v, sizeof(Vector3));
        size_t pos = static_cast<size_t>(h) & mask;
        int32_t found = -1;
        while (table[pos] != -1) {
            int32_t idx = table[pos];
            if (std::memcmp(&unique_verts[static_cast<size_t>(idx)], &v, sizeof(Vector3)) == 0) {
                found = idx;
                break;
            }
            pos = (pos + 1) & mask;
        }
        if (found == -1) {
            if (unique_verts.size() >= 65535) {
                overflowed = true;
                break;
            }
            found = static_cast<int32_t>(unique_verts.size());
            unique_verts.push_back(v);
            table[pos] = found;
        }
        indices.push_back(static_cast<uint16_t>(found));
    }

    if (!overflowed) {
        dst.vertexCount = static_cast<int>(unique_verts.size());
        dst.triangleCount = static_cast<int>(src.size() / 3);
        dst.vertices = static_cast<float*>(MemAlloc(unique_verts.size() * 3 * sizeof(float)));
        std::memcpy(dst.vertices, unique_verts.data(), unique_verts.size() * sizeof(Vector3));
        dst.indices = static_cast<unsigned short*>(MemAlloc(indices.size() * sizeof(unsigned short)));
        std::memcpy(dst.indices, indices.data(), indices.size() * sizeof(unsigned short));
    } else {
        dst.vertexCount = static_cast<int>(src.size());
        dst.triangleCount = static_cast<int>(src.size() / 3);
        dst.vertices = static_cast<float*>(MemAlloc(src.size() * 3 * sizeof(float)));
        std::memcpy(dst.vertices, src.data(), src.size() * sizeof(Vector3));
    }
}

} // namespace

Chunk::Chunk(int x, int z) : cx(x), cz(z) {
    int total_blocks = (CHUNK_SIZE + 1) * GRID_Y * (CHUNK_SIZE + 1);
    voxels.resize(total_blocks);
    for (auto& g : subchunk_vis_graph) {
        g.store(0xFFFFu, std::memory_order_relaxed);
    }
}

Chunk::~Chunk() {
    cancelled.store(true, std::memory_order_relaxed);
    if (gen_future.valid()) gen_future.wait();
    voxels.clear();
    for (int s = 0; s < Config::NUM_SUBCHUNKS; ++s) {
        free_raycast_mesh(subchunks[s].solid_mesh);
        free_raycast_mesh(subchunks[s].build_mesh);
        free_raycast_mesh(subchunks[s].trans_mesh);
        free_raycast_mesh(subchunks[s].next_solid_mesh);
        free_raycast_mesh(subchunks[s].next_build_mesh);
        free_raycast_mesh(subchunks[s].next_trans_mesh);
    }
    enqueue_gpu_buf_delete(gpu_solid, gl_queue_mutex, gl_delete_queue);
    enqueue_gpu_buf_delete(gpu_plants, gl_queue_mutex, gl_delete_queue);
    enqueue_gpu_buf_delete(gpu_trans, gl_queue_mutex, gl_delete_queue);
    enqueue_gpu_buf_delete(gpu_water, gl_queue_mutex, gl_delete_queue);
}

void Chunk::flush_gl_delete_queue(int max_meshes) {
    std::vector<GpuChunkBuf> pending;
    {
        std::lock_guard<std::mutex> lock(gl_queue_mutex);
        if (gl_delete_queue.empty()) return;
        if (max_meshes <= 0 || static_cast<int>(gl_delete_queue.size()) <= max_meshes) {
            pending.swap(gl_delete_queue);
        } else {
            size_t keep = gl_delete_queue.size() - static_cast<size_t>(max_meshes);
            pending.assign(gl_delete_queue.begin() + keep, gl_delete_queue.end());
            gl_delete_queue.resize(keep);
        }
    }
    for (GpuChunkBuf& b : pending) {
        if (b.vao) rlUnloadVertexArray(b.vao);
        if (b.vbo) rlUnloadVertexBuffer(b.vbo);
        if (b.ebo) rlUnloadVertexBuffer(b.ebo);
    }
}

void Chunk::start_generation() {
    generating = true;
    std::shared_ptr<Chunk> holder = shared_from_this();
    gen_future = global_thread_pool.enqueue([holder, this] {
        this->generate_thread();
    });
}


void Chunk::generate_thread() {
    if (cancelled.load(std::memory_order_relaxed)) {
        generating = false;
        return;
    }
    int total_blocks = (CHUNK_SIZE + 1) * GRID_Y * (CHUNK_SIZE + 1);
    bool loaded = DatabaseIO::get().load_chunk_voxels(cx, cz, voxels.data(), total_blocks);

    if (!loaded) {
        int seed_offset = static_cast<int>(static_cast<uint32_t>(Config::WORLD_SEED) * 1000U);
        
        constexpr int TREE_PAD = 5;
        constexpr int EXT_PAD = TREE_PAD + 1;
        constexpr int EXT_W = CHUNK_SIZE + 1 + 2 * EXT_PAD;
        auto ext_idx = [&](int lx, int lz) -> int {
            return (lz + EXT_PAD) * EXT_W + (lx + EXT_PAD);
        };

        std::vector<int> top_solid_y( (CHUNK_SIZE + 1) * (CHUNK_SIZE + 1), 0 );
        std::vector<bool> has_solid( (CHUNK_SIZE + 1) * (CHUNK_SIZE + 1), false );
        std::vector<BiomeConfig> col_biomes( (CHUNK_SIZE + 1) * (CHUNK_SIZE + 1) );
        std::vector<bool> cave_air( (CHUNK_SIZE + 1) * GRID_Y * (CHUNK_SIZE + 1), false );
        std::vector<float> river_cols( (CHUNK_SIZE + 1) * (CHUNK_SIZE + 1), 0.0f );
        std::vector<bool> alpine_cols( (CHUNK_SIZE + 1) * (CHUNK_SIZE + 1), false );

        std::vector<int> ext_top(EXT_W * EXT_W, 0);
        std::vector<bool> ext_has_solid(EXT_W * EXT_W, false);
        std::vector<bool> ext_top_caved(EXT_W * EXT_W, false);
        std::vector<BiomeConfig> ext_biomes(EXT_W * EXT_W);
        std::vector<float> ext_river(EXT_W * EXT_W, 0.0f);
        std::vector<bool> ext_alpine(EXT_W * EXT_W, false);
        std::vector<bool> ext_water_col(EXT_W * EXT_W, false);
        std::vector<bool> ext_shore_col(EXT_W * EXT_W, false);
        std::vector<uint8_t> ext_surf_block(EXT_W * EXT_W, Config::AIR);
        const int ALPINE_LAKE_Y = 70;

        Caves::CaveMap cave_map;
        cave_map.generate(cx, cz, (uint32_t)Config::WORLD_SEED);
        auto struct_placements = StructureSystem::get().query_chunk_placements(cx, cz, Config::WORLD_SEED, EXT_PAD);
        std::array<float, GRID_Y> col_densities{};
        std::array<bool, GRID_Y> col_cave_air{};

        for (int lx = -EXT_PAD; lx <= CHUNK_SIZE + EXT_PAD; ++lx) {
            for (int lz = -EXT_PAD; lz <= CHUNK_SIZE + EXT_PAD; ++lz) {
                const bool in_inner = (lx >= 0 && lx <= CHUNK_SIZE && lz >= 0 && lz <= CHUNK_SIZE);
                const int eidx = ext_idx(lx, lz);
                double wx = cx * CHUNK_SIZE + lx;
                double wz = cz * CHUNK_SIZE + lz;

                TerrainColumnSample col_sample = StructureSystem::sample_terrain_column(wx, wz, seed_offset);
                const BiomeConfig& biome = col_sample.biome;
                ext_biomes[eidx] = biome;
                float base_h = col_sample.base_h;
                float river_w = col_sample.river_w;
                bool is_alpine = col_sample.is_alpine;
                ext_river[eidx] = river_w;
                ext_alpine[eidx] = is_alpine;

                double sx = wx + seed_offset;
                double sz = wz + seed_offset;

                int highest_y = 0;
                bool found_solid = false;

                if (in_inner) {
                    int inner_idx = lz * (CHUNK_SIZE + 1) + lx;
                    col_biomes[inner_idx] = biome;
                    river_cols[inner_idx] = river_w;
                    alpine_cols[inner_idx] = is_alpine;

                    for (int y = 0; y < GRID_Y; ++y) {
                        float n3d = pnoise3(sx * 0.05f, y * 0.05f, sz * 0.05f, 2, 0.4f);
                        float d = (base_h - y) + (n3d * 2.5f);
                        if (y == 0) d = 1.0f;
                        if (y == GRID_Y - 1) d = -1.0f;
                        d = std::max(-1.0f, std::min(1.0f, d));

                        if (d >= ISO_SURFACE) {
                            highest_y = y;
                            found_solid = true;
                        }

                        bool in_cave = false;
                        if (y >= 3 && y <= 72) {
                            in_cave = cave_map.is_cave_at((float)wx, (float)y, (float)wz, base_h, seed_offset);
                        }

                        float bedrock_noise = pnoise3(sx * 0.3f, y * 0.3f, sz * 0.3f, 1, 0.5f);
                        if (y <= 1 || (y <= 4 && bedrock_noise > -0.2f)) {
                            d = 1.0f;
                            in_cave = false;
                        }

                        if (in_cave) {
                            d = -1.0f;
                            col_cave_air[y] = true;
                        } else {
                            col_cave_air[y] = false;
                        }
                        col_densities[y] = d;
                    }
                    bool top_caved_in = found_solid ? col_cave_air[highest_y] : false;
                    if (!struct_placements.empty()) {
                        StructureSystem::get().terraform_column(
                            static_cast<int>(wx), static_cast<int>(wz), struct_placements,
                            col_densities.data(), col_cave_air.data(),
                            highest_y, found_solid, top_caved_in
                        );
                    }
                    for (int y = 0; y < GRID_Y; ++y) {
                        int vidx = get_idx(lx, y, lz);
                        voxels[vidx].density = col_densities[y];
                        cave_air[vidx] = col_cave_air[y];
                    }
                    top_solid_y[inner_idx] = highest_y;
                    has_solid[inner_idx] = found_solid;
                    ext_top_caved[eidx] = top_caved_in;
                } else {
                    int y_scan_top = std::min(GRID_Y - 2, (int)std::ceil(base_h) + 4);
                    for (int y = y_scan_top; y >= 0; --y) {
                        float n3d = pnoise3(sx * 0.05f, y * 0.05f, sz * 0.05f, 2, 0.4f);
                        float d = (base_h - y) + (n3d * 2.5f);
                        if (y == 0) d = 1.0f;
                        if (d >= ISO_SURFACE) {
                            highest_y = y;
                            found_solid = true;
                            break;
                        }
                    }
                    bool top_caved = false;
                    if (highest_y >= 3 && highest_y <= 72) {
                        top_caved = cave_map.is_cave_at((float)wx, (float)highest_y, (float)wz, base_h, seed_offset);
                    }
                    if (highest_y <= 4) {
                        float bedrock_noise = pnoise3(sx * 0.3f, highest_y * 0.3f, sz * 0.3f, 1, 0.5f);
                        if (highest_y <= 1 || bedrock_noise > -0.2f) top_caved = false;
                    }
                    if (!struct_placements.empty()) {
                        StructureSystem::get().terraform_ext_top(
                            static_cast<int>(wx), static_cast<int>(wz), struct_placements,
                            base_h, seed_offset, highest_y, found_solid, top_caved
                        );
                    }
                    ext_top_caved[eidx] = top_caved;

                    int water_cap = is_alpine ? std::max((int)WATER_LEVEL, ALPINE_LAKE_Y) : (int)WATER_LEVEL;
                    if (highest_y <= water_cap) {
                        for (int wy = highest_y; wy <= water_cap; ++wy) {
                            bool empty_here = (wy > highest_y) || top_caved;
                            if (!empty_here) continue;
                            bool wc = (wy >= 3 && wy <= 72) && cave_map.is_cave_at((float)wx, (float)wy, (float)wz, base_h, seed_offset);
                            if (!wc) {
                                ext_water_col[eidx] = true;
                                break;
                            }
                        }
                    }
                }
                ext_top[eidx] = highest_y;
                ext_has_solid[eidx] = found_solid;
            }
        }

        std::vector<bool> is_water( (CHUNK_SIZE + 1) * GRID_Y * (CHUNK_SIZE + 1), false );
        std::vector<bool> water_columns( (CHUNK_SIZE + 1) * (CHUNK_SIZE + 1), false );

        for (int lx = 0; lx <= CHUNK_SIZE; ++lx) {
            for (int lz = 0; lz <= CHUNK_SIZE; ++lz) {
                int col_idx = lz * (CHUNK_SIZE + 1) + lx;
                int eidx = ext_idx(lx, lz);
                int top = top_solid_y[col_idx];
                bool solid_exists = has_solid[col_idx];
                const BiomeConfig& biome = col_biomes[col_idx];
                
                // Calcular pendiente local con vecinos globales (sin artefacto de clamp en bordes)
                int max_slope = 0;
                for (int dx = -1; dx <= 1; dx++) {
                    for (int dz = -1; dz <= 1; dz++) {
                        max_slope = std::max(max_slope, std::abs(top - ext_top[ext_idx(lx + dx, lz + dz)]));
                    }
                }
                bool is_steep_cliff = (biome.type == BIOME_MOUNTAINS && (max_slope >= 3 || top > 108));
                
                for (int y = 0; y < GRID_Y; ++y) {
                    int i = get_idx(lx, y, lz);
                    voxels[i].block = AIR;
                    
                    if (voxels[i].density >= ISO_SURFACE) {
                        voxels[i].block = STONE;
                        if (solid_exists) {
                            if (is_steep_cliff) {
                                voxels[i].block = STONE;
                            } else if (biome.type == BIOME_OCEAN || biome.type == BIOME_BEACH) {
                                if (y > top - 3 && y <= top) {
                                    voxels[i].block = Config::SAND;
                                } else if (y > top - 6 && y <= top - 3) {
                                    voxels[i].block = Config::GRAVEL;
                                }
                            } else if (biome.type == BIOME_DESERT) {
                                if (y > top - 3 && y <= top) {
                                    voxels[i].block = Config::SAND;
                                } else if (y > top - 7 && y <= top - 3) {
                                    voxels[i].block = Config::RED_CLAY;
                                }
                            } else {
                                float rw = river_cols[col_idx];
                                if (rw > 0.55f && y > top - 3 && y <= top) {
                                    voxels[i].block = Config::GRAVEL;
                                } else if (rw > 0.18f && top <= (int)WATER_LEVEL + 1 && y > top - 3 && y <= top) {
                                    voxels[i].block = Config::SAND;
                                } else if (y > top - 2 && y <= top) {
                                    voxels[i].block = biome.surface_block;
                                } else if (y > top - 6 && y <= top - 2) {
                                    voxels[i].block = biome.subsurface_block;
                                }
                            }
                        }
                    }
                    
                    if (y <= (int)WATER_LEVEL && voxels[i].density < ISO_SURFACE && y >= top && !cave_air[i]) {
                        voxels[i].block = WATER;
                        is_water[i] = true;
                        water_columns[col_idx] = true;
                        ext_water_col[eidx] = true;
                    } else if (alpine_cols[col_idx] && y <= ALPINE_LAKE_Y && voxels[i].density < ISO_SURFACE && y >= top && !cave_air[i]) {
                        voxels[i].block = WATER;
                        is_water[i] = true;
                        water_columns[col_idx] = true;
                        ext_water_col[eidx] = true;
                    }
                }
            }
        }

        // Propagar columna costera sobre toda la vecindad de arboles [-TREE_PAD .. CHUNK_SIZE + TREE_PAD]
        for (int lx = -TREE_PAD; lx <= CHUNK_SIZE + TREE_PAD; ++lx) {
            for (int lz = -TREE_PAD; lz <= CHUNK_SIZE + TREE_PAD; ++lz) {
                int eidx = ext_idx(lx, lz);
                bool has_adj_water = false;
                for (int dx = -1; dx <= 1 && !has_adj_water; ++dx) {
                    for (int dz = -1; dz <= 1; ++dz) {
                        if (ext_water_col[ext_idx(lx + dx, lz + dz)]) {
                            has_adj_water = true;
                            break;
                        }
                    }
                }
                ext_shore_col[eidx] = has_adj_water;

                int top = ext_top[eidx];
                const BiomeConfig& biome = ext_biomes[eidx];
                uint8_t sb = Config::AIR;
                if (ext_has_solid[eidx] && !ext_top_caved[eidx]) {
                    int max_slope = 0;
                    for (int dx = -1; dx <= 1; dx++) {
                        for (int dz = -1; dz <= 1; dz++) {
                            max_slope = std::max(max_slope, std::abs(top - ext_top[ext_idx(lx + dx, lz + dz)]));
                        }
                    }
                    bool is_steep_cliff = (biome.type == BIOME_MOUNTAINS && (max_slope >= 3 || top > 108));
                    if (is_steep_cliff) {
                        sb = STONE;
                    } else if (biome.type == BIOME_OCEAN || biome.type == BIOME_BEACH || biome.type == BIOME_DESERT) {
                        sb = Config::SAND;
                    } else {
                        float rw = ext_river[eidx];
                        if (rw > 0.55f) sb = Config::GRAVEL;
                        else if (rw > 0.18f && top <= (int)WATER_LEVEL + 1) sb = Config::SAND;
                        else sb = biome.surface_block;
                    }
                    if (sb == GRASS && (top < (int)WATER_LEVEL || has_adj_water)) {
                        sb = (biome.type == BIOME_BEACH || biome.type == BIOME_DESERT || biome.type == BIOME_OCEAN) ? Config::SAND : Config::DIRT;
                    }
                }
                ext_surf_block[eidx] = sb;
            }
        }

        for (int lx = 0; lx <= CHUNK_SIZE; ++lx) {
            for (int lz = 0; lz <= CHUNK_SIZE; ++lz) {
                bool is_shore = ext_shore_col[ext_idx(lx, lz)];
                const BiomeConfig& biome = col_biomes[lz * (CHUNK_SIZE + 1) + lx];
                for (int y = 0; y < GRID_Y; ++y) {
                    int i = get_idx(lx, y, lz);
                    if (voxels[i].block == GRASS) {
                        if (y < (int)WATER_LEVEL || is_shore) {
                            voxels[i].block = (biome.type == BIOME_BEACH || biome.type == BIOME_DESERT || biome.type == BIOME_OCEAN) ? Config::SAND : Config::DIRT;
                        }
                    }
                }
            }
        }
        
        // Generacion de minerales (vetas y menas 3D organicas en clusters)
        {
            struct OreVeinConfig {
                Config::BlockID block;
                int min_y;
                int max_y;
                int veins_per_chunk;
                int min_size;
                int max_size;
                float radius_scale;
            };

            static const OreVeinConfig ORE_CONFIGS[] = {
                // Diamante: Muy profundo, cerca del Bedrock (Y=2..18), vetas compactas de 2 a 5 bloques
                { Config::DIAMOND_ORE, 2,  18,  2,  2,  5, 1.4f },
                // Oro: Subsuelo profundo (Y=5..35), vetas de 3 a 7 bloques
                { Config::GOLD_ORE,    5,  35,  4,  3,  7, 1.7f },
                // Plata: Subsuelo medio-bajo (Y=10..52), vetas de 4 a 8 bloques
                { Config::SILVER_ORE,  10, 52,  5,  4,  8, 1.8f },
                // Hierro: Amplia presencia en cuevas y subsuelo (Y=5..75), vetas de 5 a 12 bloques
                { Config::IRON_ORE,    5,  75, 12,  5, 12, 2.2f },
                // Carbon: Comun en subsuelo y expuesto en montañas (Y=15..115), vetas de 8 a 18 bloques
                { Config::COAL_ORE,   15, 115, 16,  8, 18, 2.8f },
            };

            for (size_t ore_idx = 0; ore_idx < sizeof(ORE_CONFIGS)/sizeof(ORE_CONFIGS[0]); ++ore_idx) {
                const auto& ore = ORE_CONFIGS[ore_idx];
                
                for (int v = 0; v < ore.veins_per_chunk; ++v) {
                    // Semilla determinista de alta entropía por veta, ore y chunk
                    uint64_t rng_state = (static_cast<uint64_t>(cx) * 73856093ULL) ^
                                         (static_cast<uint64_t>(cz) * 19349663ULL) ^
                                         (static_cast<uint64_t>(Config::WORLD_SEED) * 83492791ULL) ^
                                         (static_cast<uint64_t>(ore_idx) * 2654435761ULL) ^
                                         (static_cast<uint64_t>(v) * 961748941ULL);

                    auto next_u32 = [&rng_state]() -> uint32_t {
                        rng_state ^= (rng_state >> 12);
                        rng_state ^= (rng_state << 25);
                        rng_state ^= (rng_state >> 27);
                        return static_cast<uint32_t>((rng_state * 0x2545F4914F6CDD1DULL) >> 32);
                    };

                    auto next_float = [&next_u32]() -> float {
                        return (next_u32() & 0xFFFFFF) / 16777216.0f;
                    };

                    float cx_local = next_float() * (float)CHUNK_SIZE;
                    float cz_local = next_float() * (float)CHUNK_SIZE;
                    float cy = (float)ore.min_y + next_float() * (float)(ore.max_y - ore.min_y);

                    int count = ore.min_size + (int)(next_float() * (float)(ore.max_size - ore.min_size + 1));
                    
                    float angle = next_float() * 3.14159265f;
                    float dx = std::sin(angle) * ((float)count / 8.0f);
                    float dz = std::cos(angle) * ((float)count / 8.0f);
                    float dy = (next_float() - 0.5f) * 2.0f;

                    float x0 = cx_local - dx, x1 = cx_local + dx;
                    float z0 = cz_local - dz, z1 = cz_local + dz;
                    float y0 = cy - dy,       y1 = cy + dy;

                    for (int step = 0; step < count; ++step) {
                        float t = (float)step / (float)count;
                        float cur_x = x0 + (x1 - x0) * t;
                        float cur_y = y0 + (y1 - y0) * t;
                        float cur_z = z0 + (z1 - z0) * t;

                        float radius_factor = std::sin(t * 3.14159265f);
                        float rx = (radius_factor * ore.radius_scale + 1.0f) * 0.5f;
                        float ry = (radius_factor * ore.radius_scale + 1.0f) * 0.5f;
                        float rz = (radius_factor * ore.radius_scale + 1.0f) * 0.5f;

                        int min_bx = std::max(0, (int)std::floor(cur_x - rx));
                        int max_bx = std::min(CHUNK_SIZE, (int)std::ceil(cur_x + rx));
                        int min_by = std::max(1, (int)std::floor(cur_y - ry));
                        int max_by = std::min(GRID_Y - 2, (int)std::ceil(cur_y + ry));
                        int min_bz = std::max(0, (int)std::floor(cur_z - rz));
                        int max_bz = std::min(CHUNK_SIZE, (int)std::ceil(cur_z + rz));

                        for (int bx = min_bx; bx <= max_bx; ++bx) {
                            float ddx = (bx - cur_x) / rx;
                            if (ddx * ddx > 1.0f) continue;
                            for (int bz = min_bz; bz <= max_bz; ++bz) {
                                float ddz = (bz - cur_z) / rz;
                                if (ddx * ddx + ddz * ddz > 1.0f) continue;
                                for (int by = min_by; by <= max_by; ++by) {
                                    float ddy = (by - cur_y) / ry;
                                    if (ddx * ddx + ddy * ddy + ddz * ddz <= 1.0f) {
                                        int idx = get_idx(bx, by, bz);
                                        if (voxels[idx].block == Config::STONE) {
                                            voxels[idx].block = ore.block;
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }

        // Arboles (Roble y Abedul): recorre vecindad [-TREE_PAD .. CHUNK_SIZE+TREE_PAD] para que
        // ninguna hoja/rama quede cortada en bordes de chunk y los nodos compartidos coincidan 100%.
        for (int lx = -TREE_PAD; lx <= CHUNK_SIZE + TREE_PAD; ++lx) {
            for (int lz = -TREE_PAD; lz <= CHUNK_SIZE + TREE_PAD; ++lz) {
                int eidx = ext_idx(lx, lz);
                int top = ext_top[eidx];
                const BiomeConfig& biome = ext_biomes[eidx];
                
                if (top > WATER_LEVEL) {
                    uint8_t surface_block = ext_surf_block[eidx];
                    bool can_tree = (surface_block == Config::GRASS && biome.tree_chance > 0);
                    bool can_cactus = (lx >= 0 && lx <= CHUNK_SIZE && lz >= 0 && lz <= CHUNK_SIZE &&
                                       surface_block == Config::SAND && biome.cactus_chance > 0);
                    
                    if (can_tree || can_cactus) {
                        int g_wx = cx * CHUNK_SIZE + lx;
                        int g_wz = cz * CHUNK_SIZE + lz;
                        if (!struct_placements.empty() && StructureSystem::get().is_tree_or_decor_blocked(g_wx, g_wz, struct_placements)) {
                            continue;
                        }
                        
                        // Hash 2D de alta entropia para distribucion organica uniforme
                        uint32_t th = (static_cast<uint32_t>(g_wx) * 374761393U) ^ 
                                      (static_cast<uint32_t>(g_wz) * 668265263U) ^ 
                                      (static_cast<uint32_t>(seed_offset) * 1274126177U);
                        th = (th ^ (th >> 13)) * 1274126177U;
                        th = th ^ (th >> 16);
                        int spawn_hash = (int)(th % 1000U);
                        
                        if (can_tree && spawn_hash < biome.tree_chance) {
                            int h_range = std::max(1, biome.tree_max_h - biome.tree_min_h + 1);
                            int tree_h = biome.tree_min_h + (spawn_hash % h_range);
                            
                            // Determinar especie: Roble (WOOD) o Abedul (BIRCH_WOOD)
                            int species_val = (int)((th / 1000U) % 100U);
                            bool is_birch = (biome.birch_tree_ratio > 0.0f) && (species_val < (int)(biome.birch_tree_ratio * 100.0f));
                            uint8_t trunk_block = is_birch ? Config::BIRCH_WOOD : Config::WOOD;
                            
                            // Densidad fina del tronco: Marching Cubes lo interpola como un cilindro delgado
                            // (en vez de un cono que se ensancha en la base) y el follaje menos "inflado".
                            const float TRUNK_DENSITY = 0.38f;
                            const float LEAF_DENSITY  = 0.55f;
                            uint32_t th2 = th * 2246822519U + 3266489917U;
                            th2 ^= th2 >> 15;
                            auto rnd = [&](int salt, int mod) -> int {
                                uint32_t h = (th2 + (uint32_t)salt * 2654435761U);
                                h ^= h >> 13; h *= 1274126177U; h ^= h >> 16;
                                return (int)(h % (uint32_t)mod);
                            };
                            auto put_leaf = [&](int nx, int ny, int nz) {
                                if (nx < 0 || nx > CHUNK_SIZE || nz < 0 || nz > CHUNK_SIZE || ny < 0 || ny >= GRID_Y) return;
                                auto& v = voxels[get_idx(nx, ny, nz)];
                                if (v.density < 0.0f) {
                                    v.density = LEAF_DENSITY;
                                    v.block = Config::LEAVES;
                                }
                            };
                            auto put_wood = [&](int nx, int ny, int nz) {
                                if (nx < 0 || nx > CHUNK_SIZE || nz < 0 || nz > CHUNK_SIZE || ny < 0 || ny >= GRID_Y) return;
                                auto& v = voxels[get_idx(nx, ny, nz)];
                                v.block = trunk_block;
                                v.density = TRUNK_DENSITY;
                            };
                            // Disco de hojas en el plano y con radio r (circular, con esquinas opcionalmente recortadas)
                            auto leaf_disc = [&](int cx0, int ny, int cz0, int r, int salt, bool trim_corners) {
                                for (int dx = -r; dx <= r; ++dx) {
                                    for (int dz = -r; dz <= r; ++dz) {
                                        int d2 = dx * dx + dz * dz;
                                        if (d2 > r * r + 1) continue;
                                        if (trim_corners && r >= 2 && d2 >= r * r + 1 && rnd(salt + dx * 7 + dz * 13 + 31, 3) != 0) continue;
                                        put_leaf(cx0 + dx, ny, cz0 + dz);
                                    }
                                }
                            };

                            for (int ty = 1; ty <= tree_h; ++ty) {
                                if (top + ty < GRID_Y) put_wood(lx, top + ty, lz);
                            }

                            const int crown_y = top + tree_h;
                            if (biome.type == BIOME_TAIGA) {
                                // Pino/abeto: copa cónica en capas alternas desde un poco sobre el suelo hasta la punta
                                int layers = std::max(5, tree_h - 1);
                                for (int k = 0; k < layers; ++k) {
                                    int ny = crown_y + 2 - k;
                                    if (ny <= top + 2) break;
                                    int rad = (k == 0) ? 0 : std::max(1, std::min(3, 1 + k / 2) - ((k % 2 == 0) ? 1 : 0));
                                    leaf_disc(lx, ny, lz, rad, 100 + k, false);
                                }
                            } else if (biome.type == BIOME_JUNGLE) {
                                // Árbol de selva: copa ancha en varias capas, raíces tablares y lianas colgantes
                                leaf_disc(lx, crown_y + 2, lz, 1, 200, false);
                                leaf_disc(lx, crown_y + 1, lz, 2, 201, true);
                                leaf_disc(lx, crown_y,     lz, 3, 202, true);
                                leaf_disc(lx, crown_y - 1, lz, 3, 203, true);
                                leaf_disc(lx, crown_y - 2, lz, 2, 204, true);
                                // Lianas de hojas colgando desde el borde de la copa
                                for (int dx = -3; dx <= 3; ++dx) {
                                    for (int dz = -3; dz <= 3; ++dz) {
                                        int d2 = dx * dx + dz * dz;
                                        if (d2 < 7 || d2 > 10) continue;
                                        int rv = rnd(300 + dx * 11 + dz * 17, 5);
                                        if (rv >= 2) continue;
                                        for (int hy = 0; hy < 1 + rv + 1; ++hy) put_leaf(lx + dx, crown_y - 2 - hy, lz + dz);
                                    }
                                }
                                // Raíces tablares en la base del tronco
                                const int rdirs[4][2] = {{1,0},{-1,0},{0,1},{0,-1}};
                                for (int d = 0; d < 4; ++d) {
                                    if (rnd(400 + d, 2) != 0) continue;
                                    int rx = lx + rdirs[d][0], rz = lz + rdirs[d][1];
                                    if (rx < 0 || rx > CHUNK_SIZE || rz < 0 || rz > CHUNK_SIZE) continue;
                                    if (voxels[get_idx(rx, top + 1, rz)].density < 0.0f &&
                                        voxels[get_idx(rx, top, rz)].density >= 0.0f) {
                                        put_wood(rx, top + 1, rz);
                                    }
                                }
                            } else {
                                // Roble/abedul: copa por capas redondeada (no una esfera perfecta) con rama lateral opcional
                                leaf_disc(lx, crown_y + 2, lz, 1, 500, false);
                                leaf_disc(lx, crown_y + 1, lz, 2, 501, true);
                                leaf_disc(lx, crown_y,     lz, 2, 502, false);
                                leaf_disc(lx, crown_y - 1, lz, (tree_h >= 5) ? 3 : 2, 503, true);
                                leaf_disc(lx, crown_y - 2, lz, 2, 504, true);
                                if (tree_h >= 5 && rnd(600, 3) != 0) {
                                    static const int bd[4][2] = {{1,0},{-1,0},{0,1},{0,-1}};
                                    int d = rnd(601, 4);
                                    int by = top + tree_h - 2;
                                    int bx = lx + bd[d][0], bz = lz + bd[d][1];
                                    put_wood(bx, by, bz);
                                    bx += bd[d][0]; bz += bd[d][1];
                                    put_wood(bx, by + 1, bz);
                                    leaf_disc(bx, by + 2, bz, 1, 610, false);
                                    leaf_disc(bx, by + 1, bz, 2, 611, true);
                                    leaf_disc(bx, by,     bz, 1, 612, false);
                                }
                            }
                        }
                        else if (can_cactus && spawn_hash < biome.cactus_chance) {
                            int h_range = 3; // 4 - 2 + 1
                            int cactus_h = 2 + (spawn_hash % h_range);
                            
                            for (int ty = 1; ty <= cactus_h; ++ty) {
                                if (top + ty < GRID_Y) {
                                    voxels[get_idx(lx, top + ty, lz)].block = Config::CACTUS;
                                    voxels[get_idx(lx, top + ty, lz)].density = 1.0f;
                                }
                            }
                        }
                    }
                }
            }
        }

        // --- Decoracion de superficie: rocas y troncos caidos (solo bloques existentes) ---
        for (int lx = 3; lx < CHUNK_SIZE - 3; ++lx) {
            for (int lz = 3; lz < CHUNK_SIZE - 3; ++lz) {
                int col_idx = lz * (CHUNK_SIZE + 1) + lx;
                int top = top_solid_y[col_idx];
                const BiomeConfig& biome = col_biomes[col_idx];
                if (top <= WATER_LEVEL + 1 || top + 3 >= GRID_Y) continue;
                if (river_cols[col_idx] > 0.1f || alpine_cols[col_idx]) continue;

                int g_wx = cx * CHUNK_SIZE + lx;
                int g_wz = cz * CHUNK_SIZE + lz;
                if (!struct_placements.empty() && StructureSystem::get().is_tree_or_decor_blocked(g_wx, g_wz, struct_placements)) {
                    continue;
                }
                uint32_t dh = (static_cast<uint32_t>(g_wx) * 2246822519U) ^
                              (static_cast<uint32_t>(g_wz) * 3266489917U) ^
                              (static_cast<uint32_t>(seed_offset) * 668265263U);
                dh ^= dh >> 15; dh *= 2654435761U; dh ^= dh >> 13;
                int roll = (int)(dh % 10000U);

                const auto& sv = voxels[get_idx(lx, top, lz)];
                bool grassy = (sv.block == Config::GRASS || sv.block == Config::DIRT);
                bool rocky  = (sv.block == Config::STONE);
                if (voxels[get_idx(lx, top + 1, lz)].density >= 0.0f) continue; // ya ocupado (arbol, planta solida)

                // Rocas redondeadas: Marching Cubes las suaviza como bloques de piedra naturales
                bool boulder_biome = (biome.type == BIOME_PLAINS || biome.type == BIOME_TAIGA ||
                                      biome.type == BIOME_MOUNTAINS || biome.type == BIOME_FOREST);
                int boulder_chance = (biome.type == BIOME_MOUNTAINS) ? 55 : (biome.type == BIOME_TAIGA ? 40 : 14);
                if (boulder_biome && (grassy || rocky) && roll < boulder_chance) {
                    auto set_rock = [&](int bx, int by, int bz, float d) {
                        if (bx < 0 || bx > CHUNK_SIZE || bz < 0 || bz > CHUNK_SIZE || by < 0 || by >= GRID_Y) return;
                        auto& v = voxels[get_idx(bx, by, bz)];
                        if (v.density < 0.0f && v.block == Config::AIR) {
                            v.block = Config::STONE;
                            v.density = d;
                        }
                    };
                    bool big = ((dh >> 20) & 3U) == 0U;
                    set_rock(lx, top + 1, lz, 0.95f);
                    set_rock(lx + 1, top + 1, lz, 0.5f);
                    set_rock(lx - 1, top + 1, lz, 0.5f);
                    set_rock(lx, top + 1, lz + 1, 0.5f);
                    set_rock(lx, top + 1, lz - 1, 0.5f);
                    set_rock(lx, top + 2, lz, big ? 0.7f : 0.4f);
                    if (big) {
                        set_rock(lx + 1, top + 1, lz + 1, 0.3f);
                        set_rock(lx - 1, top + 1, lz - 1, 0.3f);
                        set_rock(lx + 1, top + 2, lz, 0.3f);
                        set_rock(lx, top + 2, lz + 1, 0.3f);
                    }
                    continue;
                }

                // Troncos caidos horizontales (3-4 bloques) sobre suelo parejo
                bool log_biome = (biome.type == BIOME_FOREST || biome.type == BIOME_TAIGA || biome.type == BIOME_JUNGLE);
                if (log_biome && grassy && roll >= 9000 && roll < 9000 + 22) {
                    bool along_x = ((dh >> 18) & 1U) != 0U;
                    int len = 3 + (int)((dh >> 22) & 1U);
                    bool birch = biome.birch_tree_ratio > 0.0f && ((dh >> 24) & 3U) == 0U;
                    uint8_t log_block = birch ? Config::BIRCH_WOOD : Config::WOOD;
                    bool ok = true;
                    for (int s = 0; s < len && ok; ++s) {
                        int bx = lx + (along_x ? s : 0);
                        int bz = lz + (along_x ? 0 : s);
                        if (bx > CHUNK_SIZE - 3 || bz > CHUNK_SIZE - 3) { ok = false; break; }
                        if (top_solid_y[bz * (CHUNK_SIZE + 1) + bx] != top) { ok = false; break; }
                        if (voxels[get_idx(bx, top + 1, bz)].density >= 0.0f) ok = false;
                        if (voxels[get_idx(bx, top, bz)].block == Config::WATER) ok = false;
                    }
                    if (ok) {
                        for (int s = 0; s < len; ++s) {
                            int bx = lx + (along_x ? s : 0);
                            int bz = lz + (along_x ? 0 : s);
                            auto& v = voxels[get_idx(bx, top + 1, bz)];
                            v.block = log_block;
                            v.density = 0.55f;
                        }
                    }
                }
            }
        }

        // --- Cuevas: estalactitas, estalagmitas y charcas subterraneas ---
        {
            struct Spel { int x, y, z; int len; bool hang; };
            std::vector<Spel> spels;
            for (int lx = 1; lx < CHUNK_SIZE; ++lx) {
                for (int lz = 1; lz < CHUNK_SIZE; ++lz) {
                    int g_wx = cx * CHUNK_SIZE + lx;
                    int g_wz = cz * CHUNK_SIZE + lz;
                    int top = top_solid_y[lz * (CHUNK_SIZE + 1) + lx];
                    for (int y = 8; y <= 70 && y < top - 3; ++y) {
                        const auto& vc = voxels[get_idx(lx, y, lz)];
                        if (vc.block != Config::AIR || vc.density >= ISO_SURFACE) continue;
                        uint32_t sh = (static_cast<uint32_t>(g_wx) * 374761393U) ^
                                      (static_cast<uint32_t>(g_wz) * 668265263U) ^
                                      (static_cast<uint32_t>(y) * 2246822519U) ^
                                      (static_cast<uint32_t>(seed_offset) * 1274126177U);
                        sh ^= sh >> 13; sh *= 1274126177U; sh ^= sh >> 16;
                        int roll = (int)(sh % 100U);
                        const auto& up = voxels[get_idx(lx, y + 1, lz)];
                        const auto& dn = voxels[get_idx(lx, y - 1, lz)];
                        if (roll < 6 && up.block == Config::STONE && up.density >= ISO_SURFACE) {
                            spels.push_back({lx, y, lz, 1 + (int)((sh >> 8) % 3U), true});
                        } else if (roll >= 94 && dn.block == Config::STONE && dn.density >= ISO_SURFACE) {
                            spels.push_back({lx, y, lz, 1 + (int)((sh >> 8) % 3U), false});
                        }
                    }
                }
            }
            for (const auto& sp : spels) {
                for (int i = 0; i < sp.len; ++i) {
                    int yy = sp.hang ? (sp.y - i) : (sp.y + i);
                    if (yy < 1 || yy >= GRID_Y - 1) break;
                    auto& v = voxels[get_idx(sp.x, yy, sp.z)];
                    if (v.block != Config::AIR || v.density >= ISO_SURFACE) break;
                    v.block = Config::STONE;
                    v.density = std::max(0.12f, 0.75f - 0.28f * (float)i);
                }
            }

            // Charcas: 1-2 sitios por chunk, relleno horizontal acotado (si se fuga, se cancela)
            for (int site = 0; site < 3; ++site) {
                uint32_t ph2 = (static_cast<uint32_t>(cx) * 73856093U) ^
                               (static_cast<uint32_t>(cz) * 19349663U) ^
                               (static_cast<uint32_t>(site + 1) * 83492791U) ^
                               (static_cast<uint32_t>(Config::WORLD_SEED) * 2654435761U);
                ph2 ^= ph2 >> 15; ph2 *= 2246822519U; ph2 ^= ph2 >> 13;
                int sx0 = 3 + (int)(ph2 % (uint32_t)(CHUNK_SIZE - 5));
                int sz0 = 3 + (int)((ph2 >> 8) % (uint32_t)(CHUNK_SIZE - 5));
                if (((ph2 >> 20) % 3U) == 0U) continue;
                int top = top_solid_y[sz0 * (CHUNK_SIZE + 1) + sx0];
                for (int y = 10; y <= 28 && y < top - 4; ++y) {
                    const auto& vc = voxels[get_idx(sx0, y, sz0)];
                    const auto& dn = voxels[get_idx(sx0, y - 1, sz0)];
                    if (vc.block != Config::AIR || vc.density >= ISO_SURFACE) continue;
                    if (dn.density < ISO_SURFACE || dn.block == Config::WATER) continue;
                    // BFS horizontal en el nivel y
                    std::vector<int> cells;
                    std::vector<char> seen((CHUNK_SIZE + 1) * (CHUNK_SIZE + 1), 0);
                    cells.push_back(sz0 * (CHUNK_SIZE + 1) + sx0);
                    seen[cells[0]] = 1;
                    bool leak = false;
                    for (size_t qi = 0; qi < cells.size() && !leak; ++qi) {
                        int cxl = cells[qi] % (CHUNK_SIZE + 1);
                        int czl = cells[qi] / (CHUNK_SIZE + 1);
                        if (cxl <= 1 || cxl >= CHUNK_SIZE - 1 || czl <= 1 || czl >= CHUNK_SIZE - 1 || cells.size() > 70) { leak = true; break; }
                        const auto& under = voxels[get_idx(cxl, y - 1, czl)];
                        if (under.density < ISO_SURFACE) { leak = true; break; }
                        const int nd[4][2] = {{1,0},{-1,0},{0,1},{0,-1}};
                        for (int d = 0; d < 4; ++d) {
                            int nx = cxl + nd[d][0], nz = czl + nd[d][1];
                            int ni = nz * (CHUNK_SIZE + 1) + nx;
                            if (seen[ni]) continue;
                            const auto& nv = voxels[get_idx(nx, y, nz)];
                            if (nv.block == Config::AIR && nv.density < ISO_SURFACE) {
                                seen[ni] = 1;
                                cells.push_back(ni);
                            }
                        }
                    }
                    if (!leak && cells.size() >= 3) {
                        for (int ci : cells) {
                            int cxl = ci % (CHUNK_SIZE + 1);
                            int czl = ci / (CHUNK_SIZE + 1);
                            voxels[get_idx(cxl, y, czl)].block = Config::WATER;
                        }
                    }
                    break;
                }
            }

            // Pozos profundos de lava en el fondo de las cuevas profundas (Y = 3..6)
            for (int lx = 0; lx <= CHUNK_SIZE; ++lx) {
                for (int lz = 0; lz <= CHUNK_SIZE; ++lz) {
                    int top = top_solid_y[lz * (CHUNK_SIZE + 1) + lx];
                    if (top <= 14) continue;
                    for (int y = 3; y <= 6; ++y) {
                        int idx = get_idx(lx, y, lz);
                        if (cave_air[idx] && voxels[idx].block == Config::AIR && voxels[idx].density < ISO_SURFACE) {
                            voxels[idx].block = Config::LAVA;
                        }
                    }
                }
            }
        }

        // --- Estructuras (superficie y subsuelo) ---
        if (!struct_placements.empty()) {
            StructureSystem::get().stamp_chunk(cx, cz, struct_placements, voxels);
        }

        // Save to DB
        if (cancelled.load(std::memory_order_relaxed)) {
            generating = false;
            return;
        }
        {
            std::vector<uint8_t> buffer = ChunkCodec::compress(voxels.data(), static_cast<size_t>(total_blocks));
            
            int cap_cx = cx;
            int cap_cz = cz;
            
            DatabaseIO::get().mark_chunk_saved(cap_cx, cap_cz);
            DatabaseIO::get().enqueue([cap_cx, cap_cz, buffer = std::move(buffer)]() {
                if (db) {
                    sqlite3_stmt* stmt;
                    const char* sql = "INSERT OR REPLACE INTO chunks (cx, cz, chunk_data) VALUES (?, ?, ?)";
                    if (sqlite3_prepare_v2(db, sql, -1, &stmt, 0) == SQLITE_OK) {
                        sqlite3_bind_int(stmt, 1, cap_cx);
                        sqlite3_bind_int(stmt, 2, cap_cz);
                        sqlite3_bind_blob(stmt, 3, buffer.data(), static_cast<int>(buffer.size()), SQLITE_TRANSIENT);
                        sqlite3_step(stmt);
                        sqlite3_finalize(stmt);
                    }
                }
            });
        }
    }

    if (!loaded) {
        for (int i = 0; i < total_blocks; ++i) {
            voxels[i].water = Config::is_fluid_block(voxels[i].block) ? 8 : 0;
        }
    } else {
        for (int i = 0; i < total_blocks; ++i) {
            if (Config::is_fluid_block(voxels[i].block) && voxels[i].water == 0) {
                voxels[i].water = 8;
            } else if (!Config::is_fluid_block(voxels[i].block)) {
                voxels[i].water = 0;
            }
        }
    }

    {
        std::lock_guard<std::mutex> lock(chunk_mutex);
        if (!pending_edits.empty()) {
            for (const auto& e : pending_edits) {
                int i = get_idx(e.x, e.y, e.z);
                uint8_t prev_b = voxels[i].block;
                if (e.type == Config::AIR && (e.rotation & 0x80) != 0) {
                    if (voxels[i].density >= Config::ISO_SURFACE) {
                        voxels[i].rotation |= 0x80;
                    } else {
                        voxels[i].block = Config::AIR;
                        voxels[i].rotation = e.rotation;
                    }
                } else if (e.type == Config::AIR && (Config::is_plant_block(prev_b) || prev_b == Config::TORCH)) {
                    voxels[i].block = Config::AIR;
                    voxels[i].rotation = e.rotation;
                } else if (Config::is_plant_block(e.type) || e.type == Config::TORCH) {
                    voxels[i].block = e.type;
                    voxels[i].rotation = e.rotation;
                } else {
                    voxels[i].block = e.type;
                    voxels[i].rotation = e.rotation;
                    if (e.type == Config::AIR) {
                        voxels[i].density = -1.0f;
                    } else if (Config::is_fluid_block(e.type)) {
                        if (voxels[i].density >= Config::ISO_SURFACE) voxels[i].density = -1.0f;
                    } else {
                        bool is_terrain = true;
                        if (Config::BLOCKS.find(e.type) != Config::BLOCKS.end()) {
                            is_terrain = (Config::BLOCKS.at(e.type).shape == Config::SHAPE_TERRAIN);
                        }
                        voxels[i].density = is_terrain ? 1.0f : -1.0f;
                    }
                    voxels[i].water = Config::is_fluid_block(e.type) ? 8 : 0;
                }
            }
            pending_edits.clear();
            needs_save = true;
        }
        dirty_subchunks_mask.store(0, std::memory_order_relaxed);
        generating = false;
    }

    if (cancelled.load(std::memory_order_relaxed)) return;

    uint8_t init_mask = 0xFF;
    build_mesh_data(voxels.data(), current_lod.load(), init_mask);
    pack_meshes(3, 0xFF, false);
    needs_upload = true;
    is_ready = true;
}

void Chunk::rebuild_thread() {
    int total_blocks = (CHUNK_SIZE + 1) * GRID_Y * (CHUNK_SIZE + 1);
    thread_local std::vector<Config::VoxelData> v_copy;
    v_copy.resize(total_blocks);
    int mode;
    for (;;) {
        {
            std::lock_guard<std::mutex> lock(rebuild_mutex);
            mode = rebuild_mode.load();
            if (mode == 0) {
                rebuild_running.store(false);
                break;
            }
            rebuild_mode.store(0);
        }
        uint8_t sub_mask = dirty_subchunks_mask.exchange(0);
        if (sub_mask == 0) sub_mask = 0xFF;

        {
            std::lock_guard<std::mutex> lock(chunk_mutex);
            std::copy(voxels.begin(), voxels.end(), v_copy.begin());
        }
        bool need_full = false;
        {
            std::lock_guard<std::mutex> lock(mesh_mutex);
            need_full = (mode >= 2) ? (!has_terrain_cache || !has_water_cache) : !has_water_cache;
        }
        if (need_full) sub_mask = 0xFF;

        int lod = current_lod.load();
        if (mode >= 2) {
            build_mesh_data(v_copy.data(), lod, sub_mask);
            pack_meshes(3, sub_mask, true);
        } else {
            build_water_mesh(v_copy.data(), lod, sub_mask);
            pack_meshes(1, sub_mask, true);
        }
        needs_upload.store(true);
    }
}

void Chunk::build_mesh_data(const Config::VoxelData* voxels_ptr, int lod, uint8_t& sub_mask) {
    std::vector<Vector3> ls_vertices, ls_normals;
    std::vector<Vector2> ls_uvs, ls_uvs2;
    std::vector<Color> ls_colors;

    std::vector<Vector3> lp_vertices, lp_normals;
    std::vector<Vector2> lp_uvs;
    std::vector<Color> lp_colors;
    std::vector<PlantHitbox> lp_hitboxes;

    std::vector<Vector3> lt_vertices, lt_normals;
    std::vector<Vector2> lt_uvs, lt_uvs2;
    std::vector<Color> lt_colors;

    // 1. Terrain Mesh (Marching Cubes)
    int seed_offset = static_cast<int>(static_cast<uint32_t>(Config::WORLD_SEED) * 1000U);

    // Pre-compute tint cache per column (17x17 for CHUNK_SIZE+1) using fast grid convolution
    const int CACHE_SIZE = CHUNK_SIZE + 1;
    std::vector<Color> grass_tint_cache(CACHE_SIZE * CACHE_SIZE);
    std::vector<Color> foliage_tint_cache(CACHE_SIZE * CACHE_SIZE);
    Biome::compute_chunk_tint_cache(cx, cz, seed_offset, grass_tint_cache.data(), foliage_tint_cache.data());

    // Calculo de Iluminacion Voxel (Luz Solar + Luz de Bloques / Antorchas)
    VoxelLighting::LightCache l_cache;
    l_cache.base_cx = cx;
    l_cache.base_cz = cz;
    
    std::shared_ptr<Chunk> neighbors[3][3];
    if (g_world) {
        g_world->get_neighbors_3x3(cx, cz, neighbors);
    }
    for (int dx = -1; dx <= 1; ++dx) {
        for (int dz = -1; dz <= 1; ++dz) {
            if (dx == 0 && dz == 0) {
                l_cache.chunks[1][1] = voxels_ptr;
            } else {
                l_cache.chunks[dx + 1][dz + 1] = neighbors[dx + 1][dz + 1]
                    ? neighbors[dx + 1][dz + 1]->voxels.data()
                    : nullptr;
            }
        }
    }

    std::vector<uint8_t> local_light_grid((Config::CHUNK_SIZE + 1) * Config::GRID_Y * (Config::CHUNK_SIZE + 1));
    VoxelLighting::compute_chunk_lighting(l_cache, local_light_grid.data());

    // Si es reconstruccion parcial, expandir sub_mask a cualquier sub-chunk cuya iluminacion haya cambiado
    if (sub_mask != 0xFF) {
        std::lock_guard<std::mutex> lock(mesh_mutex);
        if (light_grid.size() != local_light_grid.size()) {
            sub_mask = 0xFF;
        } else {
            constexpr size_t slice_bytes = static_cast<size_t>((Config::CHUNK_SIZE + 1) * (Config::CHUNK_SIZE + 1));
            for (int s = 0; s < Config::NUM_SUBCHUNKS; ++s) {
                if ((sub_mask & (1u << s)) != 0) continue;
                int y0 = std::max(0, s * Config::SUBCHUNK_SIZE - 1);
                int y1 = std::min(Config::GRID_Y, (s + 1) * Config::SUBCHUNK_SIZE + 1);
                if (std::memcmp(&light_grid[y0 * slice_bytes],
                                &local_light_grid[y0 * slice_bytes],
                                static_cast<size_t>(y1 - y0) * slice_bytes) != 0) {
                    sub_mask |= static_cast<uint8_t>(1u << s);
                }
            }
        }
    }

    int min_sub = 0;
    while (min_sub < Config::NUM_SUBCHUNKS && !(sub_mask & (1 << min_sub))) min_sub++;
    int max_sub = Config::NUM_SUBCHUNKS - 1;
    while (max_sub >= 0 && !(sub_mask & (1 << max_sub))) max_sub--;

    if (min_sub <= max_sub) {
        // Incluir una fila inferior extra para no recortar triangulos planos en la frontera y == min_sub * 16
        int mc_min_y = (min_sub > 0) ? (min_sub * Config::SUBCHUNK_SIZE - 1) : 0;
        int mc_max_y = (max_sub + 1) * Config::SUBCHUNK_SIZE;

        bool used_gpu_mc = false;
        if (g_gpu_mc && g_gpu_mc->is_enabled() && lod == 1 && voxels_ptr) {
            used_gpu_mc = g_gpu_mc->generate(
                voxels_ptr, CHUNK_SIZE + 1, GRID_Y, CHUNK_SIZE + 1, ISO_SURFACE, Config::GRASS,
                ls_vertices, ls_normals, ls_uvs, ls_uvs2, ls_colors,
                lt_vertices, lt_normals, lt_uvs, lt_uvs2, lt_colors,
                lod, grass_tint_cache.data(), foliage_tint_cache.data(), local_light_grid.data(),
                mc_min_y, mc_max_y);
        }

        if (!used_gpu_mc) {
            mc::generate(voxels_ptr, nullptr, CHUNK_SIZE + 1, GRID_Y, CHUNK_SIZE + 1, ISO_SURFACE, Config::GRASS, 
                         ls_vertices, ls_normals, ls_uvs, ls_uvs2, ls_colors, 
                         lt_vertices, lt_normals, lt_uvs, lt_uvs2, lt_colors,
                         cx * CHUNK_SIZE, cz * CHUNK_SIZE, seed_offset, lod, 
                         grass_tint_cache.data(), foliage_tint_cache.data(), local_light_grid.data(),
                         mc_min_y, mc_max_y);
        }
    }
    
    // Remap vertices to global coords
    for (auto& v : ls_vertices) {
        v.x += cx * CHUNK_SIZE;
        v.z += cz * CHUNK_SIZE;
    }
    for (auto& v : lt_vertices) {
        v.x += cx * CHUNK_SIZE;
        v.z += cz * CHUNK_SIZE;
    }

    // [Water and plants... omitted for brevity, I will update water separately]
    
    auto emit_plant_cross = [&](uint8_t plant_type, Vector3 base_pos, Color plant_color,
                                float plant_height, float plant_width,
                                int vx_w, int vy_w, int vz_w, bool is_placed_flag,
                                std::vector<Vector3>& out_v, std::vector<Vector3>& out_n,
                                std::vector<Vector2>& out_uv, std::vector<Color>& out_col,
                                std::vector<PlantHitbox>& out_hb) {
        if (Config::BLOCKS.find(plant_type) == Config::BLOCKS.end()) return;
        const BlockType& bt = Config::BLOCKS.at(plant_type);
        float tw = 1.0f / (float)Config::TILES_ATLAS_COLS;
        float th = 1.0f / (float)Config::TILES_ATLAS_ROWS;
        float sway = bt.is_waving ? 10.0f : 0.0f;
        float u0 = bt.tex_x * tw;
        float v0 = ((float)Config::TILES_ATLAS_ROWS - 1.0f - (float)bt.tex_y) * th;
        float u1 = u0 + tw;
        float v1 = v0 + th;

        Vector3 up = { 0.0f, 1.0f, 0.0f };
        Vector3 right = { 1.0f, 0.0f, 0.0f };
        Vector3 fwd = { 0.0f, 0.0f, 1.0f };

        Vector3 d1 = Vector3Add(Vector3Scale(right, plant_width), Vector3Scale(fwd, plant_width));
        Vector3 d2 = Vector3Subtract(Vector3Scale(right, plant_width), Vector3Scale(fwd, plant_width));
        Vector3 ht = Vector3Scale(up, plant_height);

        Vector3 q1_v[] = {
            Vector3Subtract(base_pos, d1),
            Vector3Add(base_pos, d1),
            Vector3Add(Vector3Add(base_pos, d1), ht),
            Vector3Add(Vector3Subtract(base_pos, d1), ht)
        };
        Vector3 q2_v[] = {
            Vector3Add(base_pos, d2),
            Vector3Subtract(base_pos, d2),
            Vector3Add(Vector3Subtract(base_pos, d2), ht),
            Vector3Add(Vector3Add(base_pos, d2), ht)
        };

        bool is_foliage_plant = (plant_type == Config::TALL_GRASS);
        float foliage_offset = is_foliage_plant ? 10.0f : 0.0f;
        if (plant_type == Config::FIREFLY_GRASS) foliage_offset = 70.0f; // 60 = flag luciernaga (bit 64) + 10 = tinte de bioma
        Vector2 uvs[] = {
            {u1, v1 + foliage_offset},
            {u0, v1 + foliage_offset},
            {u0 + sway, v0 + foliage_offset},
            {u1 + sway, v0 + foliage_offset}
        };

        float plx = base_pos.x - (float)(cx * CHUNK_SIZE);
        float ply = base_pos.y + 0.4f;
        float plz = base_pos.z - (float)(cz * CHUNK_SIZE);
        auto plant_light = VoxelLighting::sample_smooth_light(local_light_grid.data(), CHUNK_SIZE + 1, GRID_Y, CHUNK_SIZE + 1, plx, ply, plz, {0, 1, 0});
        Vector3 nor = { 1.0f, plant_light.sunlight, plant_light.blocklight };

        auto add_quad = [&](Vector3* v) {
            out_v.push_back(v[0]); out_v.push_back(v[1]); out_v.push_back(v[2]);
            out_v.push_back(v[0]); out_v.push_back(v[2]); out_v.push_back(v[3]);
            for (int j = 0; j < 6; j++) {
                out_n.push_back(nor);
                out_col.push_back(plant_color);
            }
            out_uv.push_back(uvs[0]); out_uv.push_back(uvs[1]); out_uv.push_back(uvs[2]);
            out_uv.push_back(uvs[0]); out_uv.push_back(uvs[2]); out_uv.push_back(uvs[3]);
        };
        add_quad(q1_v);
        add_quad(q2_v);

        PlantHitbox ph;
        ph.base = base_pos;
        ph.half_w = (plant_type == Config::RED_MUSHROOM || plant_type == Config::BROWN_MUSHROOM) ? 0.24f : 0.32f;
        ph.height = plant_height;
        ph.plant_id = plant_type;
        ph.vx = static_cast<int16_t>(vx_w);
        ph.vy = static_cast<int16_t>(vy_w);
        ph.vz = static_cast<int16_t>(vz_w);
        ph.is_placed = is_placed_flag;
        out_hb.push_back(ph);
    };

    // Plant / Vegetation Cross-Quad Generation (Pasto Alto, Setas, Arbustos)
    for (size_t i = 0; i < ls_vertices.size(); i += 3) {
        Vector3 n = ls_normals[i];
        if (n.y > 0.8f) { // Superficies horizontales o suaves
            Vector3 center = { (ls_vertices[i].x + ls_vertices[i+1].x + ls_vertices[i+2].x) / 3.0f,
                               (ls_vertices[i].y + ls_vertices[i+1].y + ls_vertices[i+2].y) / 3.0f,
                               (ls_vertices[i].z + ls_vertices[i+1].z + ls_vertices[i+2].z) / 3.0f };
                               
            int lx = std::clamp((int)std::floor(center.x) - cx * CHUNK_SIZE, 0, CHUNK_SIZE);
            int ly = std::clamp((int)std::floor(center.y), 0, GRID_Y - 1);
            int lz = std::clamp((int)std::floor(center.z) - cz * CHUNK_SIZE, 0, CHUNK_SIZE);
            
            int ly_air = ly;
            int ly_limit = std::min(ly + 2, GRID_Y - 1);
            while (ly_air < ly_limit && voxels_ptr[get_idx(lx, ly_air, lz)].density >= Config::ISO_SURFACE) {
                ++ly_air;
            }
            const Config::VoxelData& v_air = voxels_ptr[get_idx(lx, ly_air, lz)];
            if ((v_air.rotation & 0x80) != 0 ||
                (v_air.block != Config::AIR && v_air.density < Config::ISO_SURFACE)) {
                continue;
            }

            uint8_t b1 = get_block(lx, ly, lz);
            uint8_t b2 = get_block(lx, ly - 1, lz);

            auto is_invalid_vicinity = [&]() {
                for (int dx = -1; dx <= 1; ++dx) {
                    for (int dy = 0; dy <= 1; ++dy) {
                        for (int dz = -1; dz <= 1; ++dz) {
                            uint8_t b = get_block(lx + dx, ly + dy, lz + dz);
                            if (b == Config::WOOD || b == Config::BIRCH_WOOD || b == Config::LEAVES || 
                                b == Config::CACTUS || b == Config::STONE || b == Config::COBBLESTONE || 
                                b == Config::PLANKS_CUBE || b == Config::WATER) {
                                return true;
                            }
                        }
                    }
                }
                return false;
            };

            if (is_invalid_vicinity()) {
                continue;
            }

            bool on_grass = (b1 == Config::GRASS || b2 == Config::GRASS);
            bool on_sand  = (b1 == Config::SAND  || b2 == Config::SAND);
            if (!on_grass && !on_sand) {
                continue;
            }
            
            int cache_idx = lz * CACHE_SIZE + lx;
            BiomeConfig biome = Biome::get_discrete_biome(center.x, center.z, seed_offset);
            Color plant_grass_tint = grass_tint_cache[cache_idx];
            
            // Hash 2D de alta entropia para plantas (sin lineas diagonales)
            int cell_x = (int)std::floor(center.x * 3.0f);
            int cell_z = (int)std::floor(center.z * 3.0f);
            uint32_t ph = (static_cast<uint32_t>(cell_x) * 374761393U) ^ 
                          (static_cast<uint32_t>(cell_z) * 668265263U) ^ 
                          (static_cast<uint32_t>(seed_offset) * 1274126177U);
            ph = (ph ^ (ph >> 13)) * 1274126177U;
            ph = ph ^ (ph >> 16);
            int hash = (int)(ph % 1000U);
            
            uint8_t plant_type = Config::AIR;
            Color plant_color = WHITE;
            float plant_height = 0.8f;
            float plant_width = 0.4f;
            
            if (on_grass) {
                if (hash < biome.tall_grass_chance) {
                    int px_c = cell_x >> 4;
                    int pz_c = cell_z >> 4;
                    uint32_t patch_h = (static_cast<uint32_t>(px_c) * 1597334677U) ^
                                       (static_cast<uint32_t>(pz_c) * 3812015801U) ^
                                       (static_cast<uint32_t>(seed_offset) * 2654435761U);
                    patch_h = (patch_h ^ (patch_h >> 15)) * 2246822519U;
                    patch_h ^= (patch_h >> 13);
                    if ((patch_h % 100U) < 12U && ((ph >> 8) % 100U) < 35U) {
                        plant_type = Config::FIREFLY_GRASS;
                        plant_color = plant_grass_tint;
                    } else {
                        plant_type = Config::TALL_GRASS;
                        plant_color = plant_grass_tint;
                    }
                } else if (hash < biome.tall_grass_chance + biome.red_mushroom_chance) {
                    plant_type = Config::RED_MUSHROOM;
                    plant_height = 0.55f;
                } else if (hash < biome.tall_grass_chance + biome.red_mushroom_chance + biome.brown_mushroom_chance) {
                    plant_type = Config::BROWN_MUSHROOM;
                    plant_height = 0.55f;
                }
            } else if (on_sand) {
                if (hash < biome.dead_bush_chance) {
                    plant_type = Config::DEAD_BUSH;
                    plant_height = 0.7f;
                }
            }
            
            if (plant_type != Config::AIR) {
                emit_plant_cross(plant_type, center, plant_color, plant_height, plant_width,
                                 cx * CHUNK_SIZE + lx, ly_air, cz * CHUNK_SIZE + lz, false,
                                 lp_vertices, lp_normals, lp_uvs, lp_colors, lp_hitboxes);
            }
        }
    }

    {
        std::lock_guard<std::mutex> lock(mesh_mutex);
        for (int s = 0; s < Config::NUM_SUBCHUNKS; ++s) {
            if ((sub_mask & (1 << s)) != 0) {
                subchunks[s].s_vertices.clear();
                subchunks[s].s_normals.clear();
                subchunks[s].s_uvs.clear();
                subchunks[s].s_uvs2.clear();
                subchunks[s].s_colors.clear();

                subchunks[s].p_vertices.clear();
                subchunks[s].p_normals.clear();
                subchunks[s].p_uvs.clear();
                subchunks[s].p_colors.clear();
                subchunks[s].p_hitboxes.clear();

                subchunks[s].t_vertices.clear();
                subchunks[s].t_normals.clear();
                subchunks[s].t_uvs.clear();
                subchunks[s].t_uvs2.clear();
                subchunks[s].t_colors.clear();
            }
        }

        for (size_t i = 0; i < ls_vertices.size(); i += 3) {
            float avg_y = (ls_vertices[i].y + ls_vertices[i+1].y + ls_vertices[i+2].y) / 3.0f;
            int s = std::clamp((int)std::floor(avg_y / (float)Config::SUBCHUNK_SIZE), 0, Config::NUM_SUBCHUNKS - 1);
            if ((sub_mask & (1 << s)) != 0) {
                subchunks[s].s_vertices.push_back(ls_vertices[i]);
                subchunks[s].s_vertices.push_back(ls_vertices[i+1]);
                subchunks[s].s_vertices.push_back(ls_vertices[i+2]);

                subchunks[s].s_normals.push_back(ls_normals[i]);
                subchunks[s].s_normals.push_back(ls_normals[i+1]);
                subchunks[s].s_normals.push_back(ls_normals[i+2]);

                subchunks[s].s_uvs.push_back(ls_uvs[i]);
                subchunks[s].s_uvs.push_back(ls_uvs[i+1]);
                subchunks[s].s_uvs.push_back(ls_uvs[i+2]);

                subchunks[s].s_uvs2.push_back(ls_uvs2[i]);
                subchunks[s].s_uvs2.push_back(ls_uvs2[i+1]);
                subchunks[s].s_uvs2.push_back(ls_uvs2[i+2]);

                subchunks[s].s_colors.push_back(ls_colors[i]);
                subchunks[s].s_colors.push_back(ls_colors[i+1]);
                subchunks[s].s_colors.push_back(ls_colors[i+2]);
            }
        }

        for (size_t i = 0; i < lp_vertices.size(); i += 3) {
            float avg_y = (lp_vertices[i].y + lp_vertices[i+1].y + lp_vertices[i+2].y) / 3.0f;
            int s = std::clamp((int)std::floor(avg_y / (float)Config::SUBCHUNK_SIZE), 0, Config::NUM_SUBCHUNKS - 1);
            if ((sub_mask & (1 << s)) != 0) {
                subchunks[s].p_vertices.push_back(lp_vertices[i]);
                subchunks[s].p_vertices.push_back(lp_vertices[i+1]);
                subchunks[s].p_vertices.push_back(lp_vertices[i+2]);

                subchunks[s].p_normals.push_back(lp_normals[i]);
                subchunks[s].p_normals.push_back(lp_normals[i+1]);
                subchunks[s].p_normals.push_back(lp_normals[i+2]);

                subchunks[s].p_uvs.push_back(lp_uvs[i]);
                subchunks[s].p_uvs.push_back(lp_uvs[i+1]);
                subchunks[s].p_uvs.push_back(lp_uvs[i+2]);

                subchunks[s].p_colors.push_back(lp_colors[i]);
                subchunks[s].p_colors.push_back(lp_colors[i+1]);
                subchunks[s].p_colors.push_back(lp_colors[i+2]);
            }
        }

        for (const auto& ph : lp_hitboxes) {
            int s = std::clamp((int)std::floor((ph.base.y + ph.height * 0.5f) / (float)Config::SUBCHUNK_SIZE), 0, Config::NUM_SUBCHUNKS - 1);
            if ((sub_mask & (1 << s)) != 0) {
                subchunks[s].p_hitboxes.push_back(ph);
            }
        }

        // Plantas colocadas manualmente por el jugador (SHAPE_PLANT)
        for (int s = 0; s < Config::NUM_SUBCHUNKS; ++s) {
            if ((sub_mask & (1 << s)) == 0) continue;
            int y_start = s * Config::SUBCHUNK_SIZE;
            int y_end = std::min(GRID_Y, (s + 1) * Config::SUBCHUNK_SIZE);
            for (int lz = 0; lz < Config::CHUNK_SIZE; ++lz) {
                for (int ly = y_start; ly < y_end; ++ly) {
                    for (int lx = 0; lx < Config::CHUNK_SIZE; ++lx) {
                        uint8_t pb = voxels_ptr[get_idx(lx, ly, lz)].block;
                        if (!Config::is_plant_block(pb)) continue;

                        if (Config::is_wheat_crop(pb)) {
                            const BlockType& bt = Config::BLOCKS.at(pb);
                            float tw = 1.0f / (float)Config::TILES_ATLAS_COLS;
                            float th = 1.0f / (float)Config::TILES_ATLAS_ROWS;
                            float sway = bt.is_waving ? 10.0f : 0.0f;
                            float u0 = bt.tex_x * tw;
                            float v0 = ((float)Config::TILES_ATLAS_ROWS - 1.0f - (float)bt.tex_y) * th;
                            float u1 = u0 + tw;
                            float v1 = v0 + th;
                            float u_mid = (u0 + u1) * 0.5f;

                            float p_h = 0.34f;
                            if (pb == Config::WHEAT_STAGE_1) p_h = 0.54f;
                            else if (pb == Config::WHEAT_STAGE_2) p_h = 0.76f;
                            else if (pb == Config::WHEAT_STAGE_3) p_h = 0.94f;

                            auto col_y = [&](int ix, int iz) -> float {
                                int dx = 0, dz = 0;
                                if (ix < 0) { dx = -1; ix += Config::CHUNK_SIZE; }
                                else if (ix > Config::CHUNK_SIZE) { dx = 1; ix -= Config::CHUNK_SIZE; }
                                if (iz < 0) { dz = -1; iz += Config::CHUNK_SIZE; }
                                else if (iz > Config::CHUNK_SIZE) { dz = 1; iz -= Config::CHUNK_SIZE; }
                                const Config::VoxelData* vp = l_cache.chunks[dx + 1][dz + 1];
                                if (!vp) {
                                    vp = voxels_ptr;
                                    ix = std::clamp(ix, 0, Config::CHUNK_SIZE);
                                    iz = std::clamp(iz, 0, Config::CHUNK_SIZE);
                                }
                                int y_top = std::min(GRID_Y - 1, ly + 1);
                                int y_bot = std::max(1, ly - 2);
                                for (int y = y_top; y >= y_bot; --y) {
                                    float d_hi = vp[get_idx(ix, y, iz)].density;
                                    float d_lo = vp[get_idx(ix, y - 1, iz)].density;
                                    if (d_lo >= Config::ISO_SURFACE && d_hi < Config::ISO_SURFACE && std::abs(d_hi - d_lo) > 1e-4f) {
                                        return static_cast<float>(y - 1) + (Config::ISO_SURFACE - d_lo) / (d_hi - d_lo) - 0.03f;
                                    }
                                }
                                return (float)ly - 0.5f;
                            };

                            auto sample_crop_ground_y = [&](float fx, float fz) -> float {
                                int ix0 = (int)std::floor(fx);
                                int iz0 = (int)std::floor(fz);
                                float tx = fx - (float)ix0;
                                float tz = fz - (float)iz0;
                                float y00 = col_y(ix0, iz0);
                                float y10 = col_y(ix0 + 1, iz0);
                                float y01 = col_y(ix0, iz0 + 1);
                                float y11 = col_y(ix0 + 1, iz0 + 1);
                                float y0 = y00 + (y10 - y00) * tx;
                                float y1 = y01 + (y11 - y01) * tx;
                                return y0 + (y1 - y0) * tz;
                            };

                            float wx0 = static_cast<float>(cx * Config::CHUNK_SIZE);
                            float wz0 = static_cast<float>(cz * Config::CHUNK_SIZE);
                            auto plant_light = VoxelLighting::sample_smooth_light(
                                local_light_grid.data(), CHUNK_SIZE + 1, GRID_Y, CHUNK_SIZE + 1,
                                (float)lx, (float)ly + 0.35f, (float)lz, { 0, 1, 0 });
                            Vector3 nor = { 1.0f, plant_light.sunlight, plant_light.blocklight };

                            float min_y = 1e9f;
                            float max_y = -1e9f;
                            auto emit_seg = [&](float fx0, float fz0, float fx1, float fz1, float ua, float ub) {
                                float gy0 = sample_crop_ground_y(fx0, fz0);
                                float gy1 = sample_crop_ground_y(fx1, fz1);
                                min_y = std::min(min_y, std::min(gy0, gy1));
                                max_y = std::max(max_y, std::max(gy0, gy1));
                                Vector3 v0w = { wx0 + fx0, gy0, wz0 + fz0 };
                                Vector3 v1w = { wx0 + fx1, gy1, wz0 + fz1 };
                                Vector3 v2w = { wx0 + fx1, gy1 + p_h, wz0 + fz1 };
                                Vector3 v3w = { wx0 + fx0, gy0 + p_h, wz0 + fz0 };
                                Vector2 uv0 = { ua, v1 };
                                Vector2 uv1 = { ub, v1 };
                                Vector2 uv2 = { ub + sway, v0 };
                                Vector2 uv3 = { ua + sway, v0 };
                                auto& ov = subchunks[s].p_vertices;
                                auto& on = subchunks[s].p_normals;
                                auto& ou = subchunks[s].p_uvs;
                                auto& oc = subchunks[s].p_colors;
                                ov.push_back(v0w); ov.push_back(v1w); ov.push_back(v2w);
                                ov.push_back(v0w); ov.push_back(v2w); ov.push_back(v3w);
                                for (int j = 0; j < 6; ++j) {
                                    on.push_back(nor);
                                    oc.push_back(WHITE);
                                }
                                ou.push_back(uv0); ou.push_back(uv1); ou.push_back(uv2);
                                ou.push_back(uv0); ou.push_back(uv2); ou.push_back(uv3);
                            };

                            auto emit_row = [&](float fx0, float fz0, float fx1, float fz1) {
                                float fm_x = (fx0 + fx1) * 0.5f;
                                float fm_z = (fz0 + fz1) * 0.5f;
                                emit_seg(fx0, fz0, fm_x, fm_z, u0, u_mid);
                                emit_seg(fm_x, fm_z, fx1, fz1, u_mid, u1);
                            };

                            // Rejilla "#" de 4 hileras adaptada a la superficie suave de Marching Cubes
                            const float off = 0.24f;
                            const float span = 0.44f;
                            emit_row((float)lx - off, (float)lz - span, (float)lx - off, (float)lz + span);
                            emit_row((float)lx + off, (float)lz - span, (float)lx + off, (float)lz + span);
                            emit_row((float)lx - span, (float)lz - off, (float)lx + span, (float)lz - off);
                            emit_row((float)lx - span, (float)lz + off, (float)lx + span, (float)lz + off);

                            PlantHitbox ph;
                            ph.base = { wx0 + (float)lx, min_y, wz0 + (float)lz };
                            ph.half_w = 0.44f;
                            ph.height = (max_y - min_y) + p_h;
                            ph.plant_id = pb;
                            ph.vx = static_cast<int16_t>(cx * Config::CHUNK_SIZE + lx);
                            ph.vy = static_cast<int16_t>(ly);
                            ph.vz = static_cast<int16_t>(cz * Config::CHUNK_SIZE + lz);
                            ph.is_placed = true;
                            subchunks[s].p_hitboxes.push_back(ph);
                            continue;
                        }

                        float d_hi = voxels_ptr[get_idx(lx, ly, lz)].density;
                        float d_lo = (ly > 0) ? voxels_ptr[get_idx(lx, ly - 1, lz)].density : 1.0f;
                        float base_y = (float)ly - 0.5f;
                        if (d_lo >= Config::ISO_SURFACE && d_hi < Config::ISO_SURFACE && std::abs(d_hi - d_lo) > 1e-4f) {
                            base_y = static_cast<float>(ly - 1) + (Config::ISO_SURFACE - d_lo) / (d_hi - d_lo) - 0.02f;
                        }
                        Vector3 base_pos = {
                            static_cast<float>(cx * Config::CHUNK_SIZE + lx),
                            base_y,
                            static_cast<float>(cz * Config::CHUNK_SIZE + lz)
                        };
                        Color p_col = (pb == Config::TALL_GRASS || pb == Config::FIREFLY_GRASS) ? grass_tint_cache[lz * CACHE_SIZE + lx] : WHITE;
                        float p_h = 0.80f;
                        float p_w = 0.40f;
                        if (pb == Config::RED_MUSHROOM || pb == Config::BROWN_MUSHROOM) p_h = 0.55f;
                        else if (pb == Config::DEAD_BUSH) p_h = 0.70f;
                        emit_plant_cross(pb, base_pos, p_col, p_h, p_w,
                                         cx * Config::CHUNK_SIZE + lx, ly, cz * CHUNK_SIZE + lz, true,
                                         subchunks[s].p_vertices, subchunks[s].p_normals,
                                         subchunks[s].p_uvs, subchunks[s].p_colors, subchunks[s].p_hitboxes);
                    }
                }
            }
        }

        for (size_t i = 0; i < lt_vertices.size(); i += 3) {
            float avg_y = (lt_vertices[i].y + lt_vertices[i+1].y + lt_vertices[i+2].y) / 3.0f;
            int s = std::clamp((int)std::floor(avg_y / (float)Config::SUBCHUNK_SIZE), 0, Config::NUM_SUBCHUNKS - 1);
            if ((sub_mask & (1 << s)) != 0) {
                subchunks[s].t_vertices.push_back(lt_vertices[i]);
                subchunks[s].t_vertices.push_back(lt_vertices[i+1]);
                subchunks[s].t_vertices.push_back(lt_vertices[i+2]);

                subchunks[s].t_normals.push_back(lt_normals[i]);
                subchunks[s].t_normals.push_back(lt_normals[i+1]);
                subchunks[s].t_normals.push_back(lt_normals[i+2]);

                subchunks[s].t_uvs.push_back(lt_uvs[i]);
                subchunks[s].t_uvs.push_back(lt_uvs[i+1]);
                subchunks[s].t_uvs.push_back(lt_uvs[i+2]);

                subchunks[s].t_uvs2.push_back(lt_uvs2[i]);
                subchunks[s].t_uvs2.push_back(lt_uvs2[i+1]);
                subchunks[s].t_uvs2.push_back(lt_uvs2[i+2]);

                subchunks[s].t_colors.push_back(lt_colors[i]);
                subchunks[s].t_colors.push_back(lt_colors[i+1]);
                subchunks[s].t_colors.push_back(lt_colors[i+2]);
            }
        }
    }

    const Config::VoxelData* n_data[4] = {nullptr, nullptr, nullptr, nullptr};
    if (neighbors[1][0]) n_data[0] = neighbors[1][0]->voxels.data();
    if (neighbors[1][2]) n_data[1] = neighbors[1][2]->voxels.data();
    if (neighbors[0][1]) n_data[2] = neighbors[0][1]->voxels.data();
    if (neighbors[2][1]) n_data[3] = neighbors[2][1]->voxels.data();
    build_construction_mesh(voxels_ptr, local_light_grid.data(), sub_mask,
                            n_data[0], n_data[1], n_data[2], n_data[3],
                            grass_tint_cache.data(), foliage_tint_cache.data());
    build_water_mesh(voxels_ptr, lod, sub_mask, local_light_grid.data(), neighbors);
    compute_subchunk_visibility(voxels_ptr, sub_mask);
    {
        std::lock_guard<std::mutex> lock(mesh_mutex);
        light_grid = std::move(local_light_grid);
    }
}

void Chunk::compute_subchunk_visibility(const Config::VoxelData* voxels_ptr, uint8_t sub_mask) {
    if (!voxels_ptr) return;

    // Lookup rápido de bits (0..14) para pares de caras (f1, f2) con f1,f2 en 0..5:
    // 0=-X, 1=+X, 2=-Y, 3=+Y, 4=-Z, 5=+Z
    static constexpr uint8_t PAIR_BIT[6][6] = {
        { 255,   0,   1,   2,   3,   4 },
        {   0, 255,   5,   6,   7,   8 },
        {   1,   5, 255,   9,  10,  11 },
        {   2,   6,   9, 255,  12,  13 },
        {   3,   7,  10,  12, 255,  14 },
        {   4,   8,  11,  13,  14, 255 }
    };

    bool opaque_cube_lut[256] = {};
    bool terrain_solid_lut[256] = {};
    for (const auto& [id, bt] : Config::BLOCKS) {
        if (bt.shape == Config::SHAPE_CUBE && !bt.transparent) {
            opaque_cube_lut[id] = true;
        }
        if (bt.shape == Config::SHAPE_TERRAIN) {
            terrain_solid_lut[id] = true;
        }
    }

    constexpr int S = Config::SUBCHUNK_SIZE; // 16
    constexpr int CELL_COUNT = S * S * S;    // 4096

    for (int s = 0; s < Config::NUM_SUBCHUNKS; ++s) {
        if ((sub_mask & (1 << s)) == 0) continue;

        int y0 = s * S;
        uint8_t opaque[CELL_COUNT] = {};
        int opaque_count = 0;

        for (int ly = 0; ly < S; ++ly) {
            int wy = y0 + ly;
            bool can_mc = (wy + 1 < Config::GRID_Y);
            for (int lz = 0; lz < S; ++lz) {
                for (int lx = 0; lx < S; ++lx) {
                    const Config::VoxelData& v = voxels_ptr[get_idx(lx, wy, lz)];
                    bool is_op = false;
                    if (v.block != Config::AIR && opaque_cube_lut[v.block]) {
                        is_op = true;
                    } else if (can_mc) {
                        // Solo es opaca la celda MC si TODAS sus 8 esquinas son terreno solido (>= ISO_SURFACE).
                        // Las pendientes o bordes de cuevas siempre tienen alguna esquina < ISO_SURFACE -> transparentes al BFS.
                        bool all8 = true;
                        for (int dy = 0; dy <= 1 && all8; ++dy) {
                            for (int dz = 0; dz <= 1 && all8; ++dz) {
                                for (int dx = 0; dx <= 1; ++dx) {
                                    const Config::VoxelData& c = voxels_ptr[get_idx(lx + dx, wy + dy, lz + dz)];
                                    if (c.block == Config::AIR || !terrain_solid_lut[c.block] || c.density < Config::ISO_SURFACE) {
                                        all8 = false;
                                        break;
                                    }
                                }
                            }
                        }
                        is_op = all8;
                    }
                    int cell_idx = (ly * S + lz) * S + lx;
                    if (is_op) {
                        opaque[cell_idx] = 1;
                        ++opaque_count;
                    }
                }
            }
        }

        if (opaque_count == CELL_COUNT) {
            subchunk_vis_graph[s].store(0u, std::memory_order_relaxed);
            continue;
        }
        if (opaque_count == 0) {
            subchunk_vis_graph[s].store(0xFFFFu, std::memory_order_relaxed);
            continue;
        }

        uint8_t visited[CELL_COUNT] = {};
        uint16_t queue[CELL_COUNT];
        uint16_t vis_bits = 0;

        for (int start = 0; start < CELL_COUNT; ++start) {
            if (opaque[start] || visited[start]) continue;

            int head = 0, tail = 0;
            queue[tail++] = static_cast<uint16_t>(start);
            visited[start] = 1;
            uint8_t touched_faces = 0;

            while (head < tail) {
                int idx = queue[head++];
                int lx = idx & 15;
                int lz = (idx >> 4) & 15;
                int ly = (idx >> 8) & 15;

                if (lx == 0)      touched_faces |= (1u << 0);
                if (lx == S - 1)  touched_faces |= (1u << 1);
                if (ly == 0)      touched_faces |= (1u << 2);
                if (ly == S - 1)  touched_faces |= (1u << 3);
                if (lz == 0)      touched_faces |= (1u << 4);
                if (lz == S - 1)  touched_faces |= (1u << 5);

                auto try_push = [&](int nidx) {
                    if (!opaque[nidx] && !visited[nidx]) {
                        visited[nidx] = 1;
                        queue[tail++] = static_cast<uint16_t>(nidx);
                    }
                };
                if (lx > 0)     try_push(idx - 1);
                if (lx < S - 1) try_push(idx + 1);
                if (lz > 0)     try_push(idx - S);
                if (lz < S - 1) try_push(idx + S);
                if (ly > 0)     try_push(idx - S * S);
                if (ly < S - 1) try_push(idx + S * S);
            }

            for (int f1 = 0; f1 < 6; ++f1) {
                if (!(touched_faces & (1u << f1))) continue;
                for (int f2 = f1 + 1; f2 < 6; ++f2) {
                    if (touched_faces & (1u << f2)) {
                        vis_bits |= static_cast<uint16_t>(1u << PAIR_BIT[f1][f2]);
                    }
                }
            }
        }

        subchunk_vis_graph[s].store(vis_bits, std::memory_order_relaxed);
    }
}

void Chunk::build_construction_mesh(const Config::VoxelData* voxels_ptr, const uint8_t* light_grid, uint8_t sub_mask,
                                     const Config::VoxelData* n_north, const Config::VoxelData* n_south,
                                     const Config::VoxelData* n_west, const Config::VoxelData* n_east,
                                     const Color* grass_tint_cache, const Color* foliage_tint_cache) {
    int min_sub = 0;
    while (min_sub < Config::NUM_SUBCHUNKS && !(sub_mask & (1 << min_sub))) min_sub++;
    int max_sub = Config::NUM_SUBCHUNKS - 1;
    while (max_sub >= 0 && !(sub_mask & (1 << max_sub))) max_sub--;
    if (min_sub > max_sub) return;

    int ly_start = min_sub * Config::SUBCHUNK_SIZE;
    int ly_end = (max_sub + 1) * Config::SUBCHUNK_SIZE;

    std::vector<Vector3> lb_vertices, lb_normals;
    std::vector<Vector2> lb_uvs, lb_uvs2;
    std::vector<Color> lb_colors;

    std::vector<Vector3> lt_vertices, lt_normals;
    std::vector<Vector2> lt_uvs, lt_uvs2;
    std::vector<Color> lt_colors;

    lb_vertices.reserve(512);
    lb_normals.reserve(512);
    lb_uvs.reserve(512);
    lb_uvs2.reserve(512);
    lb_colors.reserve(512);
    
    lt_vertices.reserve(512);
    lt_normals.reserve(512);
    lt_uvs.reserve(512);
    lt_uvs2.reserve(512);
    lt_colors.reserve(512);

    float tw = 1.0f / (float)Config::TILES_ATLAS_COLS;
    float th = 1.0f / (float)Config::TILES_ATLAS_ROWS;

    auto get_face_uv = [&](int tx, int ty) -> std::array<Vector2, 4> {
        float u0 = (float)tx * tw;
        float v0 = ((float)Config::TILES_ATLAS_ROWS - 1.0f - (float)ty) * th;
        float u1 = u0 + tw;
        float v1 = v0 + th;
        return { Vector2{u0, v1}, Vector2{u1, v1}, Vector2{u1, v0}, Vector2{u0, v0} };
    };

    auto get_face_sub_uv = [&](int tx, int ty, float u0_16, float v0_16, float u1_16, float v1_16) -> std::array<Vector2, 4> {
        return Config::get_tile_uv(tx, ty, u0_16 / 16.0f, v0_16 / 16.0f, u1_16 / 16.0f, v1_16 / 16.0f);
    };

    auto is_opaque_cube = [&](int x, int y, int z) -> bool {
        if (y < 0 || y >= Config::GRID_Y) return false;
        if (x >= 0 && x <= Config::CHUNK_SIZE && z >= 0 && z <= Config::CHUNK_SIZE) {
            int idx = get_idx(x, y, z);
            uint8_t b = voxels_ptr[idx].block;
            if (b == Config::AIR || Config::is_fluid_block(b)) return false;
            if (Config::BLOCKS.find(b) == Config::BLOCKS.end()) return false;
            const auto& nb_t = Config::BLOCKS.at(b);
            return (nb_t.shape == Config::SHAPE_CUBE && !nb_t.transparent);
        }
        // Cross-chunk lookup
        const Config::VoxelData* n_ptr = nullptr;
        int lx = x, lz = z;
        if (x < 0) { n_ptr = n_west; lx = x + Config::CHUNK_SIZE; }
        else if (x > Config::CHUNK_SIZE) { n_ptr = n_east; lx = x - Config::CHUNK_SIZE; }
        if (z < 0) { n_ptr = n_north; lz = z + Config::CHUNK_SIZE; }
        else if (z > Config::CHUNK_SIZE) { n_ptr = n_south; lz = z - Config::CHUNK_SIZE; }
        if (!n_ptr) return false;
        int idx = y * (Config::CHUNK_SIZE + 1) * (Config::CHUNK_SIZE + 1) + lz * (Config::CHUNK_SIZE + 1) + lx;
        uint8_t b = n_ptr[idx].block;
        if (b == Config::AIR || Config::is_fluid_block(b)) return false;
        if (Config::BLOCKS.find(b) == Config::BLOCKS.end()) return false;
        const auto& nb_t = Config::BLOCKS.at(b);
        return (nb_t.shape == Config::SHAPE_CUBE && !nb_t.transparent);
    };

    auto is_same_block = [&](int x, int y, int z, uint8_t self_b) -> bool {
        if (y < 0 || y >= Config::GRID_Y) return false;
        if (x >= 0 && x <= Config::CHUNK_SIZE && z >= 0 && z <= Config::CHUNK_SIZE) {
            int idx = get_idx(x, y, z);
            return (voxels_ptr[idx].block == self_b);
        }
        const Config::VoxelData* n_ptr = nullptr;
        int lx = x, lz = z;
        if (x < 0) { n_ptr = n_west; lx = x + Config::CHUNK_SIZE; }
        else if (x > Config::CHUNK_SIZE) { n_ptr = n_east; lx = x - Config::CHUNK_SIZE; }
        if (z < 0) { n_ptr = n_north; lz = z + Config::CHUNK_SIZE; }
        else if (z > Config::CHUNK_SIZE) { n_ptr = n_south; lz = z - Config::CHUNK_SIZE; }
        if (!n_ptr) return false;
        int idx = y * (Config::CHUNK_SIZE + 1) * (Config::CHUNK_SIZE + 1) + lz * (Config::CHUNK_SIZE + 1) + lx;
        return (n_ptr[idx].block == self_b);
    };

    auto is_solid_block = [&](int x, int y, int z) -> bool {
        if (y < 0 || y >= Config::GRID_Y) return false;
        if (x >= 0 && x <= Config::CHUNK_SIZE && z >= 0 && z <= Config::CHUNK_SIZE) {
            int idx = get_idx(x, y, z);
            uint8_t b = voxels_ptr[idx].block;
            return (b != Config::AIR && !Config::is_fluid_block(b));
        }
        const Config::VoxelData* n_ptr = nullptr;
        int lx = x, lz = z;
        if (x < 0) { n_ptr = n_west; lx = x + Config::CHUNK_SIZE; }
        else if (x > Config::CHUNK_SIZE) { n_ptr = n_east; lx = x - Config::CHUNK_SIZE; }
        if (z < 0) { n_ptr = n_north; lz = z + Config::CHUNK_SIZE; }
        else if (z > Config::CHUNK_SIZE) { n_ptr = n_south; lz = z - Config::CHUNK_SIZE; }
        if (!n_ptr) return false;
        int idx = y * (Config::CHUNK_SIZE + 1) * (Config::CHUNK_SIZE + 1) + lz * (Config::CHUNK_SIZE + 1) + lx;
        uint8_t b = n_ptr[idx].block;
        return (b != Config::AIR && !Config::is_fluid_block(b));
    };

    auto calc_ao = [&](bool s1, bool s2, bool c) -> float {
        int level = (s1 && s2) ? 0 : 3 - (s1 + s2 + c);
        return 0.78f + 0.0733f * (float)level;
    };

    auto is_solid_terrain_at = [&](int x, int y, int z) -> bool {
        if (y < 0 || y >= Config::GRID_Y) return false;
        const Config::VoxelData* ptr = nullptr;
        int lx = x, lz = z;
        if (x >= 0 && x <= Config::CHUNK_SIZE && z >= 0 && z <= Config::CHUNK_SIZE) {
            ptr = voxels_ptr;
        } else {
            if (x < 0) { ptr = n_west; lx = x + Config::CHUNK_SIZE; }
            else if (x > Config::CHUNK_SIZE) { ptr = n_east; lx = x - Config::CHUNK_SIZE; }
            if (z < 0) { ptr = n_north; lz = z + Config::CHUNK_SIZE; }
            else if (z > Config::CHUNK_SIZE) { ptr = n_south; lz = z - Config::CHUNK_SIZE; }
            if (!ptr || lx < 0 || lx > Config::CHUNK_SIZE || lz < 0 || lz > Config::CHUNK_SIZE) return false;
        }
        const auto& v = ptr[y * (Config::CHUNK_SIZE + 1) * (Config::CHUNK_SIZE + 1) + lz * (Config::CHUNK_SIZE + 1) + lx];
        if (v.block == Config::AIR || Config::is_fluid_block(v.block) || v.density < Config::ISO_SURFACE) return false;
        auto it = Config::BLOCKS.find(v.block);
        return (it != Config::BLOCKS.end() && it->second.shape == Config::SHAPE_TERRAIN);
    };

    auto sample_face_light = [&](int lx, int ly, int lz, int nx, int ny, int nz) -> VoxelLighting::LightSample {
        auto self_ls = VoxelLighting::sample_block_face_light(light_grid, CHUNK_SIZE + 1, GRID_Y, CHUNK_SIZE + 1, lx, ly, lz);
        if (is_opaque_cube(nx, ny, nz)) {
            return self_ls;
        }
        auto n_ls = VoxelLighting::sample_block_face_light(light_grid, CHUNK_SIZE + 1, GRID_Y, CHUNK_SIZE + 1, nx, ny, nz);
        float sun = std::max(self_ls.sunlight, n_ls.sunlight);
        float blk = std::max(self_ls.blocklight, n_ls.blocklight);

        // Bloques de terreno suave (Marching Cubes) tienen light_filter=15 pero no cubren
        // toda la celda; muestrear aire tangente evita el cuadro negro bajo troncos/bordes.
        if (is_solid_terrain_at(nx, ny, nz)) {
            int t1x = 0, t1y = 0, t1z = 0;
            int t2x = 0, t2y = 0, t2z = 0;
            if (ny != ly)      { t1x = 1; t2z = 1; }
            else if (nx != lx) { t1y = 1; t2z = 1; }
            else               { t1x = 1; t2y = 1; }

            auto try_tangent = [&](int tx, int ty, int tz, float scale, float& out_sun, float& out_blk) {
                if (ty < 0 || ty >= GRID_Y || tx < 0 || tx > CHUNK_SIZE || tz < 0 || tz > CHUNK_SIZE) return;
                if (is_opaque_cube(tx, ty, tz) || is_solid_terrain_at(tx, ty, tz)) return;
                auto tls = VoxelLighting::sample_block_face_light(light_grid, CHUNK_SIZE + 1, GRID_Y, CHUNK_SIZE + 1, tx, ty, tz);
                out_sun = std::max(out_sun, tls.sunlight * scale);
                out_blk = std::max(out_blk, tls.blocklight * scale);
            };

            float t_sun = 0.0f, t_blk = 0.0f;
            try_tangent(nx + t1x, ny + t1y, nz + t1z, 0.90f, t_sun, t_blk);
            try_tangent(nx - t1x, ny - t1y, nz - t1z, 0.90f, t_sun, t_blk);
            try_tangent(nx + t2x, ny + t2y, nz + t2z, 0.90f, t_sun, t_blk);
            try_tangent(nx - t2x, ny - t2y, nz - t2z, 0.90f, t_sun, t_blk);
            if (t_sun == 0.0f && t_blk == 0.0f) {
                try_tangent(nx + t1x + t2x, ny + t1y + t2y, nz + t1z + t2z, 0.85f, t_sun, t_blk);
                try_tangent(nx + t1x - t2x, ny + t1y - t2y, nz + t1z - t2z, 0.85f, t_sun, t_blk);
                try_tangent(nx - t1x + t2x, ny - t1y + t2y, nz - t1z + t2z, 0.85f, t_sun, t_blk);
                try_tangent(nx - t1x - t2x, ny - t1y - t2y, nz - t1z - t2z, 0.85f, t_sun, t_blk);
            }
            sun = std::max(sun, t_sun);
            blk = std::max(blk, t_blk);
        }
        return { sun, blk };
    };

    auto add_quad = [&](Vector3 v0, Vector3 v1, Vector3 v2, Vector3 v3, float ao0, float ao1, float ao2, float ao3, float sun, float block, int tx, int ty, bool is_trans = false) {
        auto uvs = get_face_uv(tx, ty);
        Color white = { 255, 255, 255, 255 };
        
        auto& v_vec = is_trans ? lt_vertices : lb_vertices;
        auto& n_vec = is_trans ? lt_normals : lb_normals;
        auto& u_vec = is_trans ? lt_uvs : lb_uvs;
        auto& c_vec = is_trans ? lt_colors : lb_colors;

        // Triangle 1: v0, v1, v2
        v_vec.push_back(v0); v_vec.push_back(v1); v_vec.push_back(v2);
        n_vec.push_back({ ao0, sun, block }); n_vec.push_back({ ao1, sun, block }); n_vec.push_back({ ao2, sun, block });
        u_vec.push_back(uvs[0]); u_vec.push_back(uvs[1]); u_vec.push_back(uvs[2]);
        c_vec.push_back(white); c_vec.push_back(white); c_vec.push_back(white);

        // Triangle 2: v0, v2, v3
        v_vec.push_back(v0); v_vec.push_back(v2); v_vec.push_back(v3);
        n_vec.push_back({ ao0, sun, block }); n_vec.push_back({ ao2, sun, block }); n_vec.push_back({ ao3, sun, block });
        u_vec.push_back(uvs[0]); u_vec.push_back(uvs[2]); u_vec.push_back(uvs[3]);
        c_vec.push_back(white); c_vec.push_back(white); c_vec.push_back(white);

        if (!is_trans) {
            lb_uvs2.push_back(uvs[0]); lb_uvs2.push_back(uvs[1]); lb_uvs2.push_back(uvs[2]);
            lb_uvs2.push_back(uvs[0]); lb_uvs2.push_back(uvs[2]); lb_uvs2.push_back(uvs[3]);
        }
    };

    auto add_quad_sub = [&](Vector3 v0, Vector3 v1, Vector3 v2, Vector3 v3, float ao0, float ao1, float ao2, float ao3, float sun, float block, int tx, int ty, float u0_16, float v0_16, float u1_16, float v1_16, bool is_trans = false) {
        auto uvs = get_face_sub_uv(tx, ty, u0_16, v0_16, u1_16, v1_16);
        Color white = { 255, 255, 255, 255 };
        
        auto& v_vec = is_trans ? lt_vertices : lb_vertices;
        auto& n_vec = is_trans ? lt_normals : lb_normals;
        auto& u_vec = is_trans ? lt_uvs : lb_uvs;
        auto& c_vec = is_trans ? lt_colors : lb_colors;

        // Triangle 1: v0, v1, v2
        v_vec.push_back(v0); v_vec.push_back(v1); v_vec.push_back(v2);
        n_vec.push_back({ ao0, sun, block }); n_vec.push_back({ ao1, sun, block }); n_vec.push_back({ ao2, sun, block });
        u_vec.push_back(uvs[0]); u_vec.push_back(uvs[1]); u_vec.push_back(uvs[2]);
        c_vec.push_back(white); c_vec.push_back(white); c_vec.push_back(white);

        // Triangle 2: v0, v2, v3
        v_vec.push_back(v0); v_vec.push_back(v2); v_vec.push_back(v3);
        n_vec.push_back({ ao0, sun, block }); n_vec.push_back({ ao2, sun, block }); n_vec.push_back({ ao3, sun, block });
        u_vec.push_back(uvs[0]); u_vec.push_back(uvs[2]); u_vec.push_back(uvs[3]);
        c_vec.push_back(white); c_vec.push_back(white); c_vec.push_back(white);

        if (!is_trans) {
            lb_uvs2.push_back(uvs[0]); lb_uvs2.push_back(uvs[1]); lb_uvs2.push_back(uvs[2]);
            lb_uvs2.push_back(uvs[0]); lb_uvs2.push_back(uvs[2]); lb_uvs2.push_back(uvs[3]);
        }
    };

    auto add_box = [&](int lx, int ly, int lz,
                       float x0, float y0, float z0, float x1, float y1, float z1,
                       int top_tx, int top_ty,
                       int bot_tx, int bot_ty,
                       int front_tx, int front_ty,
                       int back_tx, int back_ty,
                       int left_tx, int left_ty,
                       int right_tx, int right_ty,
                       bool cull_top = false, bool cull_bot = false,
                       bool cull_front = false, bool cull_back = false,
                       bool cull_left = false, bool cull_right = false,
                       bool is_custom_shape = false, bool is_trans = false) {
        if (!cull_top) {
            float ao0 = is_custom_shape ? 1.0f : calc_ao(is_solid_block(lx-1, ly+1, lz), is_solid_block(lx, ly+1, lz+1), is_solid_block(lx-1, ly+1, lz+1));
            float ao1 = is_custom_shape ? 1.0f : calc_ao(is_solid_block(lx+1, ly+1, lz), is_solid_block(lx, ly+1, lz+1), is_solid_block(lx+1, ly+1, lz+1));
            float ao2 = is_custom_shape ? 1.0f : calc_ao(is_solid_block(lx+1, ly+1, lz), is_solid_block(lx, ly+1, lz-1), is_solid_block(lx+1, ly+1, lz-1));
            float ao3 = is_custom_shape ? 1.0f : calc_ao(is_solid_block(lx-1, ly+1, lz), is_solid_block(lx, ly+1, lz-1), is_solid_block(lx-1, ly+1, lz-1));
            auto ls = sample_face_light(lx, ly, lz, lx, ly+1, lz);
            add_quad({x0, y1, z1}, {x1, y1, z1}, {x1, y1, z0}, {x0, y1, z0}, ao0, ao1, ao2, ao3, ls.sunlight, ls.blocklight, top_tx, top_ty, is_trans);
        }
        if (!cull_bot) {
            float ao0 = is_custom_shape ? 1.0f : calc_ao(is_solid_block(lx-1, ly-1, lz), is_solid_block(lx, ly-1, lz-1), is_solid_block(lx-1, ly-1, lz-1));
            float ao1 = is_custom_shape ? 1.0f : calc_ao(is_solid_block(lx+1, ly-1, lz), is_solid_block(lx, ly-1, lz-1), is_solid_block(lx+1, ly-1, lz-1));
            float ao2 = is_custom_shape ? 1.0f : calc_ao(is_solid_block(lx+1, ly-1, lz), is_solid_block(lx, ly-1, lz+1), is_solid_block(lx+1, ly-1, lz+1));
            float ao3 = is_custom_shape ? 1.0f : calc_ao(is_solid_block(lx-1, ly-1, lz), is_solid_block(lx, ly-1, lz+1), is_solid_block(lx-1, ly-1, lz+1));
            auto ls = sample_face_light(lx, ly, lz, lx, ly-1, lz);
            add_quad({x0, y0, z0}, {x1, y0, z0}, {x1, y0, z1}, {x0, y0, z1}, ao0, ao1, ao2, ao3, ls.sunlight, ls.blocklight, bot_tx, bot_ty, is_trans);
        }
        if (!cull_front) {
            float ao0 = is_custom_shape ? 1.0f : calc_ao(is_solid_block(lx-1, ly, lz+1), is_solid_block(lx, ly-1, lz+1), is_solid_block(lx-1, ly-1, lz+1));
            float ao1 = is_custom_shape ? 1.0f : calc_ao(is_solid_block(lx+1, ly, lz+1), is_solid_block(lx, ly-1, lz+1), is_solid_block(lx+1, ly-1, lz+1));
            float ao2 = is_custom_shape ? 1.0f : calc_ao(is_solid_block(lx+1, ly, lz+1), is_solid_block(lx, ly+1, lz+1), is_solid_block(lx+1, ly+1, lz+1));
            float ao3 = is_custom_shape ? 1.0f : calc_ao(is_solid_block(lx-1, ly, lz+1), is_solid_block(lx, ly+1, lz+1), is_solid_block(lx-1, ly+1, lz+1));
            auto ls = sample_face_light(lx, ly, lz, lx, ly, lz+1);
            add_quad({x0, y0, z1}, {x1, y0, z1}, {x1, y1, z1}, {x0, y1, z1}, ao0, ao1, ao2, ao3, ls.sunlight, ls.blocklight, front_tx, front_ty, is_trans);
        }
        if (!cull_back) {
            float ao0 = is_custom_shape ? 1.0f : calc_ao(is_solid_block(lx+1, ly, lz-1), is_solid_block(lx, ly-1, lz-1), is_solid_block(lx+1, ly-1, lz-1));
            float ao1 = is_custom_shape ? 1.0f : calc_ao(is_solid_block(lx-1, ly, lz-1), is_solid_block(lx, ly-1, lz-1), is_solid_block(lx-1, ly-1, lz-1));
            float ao2 = is_custom_shape ? 1.0f : calc_ao(is_solid_block(lx-1, ly, lz-1), is_solid_block(lx, ly+1, lz-1), is_solid_block(lx-1, ly+1, lz-1));
            float ao3 = is_custom_shape ? 1.0f : calc_ao(is_solid_block(lx+1, ly, lz-1), is_solid_block(lx, ly+1, lz-1), is_solid_block(lx+1, ly+1, lz-1));
            auto ls = sample_face_light(lx, ly, lz, lx, ly, lz-1);
            add_quad({x1, y0, z0}, {x0, y0, z0}, {x0, y1, z0}, {x1, y1, z0}, ao0, ao1, ao2, ao3, ls.sunlight, ls.blocklight, back_tx, back_ty, is_trans);
        }
        if (!cull_right) {
            float ao0 = is_custom_shape ? 1.0f : calc_ao(is_solid_block(lx+1, ly-1, lz), is_solid_block(lx+1, ly, lz-1), is_solid_block(lx+1, ly-1, lz-1));
            float ao1 = is_custom_shape ? 1.0f : calc_ao(is_solid_block(lx+1, ly-1, lz), is_solid_block(lx+1, ly, lz+1), is_solid_block(lx+1, ly-1, lz+1));
            float ao2 = is_custom_shape ? 1.0f : calc_ao(is_solid_block(lx+1, ly+1, lz), is_solid_block(lx+1, ly, lz+1), is_solid_block(lx+1, ly+1, lz+1));
            float ao3 = is_custom_shape ? 1.0f : calc_ao(is_solid_block(lx+1, ly+1, lz), is_solid_block(lx+1, ly, lz-1), is_solid_block(lx+1, ly+1, lz-1));
            auto ls = sample_face_light(lx, ly, lz, lx+1, ly, lz);
            add_quad({x1, y0, z1}, {x1, y0, z0}, {x1, y1, z0}, {x1, y1, z1}, ao0, ao1, ao2, ao3, ls.sunlight, ls.blocklight, right_tx, right_ty, is_trans);
        }
        if (!cull_left) {
            float ao0 = is_custom_shape ? 1.0f : calc_ao(is_solid_block(lx-1, ly-1, lz), is_solid_block(lx-1, ly, lz+1), is_solid_block(lx-1, ly-1, lz+1));
            float ao1 = is_custom_shape ? 1.0f : calc_ao(is_solid_block(lx-1, ly-1, lz), is_solid_block(lx-1, ly, lz-1), is_solid_block(lx-1, ly-1, lz-1));
            float ao2 = is_custom_shape ? 1.0f : calc_ao(is_solid_block(lx-1, ly+1, lz), is_solid_block(lx-1, ly, lz-1), is_solid_block(lx-1, ly+1, lz-1));
            float ao3 = is_custom_shape ? 1.0f : calc_ao(is_solid_block(lx-1, ly+1, lz), is_solid_block(lx-1, ly, lz+1), is_solid_block(lx-1, ly+1, lz+1));
            auto ls = sample_face_light(lx, ly, lz, lx-1, ly, lz);
            add_quad({x0, y0, z0}, {x0, y0, z1}, {x0, y1, z1}, {x0, y1, z0}, ao0, ao1, ao2, ao3, ls.sunlight, ls.blocklight, left_tx, left_ty, is_trans);
        }
    };

    auto get_neighbor_voxel_safe = [&](int x, int y, int z) -> Config::VoxelData {
        Config::VoxelData fallback{};
        fallback.block = Config::AIR;
        fallback.density = -1.0f;
        if (y < 0 || y >= Config::GRID_Y) return fallback;
        if (x >= 0 && x <= Config::CHUNK_SIZE && z >= 0 && z <= Config::CHUNK_SIZE) {
            return voxels_ptr[get_idx(x, y, z)];
        }
        bool oob_x = (x < 0 || x > Config::CHUNK_SIZE);
        bool oob_z = (z < 0 || z > Config::CHUNK_SIZE);
        if (oob_x && oob_z) { fallback.density = 0.0f; return fallback; }
        const Config::VoxelData* n_ptr = nullptr;
        int nx = x, nz = z;
        if (x < 0) { n_ptr = n_west; nx = x + Config::CHUNK_SIZE; }
        else if (x > Config::CHUNK_SIZE) { n_ptr = n_east; nx = x - Config::CHUNK_SIZE; }
        else if (z < 0) { n_ptr = n_north; nz = z + Config::CHUNK_SIZE; }
        else if (z > Config::CHUNK_SIZE) { n_ptr = n_south; nz = z - Config::CHUNK_SIZE; }
        if (!n_ptr) { fallback.density = 0.0f; return fallback; }
        return n_ptr[y * (Config::CHUNK_SIZE + 1) * (Config::CHUNK_SIZE + 1) + nz * (Config::CHUNK_SIZE + 1) + nx];
    };

    auto emit_foundation_skirt = [&](int lx, int ly, int lz, float gx, float gy, float gz, const Config::BlockType& bt, uint8_t rot) {
        if (ly < 1) return;
        bool eligible = (bt.shape == Config::SHAPE_CUBE || bt.shape == Config::SHAPE_GLASS ||
                         bt.shape == Config::SHAPE_STAIRS || bt.shape == Config::SHAPE_FURNACE ||
                         bt.shape == Config::SHAPE_CRAFTING_TABLE || bt.shape == Config::SHAPE_CHEST ||
                         bt.shape == Config::SHAPE_BED || (bt.shape == Config::SHAPE_DOOR && (rot & 8) == 0));
        if (!eligible) return;

        auto is_terr = [&](uint8_t b) -> bool {
            return b != Config::AIR && !Config::is_fluid_block(b) &&
                   Config::BLOCKS.count(b) && Config::BLOCKS.at(b).shape == Config::SHAPE_TERRAIN;
        };

        const auto& below_v = voxels_ptr[get_idx(lx, ly - 1, lz)];
        uint8_t below_b = below_v.block;
        if (!is_terr(below_b) || below_v.density < Config::ISO_SURFACE) return;

        bool already_flat = true;
        for (int dx = -1; dx <= 1 && already_flat; ++dx) {
            for (int dz = -1; dz <= 1; ++dz) {
                if (get_neighbor_voxel_safe(lx + dx, ly - 1, lz + dz).density < 0.999f) {
                    already_flat = false;
                    break;
                }
            }
        }
        if (already_flat) return;

        auto pick_corner_block = [&](int sx, int sz) -> uint8_t {
            auto chk = [&](int ox, int oy, int oz) -> uint8_t {
                Config::VoxelData v = get_neighbor_voxel_safe(lx + ox, oy, lz + oz);
                return (is_terr(v.block) && v.density >= Config::ISO_SURFACE) ? v.block : (uint8_t)Config::AIR;
            };
            uint8_t b = chk(sx, ly - 1, sz);
            if (b == Config::AIR) b = chk(sx, ly - 1, 0);
            if (b == Config::AIR) b = chk(0, ly - 1, sz);
            if (b == Config::AIR) b = chk(sx, ly - 2, sz);
            return (b != Config::AIR) ? b : below_b;
        };

        auto resolve_mat = [&](uint8_t mat_b, int& out_tx, int& out_ty, bool& out_foliage, bool& out_is_leaves) {
            const auto& mbt = Config::BLOCKS.at(mat_b);
            out_tx = mbt.tex_x;
            out_ty = mbt.tex_y;
            out_is_leaves = (mat_b == Config::LEAVES);
            out_foliage = mbt.is_grass || mbt.is_foliage || mat_b == Config::GRASS || out_is_leaves;
        };

        auto tint_for = [&](bool need_tint, bool leaves_hint) -> Color {
            Color c = { 255, 255, 255, 255 };
            if (!need_tint) return c;
            constexpr int CACHE_SIZE = Config::CHUNK_SIZE + 1;
            if (leaves_hint && foliage_tint_cache) {
                c = foliage_tint_cache[lz * CACHE_SIZE + lx];
            } else if (grass_tint_cache) {
                c = grass_tint_cache[lz * CACHE_SIZE + lx];
            }
            c.a = 255;
            return c;
        };

        bool full_footprint = (bt.shape != Config::SHAPE_CHEST);
        float sx0 = full_footprint ? gx : (gx + 1.0f / 16.0f);
        float sx1 = full_footprint ? (gx + 1.0f) : (gx + 15.0f / 16.0f);
        float sz0 = full_footprint ? gz : (gz + 1.0f / 16.0f);
        float sz1 = full_footprint ? (gz + 1.0f) : (gz + 15.0f / 16.0f);

        // Acampanar suavemente hacia afuera salvo en lados compartidos con otro bloque adyacente
        bool adj_s = full_footprint && is_opaque_cube(lx, ly, lz + 1);
        bool adj_n = full_footprint && is_opaque_cube(lx, ly, lz - 1);
        bool adj_e = full_footprint && is_opaque_cube(lx + 1, ly, lz);
        bool adj_w = full_footprint && is_opaque_cube(lx - 1, ly, lz);
        const float flare = full_footprint ? 0.28f : 0.14f;

        float bx0 = sx0 - (adj_w ? 0.0f : flare);
        float bx1 = sx1 + (adj_e ? 0.0f : flare);
        float bz0 = sz0 - (adj_n ? 0.0f : flare);
        float bz1 = sz1 + (adj_s ? 0.0f : flare);
        float sy1 = gy;
        float sy0 = gy - 1.0f;

        auto push_blend_quad = [&](Vector3 v0, Vector3 v1, Vector3 v2, Vector3 v3,
                                   uint8_t pri_b, uint8_t sec_b,
                                   uint8_t a0, uint8_t a1, uint8_t a2, uint8_t a3,
                                   float ao_bot, float ao_top, float sun, float blk) {
            int p_tx, p_ty, s_tx, s_ty;
            bool p_fol, p_lvs, s_fol, s_lvs;
            resolve_mat(pri_b, p_tx, p_ty, p_fol, p_lvs);
            resolve_mat(sec_b, s_tx, s_ty, s_fol, s_lvs);

            auto uv1 = get_face_uv(p_tx, p_ty);
            auto uv2 = get_face_uv(s_tx, s_ty);
            if (p_fol) { for (int k = 0; k < 4; ++k) uv1[k].y += 10.0f; }
            if (s_fol) { for (int k = 0; k < 4; ++k) uv2[k].y += 10.0f; }

            Color base_c = tint_for(p_fol || s_fol, p_lvs || s_lvs);
            Color c0 = base_c; c0.a = a0;
            Color c1 = base_c; c1.a = a1;
            Color c2 = base_c; c2.a = a2;
            Color c3 = base_c; c3.a = a3;

            lb_vertices.push_back(v0); lb_vertices.push_back(v1); lb_vertices.push_back(v2);
            lb_normals.push_back({ ao_bot, sun, blk }); lb_normals.push_back({ ao_bot, sun, blk }); lb_normals.push_back({ ao_top, sun, blk });
            lb_uvs.push_back(uv1[0]); lb_uvs.push_back(uv1[1]); lb_uvs.push_back(uv1[2]);
            lb_uvs2.push_back(uv2[0]); lb_uvs2.push_back(uv2[1]); lb_uvs2.push_back(uv2[2]);
            lb_colors.push_back(c0); lb_colors.push_back(c1); lb_colors.push_back(c2);

            lb_vertices.push_back(v0); lb_vertices.push_back(v2); lb_vertices.push_back(v3);
            lb_normals.push_back({ ao_bot, sun, blk }); lb_normals.push_back({ ao_top, sun, blk }); lb_normals.push_back({ ao_top, sun, blk });
            lb_uvs.push_back(uv1[0]); lb_uvs.push_back(uv1[2]); lb_uvs.push_back(uv1[3]);
            lb_uvs2.push_back(uv2[0]); lb_uvs2.push_back(uv2[2]); lb_uvs2.push_back(uv2[3]);
            lb_colors.push_back(c0); lb_colors.push_back(c2); lb_colors.push_back(c3);
        };

        auto add_skirt_side = [&](Vector3 v0, Vector3 v1, Vector3 v2, Vector3 v3,
                                  int nx, int nz, uint8_t b_left, uint8_t b_right) {
            auto ls_hi = sample_face_light(lx, ly, lz, nx, ly, nz);
            auto ls_lo = sample_face_light(lx, ly - 1, lz, nx, ly - 1, nz);
            float sun = std::max(ls_hi.sunlight, ls_lo.sunlight);
            float blk = std::max(ls_hi.blocklight, ls_lo.blocklight);

            uint8_t pri_b = below_b;
            uint8_t sec_b = (b_left != pri_b) ? b_left : ((b_right != pri_b) ? b_right : pri_b);
            uint8_t a0 = 255, a1 = 255, a2 = 255, a3 = 255;
            if (sec_b != pri_b) {
                if (b_left == sec_b)  { a0 = 0; a3 = 90; }
                if (b_right == sec_b) { a1 = 0; a2 = 90; }
            }
            push_blend_quad(v0, v1, v2, v3, pri_b, sec_b, a0, a1, a2, a3, 0.90f, 0.97f, sun, blk);
        };

        auto should_cull_side = [&](int nx, int nz) -> bool {
            if (!full_footprint) return false;
            if (is_opaque_cube(nx, ly - 1, nz)) return true;
            return get_neighbor_voxel_safe(nx, ly - 1, nz).density >= 0.999f && is_opaque_cube(nx, ly, nz);
        };

        uint8_t c_sw = pick_corner_block(-1, +1);
        uint8_t c_se = pick_corner_block(+1, +1);
        uint8_t c_ne = pick_corner_block(+1, -1);
        uint8_t c_nw = pick_corner_block(-1, -1);

        if (bt.transparent) {
            auto ls_top = sample_face_light(lx, ly, lz, lx, ly, lz);
            float ty = sy1 - 0.001f;
            uint8_t sec_top = below_b;
            for (uint8_t cb : { c_sw, c_se, c_ne, c_nw }) {
                if (cb != below_b) { sec_top = cb; break; }
            }
            uint8_t a_sw = (sec_top != below_b && c_sw == sec_top) ? 70 : 255;
            uint8_t a_se = (sec_top != below_b && c_se == sec_top) ? 70 : 255;
            uint8_t a_ne = (sec_top != below_b && c_ne == sec_top) ? 70 : 255;
            uint8_t a_nw = (sec_top != below_b && c_nw == sec_top) ? 70 : 255;
            push_blend_quad({ sx0, ty, sz1 }, { sx1, ty, sz1 }, { sx1, ty, sz0 }, { sx0, ty, sz0 },
                            below_b, sec_top, a_sw, a_se, a_ne, a_nw, 0.98f, 0.98f, ls_top.sunlight, ls_top.blocklight);
        }

        if (!should_cull_side(lx, lz + 1)) add_skirt_side({ bx0, sy0, bz1 }, { bx1, sy0, bz1 }, { sx1, sy1, sz1 }, { sx0, sy1, sz1 }, lx, lz + 1, c_sw, c_se);
        if (!should_cull_side(lx, lz - 1)) add_skirt_side({ bx1, sy0, bz0 }, { bx0, sy0, bz0 }, { sx0, sy1, sz0 }, { sx1, sy1, sz0 }, lx, lz - 1, c_ne, c_nw);
        if (!should_cull_side(lx + 1, lz)) add_skirt_side({ bx1, sy0, bz1 }, { bx1, sy0, bz0 }, { sx1, sy1, sz0 }, { sx1, sy1, sz1 }, lx + 1, lz, c_se, c_ne);
        if (!should_cull_side(lx - 1, lz)) add_skirt_side({ bx0, sy0, bz0 }, { bx0, sy0, bz1 }, { sx0, sy1, sz1 }, { sx0, sy1, sz0 }, lx - 1, lz, c_nw, c_sw);
    };

    for (int lz = 0; lz < Config::CHUNK_SIZE; ++lz) {
        for (int ly = ly_start; ly < ly_end; ++ly) {
            for (int lx = 0; lx < Config::CHUNK_SIZE; ++lx) {
                int idx = get_idx(lx, ly, lz);
                uint8_t b = voxels_ptr[idx].block;
                if (b == Config::AIR || b == Config::WATER) continue;
                if (Config::BLOCKS.find(b) == Config::BLOCKS.end()) continue;
                const auto& bt = Config::BLOCKS.at(b);
                if (bt.shape == Config::SHAPE_TERRAIN || bt.shape == Config::SHAPE_PLANT) continue;

                float gx = (float)(cx * Config::CHUNK_SIZE + lx) - 0.5f;
                float gy = (float)ly - 0.5f;
                float gz = (float)(cz * Config::CHUNK_SIZE + lz) - 0.5f;

                int def_tx = bt.tex_x, def_ty = bt.tex_y;
                uint8_t rot = voxels_ptr[idx].rotation;

                emit_foundation_skirt(lx, ly, lz, gx, gy, gz, bt, rot);

                if (bt.shape != Config::SHAPE_TORCH && !bt.elements.empty()) {
                    // Modelos 3D nativos definidos por JSON con rotacion
                    uint8_t elem_rot = rot & 3;

                    // Tabla de remapeo de caras: face_remap[rot][element_face] = world_face
                    // En modelos nativos, la cara frontal es SOUTH (3)
                    static const int face_remap[4][6] = {
                        {0, 1, 2, 3, 4, 5},  // rot=0: mira al Sur (+Z, hacia player)
                        {0, 1, 5, 4, 2, 3},  // rot=1: 90 CW -> mira al Oeste (-X, hacia player)
                        {0, 1, 3, 2, 5, 4},  // rot=2: 180° -> mira al Norte (-Z, hacia player)
                        {0, 1, 4, 5, 3, 2}   // rot=3: 270 CW -> mira al Este (+X, hacia player)
                    };

                    for (const auto& elem : bt.elements) {
                        // Rotar coordenadas from/to alrededor del eje Y (centro = 8 en espacio 0..16)
                        float fx0 = elem.from.x, fz0 = elem.from.z;
                        float fx1 = elem.to.x,   fz1 = elem.to.z;
                        switch (elem_rot) {
                            case 1: { float t = fx0; fx0 = 16.0f - fz0; fz0 = t; t = fx1; fx1 = 16.0f - fz1; fz1 = t; break; }
                            case 2: fx0 = 16.0f - fx0; fz0 = 16.0f - fz0; fx1 = 16.0f - fx1; fz1 = 16.0f - fz1; break;
                            case 3: { float t = fx0; fx0 = fz0; fz0 = 16.0f - t; t = fx1; fx1 = fz1; fz1 = 16.0f - t; break; }
                            default: break;
                        }
                        // Calcular bounding box rotado (Y no rota)
                        float rx0 = fx0 < fx1 ? fx0 : fx1, rx1 = fx0 < fx1 ? fx1 : fx0;
                        float ry0 = elem.from.y, ry1 = elem.to.y;
                        float rz0 = fz0 < fz1 ? fz0 : fz1, rz1 = fz0 < fz1 ? fz1 : fz0;
                        // Coordenadas world-space
                        float ex0 = gx + rx0 / 16.0f, ey0 = gy + ry0 / 16.0f, ez0 = gz + rz0 / 16.0f;
                        float ex1 = gx + rx1 / 16.0f, ey1 = gy + ry1 / 16.0f, ez1 = gz + rz1 / 16.0f;

                        // Renderizar cada cara del elemento con remapeo de rotacion
                        for (int ef = 0; ef < 6; ef++) {
                            if (!elem.faces[ef].enabled) continue;
                            const auto& f = elem.faces[ef];
                            int wf = face_remap[elem_rot][ef]; // Direccion world de esta cara

                            // Culling: si cullface esta definido, verificar vecino en la direccion world
                            bool cull = false;
                            if (!f.cullface.empty()) {
                                if (bt.transparent) {
                                    switch (wf) {
                                        case 1: cull = is_same_block(lx, ly + 1, lz, b); break;
                                        case 0: cull = is_same_block(lx, ly - 1, lz, b); break;
                                        case 2: cull = is_same_block(lx, ly, lz - 1, b); break;
                                        case 3: cull = is_same_block(lx, ly, lz + 1, b); break;
                                        case 4: cull = is_same_block(lx - 1, ly, lz, b); break;
                                        case 5: cull = is_same_block(lx + 1, ly, lz, b); break;
                                    }
                                } else {
                                    switch (wf) {
                                        case 1: cull = is_opaque_cube(lx, ly + 1, lz); break;
                                        case 0: cull = is_opaque_cube(lx, ly - 1, lz); break;
                                        case 2: cull = is_opaque_cube(lx, ly, lz - 1); break;
                                        case 3: cull = is_opaque_cube(lx, ly, lz + 1); break;
                                        case 4: cull = is_opaque_cube(lx - 1, ly, lz); break;
                                        case 5: cull = is_opaque_cube(lx + 1, ly, lz); break;
                                    }
                                }
                            }
                            if (cull) continue;

                            // Muestreo de luz segun la direccion world de la cara
                            int nx = lx, ny = ly, nz = lz;
                            switch (wf) {
                                case 1: ny++; break;
                                case 0: ny--; break;
                                case 2: nz--; break;
                                case 3: nz++; break;
                                case 4: nx--; break;
                                case 5: nx++; break;
                            }
                            auto ls = sample_face_light(lx, ly, lz, nx, ny, nz);

                            auto add_face_quad = [&](Vector3 v0, Vector3 v1, Vector3 v2, Vector3 v3) {
                                add_quad_sub(v0, v1, v2, v3, 1.0f, 1.0f, 1.0f, 1.0f, ls.sunlight, ls.blocklight,
                                             f.tex_x, f.tex_y, f.uv[0], f.uv[1], f.uv[2], f.uv[3], bt.transparent);
                            };

                            // Renderizar cara segun su direccion world con orden de vertices CCW y normales hacia afuera
                            switch (wf) {
                                case 1: // UP (+Y)
                                    add_face_quad({ex0, ey1, ez1}, {ex1, ey1, ez1}, {ex1, ey1, ez0}, {ex0, ey1, ez0});
                                    break;
                                case 0: // DOWN (-Y)
                                    add_face_quad({ex0, ey0, ez0}, {ex1, ey0, ez0}, {ex1, ey0, ez1}, {ex0, ey0, ez1});
                                    break;
                                case 2: // NORTH (-Z)
                                    add_face_quad({ex1, ey0, ez0}, {ex0, ey0, ez0}, {ex0, ey1, ez0}, {ex1, ey1, ez0});
                                    break;
                                case 3: // SOUTH (+Z)
                                    add_face_quad({ex0, ey0, ez1}, {ex1, ey0, ez1}, {ex1, ey1, ez1}, {ex0, ey1, ez1});
                                    break;
                                case 4: // WEST (-X)
                                    add_face_quad({ex0, ey0, ez0}, {ex0, ey0, ez1}, {ex0, ey1, ez1}, {ex0, ey1, ez0});
                                    break;
                                case 5: // EAST (+X)
                                    add_face_quad({ex1, ey0, ez1}, {ex1, ey0, ez0}, {ex1, ey1, ez0}, {ex1, ey1, ez1});
                                    break;
                            }
                        }
                    }
                } else {
                    switch (bt.shape) {
                    case Config::SHAPE_DOOR: {
                        int facing = rot & 3;
                        bool is_open = (rot & 4) != 0;
                        float T = 0.1875f; // Door thickness (3/16 block)
                        
                        float x0 = gx, x1 = gx + 1.0f;
                        float z0 = gz, z1 = gz + 1.0f;
                        
                        if (facing == 0) { // Facing North (-Z)
                            if (!is_open) {
                                z0 = gz;
                                z1 = gz + T;
                            } else {
                                x0 = gx;
                                x1 = gx + T;
                            }
                        } else if (facing == 1) { // Facing East (+X)
                            if (!is_open) {
                                x0 = gx + 1.0f - T;
                                x1 = gx + 1.0f;
                            } else {
                                z0 = gz;
                                z1 = gz + T;
                            }
                        } else if (facing == 2) { // Facing South (+Z)
                            if (!is_open) {
                                z0 = gz + 1.0f - T;
                                z1 = gz + 1.0f;
                            } else {
                                x0 = gx + 1.0f - T;
                                x1 = gx + 1.0f;
                            }
                        } else { // Facing West (-X)
                            if (!is_open) {
                                x0 = gx;
                                x1 = gx + T;
                            } else {
                                z0 = gz + 1.0f - T;
                                z1 = gz + 1.0f;
                            }
                        }
                        
                        bool is_top_half = (rot & 8) != 0;
                        int d_tx = (is_top_half && bt.tex_top_x >= 0) ? bt.tex_top_x : def_tx;
                        int d_ty = (is_top_half && bt.tex_top_y >= 0) ? bt.tex_top_y : def_ty;
                        int edge_tx = def_tx;
                        int edge_ty = def_ty;

                        // Orientación consistente: bisagras siempre en el pivote y manilla en el lado que abre (en ambas caras)
                        bool panel_faces_z = ((facing & 1) == 0) ? !is_open : is_open;
                        bool mirror_handles = false;
                        if (!is_open) {
                            mirror_handles = (facing == 2 || facing == 3);
                        } else {
                            mirror_handles = (facing == 1 || facing == 2);
                        }

                        auto door_face = [&](Vector3 v0, Vector3 v1, Vector3 v2, Vector3 v3,
                                             int nx, int ny, int nz, int f_tx, int f_ty,
                                             float u0_16, float v0_16, float u1_16, float v1_16) {
                            auto ls = sample_face_light(lx, ly, lz, nx, ny, nz);
                            add_quad_sub(v0, v1, v2, v3, 1.0f, 1.0f, 1.0f, 1.0f,
                                         ls.sunlight, ls.blocklight, f_tx, f_ty,
                                         u0_16, v0_16, u1_16, v1_16, bt.transparent);
                        };

                        float y0 = gy, y1 = gy + 1.0f;
                        // Top (+Y) y Bottom (-Y): cantos limpios de madera sólida del centro
                        door_face({x0, y1, z1}, {x1, y1, z1}, {x1, y1, z0}, {x0, y1, z0}, lx, ly + 1, lz, edge_tx, edge_ty, 4.0f, 4.0f, 12.0f, 12.0f);
                        door_face({x0, y0, z0}, {x1, y0, z0}, {x1, y0, z1}, {x0, y0, z1}, lx, ly - 1, lz, edge_tx, edge_ty, 4.0f, 4.0f, 12.0f, 12.0f);

                        if (panel_faces_z) {
                            float fu0 = mirror_handles ? 16.0f : 0.0f;
                            float fu1 = mirror_handles ? 0.0f  : 16.0f;
                            float bu0 = mirror_handles ? 0.0f  : 16.0f;
                            float bu1 = mirror_handles ? 16.0f : 0.0f;
                            // Caras anchas (+Z y -Z) con manilla y bisagra alineadas
                            door_face({x0, y0, z1}, {x1, y0, z1}, {x1, y1, z1}, {x0, y1, z1}, lx, ly, lz + 1, d_tx, d_ty, fu0, 0.0f, fu1, 16.0f);
                            door_face({x1, y0, z0}, {x0, y0, z0}, {x0, y1, z0}, {x1, y1, z0}, lx, ly, lz - 1, d_tx, d_ty, bu0, 0.0f, bu1, 16.0f);
                            // Cantos estrechos (+X y -X) en madera sólida
                            door_face({x1, y0, z1}, {x1, y0, z0}, {x1, y1, z0}, {x1, y1, z1}, lx + 1, ly, lz, edge_tx, edge_ty, 4.0f, 4.0f, 12.0f, 12.0f);
                            door_face({x0, y0, z0}, {x0, y0, z1}, {x0, y1, z1}, {x0, y1, z0}, lx - 1, ly, lz, edge_tx, edge_ty, 4.0f, 4.0f, 12.0f, 12.0f);
                        } else {
                            float lu0 = mirror_handles ? 16.0f : 0.0f;
                            float lu1 = mirror_handles ? 0.0f  : 16.0f;
                            float ru0 = mirror_handles ? 0.0f  : 16.0f;
                            float ru1 = mirror_handles ? 16.0f : 0.0f;
                            // Caras anchas (+X y -X) con manilla y bisagra alineadas
                            door_face({x1, y0, z1}, {x1, y0, z0}, {x1, y1, z0}, {x1, y1, z1}, lx + 1, ly, lz, d_tx, d_ty, ru0, 0.0f, ru1, 16.0f);
                            door_face({x0, y0, z0}, {x0, y0, z1}, {x0, y1, z1}, {x0, y1, z0}, lx - 1, ly, lz, d_tx, d_ty, lu0, 0.0f, lu1, 16.0f);
                            // Cantos estrechos (+Z y -Z) en madera sólida
                            door_face({x0, y0, z1}, {x1, y0, z1}, {x1, y1, z1}, {x0, y1, z1}, lx, ly, lz + 1, edge_tx, edge_ty, 4.0f, 4.0f, 12.0f, 12.0f);
                            door_face({x1, y0, z0}, {x0, y0, z0}, {x0, y1, z0}, {x1, y1, z0}, lx, ly, lz - 1, edge_tx, edge_ty, 4.0f, 4.0f, 12.0f, 12.0f);
                        }
                        break;
                    }
                    case Config::SHAPE_FENCE: {
                        int post_tx = def_tx, post_ty = def_ty;
                        int top_tx  = (bt.tex_top_x >= 0) ? bt.tex_top_x : post_tx;
                        int top_ty  = (bt.tex_top_y >= 0) ? bt.tex_top_y : post_ty;
                        int rail_tx = (bt.tex_front_x >= 0) ? bt.tex_front_x : post_tx;
                        int rail_ty = (bt.tex_front_y >= 0) ? bt.tex_front_y : post_ty;

                        // Poste central
                        add_box(lx, ly, lz,
                                gx + 0.375f, gy, gz + 0.375f, gx + 0.625f, gy + 1.0f, gz + 0.625f,
                                top_tx, top_ty, top_tx, top_ty,
                                post_tx, post_ty, post_tx, post_ty,
                                post_tx, post_ty, post_tx, post_ty,
                                false, false, false, false, false, false, true);
                        
                        auto can_fence_connect = [&](int x, int y, int z, bool axis_x) -> bool {
                            if (y < 0 || y >= Config::GRID_Y) return false;
                            uint8_t nb_b = Config::AIR;
                            uint8_t nb_rot = 0;
                            if (x >= 0 && x <= Config::CHUNK_SIZE && z >= 0 && z <= Config::CHUNK_SIZE) {
                                int nb_idx = get_idx(x, y, z);
                                nb_b = voxels_ptr[nb_idx].block;
                                nb_rot = voxels_ptr[nb_idx].rotation;
                            } else {
                                const Config::VoxelData* n_ptr = nullptr;
                                int nx = x, nz = z;
                                if (x < 0) { n_ptr = n_west; nx = x + Config::CHUNK_SIZE; }
                                else if (x > Config::CHUNK_SIZE) { n_ptr = n_east; nx = x - Config::CHUNK_SIZE; }
                                if (z < 0) { n_ptr = n_north; nz = z + Config::CHUNK_SIZE; }
                                else if (z > Config::CHUNK_SIZE) { n_ptr = n_south; nz = z - Config::CHUNK_SIZE; }
                                if (!n_ptr) return false;
                                int nb_idx = y * (Config::CHUNK_SIZE + 1) * (Config::CHUNK_SIZE + 1) + nz * (Config::CHUNK_SIZE + 1) + nx;
                                nb_b = n_ptr[nb_idx].block;
                                nb_rot = n_ptr[nb_idx].rotation;
                            }
                            if (nb_b == Config::AIR || Config::is_fluid_block(nb_b)) return false;
                            if (Config::BLOCKS.find(nb_b) == Config::BLOCKS.end()) return false;
                            const auto& st = Config::BLOCKS.at(nb_b);
                            if (st.shape == Config::SHAPE_FENCE || st.shape == Config::SHAPE_CUBE) return true;
                            if (st.shape == Config::SHAPE_FENCE_GATE) {
                                bool gate_along_x = ((nb_rot & 1) == 0);
                                return gate_along_x == axis_x;
                            }
                            return false;
                        };

                        if (can_fence_connect(lx + 1, ly, lz, true)) {
                            add_box(lx, ly, lz, gx + 0.625f, gy + 0.2f, gz + 0.44f, gx + 1.0f, gy + 0.38f, gz + 0.56f, rail_tx, rail_ty, rail_tx, rail_ty, rail_tx, rail_ty, rail_tx, rail_ty, rail_tx, rail_ty, rail_tx, rail_ty, false, false, false, false, false, false, true);
                            add_box(lx, ly, lz, gx + 0.625f, gy + 0.65f, gz + 0.44f, gx + 1.0f, gy + 0.83f, gz + 0.56f, rail_tx, rail_ty, rail_tx, rail_ty, rail_tx, rail_ty, rail_tx, rail_ty, rail_tx, rail_ty, rail_tx, rail_ty, false, false, false, false, false, false, true);
                        }
                        if (can_fence_connect(lx - 1, ly, lz, true)) {
                            add_box(lx, ly, lz, gx, gy + 0.2f, gz + 0.44f, gx + 0.375f, gy + 0.38f, gz + 0.56f, rail_tx, rail_ty, rail_tx, rail_ty, rail_tx, rail_ty, rail_tx, rail_ty, rail_tx, rail_ty, rail_tx, rail_ty, false, false, false, false, false, false, true);
                            add_box(lx, ly, lz, gx, gy + 0.65f, gz + 0.44f, gx + 0.375f, gy + 0.83f, gz + 0.56f, rail_tx, rail_ty, rail_tx, rail_ty, rail_tx, rail_ty, rail_tx, rail_ty, rail_tx, rail_ty, rail_tx, rail_ty, false, false, false, false, false, false, true);
                        }
                        if (can_fence_connect(lx, ly, lz + 1, false)) {
                            add_box(lx, ly, lz, gx + 0.44f, gy + 0.2f, gz + 0.625f, gx + 0.56f, gy + 0.38f, gz + 1.0f, rail_tx, rail_ty, rail_tx, rail_ty, rail_tx, rail_ty, rail_tx, rail_ty, rail_tx, rail_ty, rail_tx, rail_ty, false, false, false, false, false, false, true);
                            add_box(lx, ly, lz, gx + 0.44f, gy + 0.65f, gz + 0.625f, gx + 0.56f, gy + 0.83f, gz + 1.0f, rail_tx, rail_ty, rail_tx, rail_ty, rail_tx, rail_ty, rail_tx, rail_ty, rail_tx, rail_ty, rail_tx, rail_ty, false, false, false, false, false, false, true);
                        }
                        if (can_fence_connect(lx, ly, lz - 1, false)) {
                            add_box(lx, ly, lz, gx + 0.44f, gy + 0.2f, gz, gx + 0.56f, gy + 0.38f, gz + 0.375f, rail_tx, rail_ty, rail_tx, rail_ty, rail_tx, rail_ty, rail_tx, rail_ty, rail_tx, rail_ty, rail_tx, rail_ty, false, false, false, false, false, false, true);
                            add_box(lx, ly, lz, gx + 0.44f, gy + 0.65f, gz, gx + 0.56f, gy + 0.83f, gz + 0.375f, rail_tx, rail_ty, rail_tx, rail_ty, rail_tx, rail_ty, rail_tx, rail_ty, rail_tx, rail_ty, rail_tx, rail_ty, false, false, false, false, false, false, true);
                        }
                        break;
                    }
                    case Config::SHAPE_FENCE_GATE: {
                        int post_tx  = def_tx, post_ty = def_ty;
                        int top_tx   = (bt.tex_top_x >= 0) ? bt.tex_top_x : post_tx;
                        int top_ty   = (bt.tex_top_y >= 0) ? bt.tex_top_y : post_ty;
                        int rail_tx  = (bt.tex_front_x >= 0) ? bt.tex_front_x : post_tx;
                        int rail_ty  = (bt.tex_front_y >= 0) ? bt.tex_front_y : post_ty;
                        int panel_tx = (bt.tex_back_x >= 0) ? bt.tex_back_x : post_tx;
                        int panel_ty = (bt.tex_back_y >= 0) ? bt.tex_back_y : post_ty;

                        int facing = rot & 3;
                        bool is_open = (rot & 4) != 0;
                        bool along_x = ((facing & 1) == 0);

                        auto gate_box = [&](float x0, float y0, float z0, float x1, float y1, float z1, int side_tx, int side_ty) {
                            add_box(lx, ly, lz, x0, y0, z0, x1, y1, z1,
                                    top_tx, top_ty, top_tx, top_ty,
                                    side_tx, side_ty, side_tx, side_ty,
                                    side_tx, side_ty, side_tx, side_ty,
                                    false, false, false, false, false, false, true);
                        };

                        if (along_x) {
                            // Postes laterales fijos que conectan con vallas vecinas en +-X
                            gate_box(gx,         gy + 0.20f, gz + 0.4375f, gx + 0.125f, gy + 0.96f, gz + 0.5625f, post_tx, post_ty);
                            gate_box(gx + 0.875f, gy + 0.20f, gz + 0.4375f, gx + 1.000f, gy + 0.96f, gz + 0.5625f, post_tx, post_ty);

                            if (!is_open) {
                                // Hojas izquierda y derecha cerradas + travesaños + montantes centrales
                                gate_box(gx + 0.125f, gy + 0.20f, gz + 0.445f, gx + 0.485f, gy + 0.38f, gz + 0.555f, rail_tx, rail_ty);
                                gate_box(gx + 0.125f, gy + 0.65f, gz + 0.445f, gx + 0.485f, gy + 0.83f, gz + 0.555f, rail_tx, rail_ty);
                                gate_box(gx + 0.375f, gy + 0.38f, gz + 0.450f, gx + 0.485f, gy + 0.65f, gz + 0.550f, panel_tx, panel_ty);

                                gate_box(gx + 0.515f, gy + 0.20f, gz + 0.445f, gx + 0.875f, gy + 0.38f, gz + 0.555f, rail_tx, rail_ty);
                                gate_box(gx + 0.515f, gy + 0.65f, gz + 0.445f, gx + 0.875f, gy + 0.83f, gz + 0.555f, rail_tx, rail_ty);
                                gate_box(gx + 0.515f, gy + 0.38f, gz + 0.450f, gx + 0.625f, gy + 0.65f, gz + 0.550f, panel_tx, panel_ty);
                            } else {
                                float z_a = (facing == 0) ? (gz + 0.0625f) : (gz + 0.5625f);
                                float z_b = (facing == 0) ? (gz + 0.4375f) : (gz + 0.9375f);
                                float s_a = (facing == 0) ? (gz + 0.0625f) : (gz + 0.825f);
                                float s_b = (facing == 0) ? (gz + 0.175f)  : (gz + 0.9375f);
                                // Hoja izquierda abierta
                                gate_box(gx + 0.01f, gy + 0.20f, z_a, gx + 0.12f, gy + 0.38f, z_b, rail_tx, rail_ty);
                                gate_box(gx + 0.01f, gy + 0.65f, z_a, gx + 0.12f, gy + 0.83f, z_b, rail_tx, rail_ty);
                                gate_box(gx + 0.015f, gy + 0.38f, s_a, gx + 0.115f, gy + 0.65f, s_b, panel_tx, panel_ty);
                                // Hoja derecha abierta
                                gate_box(gx + 0.88f, gy + 0.20f, z_a, gx + 0.99f, gy + 0.38f, z_b, rail_tx, rail_ty);
                                gate_box(gx + 0.88f, gy + 0.65f, z_a, gx + 0.99f, gy + 0.83f, z_b, rail_tx, rail_ty);
                                gate_box(gx + 0.885f, gy + 0.38f, s_a, gx + 0.985f, gy + 0.65f, s_b, panel_tx, panel_ty);
                            }
                        } else {
                            // Postes laterales fijos que conectan con vallas vecinas en +-Z
                            gate_box(gx + 0.4375f, gy + 0.20f, gz,          gx + 0.5625f, gy + 0.96f, gz + 0.125f, post_tx, post_ty);
                            gate_box(gx + 0.4375f, gy + 0.20f, gz + 0.875f, gx + 0.5625f, gy + 0.96f, gz + 1.000f, post_tx, post_ty);

                            if (!is_open) {
                                // Hojas cerradas sobre el eje Z
                                gate_box(gx + 0.445f, gy + 0.20f, gz + 0.125f, gx + 0.555f, gy + 0.38f, gz + 0.485f, rail_tx, rail_ty);
                                gate_box(gx + 0.445f, gy + 0.65f, gz + 0.125f, gx + 0.555f, gy + 0.83f, gz + 0.485f, rail_tx, rail_ty);
                                gate_box(gx + 0.450f, gy + 0.38f, gz + 0.375f, gx + 0.550f, gy + 0.65f, gz + 0.485f, panel_tx, panel_ty);

                                gate_box(gx + 0.445f, gy + 0.20f, gz + 0.515f, gx + 0.555f, gy + 0.38f, gz + 0.875f, rail_tx, rail_ty);
                                gate_box(gx + 0.445f, gy + 0.65f, gz + 0.515f, gx + 0.555f, gy + 0.83f, gz + 0.875f, rail_tx, rail_ty);
                                gate_box(gx + 0.450f, gy + 0.38f, gz + 0.515f, gx + 0.550f, gy + 0.65f, gz + 0.625f, panel_tx, panel_ty);
                            } else {
                                float x_a = (facing == 3) ? (gx + 0.0625f) : (gx + 0.5625f);
                                float x_b = (facing == 3) ? (gx + 0.4375f) : (gx + 0.9375f);
                                float s_a = (facing == 3) ? (gx + 0.0625f) : (gx + 0.825f);
                                float s_b = (facing == 3) ? (gx + 0.175f)  : (gx + 0.9375f);
                                // Hoja norte abierta
                                gate_box(x_a, gy + 0.20f, gz + 0.01f, x_b, gy + 0.38f, gz + 0.12f, rail_tx, rail_ty);
                                gate_box(x_a, gy + 0.65f, gz + 0.01f, x_b, gy + 0.83f, gz + 0.12f, rail_tx, rail_ty);
                                gate_box(s_a, gy + 0.38f, gz + 0.015f, s_b, gy + 0.65f, gz + 0.115f, panel_tx, panel_ty);
                                // Hoja sur abierta
                                gate_box(x_a, gy + 0.20f, gz + 0.88f, x_b, gy + 0.38f, gz + 0.99f, rail_tx, rail_ty);
                                gate_box(x_a, gy + 0.65f, gz + 0.88f, x_b, gy + 0.83f, gz + 0.99f, rail_tx, rail_ty);
                                gate_box(s_a, gy + 0.38f, gz + 0.885f, s_b, gy + 0.65f, gz + 0.985f, panel_tx, panel_ty);
                            }
                        }
                        break;
                    }
                    case Config::SHAPE_TORCH: {
                        // Antorcha estilo Minecraft (2/16 de ancho, 10/16 de alto) + halo de fuego con caras invertidas
                        int stick_tx = def_tx, stick_ty = def_ty;
                        int collar_tx = def_tx, collar_ty = def_ty;
                        int flame_tx = def_tx, flame_ty = def_ty;
                        if (bt.elements.size() >= 1 && bt.elements[0].faces[Config::FACE_SOUTH].tex_x >= 0) {
                            stick_tx = bt.elements[0].faces[Config::FACE_SOUTH].tex_x;
                            stick_ty = bt.elements[0].faces[Config::FACE_SOUTH].tex_y;
                        }
                        if (bt.elements.size() >= 2 && bt.elements[1].faces[Config::FACE_SOUTH].tex_x >= 0) {
                            collar_tx = bt.elements[1].faces[Config::FACE_SOUTH].tex_x;
                            collar_ty = bt.elements[1].faces[Config::FACE_SOUTH].tex_y;
                        }
                        if (bt.elements.size() >= 3 && bt.elements[2].faces[Config::FACE_SOUTH].tex_x >= 0) {
                            flame_tx = bt.elements[2].faces[Config::FACE_SOUTH].tex_x;
                            flame_ty = bt.elements[2].faces[Config::FACE_SOUTH].tex_y;
                        }

                        // 1. Palo de madera (7..9, 0..7.5, 7..9) y collar de brasa (6.95..9.05, 7.5..8.5)
                        add_box(lx, ly, lz,
                                gx + 7.0f/16.0f, gy, gz + 7.0f/16.0f,
                                gx + 9.0f/16.0f, gy + 7.5f/16.0f, gz + 9.0f/16.0f,
                                stick_tx, stick_ty, stick_tx, stick_ty,
                                stick_tx, stick_ty, stick_tx, stick_ty,
                                stick_tx, stick_ty, stick_tx, stick_ty,
                                true, false, false, false, false, false, true, true);
                        add_box(lx, ly, lz,
                                gx + 6.95f/16.0f, gy + 7.5f/16.0f, gz + 6.95f/16.0f,
                                gx + 9.05f/16.0f, gy + 8.5f/16.0f, gz + 9.05f/16.0f,
                                collar_tx, collar_ty, collar_tx, collar_ty,
                                collar_tx, collar_ty, collar_tx, collar_ty,
                                collar_tx, collar_ty, collar_tx, collar_ty,
                                true, true, false, false, false, false, true, true);

                        // Helper para quads con bitflags en UV (u+30 -> flame_sway bit16, v+30 -> inverted halo bit32)
                        auto add_flame_quad = [&](Vector3 v0, Vector3 v1, Vector3 v2, Vector3 v3,
                                                  int tx, int ty, bool u_sway01, bool u_sway23, bool is_halo) {
                            auto uvs = get_face_uv(tx, ty);
                            Vector2 q[4] = { uvs[0], uvs[1], uvs[2], uvs[3] };
                            if (u_sway01) { q[0].x += 30.0f; q[1].x += 30.0f; }
                            if (u_sway23) { q[2].x += 30.0f; q[3].x += 30.0f; }
                            if (is_halo)  { for (int k = 0; k < 4; ++k) q[k].y += 30.0f; }
                            Color white = { 255, 255, 255, 255 };
                            lt_vertices.push_back(v0); lt_vertices.push_back(v1); lt_vertices.push_back(v2);
                            lt_normals.push_back({ 1.0f, 1.0f, 1.0f });
                            lt_normals.push_back({ 1.0f, 1.0f, 1.0f });
                            lt_normals.push_back({ 1.0f, 1.0f, 1.0f });
                            lt_uvs.push_back(q[0]); lt_uvs.push_back(q[1]); lt_uvs.push_back(q[2]);
                            lt_colors.push_back(white); lt_colors.push_back(white); lt_colors.push_back(white);

                            lt_vertices.push_back(v0); lt_vertices.push_back(v2); lt_vertices.push_back(v3);
                            lt_normals.push_back({ 1.0f, 1.0f, 1.0f });
                            lt_normals.push_back({ 1.0f, 1.0f, 1.0f });
                            lt_normals.push_back({ 1.0f, 1.0f, 1.0f });
                            lt_uvs.push_back(q[0]); lt_uvs.push_back(q[2]); lt_uvs.push_back(q[3]);
                            lt_colors.push_back(white); lt_colors.push_back(white); lt_colors.push_back(white);
                        };

                        // 2. Nucleo luminoso interior (fijo estilo Minecraft, auto-iluminado sin bamboleo gelatinoso)
                        float cx0 = gx + 7.1f/16.0f, cx1 = gx + 8.9f/16.0f;
                        float cy0 = gy + 8.4f/16.0f, cy1 = gy + 10.25f/16.0f;
                        float cz0 = gz + 7.1f/16.0f, cz1 = gz + 8.9f/16.0f;
                        add_flame_quad({cx0,cy1,cz1}, {cx1,cy1,cz1}, {cx1,cy1,cz0}, {cx0,cy1,cz0}, flame_tx, flame_ty, true, true, false);
                        add_flame_quad({cx0,cy0,cz1}, {cx1,cy0,cz1}, {cx1,cy1,cz1}, {cx0,cy1,cz1}, flame_tx, flame_ty, true, true, false);
                        add_flame_quad({cx1,cy0,cz0}, {cx0,cy0,cz0}, {cx0,cy1,cz0}, {cx1,cy1,cz0}, flame_tx, flame_ty, true, true, false);
                        add_flame_quad({cx1,cy0,cz1}, {cx1,cy0,cz0}, {cx1,cy1,cz0}, {cx1,cy1,cz1}, flame_tx, flame_ty, true, true, false);
                        add_flame_quad({cx0,cy0,cz0}, {cx0,cy0,cz1}, {cx0,cy1,cz1}, {cx0,cy1,cz0}, flame_tx, flame_ty, true, true, false);

                        // 3. Halo exterior estilizado con CARAS AL REVES y respiracion sutil en la punta
                        float hx0b = gx + 6.45f/16.0f, hx1b = gx + 9.55f/16.0f;
                        float hz0b = gz + 6.45f/16.0f, hz1b = gz + 9.55f/16.0f;
                        float hx0t = gx + 7.15f/16.0f, hx1t = gx + 8.85f/16.0f;
                        float hz0t = gz + 7.15f/16.0f, hz1t = gz + 8.85f/16.0f;
                        float hy0  = gy + 8.05f/16.0f, hy1  = gy + 11.45f/16.0f;
                        // Invertimos (v3, v2, v1, v0) respecto al orden exterior para que miren hacia adentro
                        add_flame_quad({hx0t,hy1,hz0t}, {hx1t,hy1,hz0t}, {hx1t,hy1,hz1t}, {hx0t,hy1,hz1t}, flame_tx, flame_ty, true,  true,  true);
                        add_flame_quad({hx0b,hy0,hz1b}, {hx1b,hy0,hz1b}, {hx1b,hy0,hz0b}, {hx0b,hy0,hz0b}, flame_tx, flame_ty, false, false, true);
                        add_flame_quad({hx0t,hy1,hz1t}, {hx1t,hy1,hz1t}, {hx1b,hy0,hz1b}, {hx0b,hy0,hz1b}, flame_tx, flame_ty, true,  false, true);
                        add_flame_quad({hx1t,hy1,hz0t}, {hx0t,hy1,hz0t}, {hx0b,hy0,hz0b}, {hx1b,hy0,hz0b}, flame_tx, flame_ty, true,  false, true);
                        add_flame_quad({hx1t,hy1,hz1t}, {hx1t,hy1,hz0t}, {hx1b,hy0,hz0b}, {hx1b,hy0,hz1b}, flame_tx, flame_ty, true,  false, true);
                        add_flame_quad({hx0t,hy1,hz0t}, {hx0t,hy1,hz1t}, {hx0b,hy0,hz1b}, {hx0b,hy0,hz0b}, flame_tx, flame_ty, true,  false, true);
                        break;
                    }
                    case Config::SHAPE_BED: {
                        bool is_head = (rot & 8) != 0;
                        uint8_t dir = rot & 3;
                        int top_tx = is_head ? (bt.tex_head_top_x >= 0 ? bt.tex_head_top_x : def_tx)
                                             : (bt.tex_top_x >= 0 ? bt.tex_top_x : def_tx);
                        int top_ty = is_head ? (bt.tex_head_top_y >= 0 ? bt.tex_head_top_y : def_ty)
                                             : (bt.tex_top_y >= 0 ? bt.tex_top_y : def_ty);
                        int bot_tx = bt.tex_bottom_x >= 0 ? bt.tex_bottom_x : def_tx;
                        int bot_ty = bt.tex_bottom_y >= 0 ? bt.tex_bottom_y : def_ty;
                        int leg_tx = bot_tx, leg_ty = bot_ty;
                        if (Config::BLOCKS.count(Config::PLANKS_CUBE)) {
                            const auto& pt = Config::BLOCKS.at(Config::PLANKS_CUBE);
                            leg_tx = pt.tex_x;
                            leg_ty = pt.tex_y;
                        }
                        int front_end_tx = bt.tex_front_x >= 0 ? bt.tex_front_x : def_tx;
                        int front_end_ty = bt.tex_front_y >= 0 ? bt.tex_front_y : def_ty;
                        int back_end_tx = bt.tex_back_x >= 0 ? bt.tex_back_x : def_tx;
                        int back_end_ty = bt.tex_back_y >= 0 ? bt.tex_back_y : def_ty;
                        int side_tx = is_head ? (bt.tex_side_head_x >= 0 ? bt.tex_side_head_x : def_tx)
                                              : (bt.tex_side_foot_x >= 0 ? bt.tex_side_foot_x : def_tx);
                        int side_ty = is_head ? (bt.tex_side_head_y >= 0 ? bt.tex_side_head_y : def_ty)
                                              : (bt.tex_side_foot_y >= 0 ? bt.tex_side_foot_y : def_ty);

                        float x0 = gx, x1 = gx + 1.0f;
                        float y0 = gy + 0.1875f, y1 = gy + 0.5625f;
                        float z0 = gz, z1 = gz + 1.0f;

                        auto add_bed_quad = [&](Vector3 v0, Vector3 v1, Vector3 v2, Vector3 v3,
                                                int nx, int ny, int nz, int tx, int ty, bool flip_u) {
                            auto uvs = get_face_uv(tx, ty);
                            auto ls = sample_face_light(lx, ly, lz, nx, ny, nz);
                            Color white = { 255, 255, 255, 255 };
                            Vector2 q0 = flip_u ? uvs[1] : uvs[0];
                            Vector2 q1 = flip_u ? uvs[0] : uvs[1];
                            Vector2 q2 = flip_u ? uvs[3] : uvs[2];
                            Vector2 q3 = flip_u ? uvs[2] : uvs[3];
                            lb_vertices.push_back(v0); lb_vertices.push_back(v1); lb_vertices.push_back(v2);
                            lb_normals.push_back({ 1.0f, ls.sunlight, ls.blocklight });
                            lb_normals.push_back({ 1.0f, ls.sunlight, ls.blocklight });
                            lb_normals.push_back({ 1.0f, ls.sunlight, ls.blocklight });
                            lb_uvs.push_back(q0); lb_uvs.push_back(q1); lb_uvs.push_back(q2);
                            lb_uvs2.push_back(q0); lb_uvs2.push_back(q1); lb_uvs2.push_back(q2);
                            lb_colors.push_back(white); lb_colors.push_back(white); lb_colors.push_back(white);
                            lb_vertices.push_back(v0); lb_vertices.push_back(v2); lb_vertices.push_back(v3);
                            lb_normals.push_back({ 1.0f, ls.sunlight, ls.blocklight });
                            lb_normals.push_back({ 1.0f, ls.sunlight, ls.blocklight });
                            lb_normals.push_back({ 1.0f, ls.sunlight, ls.blocklight });
                            lb_uvs.push_back(q0); lb_uvs.push_back(q2); lb_uvs.push_back(q3);
                            lb_uvs2.push_back(q0); lb_uvs2.push_back(q2); lb_uvs2.push_back(q3);
                            lb_colors.push_back(white); lb_colors.push_back(white); lb_colors.push_back(white);
                        };

                        // Top face rotated so head always points toward bed dir (0:-Z, 1:+X, 2:+Z, 3:-X)
                        if (dir == 0)      add_bed_quad({x0,y1,z1}, {x1,y1,z1}, {x1,y1,z0}, {x0,y1,z0}, lx, ly+1, lz, top_tx, top_ty, false);
                        else if (dir == 1) add_bed_quad({x0,y1,z0}, {x0,y1,z1}, {x1,y1,z1}, {x1,y1,z0}, lx, ly+1, lz, top_tx, top_ty, false);
                        else if (dir == 2) add_bed_quad({x1,y1,z0}, {x0,y1,z0}, {x0,y1,z1}, {x1,y1,z1}, lx, ly+1, lz, top_tx, top_ty, false);
                        else               add_bed_quad({x1,y1,z1}, {x1,y1,z0}, {x0,y1,z0}, {x0,y1,z1}, lx, ly+1, lz, top_tx, top_ty, false);

                        // Bottom plank underside
                        add_bed_quad({x0,y0,z0}, {x1,y0,z0}, {x1,y0,z1}, {x0,y0,z1}, lx, ly-1, lz, leg_tx, leg_ty, false);

                        // Horizontal faces: skip inner seam between head and foot halves!
                        if (dir == 0) { // Head -Z, Foot +Z
                            if (!is_head) add_bed_quad({x0,y0,z1}, {x1,y0,z1}, {x1,y1,z1}, {x0,y1,z1}, lx, ly, lz+1, front_end_tx, front_end_ty, false);
                            if (is_head)  add_bed_quad({x1,y0,z0}, {x0,y0,z0}, {x0,y1,z0}, {x1,y1,z0}, lx, ly, lz-1, back_end_tx, back_end_ty, false);
                            add_bed_quad({x1,y0,z1}, {x1,y0,z0}, {x1,y1,z0}, {x1,y1,z1}, lx+1, ly, lz, side_tx, side_ty, true);
                            add_bed_quad({x0,y0,z0}, {x0,y0,z1}, {x0,y1,z1}, {x0,y1,z0}, lx-1, ly, lz, side_tx, side_ty, false);
                        } else if (dir == 1) { // Head +X, Foot -X
                            add_bed_quad({x0,y0,z1}, {x1,y0,z1}, {x1,y1,z1}, {x0,y1,z1}, lx, ly, lz+1, side_tx, side_ty, true);
                            add_bed_quad({x1,y0,z0}, {x0,y0,z0}, {x0,y1,z0}, {x1,y1,z0}, lx, ly, lz-1, side_tx, side_ty, false);
                            if (is_head)  add_bed_quad({x1,y0,z1}, {x1,y0,z0}, {x1,y1,z0}, {x1,y1,z1}, lx+1, ly, lz, back_end_tx, back_end_ty, false);
                            if (!is_head) add_bed_quad({x0,y0,z0}, {x0,y0,z1}, {x0,y1,z1}, {x0,y1,z0}, lx-1, ly, lz, front_end_tx, front_end_ty, false);
                        } else if (dir == 2) { // Head +Z, Foot -Z
                            if (is_head)  add_bed_quad({x0,y0,z1}, {x1,y0,z1}, {x1,y1,z1}, {x0,y1,z1}, lx, ly, lz+1, back_end_tx, back_end_ty, false);
                            if (!is_head) add_bed_quad({x1,y0,z0}, {x0,y0,z0}, {x0,y1,z0}, {x1,y1,z0}, lx, ly, lz-1, front_end_tx, front_end_ty, false);
                            add_bed_quad({x1,y0,z1}, {x1,y0,z0}, {x1,y1,z0}, {x1,y1,z1}, lx+1, ly, lz, side_tx, side_ty, false);
                            add_bed_quad({x0,y0,z0}, {x0,y0,z1}, {x0,y1,z1}, {x0,y1,z0}, lx-1, ly, lz, side_tx, side_ty, true);
                        } else { // Head -X, Foot +X
                            add_bed_quad({x0,y0,z1}, {x1,y0,z1}, {x1,y1,z1}, {x0,y1,z1}, lx, ly, lz+1, side_tx, side_ty, false);
                            add_bed_quad({x1,y0,z0}, {x0,y0,z0}, {x0,y1,z0}, {x1,y1,z0}, lx, ly, lz-1, side_tx, side_ty, true);
                            if (!is_head) add_bed_quad({x1,y0,z1}, {x1,y0,z0}, {x1,y1,z0}, {x1,y1,z1}, lx+1, ly, lz, front_end_tx, front_end_ty, false);
                            if (is_head)  add_bed_quad({x0,y0,z0}, {x0,y0,z1}, {x0,y1,z1}, {x0,y1,z0}, lx-1, ly, lz, back_end_tx, back_end_ty, false);
                        }

                        // Corner wooden legs (2 outer corners per half)
                        const float lw = 0.1875f;
                        auto add_leg = [&](float lx0, float lz0) {
                            add_box(lx, ly, lz, lx0, gy, lz0, lx0 + lw, gy + 0.1875f, lz0 + lw,
                                    leg_tx, leg_ty, leg_tx, leg_ty,
                                    leg_tx, leg_ty, leg_tx, leg_ty,
                                    leg_tx, leg_ty, leg_tx, leg_ty,
                                    true, false, false, false, false, false, true);
                        };
                        bool leg_n = (dir == 0 && is_head) || (dir == 2 && !is_head);
                        bool leg_s = (dir == 2 && is_head) || (dir == 0 && !is_head);
                        bool leg_e = (dir == 1 && is_head) || (dir == 3 && !is_head);
                        bool leg_w = (dir == 3 && is_head) || (dir == 1 && !is_head);
                        if (leg_n) { add_leg(x0, z0); add_leg(x1 - lw, z0); }
                        if (leg_s) { add_leg(x0, z1 - lw); add_leg(x1 - lw, z1 - lw); }
                        if (leg_e) { add_leg(x1 - lw, z0); add_leg(x1 - lw, z1 - lw); }
                        if (leg_w) { add_leg(x0, z0); add_leg(x0, z1 - lw); }
                        break;
                    }
                    default:
                        break;
                }
                }
            }
        }
    }

    {
        std::lock_guard<std::mutex> lock(mesh_mutex);
        for (int s = 0; s < Config::NUM_SUBCHUNKS; ++s) {
            if ((sub_mask & (1 << s)) != 0) {
                subchunks[s].b_vertices.clear();
                subchunks[s].b_normals.clear();
                subchunks[s].b_uvs.clear();
                subchunks[s].b_uvs2.clear();
                subchunks[s].b_colors.clear();
            }
        }

        for (size_t i = 0; i < lb_vertices.size(); i += 3) {
            float avg_y = (lb_vertices[i].y + lb_vertices[i+1].y + lb_vertices[i+2].y) / 3.0f;
            int s = std::clamp((int)std::floor(avg_y / (float)Config::SUBCHUNK_SIZE), 0, Config::NUM_SUBCHUNKS - 1);
            if ((sub_mask & (1 << s)) != 0) {
                subchunks[s].b_vertices.push_back(lb_vertices[i]);
                subchunks[s].b_vertices.push_back(lb_vertices[i+1]);
                subchunks[s].b_vertices.push_back(lb_vertices[i+2]);

                subchunks[s].b_normals.push_back(lb_normals[i]);
                subchunks[s].b_normals.push_back(lb_normals[i+1]);
                subchunks[s].b_normals.push_back(lb_normals[i+2]);

                subchunks[s].b_uvs.push_back(lb_uvs[i]);
                subchunks[s].b_uvs.push_back(lb_uvs[i+1]);
                subchunks[s].b_uvs.push_back(lb_uvs[i+2]);

                subchunks[s].b_uvs2.push_back(lb_uvs2[i]);
                subchunks[s].b_uvs2.push_back(lb_uvs2[i+1]);
                subchunks[s].b_uvs2.push_back(lb_uvs2[i+2]);

                subchunks[s].b_colors.push_back(lb_colors[i]);
                subchunks[s].b_colors.push_back(lb_colors[i+1]);
                subchunks[s].b_colors.push_back(lb_colors[i+2]);
            }
        }

        for (size_t i = 0; i < lt_vertices.size(); i += 3) {
            float avg_y = (lt_vertices[i].y + lt_vertices[i+1].y + lt_vertices[i+2].y) / 3.0f;
            int s = std::clamp((int)std::floor(avg_y / (float)Config::SUBCHUNK_SIZE), 0, Config::NUM_SUBCHUNKS - 1);
            if ((sub_mask & (1 << s)) != 0) {
                subchunks[s].t_vertices.push_back(lt_vertices[i]);
                subchunks[s].t_vertices.push_back(lt_vertices[i+1]);
                subchunks[s].t_vertices.push_back(lt_vertices[i+2]);

                subchunks[s].t_normals.push_back(lt_normals[i]);
                subchunks[s].t_normals.push_back(lt_normals[i+1]);
                subchunks[s].t_normals.push_back(lt_normals[i+2]);

                subchunks[s].t_uvs.push_back(lt_uvs[i]);
                subchunks[s].t_uvs.push_back(lt_uvs[i+1]);
                subchunks[s].t_uvs.push_back(lt_uvs[i+2]);

                subchunks[s].t_uvs2.push_back({0,0});
                subchunks[s].t_uvs2.push_back({0,0});
                subchunks[s].t_uvs2.push_back({0,0});

                subchunks[s].t_colors.push_back(lt_colors[i]);
                subchunks[s].t_colors.push_back(lt_colors[i+1]);
                subchunks[s].t_colors.push_back(lt_colors[i+2]);
            }
        }
    }
}

void Chunk::build_water_mesh(const Config::VoxelData* voxels_ptr, int lod, uint8_t sub_mask,
                             const uint8_t* light_grid_ptr, const std::shared_ptr<Chunk> (*nb_in)[3]) {
    (void)lod;
    int min_sub = 0;
    while (min_sub < Config::NUM_SUBCHUNKS && !(sub_mask & (1 << min_sub))) min_sub++;
    int max_sub = Config::NUM_SUBCHUNKS - 1;
    while (max_sub >= 0 && !(sub_mask & (1 << max_sub))) max_sub--;
    if (min_sub > max_sub) return;

    int ly_start = std::max(1, min_sub * Config::SUBCHUNK_SIZE);
    int ly_end = std::min(Config::GRID_Y - 1, (max_sub + 1) * Config::SUBCHUNK_SIZE);

    std::vector<uint8_t> light_copy;
    const uint8_t* active_light = light_grid_ptr;
    if (!active_light) {
        std::lock_guard<std::mutex> lock(mesh_mutex);
        if (!light_grid.empty()) {
            light_copy = light_grid;
            active_light = light_copy.data();
        }
    }

    // Grab neighbor chunks for seamless water across chunk borders (single lock if not provided)
    std::shared_ptr<Chunk> nb_chunks[3][3];
    const Config::VoxelData* nb_data[3][3] = {};
    nb_data[1][1] = voxels_ptr;
    const auto* nb_src = nb_in;
    if (!nb_src && g_world) {
        g_world->get_neighbors_3x3(cx, cz, nb_chunks);
        nb_src = nb_chunks;
    }
    if (nb_src) {
        for (int dx = -1; dx <= 1; ++dx) {
            for (int dz = -1; dz <= 1; ++dz) {
                if (dx == 0 && dz == 0) continue;
                const auto& nb = nb_src[dx + 1][dz + 1];
                if (nb && !nb->voxels.empty()) {
                    nb_data[dx + 1][dz + 1] = nb->voxels.data();
                }
            }
        }
    }

    const int stride_z = Config::CHUNK_SIZE + 1;
    const int stride_y = stride_z * stride_z;

    auto get_voxel = [&](int lx, int ly, int lz) -> Config::VoxelData {
        if (ly < 0 || ly >= Config::GRID_Y) return {-1.0f, Config::AIR, 0, 0};
        if (lx >= 0 && lx <= Config::CHUNK_SIZE && lz >= 0 && lz <= Config::CHUNK_SIZE) {
            return voxels_ptr[ly * stride_y + lz * stride_z + lx];
        }
        int dcx = 0, dcz = 0;
        int nlx = lx, nlz = lz;
        if (lx < 0) { dcx = -1; nlx = lx + Config::CHUNK_SIZE; }
        else if (lx > Config::CHUNK_SIZE) { dcx = 1; nlx = lx - Config::CHUNK_SIZE; }
        if (lz < 0) { dcz = -1; nlz = lz + Config::CHUNK_SIZE; }
        else if (lz > Config::CHUNK_SIZE) { dcz = 1; nlz = lz - Config::CHUNK_SIZE; }
        if (nlx >= 0 && nlx <= Config::CHUNK_SIZE && nlz >= 0 && nlz <= Config::CHUNK_SIZE) {
            const Config::VoxelData* ptr = nb_data[dcx + 1][dcz + 1];
            if (ptr) return ptr[ly * stride_y + nlz * stride_z + nlx];
        }
        int clx = std::clamp(lx, 0, Config::CHUNK_SIZE);
        int clz = std::clamp(lz, 0, Config::CHUNK_SIZE);
        return voxels_ptr[ly * stride_y + clz * stride_z + clx];
    };

    auto is_solid_voxel = [&](const Config::VoxelData& v) -> bool {
        if (v.block == Config::AIR || Config::is_fluid_block(v.block) || v.water > 0) return false;
        if (Config::is_plant_block(v.block) || v.block == Config::TORCH) return false;
        auto it = Config::BLOCKS.find(v.block);
        if (it == Config::BLOCKS.end()) return v.density >= Config::ISO_SURFACE;
        const auto& bt = it->second;
        if (bt.shape == Config::SHAPE_TORCH || bt.shape == Config::SHAPE_PLANT || bt.shape == Config::SHAPE_FLUID) return false;
        if (bt.shape == Config::SHAPE_TERRAIN) return v.density >= Config::ISO_SURFACE;
        return true;
    };

    auto is_smooth_terrain_solid = [&](const Config::VoxelData& v) -> bool {
        if (v.block == Config::AIR || Config::is_fluid_block(v.block) || v.water > 0) return false;
        if (v.density < Config::ISO_SURFACE) return false;
        auto it = Config::BLOCKS.find(v.block);
        if (it == Config::BLOCKS.end()) return true;
        return it->second.shape == Config::SHAPE_TERRAIN;
    };

    // Exact Marching Cubes terrain floor height below (x, y, z)
    auto get_terrain_floor_y = [&](int x, int y, int z) -> float {
        Config::VoxelData v_hi = get_voxel(x, y, z);
        Config::VoxelData v_lo = get_voxel(x, y - 1, z);
        float d_hi = v_hi.density;
        float d_lo = v_lo.density;
        if (d_lo >= Config::ISO_SURFACE && d_hi < Config::ISO_SURFACE) {
            float denom = d_lo - d_hi;
            float t = (denom > 1e-4f) ? (d_lo - Config::ISO_SURFACE) / denom : 0.5f;
            return (float)(y - 1) + std::clamp(t, 0.0f, 1.0f);
        }
        return (float)y - 0.5f;
    };

    auto get_raw_water = [&](int x, int y, int z, uint8_t target_fluid = Config::WATER) -> uint8_t {
        const Config::VoxelData v = get_voxel(x, y, z);
        return (v.block == target_fluid) ? v.water : 0;
    };

    // Determine whether fluid at (x, y, z) is part of a flat hydrostatic pool/lake at ANY layer Y
    auto is_contained_pool_cell = [&](int x, int y, int z, uint8_t L, uint8_t tf) -> bool {
        if (L < 7) return false;
        uint8_t w_up = get_raw_water(x, y + 1, z, tf);
        if (w_up > 0 && w_up < 8) return false; // Waterfall landing cell, not a hydrostatic pool
        if (L >= 8) return true;
        if (w_up > 0) return false;
        if (get_raw_water(x, y - 1, z, tf) > 0) return false;
        if (!is_solid_voxel(get_voxel(x, y - 1, z))) return false;
        const int dirs[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
        int full_nb = 0;
        int contained_sides = 0;
        for (int d = 0; d < 4; ++d) {
            int nx = x + dirs[d][0];
            int nz = z + dirs[d][1];
            uint8_t nw = get_raw_water(nx, y, nz, tf);
            uint8_t nw_up = get_raw_water(nx, y + 1, nz, tf);
            if (nw == 8 && (nw_up == 0 || nw_up == 8)) full_nb++;
            if (nw >= 7 && get_raw_water(nx, y - 1, nz, tf) == 0) {
                contained_sides++;
            } else if (is_solid_voxel(get_voxel(nx, y, nz))) {
                contained_sides++;
            }
        }
        return (full_nb >= 1 && contained_sides == 4);
    };

    // Detect a 1-block cascade step cell (not a multi-block vertical waterfall shaft from a ceiling hole)
    auto is_one_block_step_cell = [&](int x, int y, int z, uint8_t tf) -> bool {
        uint8_t L = get_raw_water(x, y, z, tf);
        uint8_t w_up = get_raw_water(x, y + 1, z, tf);
        if (L == 0 || w_up == 0) return false;
        if (is_contained_pool_cell(x, y, z, L, tf)) return false;
        if (get_raw_water(x, y + 2, z, tf) > 0) return false; // Vertical waterfall shaft from ceiling
        if (get_raw_water(x, y - 1, z, tf) > 0) return false; // Continues falling below
        return true;
    };

    // Hydrostatic surface height at ANY height Y (0..127): strictly flat for pools/lakes, smooth gradient for streams/puddles
    auto get_cell_surface_y = [&](int x, int y, int z, uint8_t tf) -> float {
        uint8_t L = get_raw_water(x, y, z, tf);
        if (L == 0) return -1000.0f;
        if (is_contained_pool_cell(x, y, z, L, tf)) {
            return (get_raw_water(x, y + 1, z, tf) > 0) ? ((float)y + 0.5f) : ((float)y - 0.06f);
        }
        if (is_one_block_step_cell(x, y, z, tf)) {
            return (float)y + 0.5f;
        }
        float y_floor = get_terrain_floor_y(x, y, z);
        float h_hydro = (float)y - 0.44f + ((float)L / 8.0f) * 0.38f;
        float min_film = 0.10f + ((float)L / 8.0f) * 0.12f;
        float clamped_floor = std::min((float)y + 0.25f, y_floor);
        return std::min((float)y + 0.46f, std::max(h_hydro, clamped_floor + min_film));
    };

    // Compute corner height for node (cx_node, cz_node) at world (cx_node - 0.5, cz_node - 0.5)
    // shared by cells (cx_node - 1 .. cx_node, cz_node - 1 .. cz_node) around layer iy
    auto compute_node_height = [&](int cx_node, int iy, int cz_node, float& out_shore_factor, uint8_t tf) -> float {
        float sum_h = 0.0f;
        float sum_w = 0.0f;
        float max_pool_h = -1000.0f;
        bool has_pool = false;
        bool has_drop_to_lower_stream = false;
        bool has_upper_stream_feeding = false;

        int solid_at_iy = 0;

        for (int dx = -1; dx <= 0; ++dx) {
            for (int dz = -1; dz <= 0; ++dz) {
                int nx = cx_node + dx;
                int nz = cz_node + dz;
                Config::VoxelData v_same = get_voxel(nx, iy, nz);
                uint8_t w_same = (v_same.block == tf) ? v_same.water : 0;
                uint8_t w_up   = get_raw_water(nx, iy + 1, nz, tf);
                uint8_t w_down = get_raw_water(nx, iy - 1, nz, tf);

                if (is_smooth_terrain_solid(v_same) || is_solid_voxel(v_same)) {
                    solid_at_iy++;
                }

                if (w_up > 0) {
                    if (w_same > 0) {
                        if (is_contained_pool_cell(nx, iy, nz, w_same, tf)) {
                            has_pool = true;
                            max_pool_h = std::max(max_pool_h, get_cell_surface_y(nx, iy, nz, tf));
                        } else if (is_one_block_step_cell(nx, iy, nz, tf)) {
                            has_upper_stream_feeding = true;
                        } else {
                            // Vertical waterfall shaft landing on floor: contribute floor stream height without pulling corners into a tent spike
                            sum_h += get_cell_surface_y(nx, iy, nz, tf);
                            sum_w += 1.0f;
                        }
                    } else if (is_solid_voxel(v_same) || is_smooth_terrain_solid(v_same)) {
                        // Neighbor cell (nx, iy + 1, nz) sits on solid step and pours down 1 block into our layer iy
                        has_upper_stream_feeding = true;
                    }
                } else if (w_same > 0) {
                    float ch = get_cell_surface_y(nx, iy, nz, tf);
                    if (is_contained_pool_cell(nx, iy, nz, w_same, tf)) {
                        has_pool = true;
                        max_pool_h = std::max(max_pool_h, ch);
                    }
                    sum_h += ch;
                    sum_w += 1.0f;
                } else if (w_down > 0 && !is_solid_voxel(v_same)) {
                    // Neighbor cell has no water at iy, but has water at iy - 1 (stream drops down across this edge)
                    has_drop_to_lower_stream = true;
                }
            }
        }

        out_shore_factor = (solid_at_iy > 0) ? 0.25f : 1.0f;

        if (has_pool) return max_pool_h;
        if (has_upper_stream_feeding) return (float)iy + 0.5f;
        if (has_drop_to_lower_stream) return (float)iy - 0.5f;

        if (sum_w > 0.0f) return sum_h / sum_w;
        return (float)iy - 0.15f;
    };

    // Compute 2D horizontal flow direction for UV scrolling & normal ripple orientation
    auto compute_flow_dir = [&](int x, int y, int z, float h_nw, float h_ne, float h_sw, float h_se, uint8_t tf) -> Vector2 {
        float fx = (h_nw + h_sw) * 0.5f - (h_ne + h_se) * 0.5f;
        float fz = (h_nw + h_ne) * 0.5f - (h_sw + h_se) * 0.5f;

        const int dirs[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
        int cur_w = (int)get_raw_water(x, y, z, tf);
        for (int d = 0; d < 4; ++d) {
            int nx = x + dirs[d][0];
            int nz = z + dirs[d][1];
            int nw = (int)get_raw_water(nx, y, nz, tf);
            if (nw > 0) {
                float diff = (float)(cur_w - nw) * 0.14f;
                fx += dirs[d][0] * diff;
                fz += dirs[d][1] * diff;
            } else if (get_raw_water(nx, y - 1, nz, tf) > 0) {
                fx += dirs[d][0] * 0.55f;
                fz += dirs[d][1] * 0.55f;
            }
        }
        float len = std::sqrt(fx * fx + fz * fz);
        if (len > 1.0f) {
            fx /= len;
            fz /= len;
        }
        return {fx, fz};
    };

    const auto& water_bt = Config::BLOCKS.at(Config::WATER);
    const auto& lava_bt  = Config::BLOCKS.count(Config::LAVA) ? Config::BLOCKS.at(Config::LAVA) : water_bt;
    const float tw = 1.0f / (float)Config::TILES_ATLAS_COLS;
    const float th = 1.0f / (float)Config::TILES_ATLAS_ROWS;
    const float pad_u = tw * 0.08f;
    const float pad_v = th * 0.08f;

    auto make_tile_uvs = [&](const Config::BlockType& bt, float& out_umin, float& out_umax, float& out_vmin, float& out_vmax) {
        float tile_u0 = bt.tex_x * tw;
        float tile_v0 = ((float)Config::TILES_ATLAS_ROWS - 1.0f - (float)bt.tex_y) * th;
        out_umin = tile_u0 + pad_u;
        out_umax = tile_u0 + tw - pad_u;
        out_vmin = tile_v0 + pad_v;
        out_vmax = tile_v0 + th - pad_v;
    };
    float w_u_min, w_u_max, w_v_min, w_v_max;
    float l_u_min, l_u_max, l_v_min, l_v_max;
    make_tile_uvs(water_bt, w_u_min, w_u_max, w_v_min, w_v_max);
    make_tile_uvs(lava_bt,  l_u_min, l_u_max, l_v_min, l_v_max);

    std::vector<Vector3> fw_vertices, fw_normals;
    std::vector<Vector2> fw_uvs;
    std::vector<Vector4> fw_uvs2;
    std::vector<Color> fw_colors;
    std::vector<uint8_t> fw_fluid_type;

    // Continuous Marching Cubes density & exact SDF shoreline / water depth evaluator
    auto get_mc_density = [&](int vx, int vy, int vz) -> float {
        Config::VoxelData v = get_voxel(vx, vy, vz);
        if (is_smooth_terrain_solid(v)) return v.density;
        if (is_solid_voxel(v)) return -0.6f; // Placed blocks use exact 2D box distance
        return v.density;
    };

    auto sample_mc_trilinear = [&](float sx, float sy, float sz) -> float {
        int ix = (int)std::floor(sx);
        int iy = std::clamp((int)std::floor(sy), 0, Config::GRID_Y - 2);
        int iz = (int)std::floor(sz);
        float fx = sx - (float)ix;
        float fy = sy - (float)iy;
        float fz = sz - (float)iz;

        float d000 = get_mc_density(ix,     iy,     iz);
        float d100 = get_mc_density(ix + 1, iy,     iz);
        float d010 = get_mc_density(ix,     iy + 1, iz);
        float d110 = get_mc_density(ix + 1, iy + 1, iz);
        float d001 = get_mc_density(ix,     iy,     iz + 1);
        float d101 = get_mc_density(ix + 1, iy,     iz + 1);
        float d011 = get_mc_density(ix,     iy + 1, iz + 1);
        float d111 = get_mc_density(ix + 1, iy + 1, iz + 1);

        float c00 = d000 * (1.0f - fx) + d100 * fx;
        float c10 = d010 * (1.0f - fx) + d110 * fx;
        float c01 = d001 * (1.0f - fx) + d101 * fx;
        float c11 = d011 * (1.0f - fx) + d111 * fx;
        float c0  = c00  * (1.0f - fz) + c01  * fz;
        float c1  = c10  * (1.0f - fz) + c11  * fz;
        return c0 * (1.0f - fy) + c1 * fy;
    };

    auto compute_shore_and_depth = [&](float px, float py, float pz, float& out_shore_norm, float& out_depth_norm) {
        // 1. Signed horizontal Euclidean distance to smooth Marching Cubes shoreline (meters)
        float d0 = sample_mc_trilinear(px, py, pz);
        bool near_shore = (d0 >= -0.02f);
        if (!near_shore) {
            static const float ring[8][2] = {
                {1.1f, 0.0f}, {-1.1f, 0.0f}, {0.0f, 1.1f}, {0.0f, -1.1f},
                {0.8f, 0.8f}, {-0.8f, 0.8f}, {0.8f, -0.8f}, {-0.8f, -0.8f}
            };
            for (int r = 0; r < 8; ++r) {
                if (sample_mc_trilinear(px + ring[r][0], py, pz + ring[r][1]) >= -0.02f) {
                    near_shore = true;
                    break;
                }
            }
        }

        float dist_shore = 1.35f;
        if (near_shore) {
            const float h = 0.35f;
            float gx = (sample_mc_trilinear(px + h, py, pz) - sample_mc_trilinear(px - h, py, pz)) / (2.0f * h);
            float gz = (sample_mc_trilinear(px, py, pz + h) - sample_mc_trilinear(px, py, pz - h)) / (2.0f * h);
            float grad_xz = std::sqrt(gx * gx + gz * gz);
            dist_shore = -d0 / std::max(grad_xz, 0.32f);
        }

        // 2. Exact 2D AABB distance to any adjacent non-terrain solid cube/construction block
        int cx0 = (int)std::floor(px + 0.5f);
        int cz0 = (int)std::floor(pz + 0.5f);
        int by = std::clamp((int)std::floor(py + 0.5f), 0, Config::GRID_Y - 1);
        for (int bx = cx0 - 1; bx <= cx0 + 1; ++bx) {
            for (int bz = cz0 - 1; bz <= cz0 + 1; ++bz) {
                Config::VoxelData vb = get_voxel(bx, by, bz);
                if (!is_smooth_terrain_solid(vb) && is_solid_voxel(vb)) {
                    float dx_b = std::max({ (float)bx - 0.5f - px, 0.0f, px - ((float)bx + 0.5f) });
                    float dz_b = std::max({ (float)bz - 0.5f - pz, 0.0f, pz - ((float)bz + 0.5f) });
                    dist_shore = std::min(dist_shore, std::sqrt(dx_b * dx_b + dz_b * dz_b));
                }
            }
        }

        // Encode [-0.45m .. +1.35m] -> [0.0 .. 1.0] (0.0m exact contour maps to 0.25)
        out_shore_norm = std::clamp((dist_shore + 0.45f) / 1.80f, 0.0f, 1.0f);

        // 3. Continuous vertical water column depth (meters in [0.0 .. 3.5])
        int y_hi_idx = std::clamp((int)std::floor(py), 1, Config::GRID_Y - 2);
        float floor_y = py - 3.5f;
        for (int step = 0; step <= 4; ++step) {
            int yc = y_hi_idx - step;
            if (yc < 0) break;
            Config::VoxelData vc = get_voxel(cx0, yc, cz0);
            if (!is_smooth_terrain_solid(vc) && is_solid_voxel(vc)) {
                floor_y = (float)yc + 0.5f;
                break;
            }
            float d_hi = sample_mc_trilinear(px, (float)(yc + 1), pz);
            float d_lo = sample_mc_trilinear(px, (float)yc, pz);
            if (d_lo >= Config::ISO_SURFACE) {
                if (d_hi >= Config::ISO_SURFACE) {
                    floor_y = (float)(yc + 1);
                } else {
                    float denom = std::max(d_lo - d_hi, 1e-4f);
                    float t = std::clamp((d_lo - Config::ISO_SURFACE) / denom, 0.0f, 1.0f);
                    floor_y = (float)yc + t;
                }
                break;
            }
        }

        float depth_m = std::clamp(py - floor_y, 0.0f, 3.5f);
        out_depth_norm = depth_m / 3.5f;
    };

    auto compute_corner_openness = [&](int cx_node, int cy, int cz_node, uint8_t tf) -> float {
        int water_cnt = 0;
        for (int dx = -3; dx <= 2; ++dx) {
            for (int dz = -3; dz <= 2; ++dz) {
                if (get_raw_water(cx_node + dx, cy, cz_node + dz, tf) > 0) {
                    water_cnt++;
                }
            }
        }
        return std::clamp(((float)water_cnt - 6.0f) / 10.0f, 0.0f, 1.0f);
    };

    auto sample_vert_light = [&](const Vector3& local_v, const Vector3& n) -> Vector2 {
        if (!active_light) return {1.0f, 0.0f};
        float sx = std::clamp(local_v.x, 0.0f, (float)Config::CHUNK_SIZE);
        float sy = std::clamp(local_v.y, 0.0f, (float)(Config::GRID_Y - 1));
        float sz = std::clamp(local_v.z, 0.0f, (float)Config::CHUNK_SIZE);
        auto lv = VoxelLighting::sample_smooth_light(active_light, Config::CHUNK_SIZE + 1, Config::GRID_Y, Config::CHUNK_SIZE + 1, sx, sy, sz, n);
        return {lv.sunlight, lv.blocklight};
    };

    auto emit_tri = [&](const Vector3& a, const Vector3& b, const Vector3& c,
                        const Vector2& uva, const Vector2& uvb, const Vector2& uvc,
                        const Color& ca, const Color& cb, const Color& cc,
                        const Vector3* custom_n = nullptr,
                        float d_a = 0.45f, float d_b = 0.45f, float d_c = 0.45f,
                        float o_a = 1.0f, float o_b = 1.0f, float o_c = 1.0f,
                        uint8_t is_lava_flag = 0) {
        Vector3 n;
        if (custom_n) {
            n = *custom_n;
        } else {
            Vector3 u = {b.x - a.x, b.y - a.y, b.z - a.z};
            Vector3 v = {c.x - a.x, c.y - a.y, c.z - a.z};
            n = {
                u.y * v.z - u.z * v.y,
                u.z * v.x - u.x * v.z,
                u.x * v.y - u.y * v.x
            };
            float len = std::sqrt(n.x * n.x + n.y * n.y + n.z * n.z);
            if (len < 1e-5f) return;
            n.x /= len; n.y /= len; n.z /= len;
        }

        Vector2 l_a = sample_vert_light(a, n);
        Vector2 l_b = sample_vert_light(b, n);
        Vector2 l_c = sample_vert_light(c, n);

        fw_vertices.push_back(a); fw_vertices.push_back(b); fw_vertices.push_back(c);
        fw_normals.push_back(n);  fw_normals.push_back(n);  fw_normals.push_back(n);
        fw_uvs.push_back(uva);    fw_uvs.push_back(uvb);    fw_uvs.push_back(uvc);
        fw_uvs2.push_back({ l_a.x, l_a.y, d_a, o_a });
        fw_uvs2.push_back({ l_b.x, l_b.y, d_b, o_b });
        fw_uvs2.push_back({ l_c.x, l_c.y, d_c, o_c });
        fw_colors.push_back(ca);  fw_colors.push_back(cb);  fw_colors.push_back(cc);
        fw_fluid_type.push_back(is_lava_flag);
        fw_fluid_type.push_back(is_lava_flag);
        fw_fluid_type.push_back(is_lava_flag);
    };

    auto make_water_color = [&](Vector2 flow, bool is_flowing_cell, float shore_foam) -> Color {
        uint8_t r = (uint8_t)std::clamp((int)((flow.x * 0.5f + 0.5f) * 255.0f), 0, 255);
        uint8_t g = (uint8_t)std::clamp((int)((flow.y * 0.5f + 0.5f) * 255.0f), 0, 255);
        uint8_t b = is_flowing_cell ? 255 : 0;
        uint8_t a = (uint8_t)std::clamp((int)(shore_foam * 255.0f), 0, 255);
        return {r, g, b, a};
    };

    // Adjust corner XZ at height y_vert: push shoreline corners into smooth terrain so the water surface
    // tucks seamlessly under Marching Cubes banks without jagged teeth or shoreline gaps.
    auto adjust_corner_xz = [&](int cx_node, int cz_node, float y_vert,
                                float& io_x, float& io_z) {
        io_x = (float)cx_node - 0.5f;
        io_z = (float)cz_node - 0.5f;

        int y0 = (int)std::floor(y_vert);
        float t = std::clamp(y_vert - (float)y0, 0.0f, 1.0f);
        auto is_smooth_solid_at_y = [&](int vx, int vz) -> bool {
            Config::VoxelData v0 = get_voxel(vx, y0, vz);
            Config::VoxelData v1 = get_voxel(vx, y0 + 1, vz);
            if (!is_smooth_terrain_solid(v0) && !is_smooth_terrain_solid(v1)) return false;
            if (y0 > 0) {
                Config::VoxelData v_below = get_voxel(vx, y0 - 1, vz);
                if (!is_smooth_terrain_solid(v_below) && !is_solid_voxel(v_below)) return false;
            }
            float d = v0.density * (1.0f - t) + v1.density * t;
            return d >= Config::ISO_SURFACE;
        };

        bool s00 = is_smooth_solid_at_y(cx_node - 1, cz_node - 1);
        bool s10 = is_smooth_solid_at_y(cx_node,     cz_node - 1);
        bool s01 = is_smooth_solid_at_y(cx_node - 1, cz_node);
        bool s11 = is_smooth_solid_at_y(cx_node,     cz_node);

        int solid_cnt = (s00 ? 1 : 0) + (s10 ? 1 : 0) + (s01 ? 1 : 0) + (s11 ? 1 : 0);
        if (solid_cnt > 0 && solid_cnt < 4) {
            float push_x = 0.0f, push_z = 0.0f;
            if (s00) { push_x -= 1.0f; push_z -= 1.0f; }
            if (s10) { push_x += 1.0f; push_z -= 1.0f; }
            if (s01) { push_x -= 1.0f; push_z += 1.0f; }
            if (s11) { push_x += 1.0f; push_z += 1.0f; }
            const float extend = (solid_cnt == 1) ? 0.22f : 0.50f;
            if (push_x < -0.1f) io_x -= extend;
            else if (push_x > 0.1f) io_x += extend;
            if (push_z < -0.1f) io_z -= extend;
            else if (push_z > 0.1f) io_z += extend;
        }
    };

    for (int iy = ly_start; iy < ly_end; ++iy) {
        for (int iz = 0; iz < Config::CHUNK_SIZE; ++iz) {
            for (int ix = 0; ix < Config::CHUNK_SIZE; ++ix) {
                Config::VoxelData cell_v = get_voxel(ix, iy, iz);
                if (!Config::is_fluid_block(cell_v.block) || cell_v.water == 0) continue;

                const uint8_t tf = cell_v.block;
                const bool is_lava_cell = (tf == Config::LAVA);
                const uint8_t lava_flag = is_lava_cell ? 1 : 0;
                const float u_min = is_lava_cell ? l_u_min : w_u_min;
                const float u_max = is_lava_cell ? l_u_max : w_u_max;
                const float v_min = is_lava_cell ? l_v_min : w_v_min;
                const float v_max = is_lava_cell ? l_v_max : w_v_max;

                uint8_t wL = cell_v.water;
                uint8_t w_above = get_raw_water(ix, iy + 1, iz, tf);
                bool has_w_above = (w_above > 0);
                bool has_w_below = (get_raw_water(ix, iy - 1, iz, tf) > 0);
                bool is_pool = is_contained_pool_cell(ix, iy, iz, wL, tf);
                bool is_submerged_pool = is_pool && has_w_above && is_contained_pool_cell(ix, iy + 1, iz, w_above, tf);
                bool is_waterfall = (!is_submerged_pool) && (has_w_above || (!is_pool && has_w_below && !is_solid_voxel(get_voxel(ix, iy - 1, iz))));

                float s_nw = 0.0f, s_sw = 0.0f, s_se = 0.0f, s_ne = 0.0f;
                float h_nw, h_sw, h_se, h_ne;

                if (has_w_above) {
                    h_nw = h_sw = h_se = h_ne = (float)iy + 0.5f;
                } else {
                    h_nw = compute_node_height(ix,     iy, iz,     s_nw, tf);
                    h_sw = compute_node_height(ix,     iy, iz + 1, s_sw, tf);
                    h_se = compute_node_height(ix + 1, iy, iz + 1, s_se, tf);
                    h_ne = compute_node_height(ix + 1, iy, iz,     s_ne, tf);
                }

                float x_nw, z_nw, x_sw, z_sw, x_se, z_se, x_ne, z_ne;
                adjust_corner_xz(ix,     iz,     h_nw, x_nw, z_nw);
                adjust_corner_xz(ix,     iz + 1, h_sw, x_sw, z_sw);
                adjust_corner_xz(ix + 1, iz + 1, h_se, x_se, z_se);
                adjust_corner_xz(ix + 1, iz,     h_ne, x_ne, z_ne);

                Vector2 flow = compute_flow_dir(ix, iy, iz, h_nw, h_ne, h_sw, h_se, tf);
                float flow_mag = std::sqrt(flow.x * flow.x + flow.y * flow.y);
                bool flowing_flag = (!is_pool && wL < 8) || is_waterfall || (flow_mag > 0.12f);

                // 1. Top Surface (shared-corner quad with smooth bilinear normal so there are zero diagonal creases)
                if (!has_w_above) {
                    Vector3 p_nw = {x_nw, h_nw, z_nw};
                    Vector3 p_sw = {x_sw, h_sw, z_sw};
                    Vector3 p_se = {x_se, h_se, z_se};
                    Vector3 p_ne = {x_ne, h_ne, z_ne};

                    Vector3 smooth_top_n = {
                        (h_nw + h_sw) * 0.5f - (h_ne + h_se) * 0.5f,
                        1.0f,
                        (h_nw + h_ne) * 0.5f - (h_sw + h_se) * 0.5f
                    };
                    float n_len = std::sqrt(smooth_top_n.x * smooth_top_n.x + smooth_top_n.y * smooth_top_n.y + smooth_top_n.z * smooth_top_n.z);
                    if (n_len > 1e-5f) {
                        smooth_top_n.x /= n_len;
                        smooth_top_n.y /= n_len;
                        smooth_top_n.z /= n_len;
                    } else {
                        smooth_top_n = {0.0f, 1.0f, 0.0f};
                    }

                    float s_norm_nw = 1.0f, s_norm_sw = 1.0f, s_norm_se = 1.0f, s_norm_ne = 1.0f;
                    float d_norm_nw = 0.5f, d_norm_sw = 0.5f, d_norm_se = 0.5f, d_norm_ne = 0.5f;
                    compute_shore_and_depth(x_nw, h_nw, z_nw, s_norm_nw, d_norm_nw);
                    compute_shore_and_depth(x_sw, h_sw, z_sw, s_norm_sw, d_norm_sw);
                    compute_shore_and_depth(x_se, h_se, z_se, s_norm_se, d_norm_se);
                    compute_shore_and_depth(x_ne, h_ne, z_ne, s_norm_ne, d_norm_ne);

                    float o_nw = is_lava_cell ? 0.0f : compute_corner_openness(ix,     iy, iz, tf);
                    float o_sw = is_lava_cell ? 0.0f : compute_corner_openness(ix,     iy, iz + 1, tf);
                    float o_se = is_lava_cell ? 0.0f : compute_corner_openness(ix + 1, iy, iz + 1, tf);
                    float o_ne = is_lava_cell ? 0.0f : compute_corner_openness(ix + 1, iy, iz, tf);

                    Color c_nw = make_water_color(flow, flowing_flag, s_norm_nw);
                    Color c_sw = make_water_color(flow, flowing_flag, s_norm_sw);
                    Color c_se = make_water_color(flow, flowing_flag, s_norm_se);
                    Color c_ne = make_water_color(flow, flowing_flag, s_norm_ne);

                    Vector2 uv_nw = {u_min, v_min};
                    Vector2 uv_sw = {u_min, v_max};
                    Vector2 uv_se = {u_max, v_max};
                    Vector2 uv_ne = {u_max, v_min};

                    emit_tri(p_nw, p_sw, p_se, uv_nw, uv_sw, uv_se, c_nw, c_sw, c_se, &smooth_top_n, d_norm_nw, d_norm_sw, d_norm_se, o_nw, o_sw, o_se, lava_flag);
                    emit_tri(p_nw, p_se, p_ne, uv_nw, uv_se, uv_ne, c_nw, c_se, c_ne, &smooth_top_n, d_norm_nw, d_norm_se, d_norm_ne, o_nw, o_se, o_ne, lava_flag);
                }

                auto is_opaque_full_cube = [&](const Config::VoxelData& v) -> bool {
                    if (v.block == Config::AIR || Config::is_fluid_block(v.block) || v.water > 0) return false;
                    auto it = Config::BLOCKS.find(v.block);
                    if (it == Config::BLOCKS.end()) return false;
                    return it->second.shape == Config::SHAPE_CUBE && !it->second.transparent;
                };

                auto corner_has_air_below = [&](int cx_node, int cz_node) -> bool {
                    for (int dx = -1; dx <= 0; ++dx) {
                        for (int dz = -1; dz <= 0; ++dz) {
                            Config::VoxelData vd = get_voxel(cx_node + dx, iy - 1, cz_node + dz);
                            if (vd.water == 0 && !is_solid_voxel(vd)) return true;
                        }
                    }
                    return false;
                };

                // Bottom heights for the 4 corners
                float b_nw, b_sw, b_se, b_ne;
                if (has_w_above && has_w_below) {
                    b_nw = b_sw = b_se = b_ne = (float)iy - 0.5f;
                } else if (has_w_below) {
                    b_nw = std::min((float)iy - 0.5f, h_nw);
                    b_sw = std::min((float)iy - 0.5f, h_sw);
                    b_se = std::min((float)iy - 0.5f, h_se);
                    b_ne = std::min((float)iy - 0.5f, h_ne);
                } else {
                    float fy = get_terrain_floor_y(ix, iy, iz);
                    float lifted_nw = std::max((float)iy - 0.5f, std::min(h_nw - 0.05f, fy - 0.10f));
                    float lifted_sw = std::max((float)iy - 0.5f, std::min(h_sw - 0.05f, fy - 0.10f));
                    float lifted_se = std::max((float)iy - 0.5f, std::min(h_se - 0.05f, fy - 0.10f));
                    float lifted_ne = std::max((float)iy - 0.5f, std::min(h_ne - 0.05f, fy - 0.10f));
                    b_nw = corner_has_air_below(ix,     iz)     ? ((float)iy - 0.5f) : lifted_nw;
                    b_sw = corner_has_air_below(ix,     iz + 1) ? ((float)iy - 0.5f) : lifted_sw;
                    b_se = corner_has_air_below(ix + 1, iz + 1) ? ((float)iy - 0.5f) : lifted_se;
                    b_ne = corner_has_air_below(ix + 1, iz)     ? ((float)iy - 0.5f) : lifted_ne;
                }

                float bx_nw, bz_nw, bx_sw, bz_sw, bx_se, bz_se, bx_ne, bz_ne;
                adjust_corner_xz(ix,     iz,     b_nw, bx_nw, bz_nw);
                adjust_corner_xz(ix,     iz + 1, b_sw, bx_sw, bz_sw);
                adjust_corner_xz(ix + 1, iz + 1, b_se, bx_se, bz_se);
                adjust_corner_xz(ix + 1, iz,     b_ne, bx_ne, bz_ne);

                // 2. Side Walls (fluid-to-air interfaces; never submerged lake-floor stairs, never cull around pointed rock spikes)
                auto is_open_air = [&](int vx, int vy, int vz) -> bool {
                    Config::VoxelData v = get_voxel(vx, vy, vz);
                    return (v.water == 0 && !is_solid_voxel(v));
                };

                const int node_ix[4] = {ix, ix, ix + 1, ix + 1};
                const int node_iz[4] = {iz, iz + 1, iz + 1, iz};
                const float cx_arr[4] = {x_nw, x_sw, x_se, x_ne};
                const float cz_arr[4] = {z_nw, z_sw, z_se, z_ne};
                const float ch_arr[4] = {h_nw, h_sw, h_se, h_ne};
                const float cb_arr[4] = {b_nw, b_sw, b_se, b_ne};
                bool is_shaft_waterfall = has_w_above && !is_submerged_pool && !is_one_block_step_cell(ix, iy, iz, tf);

                auto emit_side_wall = [&](int dx, int dz, int k0, int k1) {
                    int nx = ix + dx;
                    int nz = iz + dz;
                    uint8_t nb_w = get_raw_water(nx, iy, nz, tf);
                    float ta = is_shaft_waterfall ? ((float)iy + 0.5f) : ch_arr[k0];
                    float tb = is_shaft_waterfall ? ((float)iy + 0.5f) : ch_arr[k1];
                    float ba = cb_arr[k0];
                    float bb = cb_arr[k1];
                    if (nb_w > 0) {
                        if (!has_w_above || is_submerged_pool || get_raw_water(nx, iy + 1, nz, tf) > 0 || is_solid_voxel(get_voxel(nx, iy + 1, nz))) return;
                        float dummy_shore0 = 0.0f, dummy_shore1 = 0.0f;
                        float nb_ta = is_contained_pool_cell(nx, iy, nz, nb_w, tf)
                            ? get_cell_surface_y(nx, iy, nz, tf)
                            : compute_node_height(node_ix[k0], iy, node_iz[k0], dummy_shore0, tf);
                        float nb_tb = is_contained_pool_cell(nx, iy, nz, nb_w, tf)
                            ? get_cell_surface_y(nx, iy, nz, tf)
                            : compute_node_height(node_ix[k1], iy, node_iz[k1], dummy_shore1, tf);
                        ba = std::max(ba, nb_ta);
                        bb = std::max(bb, nb_tb);
                    } else {
                        Config::VoxelData nv = get_voxel(nx, iy, nz);
                        if (is_solid_voxel(nv) || is_smooth_terrain_solid(nv)) {
                            int px = (dz != 0) ? 1 : 0;
                            int pz = (dx != 0) ? 1 : 0;
                            bool neighbor_touches_air =
                                is_open_air(nx + dx, iy, nz + dz) ||
                                is_open_air(nx, iy - 1, nz) ||
                                is_open_air(nx - px, iy, nz - pz) ||
                                is_open_air(nx + px, iy, nz + pz);
                            if (!neighbor_touches_air) return;
                        } else if (!is_pool && get_raw_water(nx, iy - 1, nz, tf) > 0) {
                            // Clamp bottom to shared edge with lower stream; naturally skips flat 1-block ramps while emitting multi-step vertical walls
                            ba = std::max(ba, (float)iy - 0.5f);
                            bb = std::max(bb, (float)iy - 0.5f);
                        }
                    }

                    if (ta - ba < 0.015f && tb - bb < 0.015f) return;

                    float bot_xa = cx_arr[k0], bot_za = cz_arr[k0];
                    float bot_xb = cx_arr[k1], bot_zb = cz_arr[k1];
                    adjust_corner_xz(node_ix[k0], node_iz[k0], ba, bot_xa, bot_za);
                    adjust_corner_xz(node_ix[k1], node_iz[k1], bb, bot_xb, bot_zb);

                    // Fast-path occlusion by full opaque constructed block
                    if (is_opaque_full_cube(get_voxel(nx, iy, nz)) &&
                        std::max(ta, tb) <= (float)iy + 0.501f &&
                        (std::min(ba, bb) >= (float)iy - 0.501f || is_opaque_full_cube(get_voxel(nx, iy - 1, nz)))) {
                        return;
                    }

                    // Exact Marching Cubes quad burial test (cull only when ALL 7 points sit inside solid rock)
                    const float push_x = 0.15f * static_cast<float>(dx);
                    const float push_z = 0.15f * static_cast<float>(dz);
                    const float ba_probe = std::min(ba + 0.02f, ta);
                    const float bb_probe = std::min(bb + 0.02f, tb);
                    const float ta_probe = std::max(ta - 0.02f, ba);
                    const float tb_probe = std::max(tb - 0.02f, bb);
                    const float mid_bot_x = 0.5f * (bot_xa + bot_xb);
                    const float mid_bot_y = 0.5f * (ba_probe + bb_probe);
                    const float mid_bot_z = 0.5f * (bot_za + bot_zb);
                    const float mid_top_x = 0.5f * (cx_arr[k0] + cx_arr[k1]);
                    const float mid_top_y = 0.5f * (ta_probe + tb_probe);
                    const float mid_top_z = 0.5f * (cz_arr[k0] + cz_arr[k1]);
                    if (sample_mc_trilinear(bot_xa + push_x, ba_probe, bot_za + push_z) >= 0.08f &&
                        sample_mc_trilinear(bot_xb + push_x, bb_probe, bot_zb + push_z) >= 0.08f &&
                        sample_mc_trilinear(cx_arr[k0] + push_x, ta_probe, cz_arr[k0] + push_z) >= 0.08f &&
                        sample_mc_trilinear(cx_arr[k1] + push_x, tb_probe, cz_arr[k1] + push_z) >= 0.08f &&
                        sample_mc_trilinear(mid_bot_x + push_x, mid_bot_y, mid_bot_z + push_z) >= 0.08f &&
                        sample_mc_trilinear(mid_top_x + push_x, mid_top_y, mid_top_z + push_z) >= 0.08f &&
                        sample_mc_trilinear(0.5f * (mid_bot_x + mid_top_x) + push_x, 0.5f * (mid_bot_y + mid_top_y), 0.5f * (mid_bot_z + mid_top_z) + push_z) >= 0.08f) {
                        return;
                    }

                    Color side_col = make_water_color({0.0f, -1.0f}, true, 0.85f);
                    Vector3 va_bot = {bot_xa, ba, bot_za};
                    Vector3 vb_bot = {bot_xb, bb, bot_zb};
                    Vector3 vb_top = {cx_arr[k1], tb, cz_arr[k1]};
                    Vector3 va_top = {cx_arr[k0], ta, cz_arr[k0]};

                    Vector2 uv_ab = {u_min, v_max};
                    Vector2 uv_bb = {u_max, v_max};
                    Vector2 uv_bt = {u_max, v_min};
                    Vector2 uv_at = {u_min, v_min};

                    emit_tri(va_bot, vb_bot, vb_top, uv_ab, uv_bb, uv_bt, side_col, side_col, side_col, nullptr, 0.45f, 0.45f, 0.45f, 1.0f, 1.0f, 1.0f, lava_flag);
                    emit_tri(va_bot, vb_top, va_top, uv_ab, uv_bt, uv_at, side_col, side_col, side_col, nullptr, 0.45f, 0.45f, 0.45f, 1.0f, 1.0f, 1.0f, lava_flag);
                };

                // West (-X: NW->SW), South (+Z: SW->SE), East (+X: SE->NE), North (-Z: NE->NW)
                emit_side_wall(-1,  0, 0, 1);
                emit_side_wall( 0,  1, 1, 2);
                emit_side_wall( 1,  0, 2, 3);
                emit_side_wall( 0, -1, 3, 0);

                // 3. Bottom Face (emit over air OR pointed/partial solid terrain bordering open air, never buried lake floor)
                Config::VoxelData v_down = get_voxel(ix, iy - 1, iz);
                if (v_down.water == 0) {
                    bool bot_buried = is_opaque_full_cube(v_down);
                    if (!bot_buried && (is_solid_voxel(v_down) || is_smooth_terrain_solid(v_down))) {
                        bool down_touches_air =
                            is_open_air(ix, iy - 2, iz) ||
                            is_open_air(ix - 1, iy - 1, iz) || is_open_air(ix + 1, iy - 1, iz) ||
                            is_open_air(ix, iy - 1, iz - 1) || is_open_air(ix, iy - 1, iz + 1);
                        if (!down_touches_air) {
                            bot_buried = true;
                        } else {
                            float cx_bot = 0.25f * (bx_nw + bx_sw + bx_se + bx_ne);
                            float cy_bot = 0.25f * (b_nw + b_sw + b_se + b_ne) - 0.08f;
                            float cz_bot = 0.25f * (bz_nw + bz_sw + bz_se + bz_ne);
                            bot_buried =
                                sample_mc_trilinear(bx_nw, b_nw - 0.08f, bz_nw) >= 0.05f &&
                                sample_mc_trilinear(bx_sw, b_sw - 0.08f, bz_sw) >= 0.05f &&
                                sample_mc_trilinear(bx_se, b_se - 0.08f, bz_se) >= 0.05f &&
                                sample_mc_trilinear(bx_ne, b_ne - 0.08f, bz_ne) >= 0.05f &&
                                sample_mc_trilinear(cx_bot, cy_bot, cz_bot) >= 0.05f;
                        }
                    }
                    if (!bot_buried) {
                        Vector3 p0 = {bx_nw, b_nw, bz_nw};
                        Vector3 p1 = {bx_sw, b_sw, bz_sw};
                        Vector3 p2 = {bx_se, b_se, bz_se};
                        Vector3 p3 = {bx_ne, b_ne, bz_ne};
                        Vector3 bot_n = {0.0f, -1.0f, 0.0f};
                        Color bot_col = make_water_color(flow, true, 0.85f);
                        emit_tri(p0, p2, p1, {u_min, v_min}, {u_max, v_max}, {u_min, v_max}, bot_col, bot_col, bot_col, &bot_n, 0.45f, 0.45f, 0.45f, 1.0f, 1.0f, 1.0f, lava_flag);
                        emit_tri(p0, p3, p2, {u_min, v_min}, {u_max, v_min}, {u_max, v_max}, bot_col, bot_col, bot_col, &bot_n, 0.45f, 0.45f, 0.45f, 1.0f, 1.0f, 1.0f, lava_flag);
                    }
                }
            }
        }
    }

    // Transform vertices to world coordinates
    for (auto& v : fw_vertices) {
        v.x += cx * Config::CHUNK_SIZE;
        v.z += cz * Config::CHUNK_SIZE;
    }

    {
        std::lock_guard<std::mutex> lock(mesh_mutex);
        for (int s = 0; s < Config::NUM_SUBCHUNKS; ++s) {
            if ((sub_mask & (1 << s)) != 0) {
                subchunks[s].w_vertices.clear();
                subchunks[s].w_normals.clear();
                subchunks[s].w_uvs.clear();
                subchunks[s].w_uvs2.clear();
                subchunks[s].w_colors.clear();
                subchunks[s].w_fluid_type.clear();
            }
        }

        for (size_t i = 0; i < fw_vertices.size(); i += 3) {
            float avg_y = (fw_vertices[i].y + fw_vertices[i+1].y + fw_vertices[i+2].y) / 3.0f;
            int s = std::clamp((int)std::floor(avg_y / (float)Config::SUBCHUNK_SIZE), 0, Config::NUM_SUBCHUNKS - 1);
            if ((sub_mask & (1 << s)) != 0) {
                subchunks[s].w_vertices.push_back(fw_vertices[i]);
                subchunks[s].w_vertices.push_back(fw_vertices[i+1]);
                subchunks[s].w_vertices.push_back(fw_vertices[i+2]);

                subchunks[s].w_normals.push_back(fw_normals[i]);
                subchunks[s].w_normals.push_back(fw_normals[i+1]);
                subchunks[s].w_normals.push_back(fw_normals[i+2]);

                subchunks[s].w_uvs.push_back(fw_uvs[i]);
                subchunks[s].w_uvs.push_back(fw_uvs[i+1]);
                subchunks[s].w_uvs.push_back(fw_uvs[i+2]);

                subchunks[s].w_uvs2.push_back(fw_uvs2[i]);
                subchunks[s].w_uvs2.push_back(fw_uvs2[i+1]);
                subchunks[s].w_uvs2.push_back(fw_uvs2[i+2]);

                subchunks[s].w_colors.push_back(fw_colors[i]);
                subchunks[s].w_colors.push_back(fw_colors[i+1]);
                subchunks[s].w_colors.push_back(fw_colors[i+2]);

                subchunks[s].w_fluid_type.push_back(fw_fluid_type[i]);
                subchunks[s].w_fluid_type.push_back(fw_fluid_type[i+1]);
                subchunks[s].w_fluid_type.push_back(fw_fluid_type[i+2]);
            }
        }
    }
}

void Chunk::pack_meshes(int mask, uint8_t sub_mask, bool cache_subchunks) {
    std::lock_guard<std::mutex> lock(mesh_mutex);

    if ((mask & 2) != 0) {
        if (!cache_subchunks) {
            size_t total_solid = 0, total_plants = 0, total_trans = 0;
            for (int s = 0; s < Config::NUM_SUBCHUNKS; ++s) {
                total_solid += subchunks[s].s_vertices.size() + subchunks[s].b_vertices.size();
                total_plants += subchunks[s].p_vertices.size();
                total_trans += subchunks[s].t_vertices.size();
            }

            std::vector<PackedTerrainVertex> raw_solid;
            std::vector<PackedTerrainVertex> raw_plants;
            std::vector<PackedTerrainVertex> raw_trans;
            raw_solid.reserve(total_solid);
            raw_plants.reserve(total_plants);
            raw_trans.reserve(total_trans);

            std::array<SubChunkRange, Config::NUM_SUBCHUNKS> solid_ranges{};
            std::array<SubChunkRange, Config::NUM_SUBCHUNKS> plants_ranges{};
            std::array<SubChunkRange, Config::NUM_SUBCHUNKS> trans_ranges{};

            for (int s = 0; s < Config::NUM_SUBCHUNKS; ++s) {
                auto& sc = subchunks[s];
                int s_start = static_cast<int>(raw_solid.size());
                int p_start = static_cast<int>(raw_plants.size());
                int t_start = static_cast<int>(raw_trans.size());

                if (!sc.s_vertices.empty()) {
                    append_packed_terrain_tris(raw_solid, sc.s_vertices, sc.s_normals, sc.s_uvs, sc.s_uvs2, sc.s_colors);
                    pack_raycast_mesh(sc.s_vertices, sc.next_solid_mesh);
                    std::vector<Vector3>().swap(sc.s_vertices);
                    std::vector<Vector3>().swap(sc.s_normals);
                    std::vector<Vector2>().swap(sc.s_uvs);
                    std::vector<Vector2>().swap(sc.s_uvs2);
                    std::vector<Color>().swap(sc.s_colors);
                } else {
                    free_raycast_mesh(sc.next_solid_mesh);
                }

                if (!sc.b_vertices.empty()) {
                    append_packed_terrain_tris(raw_solid, sc.b_vertices, sc.b_normals, sc.b_uvs, sc.b_uvs2, sc.b_colors);
                    pack_raycast_mesh(sc.b_vertices, sc.next_build_mesh);
                    std::vector<Vector3>().swap(sc.b_vertices);
                    std::vector<Vector3>().swap(sc.b_normals);
                    std::vector<Vector2>().swap(sc.b_uvs);
                    std::vector<Vector2>().swap(sc.b_uvs2);
                    std::vector<Color>().swap(sc.b_colors);
                } else {
                    free_raycast_mesh(sc.next_build_mesh);
                }

                sc.next_plant_hitboxes = std::move(sc.p_hitboxes);
                if (!sc.p_vertices.empty()) {
                    append_packed_terrain_tris(raw_plants, sc.p_vertices, sc.p_normals, sc.p_uvs, sc.p_uvs, sc.p_colors);
                    std::vector<Vector3>().swap(sc.p_vertices);
                    std::vector<Vector3>().swap(sc.p_normals);
                    std::vector<Vector2>().swap(sc.p_uvs);
                    std::vector<Color>().swap(sc.p_colors);
                }

                if (!sc.t_vertices.empty()) {
                    append_packed_terrain_tris(raw_trans, sc.t_vertices, sc.t_normals, sc.t_uvs, sc.t_uvs2, sc.t_colors);
                    pack_raycast_mesh(sc.t_vertices, sc.next_trans_mesh);
                    std::vector<Vector3>().swap(sc.t_vertices);
                    std::vector<Vector3>().swap(sc.t_normals);
                    std::vector<Vector2>().swap(sc.t_uvs);
                    std::vector<Vector2>().swap(sc.t_uvs2);
                    std::vector<Color>().swap(sc.t_colors);
                } else {
                    free_raycast_mesh(sc.next_trans_mesh);
                }

                solid_ranges[s]  = { s_start, static_cast<int>(raw_solid.size())  - s_start };
                plants_ranges[s] = { p_start, static_cast<int>(raw_plants.size()) - p_start };
                trans_ranges[s]  = { t_start, static_cast<int>(raw_trans.size())  - t_start };
            }

            dedup_into_staged(raw_solid, next_gpu_solid, 0.25f);
            dedup_into_staged(raw_plants, next_gpu_plants, 0.25f);
            dedup_into_staged(raw_trans, next_gpu_trans, 0.25f);
            next_gpu_solid.sub_ranges  = solid_ranges;
            next_gpu_plants.sub_ranges = plants_ranges;
            next_gpu_trans.sub_ranges  = trans_ranges;
        } else {
            for (int s = 0; s < Config::NUM_SUBCHUNKS; ++s) {
                if ((sub_mask & (1u << s)) == 0) continue;
                auto& sc = subchunks[s];
                sc.cached_solid.clear();
                sc.cached_plants.clear();
                sc.cached_trans.clear();

                if (!sc.s_vertices.empty()) {
                    append_packed_terrain_tris(sc.cached_solid, sc.s_vertices, sc.s_normals, sc.s_uvs, sc.s_uvs2, sc.s_colors);
                    pack_raycast_mesh(sc.s_vertices, sc.next_solid_mesh);
                    std::vector<Vector3>().swap(sc.s_vertices);
                    std::vector<Vector3>().swap(sc.s_normals);
                    std::vector<Vector2>().swap(sc.s_uvs);
                    std::vector<Vector2>().swap(sc.s_uvs2);
                    std::vector<Color>().swap(sc.s_colors);
                } else {
                    free_raycast_mesh(sc.next_solid_mesh);
                }

                if (!sc.b_vertices.empty()) {
                    append_packed_terrain_tris(sc.cached_solid, sc.b_vertices, sc.b_normals, sc.b_uvs, sc.b_uvs2, sc.b_colors);
                    pack_raycast_mesh(sc.b_vertices, sc.next_build_mesh);
                    std::vector<Vector3>().swap(sc.b_vertices);
                    std::vector<Vector3>().swap(sc.b_normals);
                    std::vector<Vector2>().swap(sc.b_uvs);
                    std::vector<Vector2>().swap(sc.b_uvs2);
                    std::vector<Color>().swap(sc.b_colors);
                } else {
                    free_raycast_mesh(sc.next_build_mesh);
                }

                sc.next_plant_hitboxes = std::move(sc.p_hitboxes);
                if (!sc.p_vertices.empty()) {
                    append_packed_terrain_tris(sc.cached_plants, sc.p_vertices, sc.p_normals, sc.p_uvs, sc.p_uvs, sc.p_colors);
                    std::vector<Vector3>().swap(sc.p_vertices);
                    std::vector<Vector3>().swap(sc.p_normals);
                    std::vector<Vector2>().swap(sc.p_uvs);
                    std::vector<Color>().swap(sc.p_colors);
                }

                if (!sc.t_vertices.empty()) {
                    append_packed_terrain_tris(sc.cached_trans, sc.t_vertices, sc.t_normals, sc.t_uvs, sc.t_uvs2, sc.t_colors);
                    pack_raycast_mesh(sc.t_vertices, sc.next_trans_mesh);
                    std::vector<Vector3>().swap(sc.t_vertices);
                    std::vector<Vector3>().swap(sc.t_normals);
                    std::vector<Vector2>().swap(sc.t_uvs);
                    std::vector<Vector2>().swap(sc.t_uvs2);
                    std::vector<Color>().swap(sc.t_colors);
                } else {
                    free_raycast_mesh(sc.next_trans_mesh);
                }
            }

            size_t total_solid = 0, total_plants = 0, total_trans = 0;
            for (int s = 0; s < Config::NUM_SUBCHUNKS; ++s) {
                total_solid += subchunks[s].cached_solid.size();
                total_plants += subchunks[s].cached_plants.size();
                total_trans += subchunks[s].cached_trans.size();
            }

            std::vector<PackedTerrainVertex> raw_solid;
            std::vector<PackedTerrainVertex> raw_plants;
            std::vector<PackedTerrainVertex> raw_trans;
            raw_solid.reserve(total_solid);
            raw_plants.reserve(total_plants);
            raw_trans.reserve(total_trans);

            std::array<SubChunkRange, Config::NUM_SUBCHUNKS> solid_ranges{};
            std::array<SubChunkRange, Config::NUM_SUBCHUNKS> plants_ranges{};
            std::array<SubChunkRange, Config::NUM_SUBCHUNKS> trans_ranges{};

            for (int s = 0; s < Config::NUM_SUBCHUNKS; ++s) {
                auto& sc = subchunks[s];
                int s_start = static_cast<int>(raw_solid.size());
                int p_start = static_cast<int>(raw_plants.size());
                int t_start = static_cast<int>(raw_trans.size());
                raw_solid.insert(raw_solid.end(), sc.cached_solid.begin(), sc.cached_solid.end());
                raw_plants.insert(raw_plants.end(), sc.cached_plants.begin(), sc.cached_plants.end());
                raw_trans.insert(raw_trans.end(), sc.cached_trans.begin(), sc.cached_trans.end());
                solid_ranges[s]  = { s_start, static_cast<int>(raw_solid.size())  - s_start };
                plants_ranges[s] = { p_start, static_cast<int>(raw_plants.size()) - p_start };
                trans_ranges[s]  = { t_start, static_cast<int>(raw_trans.size())  - t_start };
            }

            dedup_into_staged(raw_solid, next_gpu_solid, 0.25f);
            dedup_into_staged(raw_plants, next_gpu_plants, 0.25f);
            dedup_into_staged(raw_trans, next_gpu_trans, 0.25f);
            next_gpu_solid.sub_ranges  = solid_ranges;
            next_gpu_plants.sub_ranges = plants_ranges;
            next_gpu_trans.sub_ranges  = trans_ranges;
            if (sub_mask == 0xFF) has_terrain_cache = true;
        }
    }

    if ((mask & 1) != 0) {
        if (!cache_subchunks) {
            size_t total_water = 0;
            for (int s = 0; s < Config::NUM_SUBCHUNKS; ++s) {
                total_water += subchunks[s].w_vertices.size();
            }
            std::vector<PackedWaterVertex> raw_water;
            raw_water.reserve(total_water);
            std::array<SubChunkRange, Config::NUM_SUBCHUNKS> water_ranges{};

            for (int s = 0; s < Config::NUM_SUBCHUNKS; ++s) {
                auto& sc = subchunks[s];
                int w_start = static_cast<int>(raw_water.size());
                if (!sc.w_vertices.empty()) {
                    for (size_t i = 0; i < sc.w_vertices.size(); ++i) {
                        uint8_t is_lava = (i < sc.w_fluid_type.size()) ? sc.w_fluid_type[i] : 0;
                        raw_water.push_back(make_water_vert(sc.w_vertices[i], sc.w_normals[i], sc.w_uvs[i], sc.w_uvs2[i], sc.w_colors[i], is_lava));
                    }
                    std::vector<Vector3>().swap(sc.w_vertices);
                    std::vector<Vector3>().swap(sc.w_normals);
                    std::vector<Vector2>().swap(sc.w_uvs);
                    std::vector<Vector4>().swap(sc.w_uvs2);
                    std::vector<Color>().swap(sc.w_colors);
                    std::vector<uint8_t>().swap(sc.w_fluid_type);
                }
                water_ranges[s] = { w_start, static_cast<int>(raw_water.size()) - w_start };
            }

            dedup_into_staged(raw_water, next_gpu_water, 0.20f);
            next_gpu_water.sub_ranges = water_ranges;
        } else {
            for (int s = 0; s < Config::NUM_SUBCHUNKS; ++s) {
                if ((sub_mask & (1u << s)) == 0) continue;
                auto& sc = subchunks[s];
                sc.cached_water.clear();
                if (!sc.w_vertices.empty()) {
                    sc.cached_water.reserve(sc.w_vertices.size());
                    for (size_t i = 0; i < sc.w_vertices.size(); ++i) {
                        uint8_t is_lava = (i < sc.w_fluid_type.size()) ? sc.w_fluid_type[i] : 0;
                        sc.cached_water.push_back(make_water_vert(sc.w_vertices[i], sc.w_normals[i], sc.w_uvs[i], sc.w_uvs2[i], sc.w_colors[i], is_lava));
                    }
                    std::vector<Vector3>().swap(sc.w_vertices);
                    std::vector<Vector3>().swap(sc.w_normals);
                    std::vector<Vector2>().swap(sc.w_uvs);
                    std::vector<Vector4>().swap(sc.w_uvs2);
                    std::vector<Color>().swap(sc.w_colors);
                    std::vector<uint8_t>().swap(sc.w_fluid_type);
                }
            }

            size_t total_water = 0;
            for (int s = 0; s < Config::NUM_SUBCHUNKS; ++s) {
                total_water += subchunks[s].cached_water.size();
            }
            std::vector<PackedWaterVertex> raw_water;
            raw_water.reserve(total_water);
            std::array<SubChunkRange, Config::NUM_SUBCHUNKS> water_ranges{};

            for (int s = 0; s < Config::NUM_SUBCHUNKS; ++s) {
                auto& sc = subchunks[s];
                int w_start = static_cast<int>(raw_water.size());
                raw_water.insert(raw_water.end(), sc.cached_water.begin(), sc.cached_water.end());
                water_ranges[s] = { w_start, static_cast<int>(raw_water.size()) - w_start };
            }

            dedup_into_staged(raw_water, next_gpu_water, 0.20f);
            next_gpu_water.sub_ranges = water_ranges;
            if (sub_mask == 0xFF) has_water_cache = true;
        }
    }

    if ((mask & 2) != 0) {
        if (!cache_subchunks) pending_subchunks_upload_mask.store(0xFF);
        else pending_subchunks_upload_mask.fetch_or(sub_mask);
    }
    pending_upload_mask.fetch_or(mask);
}

bool Chunk::upload_meshes(int& chunk_budget) {
    std::lock_guard<std::mutex> lock(mesh_mutex);
    int mask = pending_upload_mask.exchange(0);
    uint8_t raycast_sub_mask = ((mask & 2) != 0) ? pending_subchunks_upload_mask.exchange(0) : 0;
    if (mask == 0) {
        if (pending_upload_mask.load() == 0) {
            needs_upload.store(false);
            urgent_upload.store(false);
        }
        return true;
    }

    auto upload_terrain_staged = [&](GpuChunkBuf& dst, StagedGpuMesh<PackedTerrainVertex>& src) {
        enqueue_gpu_buf_delete(dst, gl_queue_mutex, gl_delete_queue);
        if (!src.verts.empty()) {
            dst.vao = rlLoadVertexArray();
            rlEnableVertexArray(dst.vao);

            int vbo_bytes = static_cast<int>(src.verts.size() * sizeof(PackedTerrainVertex));
            dst.vbo = rlLoadVertexBuffer(src.verts.data(), vbo_bytes, false);

            rlSetVertexAttribute(0, 3, GL_TYPE_FLOAT, false, 28, 0);
            rlEnableVertexAttribute(0);
            rlSetVertexAttribute(1, 2, GL_TYPE_USHORT, true, 28, 12);
            rlEnableVertexAttribute(1);
            rlSetVertexAttribute(2, 4, GL_TYPE_UBYTE, true, 28, 16);
            rlEnableVertexAttribute(2);
            rlSetVertexAttribute(3, 4, GL_TYPE_UBYTE, true, 28, 20);
            rlEnableVertexAttribute(3);
            rlSetVertexAttribute(5, 2, GL_TYPE_USHORT, true, 28, 24);
            rlEnableVertexAttribute(5);

            if (!src.indices.empty()) {
                int ebo_bytes = static_cast<int>(src.indices.size() * sizeof(uint16_t));
                dst.ebo = rlLoadVertexBufferElement(src.indices.data(), ebo_bytes, false);
                dst.index_count = static_cast<int>(src.indices.size());
                dst.byte_size = vbo_bytes + ebo_bytes;
            } else {
                dst.index_count = 0;
                dst.byte_size = vbo_bytes;
            }
            dst.vertex_count = static_cast<int>(src.verts.size());
            dst.min_y = src.min_y;
            dst.max_y = src.max_y;
            dst.sub_ranges = src.sub_ranges;
            uint8_t occ = 0;
            for (int s = 0; s < Config::NUM_SUBCHUNKS; ++s) {
                if (dst.sub_ranges[s].count > 0) occ |= static_cast<uint8_t>(1u << s);
            }
            dst.occupied_mask = occ;
            total_gpu_mesh_bytes.fetch_add(dst.byte_size, std::memory_order_relaxed);

            // Unbind VAO BEFORE VBO/EBO so VAO keeps its element array buffer binding intact
            rlDisableVertexArray();
            rlDisableVertexBuffer();
            rlDisableVertexBufferElement();
        }
        std::vector<PackedTerrainVertex>().swap(src.verts);
        std::vector<uint16_t>().swap(src.indices);
    };

    auto upload_water_staged = [&](GpuChunkBuf& dst, StagedGpuMesh<PackedWaterVertex>& src) {
        enqueue_gpu_buf_delete(dst, gl_queue_mutex, gl_delete_queue);
        if (!src.verts.empty()) {
            dst.vao = rlLoadVertexArray();
            rlEnableVertexArray(dst.vao);

            int vbo_bytes = static_cast<int>(src.verts.size() * sizeof(PackedWaterVertex));
            dst.vbo = rlLoadVertexBuffer(src.verts.data(), vbo_bytes, false);

            rlSetVertexAttribute(0, 3, GL_TYPE_FLOAT, false, 28, 0);
            rlEnableVertexAttribute(0);
            rlSetVertexAttribute(1, 2, GL_TYPE_USHORT, true, 28, 12);
            rlEnableVertexAttribute(1);
            rlSetVertexAttribute(2, 4, GL_TYPE_BYTE, true, 28, 16);
            rlEnableVertexAttribute(2);
            rlSetVertexAttribute(3, 4, GL_TYPE_UBYTE, true, 28, 20);
            rlEnableVertexAttribute(3);
            rlSetVertexAttribute(5, 4, GL_TYPE_UBYTE, true, 28, 24);
            rlEnableVertexAttribute(5);

            if (!src.indices.empty()) {
                int ebo_bytes = static_cast<int>(src.indices.size() * sizeof(uint16_t));
                dst.ebo = rlLoadVertexBufferElement(src.indices.data(), ebo_bytes, false);
                dst.index_count = static_cast<int>(src.indices.size());
                dst.byte_size = vbo_bytes + ebo_bytes;
            } else {
                dst.index_count = 0;
                dst.byte_size = vbo_bytes;
            }
            dst.vertex_count = static_cast<int>(src.verts.size());
            dst.min_y = src.min_y;
            dst.max_y = src.max_y;
            dst.sub_ranges = src.sub_ranges;
            uint8_t occ = 0;
            for (int s = 0; s < Config::NUM_SUBCHUNKS; ++s) {
                if (dst.sub_ranges[s].count > 0) occ |= static_cast<uint8_t>(1u << s);
            }
            dst.occupied_mask = occ;
            total_gpu_mesh_bytes.fetch_add(dst.byte_size, std::memory_order_relaxed);

            // Unbind VAO BEFORE VBO/EBO so VAO keeps its element array buffer binding intact
            rlDisableVertexArray();
            rlDisableVertexBuffer();
            rlDisableVertexBufferElement();
        }
        std::vector<PackedWaterVertex>().swap(src.verts);
        std::vector<uint16_t>().swap(src.indices);
    };

    if ((mask & 2) != 0) {
        for (int s = 0; s < Config::NUM_SUBCHUNKS; ++s) {
            if ((raycast_sub_mask & (1u << s)) == 0) continue;
            auto& sc = subchunks[s];
            free_raycast_mesh(sc.solid_mesh);
            sc.solid_mesh = sc.next_solid_mesh;
            sc.next_solid_mesh = { 0 };

            free_raycast_mesh(sc.build_mesh);
            sc.build_mesh = sc.next_build_mesh;
            sc.next_build_mesh = { 0 };

            free_raycast_mesh(sc.trans_mesh);
            sc.trans_mesh = sc.next_trans_mesh;
            sc.next_trans_mesh = { 0 };

            sc.plant_hitboxes = std::move(sc.next_plant_hitboxes);
        }
        upload_terrain_staged(gpu_solid, next_gpu_solid);
        upload_terrain_staged(gpu_plants, next_gpu_plants);
        upload_terrain_staged(gpu_trans, next_gpu_trans);
    }

    if ((mask & 1) != 0) {
        upload_water_staged(gpu_water, next_gpu_water);
    }

    float min_y = static_cast<float>(Config::GRID_Y);
    float max_y = 0.0f;
    bool any = false;
    auto accum_bounds = [&](const GpuChunkBuf& b) {
        if (b.vao != 0) {
            if (!any) {
                min_y = b.min_y;
                max_y = b.max_y;
                any = true;
            } else {
                min_y = std::min(min_y, b.min_y);
                max_y = std::max(max_y, b.max_y);
            }
        }
    };
    accum_bounds(gpu_solid);
    accum_bounds(gpu_plants);
    accum_bounds(gpu_trans);
    accum_bounds(gpu_water);
    if (!any) {
        min_y = 0.0f;
        max_y = 0.0f;
    }
    all_min_y.store(min_y, std::memory_order_relaxed);
    all_max_y.store(max_y, std::memory_order_relaxed);

    --chunk_budget;
    if (pending_upload_mask.load() == 0) {
        urgent_upload.store(false);
        needs_upload.store(false);
    }
    return true;
}

void Chunk::update_logic(int& chunk_budget) {
    if (needs_upload && (chunk_budget > 0 || urgent_upload.load(std::memory_order_relaxed))) {
        upload_meshes(chunk_budget);
    }
    
    if (is_dirty) {
        rebuild_mesh(water_only_rebuild.load());
        water_only_rebuild = false;
        is_dirty = false;
    }
}


void Chunk::set_block(int x, int y, int z, uint8_t type, uint8_t rotation) {
    if (x < 0 || x > CHUNK_SIZE || y < 0 || y >= GRID_Y || z < 0 || z > CHUNK_SIZE) return;
    
    std::lock_guard<std::mutex> lock(chunk_mutex);
    if (generating) {
        pending_edits.push_back({x, y, z, type, rotation});
        needs_save = true;
        return;
    }
    int i = get_idx(x, y, z);
    uint8_t prev_block = voxels[i].block;

    if (type == AIR && (rotation & 0x80) != 0) {
        // Romper pasto/setas/plantas: nunca alterar pesos/densidad de Marching Cubes ni borrar terreno solido
        if (voxels[i].density >= Config::ISO_SURFACE) {
            voxels[i].rotation |= 0x80;
        } else {
            voxels[i].block = AIR;
            voxels[i].rotation = rotation;
            voxels[i].water = 0;
        }
    } else if (type == AIR && (Config::is_plant_block(prev_block) || prev_block == Config::TORCH)) {
        // Romper una planta o antorcha colocada manualmente sin tocar los pesos de Marching Cubes
        voxels[i].block = AIR;
        voxels[i].rotation = rotation;
        voxels[i].water = 0;
    } else if (Config::is_plant_block(type) || type == Config::TORCH) {
        // Colocar pasto/setas/antorcha sin sobrescribir la densidad negativa de Marching Cubes
        voxels[i].block = type;
        voxels[i].rotation = rotation;
        voxels[i].water = 0;
    } else {
        voxels[i].block = type;
        voxels[i].rotation = rotation;

        if (type == AIR) {
            voxels[i].density = -1.0f;
        } else if (Config::is_fluid_block(type)) {
            if (voxels[i].density >= Config::ISO_SURFACE) {
                voxels[i].density = -1.0f;
            }
        } else {
            bool is_terrain = true;
            if (Config::BLOCKS.find(type) != Config::BLOCKS.end()) {
                is_terrain = (Config::BLOCKS.at(type).shape == Config::SHAPE_TERRAIN);
            }
            if (is_terrain) {
                bool keep_farm_density = (Config::is_farmland(type) || Config::is_farmland(prev_block)) &&
                                         voxels[i].density >= Config::ISO_SURFACE;
                if (!keep_farm_density) {
                    voxels[i].density = 1.0f;
                }
            } else {
                voxels[i].density = -1.0f;
            }
        }

        voxels[i].water = Config::is_fluid_block(type) ? 8 : 0;
    }
    
    int sub_y = std::clamp(y / Config::SUBCHUNK_SIZE, 0, Config::NUM_SUBCHUNKS - 1);
    uint8_t sub_mask = (1 << sub_y);
    if (sub_y > 0) sub_mask |= (1 << (sub_y - 1));
    if (sub_y < Config::NUM_SUBCHUNKS - 1) sub_mask |= (1 << (sub_y + 1));
    dirty_subchunks_mask.fetch_or(sub_mask);

    is_dirty = true;
    urgent_upload.store(true, std::memory_order_relaxed);
    needs_save = true;
    water_only_rebuild = false;
}

bool Chunk::set_density(int x, int y, int z, float density, uint8_t new_solid_block) {
    if (x < 0 || x > CHUNK_SIZE || y < 0 || y >= GRID_Y || z < 0 || z > CHUNK_SIZE) return false;
    std::lock_guard<std::mutex> lock(chunk_mutex);
    if (generating) return false;
    int i = get_idx(x, y, z);
    bool became_air = false;
    density = std::clamp(density, -1.0f, 1.0f);
    voxels[i].density = density;
    if (density < Config::ISO_SURFACE) {
        if (voxels[i].block != AIR && !Config::is_fluid_block(voxels[i].block)) {
            auto it = Config::BLOCKS.find(voxels[i].block);
            if (it == Config::BLOCKS.end() || it->second.shape == Config::SHAPE_TERRAIN) {
                voxels[i].block = AIR;
                voxels[i].rotation = 0;
                became_air = true;
            }
        }
    } else if (voxels[i].block == AIR || Config::is_fluid_block(voxels[i].block)) {
        voxels[i].block = new_solid_block;
        voxels[i].water = 0;
    }

    int sub_y = std::clamp(y / Config::SUBCHUNK_SIZE, 0, Config::NUM_SUBCHUNKS - 1);
    uint8_t sub_mask = (1 << sub_y);
    if (sub_y > 0) sub_mask |= (1 << (sub_y - 1));
    if (sub_y < Config::NUM_SUBCHUNKS - 1) sub_mask |= (1 << (sub_y + 1));
    dirty_subchunks_mask.fetch_or(sub_mask);
    is_dirty = true;
    urgent_upload.store(true, std::memory_order_relaxed);
    needs_save = true;
    water_only_rebuild = false;
    return became_air;
}

void Chunk::rebuild_mesh(bool water_only, uint8_t sub_mask) {
    if (sub_mask != 0) dirty_subchunks_mask.fetch_or(sub_mask);
    int want = water_only ? 1 : 2;
    std::lock_guard<std::mutex> lock(rebuild_mutex);
    int current = rebuild_mode.load();
    if (rebuild_running.load()) {
        rebuild_mode.store(current > want ? current : want);
        return;
    }
    rebuild_mode.store(want);
    rebuild_running.store(true);
    std::shared_ptr<Chunk> holder = shared_from_this();
    auto task_fn = [holder] {
        holder->rebuild_thread();
    };
    if (urgent_upload.load(std::memory_order_relaxed)) {
        global_thread_pool.enqueue_priority(std::move(task_fn));
    } else {
        global_thread_pool.enqueue(std::move(task_fn));
    }
}

void Chunk::save_to_disk() {
    if (generating.load(std::memory_order_acquire)) return;
    if (!needs_save.exchange(false, std::memory_order_acq_rel)) return;
    int cap_cx = cx;
    int cap_cz = cz;
    int total_blocks = (Config::CHUNK_SIZE + 1) * Config::GRID_Y * (Config::CHUNK_SIZE + 1);
    std::vector<uint8_t> buffer;
    {
        std::lock_guard<std::mutex> lock(chunk_mutex);
        if (voxels.size() < static_cast<size_t>(total_blocks)) return;
        buffer = ChunkCodec::compress(voxels.data(), static_cast<size_t>(total_blocks));
    }
    DatabaseIO::get().save_chunk_blob(cap_cx, cap_cz, std::move(buffer));
}



void Chunk::set_fluid_node(int x, int y, int z, uint8_t level, uint8_t fluid_block, bool mark_save) {
    if (x < 0 || x > Config::CHUNK_SIZE || y < 0 || y >= Config::GRID_Y || z < 0 || z > Config::CHUNK_SIZE) return;
    std::lock_guard<std::mutex> lock(chunk_mutex);
    int i = get_idx(x, y, z);
    uint8_t target_block = (level > 0) ? fluid_block : Config::AIR;
    uint8_t clamped_level = (level > 8) ? 8 : level;
    if (voxels[i].water == clamped_level && voxels[i].block == target_block) return;

    bool involves_lava = (voxels[i].block == Config::LAVA) || (target_block == Config::LAVA);

    voxels[i].block = target_block;
    voxels[i].water = (level > 0) ? clamped_level : 0;
    if (voxels[i].density >= Config::ISO_SURFACE) {
        voxels[i].density = -1.0f;
    }

    int sub_y = std::clamp(y / Config::SUBCHUNK_SIZE, 0, Config::NUM_SUBCHUNKS - 1);
    uint8_t sub_mask = (1 << sub_y);
    if (sub_y > 0) sub_mask |= (1 << (sub_y - 1));
    if (sub_y < Config::NUM_SUBCHUNKS - 1) sub_mask |= (1 << (sub_y + 1));
    dirty_subchunks_mask.fetch_or(sub_mask);

    if (involves_lava) {
        water_only_rebuild = false; // La lava emite luz (15), necesita recalcular iluminacion
    } else if (!is_dirty.load()) {
        water_only_rebuild = true;
    }
    is_dirty = true;
    urgent_upload.store(true, std::memory_order_relaxed);
    if (mark_save || DatabaseIO::get().has_saved_chunk(cx, cz)) {
        needs_save = true;
    }
}

void Chunk::set_water_node(int x, int y, int z, uint8_t level, bool mark_save) {
    set_fluid_node(x, y, z, level, Config::WATER, mark_save);
}

uint8_t Chunk::get_rotation(int x, int y, int z) {
    if (x < 0 || x > Config::CHUNK_SIZE || y < 0 || y >= Config::GRID_Y || z < 0 || z > Config::CHUNK_SIZE) return 0;
    std::lock_guard<std::mutex> lock(chunk_mutex);
    if (voxels.empty()) return 0;
    return voxels[get_idx(x, y, z)].rotation;
}
