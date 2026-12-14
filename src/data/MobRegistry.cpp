#include "data/MobRegistry.hpp"
#include "core/Config.hpp"
#include "core/json.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <iostream>

using json = nlohmann::json;
namespace fs = std::filesystem;

namespace MobRegistry {

namespace {

std::vector<MobDefinition> g_defs;
std::unordered_map<std::string, int> g_lookup;
const MobDefinition g_empty_def{};

inline std::string to_lower_ascii(std::string s) {
    for (char& ch : s) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return s;
}

inline Vector3 parse_vec3(const json& arr, Vector3 fallback = { 0.0f, 0.0f, 0.0f }) {
    if (!arr.is_array() || arr.size() < 3) return fallback;
    return Vector3{ arr[0].get<float>(), arr[1].get<float>(), arr[2].get<float>() };
}

inline Vector2 parse_vec2(const json& arr, Vector2 fallback = { 0.1f, 0.1f }) {
    if (!arr.is_array() || arr.size() < 2) return fallback;
    return Vector2{ arr[0].get<float>(), arr[1].get<float>() };
}

Color parse_color_value(const json& v, Color fallback = WHITE) {
    if (v.is_array() && v.size() >= 3) {
        unsigned char r = static_cast<unsigned char>(std::clamp(v[0].get<int>(), 0, 255));
        unsigned char g = static_cast<unsigned char>(std::clamp(v[1].get<int>(), 0, 255));
        unsigned char b = static_cast<unsigned char>(std::clamp(v[2].get<int>(), 0, 255));
        unsigned char a = (v.size() >= 4)
            ? static_cast<unsigned char>(std::clamp(v[3].get<int>(), 0, 255))
            : static_cast<unsigned char>(255);
        return Color{ r, g, b, a };
    }
    if (v.is_string()) {
        std::string s = v.get<std::string>();
        if (!s.empty() && s[0] == '#') s = s.substr(1);
        if (s.size() == 6 || s.size() == 8) {
            try {
                unsigned int r = std::stoul(s.substr(0, 2), nullptr, 16);
                unsigned int g = std::stoul(s.substr(2, 2), nullptr, 16);
                unsigned int b = std::stoul(s.substr(4, 2), nullptr, 16);
                unsigned int a = (s.size() == 8) ? std::stoul(s.substr(6, 2), nullptr, 16) : 255u;
                return Color{
                    static_cast<unsigned char>(r),
                    static_cast<unsigned char>(g),
                    static_cast<unsigned char>(b),
                    static_cast<unsigned char>(a)
                };
            } catch (...) {}
        }
    }
    return fallback;
}

Color resolve_part_color(const std::unordered_map<std::string, Color>& palette,
                         const json& jval,
                         std::string& out_key,
                         Color fallback = WHITE) {
    if (jval.is_string()) {
        out_key = jval.get<std::string>();
        auto it = palette.find(out_key);
        if (it != palette.end()) return it->second;
        return parse_color_value(jval, fallback);
    }
    return parse_color_value(jval, fallback);
}

SoundType parse_sound_type(const std::string& name, SoundType fallback) {
    std::string k = to_lower_ascii(name);
    if (k == "zombie_hurt" || k == "mob_zombie_hurt") return SoundType::MOB_ZOMBIE_HURT;
    if (k == "zombie_death" || k == "mob_zombie_death") return SoundType::MOB_ZOMBIE_DEATH;
    if (k == "slime_hurt" || k == "mob_slime_hurt") return SoundType::MOB_SLIME_HURT;
    if (k == "slime_death" || k == "mob_slime_death") return SoundType::MOB_SLIME_DEATH;
    if (k == "animal_hurt" || k == "mob_animal_hurt") return SoundType::MOB_ANIMAL_HURT;
    if (k == "animal_death" || k == "mob_animal_death") return SoundType::MOB_ANIMAL_DEATH;
    if (k == "hit_stone") return SoundType::HIT_STONE;
    if (k == "hit_wood") return SoundType::HIT_WOOD;
    if (k == "hit_dirt") return SoundType::HIT_DIRT;
    return fallback;
}

MobAnimType parse_anim_type(const std::string& s) {
    std::string k = to_lower_ascii(s);
    if (k == "biped_leg") return MobAnimType::BIPED_LEG;
    if (k == "biped_arm") return MobAnimType::BIPED_ARM;
    if (k == "quad_leg") return MobAnimType::QUAD_LEG;
    if (k == "graze_head") return MobAnimType::GRAZE_HEAD;
    if (k == "burn_only") return MobAnimType::BURN_ONLY;
    return MobAnimType::NONE;
}

MobPrimType parse_prim_type(const std::string& s) {
    std::string k = to_lower_ascii(s);
    if (k == "dome") return MobPrimType::DOME;
    if (k == "taper") return MobPrimType::TAPER;
    if (k == "cone") return MobPrimType::CONE;
    if (k == "quad_leg") return MobPrimType::QUAD_LEG;
    return MobPrimType::ELLIPSOID;
}

bool resolve_drop_id(const json& dj, bool is_item, uint8_t& out_id) {
    if (dj.contains("id") && dj["id"].is_number_integer()) {
        out_id = static_cast<uint8_t>(std::clamp(dj["id"].get<int>(), 0, 255));
        return true;
    }
    std::string key;
    if (dj.contains("item") && dj["item"].is_string()) key = dj["item"].get<std::string>();
    else if (dj.contains("block") && dj["block"].is_string()) key = dj["block"].get<std::string>();
    else if (dj.contains("id") && dj["id"].is_string()) key = dj["id"].get<std::string>();

    std::string k = to_lower_ascii(key);
    if (is_item) {
        if (k == "stick" || k == "palo") { out_id = Config::ITEM_STICK; return true; }
        if (k == "coal" || k == "carbon") { out_id = Config::ITEM_COAL; return true; }
        if (k == "planks" || k == "tablas") { out_id = Config::ITEM_PLANKS; return true; }
        if (k == "copper_ingot") { out_id = Config::ITEM_COPPER_INGOT; return true; }
        if (k == "iron_ingot" || k == "hierro") { out_id = Config::ITEM_IRON_INGOT; return true; }
        if (k == "silver_ingot" || k == "plata") { out_id = Config::ITEM_SILVER_INGOT; return true; }
        if (k == "gold_ingot" || k == "oro") { out_id = Config::ITEM_GOLD_INGOT; return true; }
        if (k == "diamond" || k == "diamond_ingot" || k == "diamante") { out_id = Config::ITEM_DIAMOND_INGOT; return true; }
        if (k == "apple" || k == "manzana") { out_id = Config::ITEM_APPLE; return true; }
        if (k == "bucket" || k == "bucket_empty") { out_id = Config::ITEM_BUCKET_EMPTY; return true; }
        if (k == "water_bucket") { out_id = Config::ITEM_BUCKET_WATER; return true; }
        if (k == "lava_bucket") { out_id = Config::ITEM_BUCKET_LAVA; return true; }
        if (k == "raw_meat" || k == "carne cruda") { out_id = Config::ITEM_RAW_MEAT; return true; }
        if (k == "cooked_meat" || k == "carne asada") { out_id = Config::ITEM_COOKED_MEAT; return true; }
        if (k == "wool" || k == "lana") { out_id = Config::ITEM_WOOL; return true; }
        if (k == "leather" || k == "cuero") { out_id = Config::ITEM_LEATHER; return true; }
        if (k == "slimeball" || k == "bola de slime") { out_id = Config::ITEM_SLIMEBALL; return true; }
        if (k == "bone" || k == "hueso") { out_id = Config::ITEM_BONE; return true; }
        if (k == "arrow" || k == "flecha") { out_id = Config::ITEM_ARROW; return true; }
    } else {
        if (k == "torch" || k == "antorcha") { out_id = Config::TORCH; return true; }
        if (k == "stone" || k == "piedra") { out_id = Config::STONE; return true; }
        if (k == "dirt" || k == "tierra") { out_id = Config::DIRT; return true; }
        if (k == "wood" || k == "madera") { out_id = Config::WOOD; return true; }
        if (k == "red_clay" || k == "arcilla roja") { out_id = Config::RED_CLAY; return true; }
        if (k == "cobblestone" || k == "adoquin") { out_id = Config::COBBLESTONE; return true; }
    }
    return false;
}

} // namespace

void unload_textures() {
    for (auto& d : g_defs) {
        if (d.has_texture && d.texture.id > 0 && IsWindowReady()) {
            UnloadTexture(d.texture);
        }
        d.texture = { 0 };
        d.has_texture = false;
    }
}

void load_textures(const std::string& pack_path) {
    if (!IsWindowReady()) return;
    for (auto& d : g_defs) {
        if (d.has_texture && d.texture.id > 0) {
            UnloadTexture(d.texture);
        }
        d.texture = { 0 };
        d.has_texture = false;
        std::string load_path;
        if (!d.texture_path.empty()) {
            if (!pack_path.empty()) {
                std::string pack_candidate = pack_path + "/" + d.texture_path;
                if (fs::exists(pack_candidate)) load_path = pack_candidate;
            }
            if (load_path.empty() && fs::exists(d.texture_path)) {
                load_path = d.texture_path;
            }
        }
        if (!load_path.empty()) {
            Texture2D tex = LoadTexture(load_path.c_str());
            if (tex.id > 0) {
                SetTextureFilter(tex, TEXTURE_FILTER_POINT);
                d.texture = tex;
                d.has_texture = true;
            }
        }
    }
}

bool load_all(const std::string& mobs_dir) {
    unload_textures();
    g_defs.clear();
    g_lookup.clear();

    if (!fs::exists(mobs_dir)) {
        std::cerr << "[MobRegistry] Directory not found: " << mobs_dir << std::endl;
        return false;
    }

    std::vector<fs::path> files;
    for (const auto& entry : fs::directory_iterator(mobs_dir)) {
        if (entry.is_regular_file() && entry.path().extension() == ".json") {
            files.push_back(entry.path());
        }
    }
    std::sort(files.begin(), files.end());

    for (const auto& path : files) {
        try {
            std::ifstream ifs(path);
            if (!ifs.is_open()) continue;
            json j;
            ifs >> j;

            MobDefinition def;
            def.id = to_lower_ascii(j.value("id", path.stem().string()));
            def.name = j.value("name", def.id);
            if (j.contains("aliases") && j["aliases"].is_array()) {
                for (const auto& aj : j["aliases"]) {
                    if (aj.is_string()) def.aliases.push_back(to_lower_ascii(aj.get<std::string>()));
                }
            }

            def.hostile = j.value("hostile", false);
            std::string beh_str = to_lower_ascii(j.value("behavior", "walker"));
            def.behavior = (beh_str == "slime") ? MobBehavior::SLIME : MobBehavior::WALKER;

            def.health = std::max(1, j.value("health", 10));
            def.half_width = std::max(0.10f, j.value("half_width", 0.35f));
            def.height = std::max(0.20f, j.value("height", 1.50f));

            if (j.contains("size_variants") && j["size_variants"].is_array()) {
                for (const auto& vj : j["size_variants"]) {
                    MobSizeVariant sv;
                    sv.size = vj.value("size", 1);
                    sv.health = std::max(1, vj.value("health", def.health));
                    sv.half_width = std::max(0.10f, vj.value("half_width", def.half_width));
                    sv.height = std::max(0.20f, vj.value("height", def.height));
                    sv.attack_damage = vj.value("attack_damage", 1);
                    sv.split_count = vj.value("split_count", 0);
                    def.size_variants.push_back(sv);
                }
            }

            if (j.contains("movement") && j["movement"].is_object()) {
                const auto& mj = j["movement"];
                def.idle_speed = mj.value("idle_speed", 1.4f);
                def.active_speed = mj.value("active_speed", 3.2f);
                def.active_speed_per_size = mj.value("active_speed_per_size", 0.0f);
                def.can_graze_pause = mj.value("can_graze_pause", !def.hostile);
                def.hop_vel_base = mj.value("hop_vel_base", 5.4f);
                def.hop_vel_per_size = mj.value("hop_vel_per_size", 0.45f);
            } else {
                def.can_graze_pause = !def.hostile;
            }

            if (j.contains("combat") && j["combat"].is_object()) {
                const auto& cj = j["combat"];
                def.attack_damage = cj.value("attack_damage", 0);
                def.attack_cooldown = cj.value("attack_cooldown", 1.0f);
                def.attack_reach = cj.value("attack_reach", 0.88f);
                def.ranged_attack = cj.value("ranged_attack", false);
                def.preferred_min_dist = cj.value("preferred_min_dist", 5.5f);
                def.preferred_max_dist = cj.value("preferred_max_dist", 11.5f);
                def.bow_draw_duration = std::max(0.20f, cj.value("bow_draw_duration", 0.65f));
                def.arrow_speed = std::max(8.0f, cj.value("arrow_speed", 23.5f));
                def.aggro_start = cj.value("aggro_start", 13.0f);
                def.aggro_lose = cj.value("aggro_lose", 20.0f);
                def.burns_in_daylight = cj.value("burns_in_daylight", false);
                def.death_message = cj.value("death_message", "Eliminado por " + def.name);
                if (cj.contains("hit_particle_color")) {
                    def.hit_particle_color = parse_color_value(cj["hit_particle_color"], def.hit_particle_color);
                }
            } else {
                def.death_message = "Eliminado por " + def.name;
            }

            if (j.contains("spawn") && j["spawn"].is_object()) {
                const auto& sj = j["spawn"];
                def.natural_spawn = sj.value("enabled", true);
                def.spawn_weight = std::max(0.01f, sj.value("weight", 1.0f));
                if (sj.contains("pack_sizes") && sj["pack_sizes"].is_array()) {
                    for (const auto& pj : sj["pack_sizes"]) {
                        MobPackOption opt;
                        opt.count = std::max(1, pj.value("count", 1));
                        opt.weight = std::max(0.01f, pj.value("weight", 1.0f));
                        def.pack_options.push_back(opt);
                    }
                }
                if (sj.contains("sizes") && sj["sizes"].is_array()) {
                    for (const auto& szv : sj["sizes"]) {
                        def.spawn_sizes.push_back(szv.get<int>());
                    }
                }
            }
            if (def.pack_options.empty()) {
                def.pack_options.push_back({ 1, 1.0f });
            }

            if (j.contains("audio") && j["audio"].is_object()) {
                const auto& aj = j["audio"];
                def.hurt_sound = parse_sound_type(aj.value("hurt", "animal_hurt"), SoundType::MOB_ANIMAL_HURT);
                def.death_sound = parse_sound_type(aj.value("death", "animal_death"), SoundType::MOB_ANIMAL_DEATH);
                def.base_pitch = aj.value("base_pitch", 1.0f);
                def.pitch_per_size_down = aj.value("pitch_per_size_down", 0.0f);
            }

            if (j.contains("drops") && j["drops"].is_array()) {
                for (const auto& dj : j["drops"]) {
                    MobDropRule dr;
                    std::string dtype = to_lower_ascii(dj.value("type", "item"));
                    dr.is_item = (dtype != "block");
                    if (!resolve_drop_id(dj, dr.is_item, dr.id)) continue;
                    dr.min_count = std::max(1, dj.value("min", dj.value("count", 1)));
                    dr.max_count = std::max(dr.min_count, dj.value("max", dr.min_count));
                    dr.chance = std::clamp(dj.value("chance", 1.0f), 0.0f, 1.0f);
                    dr.max_size_filter = dj.value("max_size", 99);
                    def.drops.push_back(dr);
                }
            }

            if (j.contains("model") && j["model"].is_object()) {
                const auto& md = j["model"];
                def.texture_path = md.value("texture", "");
                def.mesh_model_path = md.value("mesh_model", "");
                def.scale_by_half_width = md.value("scale_by_half_width", false);
                def.squash_stretch = md.value("squash_stretch", false);

                if (md.contains("palette") && md["palette"].is_object()) {
                    for (auto it = md["palette"].begin(); it != md["palette"].end(); ++it) {
                        def.palette[it.key()] = parse_color_value(it.value(), WHITE);
                    }
                }

                if (md.contains("groups") && md["groups"].is_array()) {
                    for (const auto& gj : md["groups"]) {
                        MobModelGroup grp;
                        grp.name = gj.value("name", "part_group");
                        grp.anim = parse_anim_type(gj.value("anim", "none"));
                        std::string pass_str = to_lower_ascii(gj.value("pass", "opaque"));
                        grp.translucent_pass = (pass_str == "translucent");
                        if (gj.contains("pivot")) grp.pivot = parse_vec3(gj["pivot"]);
                        grp.phase_sign = gj.value("phase_sign", 1.0f);
                        grp.amp = gj.value("amp", 0.0f);
                        grp.base_rot_x = gj.value("base_rot_x", 0.0f);
                        grp.base_rot_z = gj.value("base_rot_z", 0.0f);
                        grp.pause_amp = gj.value("pause_amp", 0.0f);
                        grp.pause_bias = gj.value("pause_bias", 0.0f);
                        grp.walk_amp = gj.value("walk_amp", 0.0f);

                        if (gj.contains("parts") && gj["parts"].is_array()) {
                            for (const auto& pj : gj["parts"]) {
                                MobModelPart part;
                                part.type = parse_prim_type(pj.value("type", "ellipsoid"));
                                if (pj.contains("center")) part.p0 = parse_vec3(pj["center"]);
                                else if (pj.contains("base")) part.p0 = parse_vec3(pj["base"]);
                                else if (pj.contains("hip")) part.p0 = parse_vec3(pj["hip"]);

                                if (pj.contains("top")) part.p1 = parse_vec3(pj["top"]);
                                else if (pj.contains("tip")) part.p1 = parse_vec3(pj["tip"]);

                                if (pj.contains("radii")) {
                                    part.radii = parse_vec3(pj["radii"]);
                                } else if (part.type == MobPrimType::TAPER) {
                                    Vector2 rb = pj.contains("r_bot") ? parse_vec2(pj["r_bot"]) : Vector2{ 0.1f, 0.1f };
                                    part.radii = { rb.x, rb.y, 0.0f };
                                } else if (part.type == MobPrimType::QUAD_LEG) {
                                    part.radii = { pj.value("length", 0.5f), 0.0f, 0.0f };
                                }

                                if (pj.contains("r_top") && pj["r_top"].is_array()) {
                                    part.r_top = parse_vec2(pj["r_top"]);
                                } else if (part.type == MobPrimType::QUAD_LEG) {
                                    part.r_top = { pj.value("r_top", 0.075f), pj.value("r_bot", 0.055f) };
                                }

                                if (part.type == MobPrimType::QUAD_LEG) {
                                    part.extra = pj.value("hoof_h", 0.05f);
                                } else {
                                    part.extra = pj.value("radius", 0.05f);
                                }

                                part.rings = std::max(2, pj.value("rings", 3));
                                part.segs = std::max(3, pj.value("segs", 6));
                                part.alpha = static_cast<unsigned char>(std::clamp(pj.value("alpha", 255), 0, 255));
                                if (pj.contains("uv") && pj["uv"].is_array() && pj["uv"].size() >= 4) {
                                    part.uv_min = { pj["uv"][0].get<float>(), pj["uv"][1].get<float>() };
                                    part.uv_max = { pj["uv"][2].get<float>(), pj["uv"][3].get<float>() };
                                }
                                part.emissive = pj.value("emissive", false);
                                part.no_hurt_tint = pj.value("no_hurt_tint", false);
                                part.p0_graze_y = pj.value("p0_graze_y", 1.0f);
                                part.p1_graze_y = pj.value("p1_graze_y", 1.0f);
                                part.tip_flicker_y = pj.value("tip_flicker_y", 0.0f);

                                if (pj.contains("color")) {
                                    part.resolved_color = resolve_part_color(def.palette, pj["color"], part.color_key, WHITE);
                                    if (part.resolved_color.a < 255 && !pj.contains("alpha")) {
                                        part.alpha = part.resolved_color.a;
                                    }
                                }
                                if (pj.contains("hoof_color")) {
                                    part.resolved_secondary_color = resolve_part_color(def.palette, pj["hoof_color"], part.secondary_color_key, BLACK);
                                } else if (pj.contains("secondary_color")) {
                                    part.resolved_secondary_color = resolve_part_color(def.palette, pj["secondary_color"], part.secondary_color_key, BLACK);
                                }
                                grp.parts.push_back(std::move(part));
                            }
                        }
                        def.groups.push_back(std::move(grp));
                    }
                }
            }

            if (!def.mesh_model_path.empty() && fs::exists(def.mesh_model_path)) {
                auto am = std::make_shared<ArticulatedModel>();
                if (ArticulatedMeshLoader::load_obj(def.mesh_model_path, *am)) {
                    def.mesh_model = std::move(am);
                }
            }

            int idx = static_cast<int>(g_defs.size());
            g_lookup[def.id] = idx;
            for (const auto& al : def.aliases) {
                g_lookup[al] = idx;
            }
            g_defs.push_back(std::move(def));
        } catch (const std::exception& e) {
            std::cerr << "[MobRegistry] Error loading " << path.string() << ": " << e.what() << std::endl;
        }
    }

    if (IsWindowReady()) {
        load_textures();
    }

    std::cout << "[MobRegistry] Loaded " << g_defs.size() << " mob definitions from " << mobs_dir << std::endl;
    return !g_defs.empty();
}

int find(const std::string& id_or_alias) {
    auto it = g_lookup.find(to_lower_ascii(id_or_alias));
    return (it != g_lookup.end()) ? it->second : -1;
}

const std::vector<MobDefinition>& all() {
    return g_defs;
}

std::vector<MobDefinition>& all_mutable() {
    return g_defs;
}

const MobDefinition& get(int index) {
    if (index >= 0 && index < static_cast<int>(g_defs.size())) {
        return g_defs[index];
    }
    return g_empty_def;
}

bool run_self_test() {
    if (!load_all("assets/data/mobs")) {
        std::cerr << "[VERIFY-MOBS] Failed to load assets/data/mobs\n";
        return false;
    }

    const char* required_ids[] = { "zombie", "slime", "deer", "sheep", "boar", "cow", "skeleton", "ciervo", "oveja", "jabali", "pig", "vaca", "esqueleto" };
    for (const char* req : required_ids) {
        if (find(req) < 0) {
            std::cerr << "[VERIFY-MOBS] Missing required mob/alias: " << req << "\n";
            return false;
        }
    }

    for (const auto& def : g_defs) {
        if (!def.mesh_model_path.empty() && (!def.mesh_model || def.mesh_model->parts.empty())) {
            std::cerr << "[VERIFY-MOBS] Failed to load articulated mesh '" << def.mesh_model_path << "' for mob '" << def.id << "'\n";
            return false;
        }
        if (def.groups.empty()) {
            std::cerr << "[VERIFY-MOBS] Mob '" << def.id << "' has 0 model groups\n";
            return false;
        }
        int total_parts = 0;
        for (const auto& grp : def.groups) {
            for (const auto& p : grp.parts) {
                total_parts++;
                if (p.segs < 3 || p.rings < 2) {
                    std::cerr << "[VERIFY-MOBS] Invalid segs/rings in mob '" << def.id << "'\n";
                    return false;
                }
                if (!p.color_key.empty() && def.palette.find(p.color_key) == def.palette.end()) {
                    std::cerr << "[VERIFY-MOBS] Missing palette key '" << p.color_key << "' in mob '" << def.id << "'\n";
                    return false;
                }
                if (!p.secondary_color_key.empty() && def.palette.find(p.secondary_color_key) == def.palette.end()) {
                    std::cerr << "[VERIFY-MOBS] Missing secondary palette key '" << p.secondary_color_key << "' in mob '" << def.id << "'\n";
                    return false;
                }
            }
        }
        if (total_parts == 0) {
            std::cerr << "[VERIFY-MOBS] Mob '" << def.id << "' has 0 parts\n";
            return false;
        }
    }

    std::cout << "[VERIFY-MOBS] Status: PASS | loaded=" << g_defs.size() << " mobs\n";
    return true;
}

} // namespace MobRegistry
