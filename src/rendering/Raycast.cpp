#include "rendering/Raycast.hpp"
#include "world/World.hpp"
#include "core/Config.hpp"
#include <raymath.h>
#include <cmath>
#include <mutex>
#include <vector>
#include <memory>

bool VoxelRaycastSmooth(World& world, Vector3 origin, Vector3 dir, float max_dist,
                        Vector3& out_hit, Vector3& out_solid, Vector3& out_empty,
                        bool include_plants, PlantHitResult* out_plant) {
    if (out_plant) *out_plant = PlantHitResult{};
    Ray ray = { origin, dir };

    RayCollision closest_hit = { 0 };
    closest_hit.distance = max_dist;
    closest_hit.hit = false;

    bool hit_is_build = false;
    bool hit_is_plant = false;
    PlantHitResult best_plant;

    // Consultar solo el vecindario local (3x3 chunks alrededor del origen) sin copiar el mapa entero
    int min_cx = static_cast<int>(std::floor((origin.x - max_dist - 1.0f) / Config::CHUNK_SIZE));
    int max_cx = static_cast<int>(std::floor((origin.x + max_dist + 1.0f) / Config::CHUNK_SIZE));
    int min_cz = static_cast<int>(std::floor((origin.z - max_dist - 1.0f) / Config::CHUNK_SIZE));
    int max_cz = static_cast<int>(std::floor((origin.z + max_dist + 1.0f) / Config::CHUNK_SIZE));

    std::shared_ptr<Chunk> local_chunks[16];
    int local_count = 0;
    {
        std::lock_guard<std::mutex> lock(world.chunks_mutex);
        const auto& chunks_map = world.get_chunks();
        for (int cx = min_cx; cx <= max_cx && local_count < 16; ++cx) {
            for (int cz = min_cz; cz <= max_cz && local_count < 16; ++cz) {
                auto it = chunks_map.find({cx, cz});
                if (it != chunks_map.end() && it->second && it->second->is_ready) {
                    local_chunks[local_count++] = it->second;
                }
            }
        }
    }

    for (int ci = 0; ci < local_count; ++ci) {
        const auto& c = local_chunks[ci];
        if (!c || !c->is_ready) continue;

        float cx_center = c->cx * Config::CHUNK_SIZE + Config::CHUNK_SIZE / 2.0f;
        float cz_center = c->cz * Config::CHUNK_SIZE + Config::CHUNK_SIZE / 2.0f;
        float dist_sq = (origin.x - cx_center)*(origin.x - cx_center) + (origin.z - cz_center)*(origin.z - cz_center);

        float max_r = max_dist + (Config::CHUNK_SIZE * 1.5f);
        if (dist_sq > max_r * max_r) continue;

        BoundingBox box = {
            { (float)(c->cx * Config::CHUNK_SIZE) - 1.0f, 0.0f, (float)(c->cz * Config::CHUNK_SIZE) - 1.0f },
            { (float)((c->cx + 1) * Config::CHUNK_SIZE) + 1.0f, (float)Config::GRID_Y, (float)((c->cz + 1) * Config::CHUNK_SIZE) + 1.0f }
        };
        if (!GetRayCollisionBox(ray, box).hit) continue;

        for (int s = 0; s < Config::NUM_SUBCHUNKS; ++s) {
            auto& sc = c->subchunks[s];
            BoundingBox sbox = {
                { (float)(c->cx * Config::CHUNK_SIZE) - 0.5f, (float)(s * Config::SUBCHUNK_SIZE) - 0.5f, (float)(c->cz * Config::CHUNK_SIZE) - 0.5f },
                { (float)((c->cx + 1) * Config::CHUNK_SIZE) + 0.5f, (float)((s + 1) * Config::SUBCHUNK_SIZE) + 0.5f, (float)((c->cz + 1) * Config::CHUNK_SIZE) + 0.5f }
            };
            if (!GetRayCollisionBox(ray, sbox).hit) continue;

            if (sc.solid_mesh.vertexCount > 0) {
                RayCollision mesh_hit = GetRayCollisionMesh(ray, sc.solid_mesh, MatrixIdentity());
                if (mesh_hit.hit && mesh_hit.distance < closest_hit.distance) {
                    closest_hit = mesh_hit;
                    hit_is_build = false;
                    hit_is_plant = false;
                }
            }

            if (sc.build_mesh.vertexCount > 0) {
                RayCollision build_hit = GetRayCollisionMesh(ray, sc.build_mesh, MatrixIdentity());
                if (build_hit.hit && build_hit.distance < closest_hit.distance) {
                    closest_hit = build_hit;
                    hit_is_build = true;
                    hit_is_plant = false;
                }
            }

            if (sc.trans_mesh.vertexCount > 0) {
                RayCollision trans_hit = GetRayCollisionMesh(ray, sc.trans_mesh, MatrixIdentity());
                if (trans_hit.hit && trans_hit.distance < closest_hit.distance) {
                    closest_hit = trans_hit;
                    hit_is_plant = false;

                    int bx = std::round(trans_hit.point.x - trans_hit.normal.x * 0.02f);
                    int by = std::round(trans_hit.point.y - trans_hit.normal.y * 0.02f);
                    int bz = std::round(trans_hit.point.z - trans_hit.normal.z * 0.02f);
                    uint8_t b = c->get_block(bx - c->cx * Config::CHUNK_SIZE, by, bz - c->cz * Config::CHUNK_SIZE);
                    if (b == Config::AIR) {
                        bx = std::floor(trans_hit.point.x);
                        by = std::floor(trans_hit.point.y);
                        bz = std::floor(trans_hit.point.z);
                        b = c->get_block(bx - c->cx * Config::CHUNK_SIZE, by, bz - c->cz * Config::CHUNK_SIZE);
                    }
                    if (Config::BLOCKS.count(b) && Config::BLOCKS.at(b).shape != Config::SHAPE_TERRAIN) {
                        hit_is_build = true;
                    } else {
                        hit_is_build = false;
                    }
                }
            }

            if (include_plants && !sc.plant_hitboxes.empty()) {
                for (const auto& ph : sc.plant_hitboxes) {
                    BoundingBox pbox = {
                        { ph.base.x - ph.half_w, ph.base.y, ph.base.z - ph.half_w },
                        { ph.base.x + ph.half_w, ph.base.y + ph.height, ph.base.z + ph.half_w }
                    };
                    RayCollision phit = GetRayCollisionBox(ray, pbox);
                    if (phit.hit && phit.distance < closest_hit.distance) {
                        closest_hit = phit;
                        hit_is_plant = true;
                        hit_is_build = false;
                        best_plant.hit = true;
                        best_plant.plant_id = ph.plant_id;
                        best_plant.base = ph.base;
                        best_plant.half_w = ph.half_w;
                        best_plant.height = ph.height;
                        best_plant.vx = ph.vx;
                        best_plant.vy = ph.vy;
                        best_plant.vz = ph.vz;
                        best_plant.is_placed = ph.is_placed;
                        best_plant.dist = phit.distance;
                    }
                }
            }
        }
    }

    if (closest_hit.hit) {
        out_hit = closest_hit.point;

        if (hit_is_plant) {
            if (out_plant) *out_plant = best_plant;
            out_solid = { static_cast<float>(best_plant.vx), static_cast<float>(best_plant.vy), static_cast<float>(best_plant.vz) };
            out_empty = out_solid;
            return true;
        }

        if (hit_is_build) {
            int bx = std::round(out_hit.x - closest_hit.normal.x * 0.02f);
            int by = std::round(out_hit.y - closest_hit.normal.y * 0.02f);
            int bz = std::round(out_hit.z - closest_hit.normal.z * 0.02f);
            out_solid = { (float)bx, (float)by, (float)bz };

            Vector3 n = closest_hit.normal;
            Vector3 card = {0, 0, 0};
            if (std::abs(n.y) >= std::abs(n.x) && std::abs(n.y) >= std::abs(n.z)) {
                card.y = (n.y > 0) ? 1.0f : -1.0f;
            } else if (std::abs(n.x) >= std::abs(n.y) && std::abs(n.x) >= std::abs(n.z)) {
                card.x = (n.x > 0) ? 1.0f : -1.0f;
            } else {
                card.z = (n.z > 0) ? 1.0f : -1.0f;
            }
            out_empty = Vector3Add(out_solid, card);
            return true;
        }

        int ix = std::floor(out_hit.x);
        int iy = std::floor(out_hit.y);
        int iz = std::floor(out_hit.z);

        float best_dist_solid = 9999.0f;
        Vector3 best_solid = { (float)ix, (float)iy, (float)iz };

        float best_dist_empty = 9999.0f;
        Vector3 best_empty = { (float)ix, (float)iy, (float)iz };

        for (int dx = 0; dx <= 1; dx++) {
            for (int dy = 0; dy <= 1; dy++) {
                for (int dz = 0; dz <= 1; dz++) {
                    int nx = ix + dx;
                    int ny = iy + dy;
                    int nz = iz + dz;

                    if (ny >= 0 && ny < Config::GRID_Y) {
                        float den = world.get_density(nx, ny, nz);
                        Vector3 node_pos = { (float)nx, (float)ny, (float)nz };
                        float dist = Vector3Distance(out_hit, node_pos);

                        if (den >= Config::ISO_SURFACE) {
                            if (dist < best_dist_solid) {
                                best_dist_solid = dist;
                                best_solid = node_pos;
                            }
                        } else {
                            if (dist < best_dist_empty) {
                                best_dist_empty = dist;
                                best_empty = node_pos;
                            }
                        }
                    }
                }
            }
        }

        out_solid = best_solid;
        out_empty = best_empty;
        return true;
    }

    return false;
}
