#include "rendering/ArticulatedMesh.hpp"
#include "core/Config.hpp"

#include <raymath.h>
#include <rlgl.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace fs = std::filesystem;

namespace {

inline Color shade_art_face(Color base,
                            Vector3 n,
                            float light,
                            float hurt_mix,
                            bool emissive,
                            unsigned char alpha_val) {
    float mul = 1.0f;
    float tr = 1.0f, tg = 1.0f, tb = 1.0f;
    if (!emissive) {
        float sun_dot = std::max(0.0f, n.x * 0.42f + n.y * 0.78f + n.z * 0.46f);
        if (Config::TOON_SHADER_ENABLED) {
            float td = (sun_dot > 0.55f) ? 1.0f : ((sun_dot > 0.16f) ? 0.55f : 0.0f);
            float th = (n.y > 0.35f) ? 0.85f : ((n.y > -0.25f) ? 0.50f : 0.15f);
            mul = std::clamp(0.54f + 0.22f * th + 0.38f * td, 0.46f, 1.12f) * light;
            if (td > 0.7f)      { tr = 1.05f; tg = 1.02f; tb = 0.94f; }
            else if (td < 0.2f) { tr = 0.86f; tg = 0.92f; tb = 1.08f; }
        } else {
            float hemi = 0.56f + 0.24f * n.y + 0.34f * sun_dot;
            mul = std::clamp(hemi, 0.48f, 1.12f) * light;
        }
    } else {
        mul = std::max(0.75f, light);
    }

    float r = static_cast<float>(base.r) * mul * tr;
    float g = static_cast<float>(base.g) * mul * tg;
    float b = static_cast<float>(base.b) * mul * tb;
    if (hurt_mix > 1.0f) {
        float w = std::clamp(hurt_mix - 1.0f, 0.0f, 1.0f);
        r = r + (255.0f - r) * w;
        g = g + (255.0f - g) * w;
        b = b + (255.0f - b) * w;
    } else if (hurt_mix > 0.0f) {
        r = r + (245.0f - r) * hurt_mix;
        g = g + (75.0f - g) * hurt_mix;
        b = b + (75.0f - b) * hurt_mix;
    }

    return Color{
        static_cast<unsigned char>(std::clamp(static_cast<int>(r), 0, 255)),
        static_cast<unsigned char>(std::clamp(static_cast<int>(g), 0, 255)),
        static_cast<unsigned char>(std::clamp(static_cast<int>(b), 0, 255)),
        alpha_val
    };
}

bool load_mtl_file(const std::string& mtl_path,
                   std::unordered_map<std::string, ArticulatedMaterial>& out_mats) {
    std::ifstream ifs(mtl_path);
    if (!ifs.is_open()) return false;

    std::string line;
    std::string cur_name;
    ArticulatedMaterial cur_mat;
    auto flush = [&]() {
        if (!cur_name.empty()) {
            out_mats[cur_name] = cur_mat;
        }
    };

    while (std::getline(ifs, line)) {
        if (line.empty() || line[0] == '#') continue;
        std::istringstream iss(line);
        std::string tok;
        iss >> tok;
        if (tok == "newmtl") {
            flush();
            iss >> cur_name;
            cur_mat = ArticulatedMaterial{};
        } else if (tok == "Kd") {
            float r = 1.0f, g = 1.0f, b = 1.0f;
            if (iss >> r >> g >> b) {
                cur_mat.color.r = static_cast<unsigned char>(std::clamp(static_cast<int>(std::round(r * 255.0f)), 0, 255));
                cur_mat.color.g = static_cast<unsigned char>(std::clamp(static_cast<int>(std::round(g * 255.0f)), 0, 255));
                cur_mat.color.b = static_cast<unsigned char>(std::clamp(static_cast<int>(std::round(b * 255.0f)), 0, 255));
            }
        } else if (tok == "d") {
            float a = 1.0f;
            if (iss >> a) {
                cur_mat.alpha = static_cast<unsigned char>(std::clamp(static_cast<int>(std::round(a * 255.0f)), 0, 255));
            }
        } else if (tok == "Ke") {
            float er = 0.0f, eg = 0.0f, eb = 0.0f;
            if (iss >> er >> eg >> eb) {
                if (er > 0.05f || eg > 0.05f || eb > 0.05f) {
                    cur_mat.emissive = true;
                }
            }
        }
    }
    flush();
    return true;
}

int parse_obj_vert_idx(const std::string& token, int vert_count) {
    size_t slash = token.find('/');
    std::string idx_str = (slash == std::string::npos) ? token : token.substr(0, slash);
    int idx = std::stoi(idx_str);
    if (idx < 0) return vert_count + idx;
    return idx - 1;
}

} // namespace

namespace ArticulatedMeshLoader {

bool load_obj(const std::string& obj_path, ArticulatedModel& out_model) {
    std::ifstream ifs(obj_path);
    if (!ifs.is_open()) return false;

    out_model = ArticulatedModel{};
    std::unordered_map<std::string, ArticulatedMaterial> mats;
    std::vector<Vector3> verts;

    struct PendingPartMeta {
        std::string parent = "root";
        Vector3 pivot = { 0.0f, 0.0f, 0.0f };
        Vector3 rot = { 0.0f, 0.0f, 0.0f };
        bool translucent = false;
        bool valid = false;
    };
    PendingPartMeta pending_meta;
    std::unordered_map<std::string, PendingPartMeta> named_meta;

    ArticulatedMaterial cur_mat;
    int cur_part_idx = -1;
    fs::path base_dir = fs::path(obj_path).parent_path();

    auto ensure_part = [&](const std::string& pname) -> int {
        for (size_t i = 0; i < out_model.parts.size(); ++i) {
            if (out_model.parts[i].name == pname) return static_cast<int>(i);
        }
        ArticulatedPart part;
        part.name = pname;
        if (named_meta.count(pname)) {
            const auto& m = named_meta[pname];
            part.parent = m.parent;
            part.pivot = m.pivot;
            part.base_rot_deg = m.rot;
            part.translucent = m.translucent;
        } else if (pending_meta.valid) {
            part.parent = pending_meta.parent;
            part.pivot = pending_meta.pivot;
            part.base_rot_deg = pending_meta.rot;
            part.translucent = pending_meta.translucent;
            pending_meta.valid = false;
        }
        out_model.parts.push_back(std::move(part));
        return static_cast<int>(out_model.parts.size() - 1);
    };

    std::string line;
    while (std::getline(ifs, line)) {
        if (line.empty()) continue;
        if (line[0] == '#') {
            std::istringstream css(line.substr(1));
            std::string tag;
            css >> tag;
            if (tag == "scale_ref") {
                float sr = 1.0f;
                if (css >> sr) out_model.scale_ref = sr;
            } else if (tag == "part") {
                std::string pname;
                css >> pname;
                PendingPartMeta pm;
                pm.valid = true;
                std::string tok;
                while (css >> tok) {
                    if (tok.rfind("parent=", 0) == 0) {
                        pm.parent = tok.substr(7);
                    } else if (tok.rfind("pivot=", 0) == 0) {
                        pm.pivot.x = std::stof(tok.substr(6));
                        css >> pm.pivot.y >> pm.pivot.z;
                    } else if (tok.rfind("rot=", 0) == 0) {
                        pm.rot.x = std::stof(tok.substr(4));
                        css >> pm.rot.y >> pm.rot.z;
                    } else if (tok.rfind("translucent=", 0) == 0) {
                        pm.translucent = (std::stoi(tok.substr(12)) != 0);
                    }
                }
                named_meta[pname] = pm;
                pending_meta = pm;
            }
            continue;
        }

        std::istringstream iss(line);
        std::string cmd;
        iss >> cmd;
        if (cmd == "mtllib") {
            std::string mtl_rel;
            iss >> mtl_rel;
            if (!mtl_rel.empty()) {
                load_mtl_file((base_dir / mtl_rel).string(), mats);
            }
        } else if (cmd == "o" || cmd == "g") {
            std::string pname;
            iss >> pname;
            if (pname.empty()) pname = "body";
            cur_part_idx = ensure_part(pname);
        } else if (cmd == "usemtl") {
            std::string mname;
            iss >> mname;
            auto it = mats.find(mname);
            if (it != mats.end()) {
                cur_mat = it->second;
            } else {
                cur_mat = ArticulatedMaterial{};
            }
        } else if (cmd == "v") {
            float x = 0.0f, y = 0.0f, z = 0.0f;
            if (iss >> x >> y >> z) {
                verts.push_back(Vector3{ x, y, z });
            }
        } else if (cmd == "f") {
            if (cur_part_idx < 0) cur_part_idx = ensure_part("body");
            std::vector<int> indices;
            std::string vtok;
            int vcount = static_cast<int>(verts.size());
            while (iss >> vtok) {
                try {
                    int vi = parse_obj_vert_idx(vtok, vcount);
                    if (vi >= 0 && vi < vcount) indices.push_back(vi);
                } catch (...) {}
            }
            if (indices.size() >= 3) {
                ArticulatedPart& part = out_model.parts[cur_part_idx];
                const Vector3& v0 = verts[indices[0]];
                for (size_t k = 1; k + 1 < indices.size(); ++k) {
                    const Vector3& v1 = verts[indices[k]];
                    const Vector3& v2 = verts[indices[k + 1]];
                    Vector3 e1 = Vector3Subtract(v1, v0);
                    Vector3 e2 = Vector3Subtract(v2, v0);
                    Vector3 n = Vector3CrossProduct(e1, e2);
                    float len = Vector3Length(n);
                    if (len > 1e-6f) {
                        n = Vector3Scale(n, 1.0f / len);
                    } else {
                        n = { 0.0f, 1.0f, 0.0f };
                    }
                    ArticulatedTri tri;
                    tri.p0 = v0;
                    tri.p1 = v1;
                    tri.p2 = v2;
                    tri.normal = n;
                    tri.color = cur_mat.color;
                    tri.alpha = cur_mat.alpha;
                    tri.emissive = cur_mat.emissive;
                    part.tris.push_back(tri);
                }
            }
        }
    }

    return !out_model.parts.empty();
}

void draw_part(const ArticulatedPart& part,
               float light,
               float hurt_mix,
               float scale_k,
               unsigned char alpha_override) {
    if (part.tris.empty()) return;

    rlSetTexture(0);
    rlBegin(RL_TRIANGLES);
    for (const auto& t : part.tris) {
        unsigned char a = (alpha_override < 255) ? alpha_override : t.alpha;
        Color c = shade_art_face(t.color, t.normal, light, hurt_mix, t.emissive, a);
        rlColor4ub(c.r, c.g, c.b, c.a);
        if (std::abs(scale_k - 1.0f) < 1e-4f) {
            rlVertex3f(t.p0.x, t.p0.y, t.p0.z);
            rlVertex3f(t.p1.x, t.p1.y, t.p1.z);
            rlVertex3f(t.p2.x, t.p2.y, t.p2.z);
        } else {
            rlVertex3f(t.p0.x * scale_k, t.p0.y * scale_k, t.p0.z * scale_k);
            rlVertex3f(t.p1.x * scale_k, t.p1.y * scale_k, t.p1.z * scale_k);
            rlVertex3f(t.p2.x * scale_k, t.p2.y * scale_k, t.p2.z * scale_k);
        }
    }
    rlEnd();
}

void draw_part_scaled_axes(const ArticulatedPart& part,
                           float light,
                           Vector3 scale_xyz,
                           float hurt_mix) {
    if (part.tris.empty()) return;

    rlSetTexture(0);
    rlBegin(RL_TRIANGLES);
    for (const auto& t : part.tris) {
        Color c = shade_art_face(t.color, t.normal, light, hurt_mix, t.emissive, t.alpha);
        rlColor4ub(c.r, c.g, c.b, c.a);
        rlVertex3f(t.p0.x * scale_xyz.x, t.p0.y * scale_xyz.y, t.p0.z * scale_xyz.z);
        rlVertex3f(t.p1.x * scale_xyz.x, t.p1.y * scale_xyz.y, t.p1.z * scale_xyz.z);
        rlVertex3f(t.p2.x * scale_xyz.x, t.p2.y * scale_xyz.y, t.p2.z * scale_xyz.z);
    }
    rlEnd();
}

} // namespace ArticulatedMeshLoader
