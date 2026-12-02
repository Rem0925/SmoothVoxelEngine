struct McParams {
    size_x: i32,
    size_y: i32,
    size_z: i32,
    start_y: i32,
    end_y: i32,
    lod: i32,
    pass_mode: u32,
    default_block: u32,
    atlas_cols: u32,
    atlas_rows: u32,
    max_vertices: u32,
    iso_surface: f32,
};

struct GpuVoxel {
    density: f32,
    packed: u32,
};

struct GpuBlockMeta {
    tex_x: i32,
    tex_y: i32,
    flags: u32, // bit0: is_terrain, bit1: is_trans, bit2: is_waving, bit3: is_foliage_or_grass, bit4: exists
    _pad: u32,
};

struct GpuMcVertex {
    pos: vec3<f32>,
    _pad0: f32,
    ao_light: vec3<f32>,
    color_rgba: u32,
    uv1: vec2<f32>,
    uv2: vec2<f32>,
};

@group(0) @binding(0) var<uniform> params: McParams;
@group(0) @binding(1) var<storage, read> voxels: array<GpuVoxel>;
@group(0) @binding(2) var<storage, read> light_packed: array<u32>;
@group(0) @binding(3) var<storage, read> edge_table: array<i32, 256>;
@group(0) @binding(4) var<storage, read> tri_table: array<i32, 4096>;
@group(0) @binding(5) var<storage, read> block_meta: array<GpuBlockMeta, 256>;
@group(0) @binding(6) var<storage, read> tint_cache: array<u32, 578>;
@group(0) @binding(7) var<storage, read_write> out_vertices: array<GpuMcVertex>;
@group(0) @binding(8) var<storage, read_write> counter: atomic<u32>;

const BLOCK_WOOD: u32 = 4u;
const BLOCK_LEAVES: u32 = 5u;
const BLOCK_WATER: u32 = 7u;
const BLOCK_LAVA: u32 = 32u;
const BLOCK_TALL_GRASS: u32 = 8u;
const BLOCK_BIRCH_WOOD: u32 = 14u;
const BLOCK_CACTUS: u32 = 15u;
const BLOCK_TORCH: u32 = 3u;
const BLOCK_AIR: u32 = 255u;

fn vox_idx(x: i32, y: i32, z: i32) -> i32 {
    return y * (params.size_x * params.size_z) + z * params.size_x + x;
}

fn get_raw_block(bx_in: i32, by_in: i32, bz_in: i32) -> u32 {
    let bx = clamp(bx_in, 0, params.size_x - 1);
    let by = clamp(by_in, 0, params.size_y - 1);
    let bz = clamp(bz_in, 0, params.size_z - 1);
    return voxels[vox_idx(bx, by, bz)].packed & 0xFFu;
}

fn is_terrain_blk(b: u32) -> bool { return (block_meta[b].flags & 1u) != 0u; }
fn is_trans_blk(b: u32) -> bool { return (block_meta[b].flags & 2u) != 0u; }
fn is_waving_blk(b: u32) -> bool { return (block_meta[b].flags & 4u) != 0u; }
fn is_foliage_blk(b: u32) -> bool { return (block_meta[b].flags & 8u) != 0u; }
fn exists_blk(b: u32) -> bool { return (block_meta[b].flags & 16u) != 0u; }

fn get_val(x: i32, y: i32, z: i32) -> f32 {
    let v = voxels[vox_idx(x, y, z)];
    if (params.pass_mode == 1u) {
        return v.density;
    }
    let b = v.packed & 0xFFu;
    if (is_trans_blk(b)) {
        return -1.0;
    }
    return v.density;
}

fn safe_normalize(v: vec3<f32>) -> vec3<f32> {
    let l = length(v);
    if (l > 0.0) {
        return v / l;
    }
    return vec3<f32>(0.0, 0.0, 0.0);
}

fn interpolate_edge(iso: f32, p1: vec3<f32>, p2: vec3<f32>, v1: f32, v2: f32) -> vec3<f32> {
    if (abs(v2 - v1) < 0.0000001) {
        return p1;
    }
    var mu = clamp((iso - v1) / (v2 - v1), 0.0, 1.0);
    mu = floor(mu * 32768.0 + 0.5) * 0.000030517578125;
    return p1 + mu * (p2 - p1);
}

fn get_v_block(v: vec3<f32>) -> u32 {
    let ix_f = i32(floor(v.x));
    let iy_f = i32(floor(v.y));
    let iz_f = i32(floor(v.z));
    let ix_c = i32(ceil(v.x));
    let iy_c = i32(ceil(v.y));
    let iz_c = i32(ceil(v.z));

    var b = get_raw_block(ix_f, iy_f, iz_f);
    if (!is_terrain_blk(b)) { b = get_raw_block(ix_c, iy_c, iz_c); }
    if (!is_terrain_blk(b)) { b = get_raw_block(ix_f, iy_f - 1, iz_f); }
    if (!is_terrain_blk(b)) { b = get_raw_block(ix_c, iy_c - 1, iz_c); }
    if (!is_terrain_blk(b)) { b = get_raw_block(ix_f, iy_f - 2, iz_f); }
    if (!is_terrain_blk(b)) { b = get_raw_block(ix_f, iy_f + 1, iz_f); }
    if (!is_terrain_blk(b)) { b = params.default_block; }
    return b;
}

fn sample_smooth_density(sx: f32, sy: f32, sz: f32) -> f32 {
    let ix = clamp(i32(floor(sx)), 0, params.size_x - 2);
    let iy = clamp(i32(floor(sy)), 0, params.size_y - 2);
    let iz = clamp(i32(floor(sz)), 0, params.size_z - 2);
    let fx = sx - f32(ix);
    let fy = sy - f32(iy);
    let fz = sz - f32(iz);

    let d000 = get_val(ix, iy, iz);
    let d100 = get_val(ix + 1, iy, iz);
    let d010 = get_val(ix, iy + 1, iz);
    let d110 = get_val(ix + 1, iy + 1, iz);
    let d001 = get_val(ix, iy, iz + 1);
    let d101 = get_val(ix + 1, iy, iz + 1);
    let d011 = get_val(ix, iy + 1, iz + 1);
    let d111 = get_val(ix + 1, iy + 1, iz + 1);

    let c00 = d000 * (1.0 - fx) + d100 * fx;
    let c10 = d010 * (1.0 - fx) + d110 * fx;
    let c01 = d001 * (1.0 - fx) + d101 * fx;
    let c11 = d011 * (1.0 - fx) + d111 * fx;
    let c0 = c00 * (1.0 - fz) + c01 * fz;
    let c1 = c10 * (1.0 - fz) + c11 * fz;
    return c0 * (1.0 - fy) + c1 * fy;
}

fn calc_vertex_ao(v_pt: vec3<f32>, n_vec: vec3<f32>, iso: f32) -> f32 {
    var ref_up = vec3<f32>(0.0, 1.0, 0.0);
    if (abs(n_vec.y) >= 0.9) {
        ref_up = vec3<f32>(1.0, 0.0, 0.0);
    }
    let tangent = safe_normalize(cross(n_vec, ref_up));
    let bitangent = cross(n_vec, tangent);
    let r = 0.75;
    let h = 0.35;

    let p1 = v_pt + n_vec * h + tangent * r;
    let p2 = v_pt + n_vec * h - tangent * r;
    let p3 = v_pt + n_vec * h + bitangent * r;
    let p4 = v_pt + n_vec * h - bitangent * r;

    var occ = 0.0;
    let d1 = sample_smooth_density(p1.x, p1.y, p1.z);
    let d2 = sample_smooth_density(p2.x, p2.y, p2.z);
    let d3 = sample_smooth_density(p3.x, p3.y, p3.z);
    let d4 = sample_smooth_density(p4.x, p4.y, p4.z);
    if (d1 >= iso) { occ = occ + clamp((d1 - iso) * 2.0, 0.1, 1.0); }
    if (d2 >= iso) { occ = occ + clamp((d2 - iso) * 2.0, 0.1, 1.0); }
    if (d3 >= iso) { occ = occ + clamp((d3 - iso) * 2.0, 0.1, 1.0); }
    if (d4 >= iso) { occ = occ + clamp((d4 - iso) * 2.0, 0.1, 1.0); }

    return clamp(1.0 - (occ / 4.0) * 0.25, 0.75, 1.0);
}

fn get_light_pair(cx: i32, cy: i32, cz: i32) -> vec2<f32> {
    let idx = u32(vox_idx(cx, cy, cz));
    let word = light_packed[idx >> 2u];
    let byte_val = (word >> ((idx & 3u) * 8u)) & 0xFFu;
    let sun = f32(byte_val & 0xFu) / 15.0;
    let blk = f32((byte_val >> 4u) & 0xFu) / 15.0;
    return vec2<f32>(sun, blk);
}

fn sample_smooth_light(x: f32, y: f32, z: f32, n: vec3<f32>) -> vec2<f32> {
    let sx = clamp(x + n.x * 0.45, 0.0, f32(params.size_x) - 1.001);
    let sy = clamp(y + n.y * 0.45, 0.0, f32(params.size_y) - 1.001);
    let sz = clamp(z + n.z * 0.45, 0.0, f32(params.size_z) - 1.001);

    let ix = clamp(i32(floor(sx)), 0, params.size_x - 2);
    let iy = clamp(i32(floor(sy)), 0, params.size_y - 2);
    let iz = clamp(i32(floor(sz)), 0, params.size_z - 2);
    let fx = sx - f32(ix);
    let fy = sy - f32(iy);
    let fz = sz - f32(iz);

    let l000 = get_light_pair(ix, iy, iz);
    let l100 = get_light_pair(ix + 1, iy, iz);
    let l010 = get_light_pair(ix, iy + 1, iz);
    let l110 = get_light_pair(ix + 1, iy + 1, iz);
    let l001 = get_light_pair(ix, iy, iz + 1);
    let l101 = get_light_pair(ix + 1, iy, iz + 1);
    let l011 = get_light_pair(ix, iy + 1, iz + 1);
    let l111 = get_light_pair(ix + 1, iy + 1, iz + 1);

    let c00 = l000 * (1.0 - fx) + l100 * fx;
    let c10 = l010 * (1.0 - fx) + l110 * fx;
    let c01 = l001 * (1.0 - fx) + l101 * fx;
    let c11 = l011 * (1.0 - fx) + l111 * fx;
    let c0 = c00 * (1.0 - fz) + c01 * fz;
    let c1 = c10 * (1.0 - fz) + c11 * fz;
    let interp = c0 * (1.0 - fy) + c1 * fy;

    let max_l = max(
        max(max(l000, l100), max(l010, l110)),
        max(max(l001, l101), max(l011, l111))
    );
    return clamp(max(interp, max_l * 0.70), vec2<f32>(0.0), vec2<f32>(1.0));
}

fn unpack_rgba_f32(c: u32) -> vec3<f32> {
    return vec3<f32>(
        f32(c & 0xFFu),
        f32((c >> 8u) & 0xFFu),
        f32((c >> 16u) & 0xFFu)
    );
}

fn sample_bilinear_tint_u32(px: f32, pz: f32, use_foliage: bool) -> vec3<u32> {
    let cx = clamp(px, 0.0, f32(params.size_x - 1));
    let cz = clamp(pz, 0.0, f32(params.size_z - 1));
    let x0 = i32(cx);
    let z0 = i32(cz);
    let x1 = min(x0 + 1, params.size_x - 1);
    let z1 = min(z0 + 1, params.size_z - 1);
    let tx = cx - f32(x0);
    let tz = cz - f32(z0);
    let off = select(0, 289, use_foliage);

    let c00 = unpack_rgba_f32(tint_cache[off + z0 * params.size_x + x0]);
    let c10 = unpack_rgba_f32(tint_cache[off + z0 * params.size_x + x1]);
    let c01 = unpack_rgba_f32(tint_cache[off + z1 * params.size_x + x0]);
    let c11 = unpack_rgba_f32(tint_cache[off + z1 * params.size_x + x1]);

    let r0 = c00 * (1.0 - tx) + c10 * tx;
    let r1 = c01 * (1.0 - tx) + c11 * tx;
    let rgb = r0 * (1.0 - tz) + r1 * tz;
    return vec3<u32>(u32(rgb.x), u32(rgb.y), u32(rgb.z));
}

fn check_sway(v: vec3<f32>) -> bool {
    var has_waving = false;
    let bx = i32(floor(v.x));
    let by = i32(floor(v.y));
    let bz = i32(floor(v.z));
    for (var dx = 0; dx <= 1; dx = dx + 1) {
        for (var dy = 0; dy <= 1; dy = dy + 1) {
            for (var dz = 0; dz <= 1; dz = dz + 1) {
                let b = get_raw_block(bx + dx, by + dy, bz + dz);
                if (b == 255u || b == BLOCK_WATER || b == BLOCK_LAVA || b == BLOCK_TALL_GRASS || b == BLOCK_AIR) {
                    continue;
                }
                if (exists_blk(b)) {
                    if (!is_waving_blk(b)) {
                        return false;
                    }
                    has_waving = true;
                }
            }
        }
    }
    return has_waving;
}

fn is_trunk(b: u32) -> bool {
    return b == BLOCK_WOOD || b == BLOCK_BIRCH_WOOD || b == BLOCK_CACTUS;
}

@compute @workgroup_size(4, 4, 4)
fn cs_main(@builtin(global_invocation_id) gid: vec3<u32>) {
    let lod = params.lod;
    let x = i32(gid.x) * lod;
    let y = params.start_y + i32(gid.y) * lod;
    let z = i32(gid.z) * lod;

    if (x >= params.size_x - lod || y >= params.end_y || z >= params.size_z - lod) {
        return;
    }

    if (params.pass_mode == 1u) {
        let touches_trans = is_trans_blk(get_raw_block(x, y, z))
            || is_trans_blk(get_raw_block(x + lod, y, z))
            || is_trans_blk(get_raw_block(x + lod, y, z + lod))
            || is_trans_blk(get_raw_block(x, y, z + lod))
            || is_trans_blk(get_raw_block(x, y + lod, z))
            || is_trans_blk(get_raw_block(x + lod, y + lod, z))
            || is_trans_blk(get_raw_block(x + lod, y + lod, z + lod))
            || is_trans_blk(get_raw_block(x, y + lod, z + lod));
        if (!touches_trans) {
            return;
        }
    }

    var val: array<f32, 8>;
    val[0] = get_val(x, y, z);
    val[1] = get_val(x + lod, y, z);
    val[2] = get_val(x + lod, y, z + lod);
    val[3] = get_val(x, y, z + lod);
    val[4] = get_val(x, y + lod, z);
    val[5] = get_val(x + lod, y + lod, z);
    val[6] = get_val(x + lod, y + lod, z + lod);
    val[7] = get_val(x, y + lod, z + lod);

    let iso = params.iso_surface;
    var cubeindex: u32 = 0u;
    if (val[0] < iso) { cubeindex |= 1u; }
    if (val[1] < iso) { cubeindex |= 2u; }
    if (val[2] < iso) { cubeindex |= 4u; }
    if (val[3] < iso) { cubeindex |= 8u; }
    if (val[4] < iso) { cubeindex |= 16u; }
    if (val[5] < iso) { cubeindex |= 32u; }
    if (val[6] < iso) { cubeindex |= 64u; }
    if (val[7] < iso) { cubeindex |= 128u; }

    let edge_flags = edge_table[cubeindex];
    if (edge_flags == 0) {
        return;
    }

    let fx = f32(x);
    let fy = f32(y);
    let fz = f32(z);
    let fl = f32(lod);
    let p0 = vec3<f32>(fx, fy, fz);
    let p1 = vec3<f32>(fx + fl, fy, fz);
    let p2 = vec3<f32>(fx + fl, fy, fz + fl);
    let p3 = vec3<f32>(fx, fy, fz + fl);
    let p4 = vec3<f32>(fx, fy + fl, fz);
    let p5 = vec3<f32>(fx + fl, fy + fl, fz);
    let p6 = vec3<f32>(fx + fl, fy + fl, fz + fl);
    let p7 = vec3<f32>(fx, fy + fl, fz + fl);

    var vertlist: array<vec3<f32>, 12>;
    if ((edge_flags & 1) != 0)    { vertlist[0]  = interpolate_edge(iso, p0, p1, val[0], val[1]); }
    if ((edge_flags & 2) != 0)    { vertlist[1]  = interpolate_edge(iso, p1, p2, val[1], val[2]); }
    if ((edge_flags & 4) != 0)    { vertlist[2]  = interpolate_edge(iso, p3, p2, val[3], val[2]); }
    if ((edge_flags & 8) != 0)    { vertlist[3]  = interpolate_edge(iso, p0, p3, val[0], val[3]); }
    if ((edge_flags & 16) != 0)   { vertlist[4]  = interpolate_edge(iso, p4, p5, val[4], val[5]); }
    if ((edge_flags & 32) != 0)   { vertlist[5]  = interpolate_edge(iso, p5, p6, val[5], val[6]); }
    if ((edge_flags & 64) != 0)   { vertlist[6]  = interpolate_edge(iso, p7, p6, val[7], val[6]); }
    if ((edge_flags & 128) != 0)  { vertlist[7]  = interpolate_edge(iso, p4, p7, val[4], val[7]); }
    if ((edge_flags & 256) != 0)  { vertlist[8]  = interpolate_edge(iso, p0, p4, val[0], val[4]); }
    if ((edge_flags & 512) != 0)  { vertlist[9]  = interpolate_edge(iso, p1, p5, val[1], val[5]); }
    if ((edge_flags & 1024) != 0) { vertlist[10] = interpolate_edge(iso, p2, p6, val[2], val[6]); }
    if ((edge_flags & 2048) != 0) { vertlist[11] = interpolate_edge(iso, p3, p7, val[3], val[7]); }

    let tex_w = 1.0 / f32(max(params.atlas_cols, 1u));
    let tex_h = 1.0 / f32(max(params.atlas_rows, 1u));
    let tri_base = cubeindex * 16u;

    for (var i = 0u; i < 16u; i = i + 3u) {
        let e0 = tri_table[tri_base + i];
        if (e0 < 0) {
            break;
        }
        let e1 = tri_table[tri_base + i + 1u];
        let e2 = tri_table[tri_base + i + 2u];

        let v1 = vertlist[e0];
        let v2 = vertlist[e1];
        let v3 = vertlist[e2];

        let u_vec = v2 - v3;
        let v_vec = v1 - v3;
        var n = cross(u_vec, v_vec);
        let n_len = length(n);
        if (n_len > 0.0) {
            n = n / n_len;
        }

        let ao1 = calc_vertex_ao(v1, n, iso);
        let ao2 = calc_vertex_ao(v2, n, iso);
        let ao3 = calc_vertex_ao(v3, n, iso);

        var b1 = get_v_block(v1);
        var b2 = get_v_block(v2);
        var b3 = get_v_block(v3);

        if (params.pass_mode == 1u) {
            let has_trans = is_trans_blk(b1) || is_trans_blk(b2) || is_trans_blk(b3);
            if (!has_trans) {
                continue;
            }
            if (!is_trans_blk(b1)) {
                if (is_trans_blk(b2)) { b1 = b2; }
                else if (is_trans_blk(b3)) { b1 = b3; }
                else { b1 = BLOCK_LEAVES; }
            }
            if (!is_trans_blk(b2)) { b2 = b1; }
            if (!is_trans_blk(b3)) { b3 = b1; }
        }

        var b_pri = b1;
        var b_sec = b1;
        if (b2 != b1) { b_sec = b2; }
        else if (b3 != b1) { b_sec = b3; }

        if (params.default_block == BLOCK_WATER || params.default_block == BLOCK_LAVA) {
            b_pri = params.default_block;
            b_sec = params.default_block;
        } else if (abs(n.y) < 0.72 && (is_trunk(b1) || is_trunk(b2) || is_trunk(b3))) {
            var tb = b3;
            if (is_trunk(b1)) { tb = b1; }
            else if (is_trunk(b2)) { tb = b2; }
            b_pri = tb;
            b_sec = tb;
        } else {
            let ok1 = b_pri != BLOCK_TORCH && b_pri != BLOCK_WATER && b_pri != BLOCK_LAVA && b_pri != BLOCK_AIR;
            let ok2 = b_sec != BLOCK_TORCH && b_sec != BLOCK_WATER && b_sec != BLOCK_LAVA && b_sec != BLOCK_AIR;
            if (!ok1 || !ok2) {
                b_sec = b_pri;
            } else if (b_pri > b_sec) {
                let tmp = b_pri;
                b_pri = b_sec;
                b_sec = tmp;
            }
        }

        let pri_foliage = is_foliage_blk(b_pri);
        let sec_foliage = is_foliage_blk(b_sec);
        let fol_pri_off = select(0.0, 10.0, pri_foliage);
        let fol_sec_off = select(0.0, 10.0, sec_foliage);

        var tri_tint_u32 = vec3<u32>(255u, 255u, 255u);
        if (pri_foliage || sec_foliage) {
            let tri_x = (v1.x + v2.x + v3.x) / 3.0;
            let tri_z = (v1.z + v2.z + v3.z) / 3.0;
            tri_tint_u32 = sample_bilinear_tint_u32(tri_x, tri_z, (b_pri == BLOCK_LEAVES || b_sec == BLOCK_LEAVES));
        }

        let ls1 = sample_smooth_light(v1.x, v1.y, v1.z, n);
        let ls2 = sample_smooth_light(v2.x, v2.y, v2.z, n);
        let ls3 = sample_smooth_light(v3.x, v3.y, v3.z, n);

        let m_pri = block_meta[b_pri];
        let m_sec = block_meta[b_sec];
        let offset_u_pri = f32(m_pri.tex_x) * tex_w;
        let offset_v_pri = f32(i32(params.atlas_rows) - 1 - m_pri.tex_y) * tex_h;
        let offset_u_sec = f32(m_sec.tex_x) * tex_w;
        let offset_v_sec = f32(i32(params.atlas_rows) - 1 - m_sec.tex_y) * tex_h;

        let min_p = min(v1, min(v2, v3));
        let abs_n = abs(n);

        let out_idx = atomicAdd(&counter, 3u);
        if (out_idx + 3u > params.max_vertices) {
            continue;
        }

        let verts = array<vec3<f32>, 3>(v3, v2, v1);
        let aos = array<f32, 3>(ao3, ao2, ao1);
        let lss = array<vec2<f32>, 3>(ls3, ls2, ls1);
        let blks = array<u32, 3>(b3, b2, b1);

        for (var j = 0u; j < 3u; j = j + 1u) {
            let vert = verts[j];
            var uv = vec2<f32>(0.0, 0.0);
            if (abs_n.y >= abs_n.x && abs_n.y >= abs_n.z) {
                uv = vec2<f32>((vert.x - min_p.x) / fl, (vert.z - min_p.z) / fl);
            } else if (abs_n.x >= abs_n.y && abs_n.x >= abs_n.z) {
                uv = vec2<f32>((vert.z - min_p.z) / fl, 1.0 - ((vert.y - min_p.y) / fl));
            } else {
                uv = vec2<f32>((vert.x - min_p.x) / fl, 1.0 - ((vert.y - min_p.y) / fl));
            }

            uv = clamp(uv, vec2<f32>(0.006, 0.006), vec2<f32>(0.994, 0.994));
            let sway = select(0.0, 10.0, check_sway(vert));
            let uv1 = vec2<f32>(uv.x * tex_w + offset_u_pri + sway, uv.y * tex_h + offset_v_pri + fol_pri_off);
            let uv2 = vec2<f32>(uv.x * tex_w + offset_u_sec + sway, uv.y * tex_h + offset_v_sec + fol_sec_off);
            let col_a = select(0u, 255u, blks[j] == b_pri);
            let col_rgba = (tri_tint_u32.x & 0xFFu)
                | ((tri_tint_u32.y & 0xFFu) << 8u)
                | ((tri_tint_u32.z & 0xFFu) << 16u)
                | (col_a << 24u);

            out_vertices[out_idx + j] = GpuMcVertex(
                vert,
                0.0,
                vec3<f32>(aos[j], lss[j].x, lss[j].y),
                col_rgba,
                uv1,
                uv2
            );
        }
    }
}
