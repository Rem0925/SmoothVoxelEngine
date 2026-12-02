#include "data/ChunkCodec.hpp"

#include <algorithm>
#include <cstring>
#include <iostream>
#include <cmath>

namespace ChunkCodec {

namespace {

inline void write_u32_le(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(static_cast<uint8_t>(v & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
}

inline uint32_t read_u32_le(const uint8_t* p) {
    return static_cast<uint32_t>(p[0])
         | (static_cast<uint32_t>(p[1]) << 8)
         | (static_cast<uint32_t>(p[2]) << 16)
         | (static_cast<uint32_t>(p[3]) << 24);
}

// Byte PackBits-like RLE:
//   bit7 == 0 => run of (header + 2) identical bytes, followed by 1 byte
//   bit7 == 1 => literal of ((header & 0x7F) + 1) bytes, followed by literal bytes
void encode_u8_stream(const std::vector<uint8_t>& src, std::vector<uint8_t>& out) {
    const size_t n = src.size();
    size_t i = 0;
    while (i < n) {
        size_t run = 1;
        while (i + run < n && run < 129 && src[i + run] == src[i]) {
            run++;
        }
        if (run >= 2) {
            out.push_back(static_cast<uint8_t>(run - 2));
            out.push_back(src[i]);
            i += run;
        } else {
            size_t lit_start = i;
            size_t lit_len = 1;
            i++;
            while (i < n && lit_len < 128) {
                if (i + 1 < n && src[i + 1] == src[i]) {
                    break;
                }
                i++;
                lit_len++;
            }
            out.push_back(static_cast<uint8_t>(0x80u | (lit_len - 1)));
            out.insert(out.end(), src.begin() + lit_start, src.begin() + lit_start + lit_len);
        }
    }
}

bool decode_u8_stream(const uint8_t* src, size_t src_size, size_t& offset, uint8_t* dst, size_t dst_count) {
    size_t out_i = 0;
    while (out_i < dst_count) {
        if (offset >= src_size) return false;
        uint8_t hdr = src[offset++];
        if ((hdr & 0x80u) == 0) {
            size_t run = static_cast<size_t>(hdr) + 2;
            if (offset >= src_size || out_i + run > dst_count) return false;
            uint8_t val = src[offset++];
            std::fill_n(dst + out_i, run, val);
            out_i += run;
        } else {
            size_t lit_len = static_cast<size_t>(hdr & 0x7Fu) + 1;
            if (offset + lit_len > src_size || out_i + lit_len > dst_count) return false;
            std::memcpy(dst + out_i, src + offset, lit_len);
            offset += lit_len;
            out_i += lit_len;
        }
    }
    return true;
}

// 32-bit word PackBits RLE (bit-exact):
//   bit7 == 0 => run of (header + 2) identical uint32_t words
//   bit7 == 1 => literal of ((header & 0x7F) + 1) uint32_t words
void encode_u32_stream(const std::vector<uint32_t>& src, std::vector<uint8_t>& out) {
    const size_t n = src.size();
    size_t i = 0;
    while (i < n) {
        size_t run = 1;
        while (i + run < n && run < 129 && src[i + run] == src[i]) {
            run++;
        }
        if (run >= 2) {
            out.push_back(static_cast<uint8_t>(run - 2));
            write_u32_le(out, src[i]);
            i += run;
        } else {
            size_t lit_start = i;
            size_t lit_len = 1;
            i++;
            while (i < n && lit_len < 128) {
                if (i + 1 < n && src[i + 1] == src[i]) {
                    break;
                }
                i++;
                lit_len++;
            }
            out.push_back(static_cast<uint8_t>(0x80u | (lit_len - 1)));
            for (size_t k = 0; k < lit_len; k++) {
                write_u32_le(out, src[lit_start + k]);
            }
        }
    }
}

bool decode_u32_stream(const uint8_t* src, size_t src_size, size_t& offset, uint32_t* dst, size_t dst_count) {
    size_t out_i = 0;
    while (out_i < dst_count) {
        if (offset >= src_size) return false;
        uint8_t hdr = src[offset++];
        if ((hdr & 0x80u) == 0) {
            size_t run = static_cast<size_t>(hdr) + 2;
            if (offset + 4 > src_size || out_i + run > dst_count) return false;
            uint32_t val = read_u32_le(src + offset);
            offset += 4;
            std::fill_n(dst + out_i, run, val);
            out_i += run;
        } else {
            size_t lit_len = static_cast<size_t>(hdr & 0x7Fu) + 1;
            if (offset + lit_len * 4 > src_size || out_i + lit_len > dst_count) return false;
            for (size_t k = 0; k < lit_len; k++) {
                dst[out_i++] = read_u32_le(src + offset);
                offset += 4;
            }
        }
    }
    return true;
}

} // namespace

bool is_compressed(const void* data, size_t size_bytes) {
    if (!data || size_bytes < 8) return false;
    const uint8_t* p = static_cast<const uint8_t*>(data);
    return p[0] == MAGIC[0] && p[1] == MAGIC[1] && p[2] == MAGIC[2] && p[3] == MAGIC[3];
}

std::vector<uint8_t> compress(const Config::VoxelData* voxels, size_t voxel_count) {
    std::vector<uint8_t> out;
    if (!voxels && voxel_count > 0) return out;

    std::vector<uint8_t> blocks(voxel_count);
    std::vector<uint8_t> waters(voxel_count);
    std::vector<uint8_t> rotations(voxel_count);
    std::vector<uint32_t> densities(voxel_count);

    for (size_t i = 0; i < voxel_count; i++) {
        blocks[i] = voxels[i].block;
        waters[i] = voxels[i].water;
        rotations[i] = voxels[i].rotation;
        uint32_t bits = 0;
        std::memcpy(&bits, &voxels[i].density, sizeof(uint32_t));
        densities[i] = bits;
    }

    out.reserve(8 + voxel_count / 2);
    out.push_back(MAGIC[0]);
    out.push_back(MAGIC[1]);
    out.push_back(MAGIC[2]);
    out.push_back(MAGIC[3]);
    write_u32_le(out, static_cast<uint32_t>(voxel_count));

    encode_u8_stream(blocks, out);
    encode_u8_stream(waters, out);
    encode_u8_stream(rotations, out);
    encode_u32_stream(densities, out);
    return out;
}

bool decompress(const void* data, size_t size_bytes, Config::VoxelData* out_voxels, size_t expected_count) {
    if (!is_compressed(data, size_bytes) || !out_voxels) return false;
    const uint8_t* src = static_cast<const uint8_t*>(data);
    uint32_t count = read_u32_le(src + 4);
    if (static_cast<size_t>(count) != expected_count) return false;

    std::vector<uint8_t> blocks(expected_count);
    std::vector<uint8_t> waters(expected_count);
    std::vector<uint8_t> rotations(expected_count);
    std::vector<uint32_t> densities(expected_count);

    size_t offset = 8;
    if (!decode_u8_stream(src, size_bytes, offset, blocks.data(), expected_count)) return false;
    if (!decode_u8_stream(src, size_bytes, offset, waters.data(), expected_count)) return false;
    if (!decode_u8_stream(src, size_bytes, offset, rotations.data(), expected_count)) return false;
    if (!decode_u32_stream(src, size_bytes, offset, densities.data(), expected_count)) return false;
    if (offset != size_bytes) return false;

    for (size_t i = 0; i < expected_count; i++) {
        out_voxels[i].block = blocks[i];
        out_voxels[i].water = waters[i];
        out_voxels[i].rotation = rotations[i];
        std::memcpy(&out_voxels[i].density, &densities[i], sizeof(float));
    }
    return true;
}

bool run_self_test() {
    constexpr size_t sx = Config::CHUNK_SIZE + 1;
    constexpr size_t sy = Config::GRID_Y;
    constexpr size_t sz = Config::CHUNK_SIZE + 1;
    constexpr size_t N = sx * sy * sz;
    std::vector<Config::VoxelData> orig(N);
    for (size_t i = 0; i < N; i++) {
        size_t y = (i / (sz * sx)) % sy;
        if (y < 40) {
            orig[i].block = Config::STONE;
            orig[i].density = 1.0f;
            orig[i].water = 0;
            orig[i].rotation = 0;
        } else if (y == 40) {
            orig[i].block = Config::GRASS;
            orig[i].density = 0.25f - 0.01f * static_cast<float>(i % 37);
            orig[i].water = static_cast<uint8_t>(i % 9);
            orig[i].rotation = static_cast<uint8_t>(i % 4);
        } else if (y < 52) {
            orig[i].block = Config::AIR;
            orig[i].density = -1.0f;
            orig[i].water = (y < 45) ? 8 : 0;
            orig[i].rotation = 0;
        } else {
            orig[i].block = Config::AIR;
            orig[i].density = -1.0f;
            orig[i].water = 0;
            orig[i].rotation = 0;
        }
    }
    // Edge case values: -0.0f and boundary rotations/water
    uint32_t neg_zero = 0x80000000u;
    std::memcpy(&orig[7].density, &neg_zero, sizeof(float));
    orig[7].block = Config::FURNACE;
    orig[7].rotation = 3;
    orig[123].block = Config::LAVA;
    orig[123].water = 8;

    std::vector<uint8_t> blob = compress(orig.data(), N);
    if (!is_compressed(blob.data(), blob.size())) {
        std::cerr << "[VERIFY-CODEC] Magic header mismatch\n";
        return false;
    }

    std::vector<Config::VoxelData> decoded(N);
    if (!decompress(blob.data(), blob.size(), decoded.data(), N)) {
        std::cerr << "[VERIFY-CODEC] Decompression failed\n";
        return false;
    }

    for (size_t i = 0; i < N; i++) {
        uint32_t a = 0, b = 0;
        std::memcpy(&a, &orig[i].density, sizeof(uint32_t));
        std::memcpy(&b, &decoded[i].density, sizeof(uint32_t));
        if (a != b ||
            orig[i].block != decoded[i].block ||
            orig[i].water != decoded[i].water ||
            orig[i].rotation != decoded[i].rotation) {
            std::cerr << "[VERIFY-CODEC] Mismatch at voxel " << i << "\n";
            return false;
        }
    }

    const size_t raw_bytes = N * sizeof(Config::VoxelData);
    double ratio = (blob.empty()) ? 0.0 : (100.0 * static_cast<double>(blob.size()) / static_cast<double>(raw_bytes));
    std::cout << "[VERIFY-CODEC] Status: PASS | raw=" << raw_bytes
              << " bytes | compressed=" << blob.size()
              << " bytes (" << ratio << "%)\n";
    return true;
}

} // namespace ChunkCodec
