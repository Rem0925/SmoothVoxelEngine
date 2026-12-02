#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>
#include "core/Config.hpp"

// =========================================================================
// ChunkCodec (SVE1) - Compresion sin perdida para bloques y densidad 3D
// =========================================================================
// Layout binario:
//   Header (8 bytes):
//     [0..3] Magic: "SVE1"
//     [4..7] uint32_t voxel_count (little-endian)
//   4 streams Structure-of-Arrays comprimidos secuencialmente con RLE:
//     1) block (uint8_t)    -> byte-RLE: [count: 1..128][val] o [0x80|(len-1)][len bytes literales]
//     2) water (uint8_t)    -> byte-RLE
//     3) rotation (uint8_t) -> byte-RLE
//     4) density (uint32_t) -> word-RLE exacto en bits:
//          Run >= 2:  [0x00 | (count - 2) (0..126)] [4 bytes LE]  (count 2..128)
//          Literal:   [0x80 | (len - 1)   (0..127)] [len * 4 bytes LE]
// Nota: preserva 100% de bit-parity incluso para NaN/±0.0f en density, manteniendo
// compatibilidad total con chunks sin comprimir (8B/voxel y legado 5B/voxel).
namespace ChunkCodec {

static constexpr uint8_t MAGIC[4] = { 'S', 'V', 'E', '1' };

bool is_compressed(const void* data, size_t size_bytes);

std::vector<uint8_t> compress(const Config::VoxelData* voxels, size_t voxel_count);

bool decompress(const void* data, size_t size_bytes, Config::VoxelData* out_voxels, size_t expected_count);

bool run_self_test();

} // namespace ChunkCodec
