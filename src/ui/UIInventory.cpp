#include "ui/UI.hpp"
#include "data/MobRegistry.hpp"
#include <algorithm>
#include <cctype>

using namespace Config;

void UI::cancel_drag() {
    if (!is_dragging) return;
    
    if (dragging_tool) {
        if (drag_source_type == 1 && drag_source_idx >= 0 && drag_source_idx <= (int)tool_inventory.size()) {
            tool_inventory.insert(tool_inventory.begin() + std::min(drag_source_idx, (int)tool_inventory.size()), drag_tool);
        } else if (drag_source_type == 3 && drag_source_idx >= 0) {
            auto key = std::make_tuple((int)active_container_pos.x, (int)active_container_pos.y, (int)active_container_pos.z);
            auto& c = world_chests[key];
            if (drag_source_idx < (int)c.slots.size() && !c.slots[drag_source_idx].is_tool && c.slots[drag_source_idx].item.count == 0) {
                c.slots[drag_source_idx].is_tool = true;
                c.slots[drag_source_idx].tool = drag_tool;
                c.slots[drag_source_idx].item = { AIR, "", 0 };
            } else {
                tool_inventory.push_back(drag_tool);
            }
        } else if (drag_source_type == 7) {
            trash_slot.is_tool = true;
            trash_slot.tool = drag_tool;
            trash_slot.item = { AIR, "", 0 };
        } else {
            tool_inventory.push_back(drag_tool);
        }
    } else {
        if (drag_item.count > 0 && (drag_item.id != Config::AIR || !drag_item.name.empty())) {
            if (drag_source_type == 0 && drag_source_idx >= 1 && drag_source_idx < (int)slots.size() && slots[drag_source_idx].count == 0) {
                slots[drag_source_idx] = drag_item;
            } else if (drag_source_type == 2 && drag_source_idx >= 0 && drag_source_idx < (int)storage.size() && storage[drag_source_idx].count == 0) {
                storage[drag_source_idx] = drag_item;
            } else if (drag_source_type == 3 && drag_source_idx >= 0) {
                auto key = std::make_tuple((int)active_container_pos.x, (int)active_container_pos.y, (int)active_container_pos.z);
                auto& c = world_chests[key];
                if (drag_source_idx < (int)c.slots.size() && !c.slots[drag_source_idx].is_tool && c.slots[drag_source_idx].item.count == 0) {
                    c.slots[drag_source_idx].is_tool = false;
                    c.slots[drag_source_idx].item = drag_item;
                } else {
                    if (drag_item.id == 254) {
                        int iid = resolve_item_id(drag_item);
                        if (iid >= 0) add_item((uint8_t)iid, drag_item.count, drag_item.durability);
                    } else if (drag_item.id == 253) {
                        int mid = resolve_mob_spawn_id(drag_item);
                        if (mid >= 0) add_mob_spawn(mid, drag_item.count);
                    } else if (drag_item.id != Config::AIR) {
                        add_resource(drag_item.id, drag_item.count);
                    }
                }
            } else if (drag_source_type == 7) {
                trash_slot.is_tool = false;
                trash_slot.item = drag_item;
            } else if (drag_source_type == 8 && drag_source_idx >= 0 && drag_source_idx < (int)Config::ARMOR_SLOT_COUNT &&
                       !armor_slots[drag_source_idx].equipped && drag_item.id == 254) {
                int iid = resolve_item_id(drag_item);
                const Config::ArmorInfo* info = (iid >= 0) ? Config::get_armor_info_by_item((uint8_t)iid) : nullptr;
                if (info && (int)info->slot == drag_source_idx) {
                    int dur = (drag_item.durability > 0) ? std::min(drag_item.durability, info->durability) : info->durability;
                    armor_slots[drag_source_idx] = { true, info->slot, info->tier, dur, info->durability };
                } else if (iid >= 0) {
                    add_item((uint8_t)iid, drag_item.count, drag_item.durability);
                }
            } else {
                if (drag_item.id == 254) {
                    int iid = resolve_item_id(drag_item);
                    if (iid >= 0) add_item((uint8_t)iid, drag_item.count, drag_item.durability);
                } else if (drag_item.id == 253) {
                    int mid = resolve_mob_spawn_id(drag_item);
                    if (mid >= 0) add_mob_spawn(mid, drag_item.count);
                } else if (drag_item.id != Config::AIR) {
                    add_resource(drag_item.id, drag_item.count);
                }
            }
        }
    }
    is_dragging = false;
    dragging_tool = false;
    drag_source_type = -1;
    drag_source_idx = -1;
}

void UI::add_tool(Config::ToolType type, Config::ToolTier tier, int durability) {
    const ToolInfo* info = nullptr;
    for (auto& t : Config::TOOLS) {
        if (t.type == type && t.tier == tier) {
            info = &t;
            break;
        }
    }
    int max_dur = info ? info->durability : 100;
    int cur_dur = (durability > 0) ? std::min(durability, max_dur) : max_dur;

    ToolSlot ts = { type, tier, cur_dur, max_dur, false };
    tool_inventory.push_back(ts);

    if (selected_tool_idx < 0) {
        selected_tool_idx = 0;
    }
}

void UI::remove_active_tool() {
    if (tool_inventory.empty()) return;
    if (selected_tool_idx >= 0 && selected_tool_idx < (int)tool_inventory.size()) {
        tool_inventory.erase(tool_inventory.begin() + selected_tool_idx);
        if (selected_tool_idx >= (int)tool_inventory.size()) {
            selected_tool_idx = tool_inventory.empty() ? -1 : (int)tool_inventory.size() - 1;
        }
    }
}

ToolSlot* UI::get_active_tool() {
    if (tool_inventory.empty()) return nullptr;
    if (selected_tool_idx >= 0 && selected_tool_idx < (int)tool_inventory.size()) {
        return &tool_inventory[selected_tool_idx];
    }
    return nullptr;
}

void UI::cycle_tool(int direction) {
    if (tool_inventory.empty()) {
        selected_tool_idx = -1;
        return;
    }
    selected_tool_idx += direction;
    if (selected_tool_idx < -1) selected_tool_idx = (int)tool_inventory.size() - 1;
    if (selected_tool_idx >= (int)tool_inventory.size()) selected_tool_idx = -1;
}

void UI::cycle_block(int direction) {
    // Cycle ONLY within block slots 1..9 (never switch to slot 0)
    int cur = selected_slot;
    if (cur < 1) cur = 1;
    if (cur > 9) cur = 9;
    cur -= 1; // 0..8
    cur = (cur + direction + 9) % 9;
    selected_slot = cur + 1; // 1..9
}

void UI::add_resource(uint8_t block_type, int count) {
    if (block_type == AIR || count <= 0) return;
    std::string bname = Config::BLOCKS.count(block_type) ? Config::BLOCKS.at(block_type).name : "Bloque";
    
    for (int i = 1; i < 10; i++) {
        if (slots[i].id == block_type && slots[i].count < 64) {
            int space = 64 - slots[i].count;
            int add = std::min(space, count);
            slots[i].count += add;
            count -= add;
            if (count <= 0) return;
        }
    }
    for (size_t i = 0; i < storage.size(); i++) {
        if (storage[i].id == block_type && storage[i].count < 64) {
            int space = 64 - storage[i].count;
            int add = std::min(space, count);
            storage[i].count += add;
            count -= add;
            if (count <= 0) return;
        }
    }
    for (int i = 1; i < 10; i++) {
        if (slots[i].count == 0) {
            int add = std::min(64, count);
            slots[i] = { block_type, bname, add };
            count -= add;
            if (count <= 0) return;
        }
    }
    for (size_t i = 0; i < storage.size(); i++) {
        if (storage[i].count == 0) {
            int add = std::min(64, count);
            storage[i] = { block_type, bname, add };
            count -= add;
            if (count <= 0) return;
        }
    }
}

void UI::clear_armor_slots() {
    for (int i = 0; i < (int)Config::ARMOR_SLOT_COUNT; ++i) {
        armor_slots[i] = { false, static_cast<Config::ArmorSlotType>(i), Config::ARMOR_LEATHER, 0, 0 };
    }
}

int UI::get_total_armor_defense() const {
    int total = 0;
    for (const auto& a : armor_slots) {
        if (!a.equipped || a.durability_current <= 0) continue;
        if (const auto* info = Config::get_armor_info(a.slot, a.tier)) {
            total += info->defense;
        }
    }
    return std::min(20, total);
}

std::vector<std::string> UI::damage_equipped_armor(int raw_damage) {
    std::vector<std::string> broken;
    if (raw_damage <= 0) return broken;
    int wear = std::max(1, raw_damage / 4);
    for (int i = 0; i < (int)Config::ARMOR_SLOT_COUNT; ++i) {
        auto& a = armor_slots[i];
        if (!a.equipped) continue;
        a.durability_current -= wear;
        if (a.durability_current <= 0) {
            std::string name = "Armadura";
            if (const auto* info = Config::get_armor_info(a.slot, a.tier)) {
                if (Config::ITEMS.count(info->item_id)) name = Config::ITEMS.at(info->item_id).name;
            }
            broken.push_back(name);
            a = { false, static_cast<Config::ArmorSlotType>(i), Config::ARMOR_LEATHER, 0, 0 };
        }
    }
    return broken;
}

bool UI::equip_armor_from_slot(InventorySlot& src) {
    if (src.count <= 0 || src.id != 254) return false;
    int iid = resolve_item_id(src);
    if (iid < 0) return false;
    const Config::ArmorInfo* info = Config::get_armor_info_by_item((uint8_t)iid);
    if (!info) return false;

    int sidx = static_cast<int>(info->slot);
    if (sidx < 0 || sidx >= (int)Config::ARMOR_SLOT_COUNT) return false;

    int new_dur = (src.durability > 0) ? std::min(src.durability, info->durability) : info->durability;
    ArmorSlot prev = armor_slots[sidx];
    armor_slots[sidx] = { true, info->slot, info->tier, new_dur, info->durability };

    if (prev.equipped && prev.durability_current > 0) {
        if (const auto* prev_info = Config::get_armor_info(prev.slot, prev.tier)) {
            std::string prev_name = Config::ITEMS.count(prev_info->item_id) ? Config::ITEMS.at(prev_info->item_id).name : "Armadura";
            if (src.count == 1) {
                src = { 254, prev_name, 1, prev.durability_current };
            } else {
                src.count -= 1;
                add_item(prev_info->item_id, 1, prev.durability_current);
            }
            return true;
        }
    }

    src.count -= 1;
    if (src.count <= 0) {
        src = { AIR, "", 0, -1 };
    }
    return true;
}

bool UI::unequip_armor_slot(int slot_idx) {
    if (slot_idx < 0 || slot_idx >= (int)Config::ARMOR_SLOT_COUNT) return false;
    auto& a = armor_slots[slot_idx];
    if (!a.equipped) return false;
    const Config::ArmorInfo* info = Config::get_armor_info(a.slot, a.tier);
    if (!info || !Config::ITEMS.count(info->item_id)) {
        a = { false, static_cast<Config::ArmorSlotType>(slot_idx), Config::ARMOR_LEATHER, 0, 0 };
        return true;
    }

    std::string iname = Config::ITEMS.at(info->item_id).name;
    for (int i = 1; i < 10; ++i) {
        if (slots[i].count == 0) {
            slots[i] = { 254, iname, 1, a.durability_current > 0 ? a.durability_current : info->durability };
            a = { false, static_cast<Config::ArmorSlotType>(slot_idx), Config::ARMOR_LEATHER, 0, 0 };
            return true;
        }
    }
    for (size_t i = 0; i < storage.size(); ++i) {
        if (storage[i].count == 0) {
            storage[i] = { 254, iname, 1, a.durability_current > 0 ? a.durability_current : info->durability };
            a = { false, static_cast<Config::ArmorSlotType>(slot_idx), Config::ARMOR_LEATHER, 0, 0 };
            return true;
        }
    }
    return false;
}

void UI::add_item(uint8_t item_id, int count, int durability) {
    if (count <= 0 || !Config::ITEMS.count(item_id)) return;
    std::string iname = Config::ITEMS.at(item_id).name;

    if (const Config::ArmorInfo* ainfo = Config::get_armor_info_by_item(item_id)) {
        int dur = (durability > 0) ? std::min(durability, ainfo->durability) : ainfo->durability;
        for (int n = 0; n < count; ++n) {
            bool placed = false;
            for (int i = 1; i < 10 && !placed; ++i) {
                if (slots[i].count == 0) {
                    slots[i] = { 254, iname, 1, dur };
                    placed = true;
                }
            }
            for (size_t i = 0; i < storage.size() && !placed; ++i) {
                if (storage[i].count == 0) {
                    storage[i] = { 254, iname, 1, dur };
                    placed = true;
                }
            }
        }
        return;
    }

    for (int i = 1; i < 10; i++) {
        if (slots[i].id == 254 && slots[i].name == iname && slots[i].count < 64) {
            int space = 64 - slots[i].count;
            int add = std::min(space, count);
            slots[i].count += add;
            count -= add;
            if (count <= 0) return;
        }
    }
    for (size_t i = 0; i < storage.size(); i++) {
        if (storage[i].id == 254 && storage[i].name == iname && storage[i].count < 64) {
            int space = 64 - storage[i].count;
            int add = std::min(space, count);
            storage[i].count += add;
            count -= add;
            if (count <= 0) return;
        }
    }
    for (int i = 1; i < 10; i++) {
        if (slots[i].count == 0) {
            int add = std::min(64, count);
            slots[i] = { 254, iname, add, -1 };
            count -= add;
            if (count <= 0) return;
        }
    }
    for (size_t i = 0; i < storage.size(); i++) {
        if (storage[i].count == 0) {
            int add = std::min(64, count);
            storage[i] = { 254, iname, add, -1 };
            count -= add;
            if (count <= 0) return;
        }
    }
}

void UI::add_mob_spawn(int mob_def_idx, int count) {
    if (count <= 0) return;
    const auto& defs = MobRegistry::all();
    if (mob_def_idx < 0 || mob_def_idx >= (int)defs.size()) return;
    const auto& def = defs[mob_def_idx];
    std::string ename = "Generar " + (def.name.empty() ? def.id : def.name);

    for (int i = 1; i < 10; i++) {
        if (slots[i].id == 253 && slots[i].name == ename && slots[i].count < 64) {
            int add = std::min(64 - slots[i].count, count);
            slots[i].count += add;
            count -= add;
            if (count <= 0) return;
        }
    }
    for (size_t i = 0; i < storage.size(); i++) {
        if (storage[i].id == 253 && storage[i].name == ename && storage[i].count < 64) {
            int add = std::min(64 - storage[i].count, count);
            storage[i].count += add;
            count -= add;
            if (count <= 0) return;
        }
    }
    for (int i = 1; i < 10; i++) {
        if (slots[i].count == 0) {
            int add = std::min(64, count);
            slots[i] = { 253, ename, add };
            count -= add;
            if (count <= 0) return;
        }
    }
    for (size_t i = 0; i < storage.size(); i++) {
        if (storage[i].count == 0) {
            int add = std::min(64, count);
            storage[i] = { 253, ename, add };
            count -= add;
            if (count <= 0) return;
        }
    }
}

int UI::resolve_mob_spawn_id(const InventorySlot& s) const {
    if (s.id != 253 || s.name.empty()) return -1;
    const auto& defs = MobRegistry::all();
    for (int i = 0; i < (int)defs.size(); ++i) {
        std::string expected = "Generar " + (defs[i].name.empty() ? defs[i].id : defs[i].name);
        if (s.name == expected || s.name == defs[i].id || s.name == defs[i].name) {
            return i;
        }
    }
    return -1;
}

void UI::give_or_select_block(uint8_t block_id) {
    if (block_id == Config::AIR || !Config::BLOCKS.count(block_id)) return;
    for (int i = 1; i < 10; ++i) {
        if (slots[i].id == block_id && slots[i].count > 0) {
            selected_slot = i;
            return;
        }
    }
    int target_slot = (selected_slot >= 1 && selected_slot <= 9) ? selected_slot : 1;
    for (int i = 1; i < 10; ++i) {
        if (slots[i].count == 0) {
            target_slot = i;
            break;
        }
    }
    slots[target_slot] = { block_id, Config::BLOCKS.at(block_id).name, 1 };
    selected_slot = target_slot;
}

void UI::give_or_select_mob_egg(int mob_def_idx) {
    const auto& defs = MobRegistry::all();
    if (mob_def_idx < 0 || mob_def_idx >= (int)defs.size()) return;
    std::string ename = "Generar " + (defs[mob_def_idx].name.empty() ? defs[mob_def_idx].id : defs[mob_def_idx].name);
    for (int i = 1; i < 10; ++i) {
        if (slots[i].id == 253 && slots[i].name == ename && slots[i].count > 0) {
            selected_slot = i;
            return;
        }
    }
    int target_slot = (selected_slot >= 1 && selected_slot <= 9) ? selected_slot : 1;
    for (int i = 1; i < 10; ++i) {
        if (slots[i].count == 0) {
            target_slot = i;
            break;
        }
    }
    slots[target_slot] = { 253, ename, 1 };
    selected_slot = target_slot;
}

void UI::clear_all_items() {
    for (int i = 1; i < (int)slots.size(); ++i) {
        slots[i] = { Config::AIR, "", 0 };
    }
    for (auto& s : storage) {
        s = { Config::AIR, "", 0 };
    }
    tool_inventory.clear();
    clear_armor_slots();
    selected_tool_idx = -1;
    trash_slot = ChestSlot();
    cancel_drag();
}

int UI::resolve_item_id(const InventorySlot& s) const {
    if (s.id != 254) return -1;
    for (const auto& [iid, itype] : Config::ITEMS) {
        if (itype.name == s.name) return (int)iid;
    }
    return -1;
}

int UI::count_item(uint8_t item_id) const {
    if (!Config::ITEMS.count(item_id)) return 0;
    std::string iname = Config::ITEMS.at(item_id).name;
    int total = 0;
    for (int i = 1; i < 10; i++) {
        if (slots[i].id == 254 && slots[i].name == iname) total += slots[i].count;
    }
    for (const auto& s : storage) {
        if (s.id == 254 && s.name == iname) total += s.count;
    }
    return total;
}

bool UI::has_item(uint8_t item_id, int count) const {
    return count_item(item_id) >= count;
}

bool UI::remove_item(uint8_t item_id, int count) {
    if (!has_item(item_id, count)) return false;
    std::string iname = Config::ITEMS.at(item_id).name;
    int rem = count;
    for (int i = 1; i < 10 && rem > 0; i++) {
        if (slots[i].id == 254 && slots[i].name == iname) {
            int take = std::min(slots[i].count, rem);
            slots[i].count -= take;
            rem -= take;
            if (slots[i].count <= 0) slots[i] = { AIR, "", 0 };
        }
    }
    for (size_t i = 0; i < storage.size() && rem > 0; i++) {
        if (storage[i].id == 254 && storage[i].name == iname) {
            int take = std::min(storage[i].count, rem);
            storage[i].count -= take;
            rem -= take;
            if (storage[i].count <= 0) storage[i] = { AIR, "", 0 };
        }
    }
    return true;
}

int UI::count_block(uint8_t block_id) const {
    int total = 0;
    for (int i = 1; i < 10; i++) {
        if (slots[i].id == block_id) total += slots[i].count;
    }
    for (const auto& s : storage) {
        if (s.id == block_id) total += s.count;
    }
    return total;
}

bool UI::remove_block(uint8_t block_id, int count) {
    if (count_block(block_id) < count) return false;
    int rem = count;
    for (int i = 1; i < 10 && rem > 0; i++) {
        if (slots[i].id == block_id) {
            int take = std::min(slots[i].count, rem);
            slots[i].count -= take;
            rem -= take;
            if (slots[i].count <= 0) slots[i] = { AIR, "", 0 };
        }
    }
    for (size_t i = 0; i < storage.size() && rem > 0; i++) {
        if (storage[i].id == block_id) {
            int take = std::min(storage[i].count, rem);
            storage[i].count -= take;
            rem -= take;
            if (storage[i].count <= 0) storage[i] = { AIR, "", 0 };
        }
    }
    return true;
}

void UI::consume_held_item() {
    if (creative_mode) return;
    if (selected_slot > 0 && selected_slot < (int)slots.size()) {
        slots[selected_slot].count--;
        if (slots[selected_slot].count <= 0) {
            slots[selected_slot].id = AIR;
            slots[selected_slot].name = "";
        }
    }
}

int UI::get_slot_heal_amount(const InventorySlot& s) const {
    if (s.count <= 0) return 0;
    if (s.id != 254) {
        if (s.id == Config::RED_MUSHROOM || s.id == Config::BROWN_MUSHROOM) return 1;
        return 0;
    }
    int iid = resolve_item_id(s);
    if (iid == Config::ITEM_APPLE || s.name == "Manzana" || s.name == "Apple") return 4;
    if (iid == Config::ITEM_BREAD || s.name == "Pan") return 5;
    if (iid == Config::ITEM_RAW_MEAT || s.name == "Carne Cruda") return 2;
    if (iid == Config::ITEM_COOKED_MEAT || s.name == "Carne Asada") return 6;
    return 0;
}

int UI::get_tool_melee_damage(Config::ToolType type, Config::ToolTier tier) {
    if (type == TOOL_BOW || type == TOOL_HOE) return 1;
    if (type == TOOL_SWORD) {
        if (tier == TIER_WOOD) return 4;
        if (tier == TIER_STONE) return 5;
        if (tier == TIER_IRON || tier == TIER_SILVER) return 6;
        if (tier == TIER_DIAMOND) return 7;
        return 4;
    }
    if (type == TOOL_AXE || type == TOOL_HAMMER) {
        if (tier == TIER_DIAMOND) return 5;
        if (tier == TIER_IRON || tier == TIER_SILVER) return 4;
        return 3;
    }
    return (tier >= TIER_IRON && tier != TIER_GOLD) ? 3 : 2;
}

float UI::get_tool_attack_speed(Config::ToolType type, Config::ToolTier tier) {
    if (type == TOOL_BOW) return 1.60f;
    if (type == TOOL_SWORD) return 1.60f;
    if (type == TOOL_PICKAXE || type == TOOL_HOE) return 1.20f;
    if (type == TOOL_SHOVEL) return 1.00f;
    if (type == TOOL_AXE) {
        if (tier == TIER_WOOD || tier == TIER_STONE) return 0.85f;
        if (tier == TIER_GOLD || tier == TIER_DIAMOND) return 1.00f;
        return 0.90f;
    }
    if (type == TOOL_HAMMER) return 0.80f;
    return 1.00f;
}

float UI::get_tool_mining_speed(Config::ToolType type, Config::ToolTier tier) const {
    for (const auto& t : Config::TOOLS) {
        if (t.type == type && t.tier == tier) return t.mining_speed;
    }
    return 1.0f;
}

std::string UI::build_tool_tooltip(Config::ToolType type, Config::ToolTier tier, int cur_dur, int max_dur) const {
    std::string title;
    for (const auto& t : Config::TOOLS) {
        if (t.type == type && t.tier == tier) {
            title = t.name;
            break;
        }
    }
    if (title.empty()) {
        int ti = std::clamp((int)type, 0, (int)TOOL_COUNT - 1);
        int tr = std::clamp((int)tier, 0, (int)TIER_COUNT - 1);
        title = std::string(Config::TOOL_TYPE_NAMES[ti]) + " de " + Config::TIER_NAMES[tr];
    }

    int dmg = get_tool_melee_damage(type, tier);
    float atk_spd = get_tool_attack_speed(type, tier);
    float mine_spd = get_tool_mining_speed(type, tier);
    int pct = (max_dur > 0) ? (int)std::round(((float)cur_dur / (float)max_dur) * 100.0f) : 100;

    std::string out = title;
    if (type == TOOL_BOW) {
        int arrows = count_item(Config::ITEM_ARROW);
        out += "\nDaño a distancia: 2 - 9 (Crítico: 11)";
        out += TextFormat("\nMunición: %d flechas  |  Mantener Clic Der", arrows);
    } else {
        out += TextFormat("\nDaño: %d  |  Vel. Ataque: %.2f/s", dmg, atk_spd);
        if (type != TOOL_SWORD) {
            out += TextFormat("\nEficiencia de minado: x%.1f", mine_spd);
            if (type == TOOL_HAMMER) {
                out += "  |  Modos: Aplanar / Densidad";
            }
        }
    }
    out += TextFormat("\nDurabilidad: %d / %d (%d%%)", cur_dur, max_dur, pct);
    return out;
}

std::string UI::build_slot_tooltip(const InventorySlot& s) const {
    if (s.count <= 0) return "";
    std::string out = s.name + " (x" + std::to_string(s.count) + ")";
    if (s.id == 253) {
        int mid = resolve_mob_spawn_id(s);
        if (mid >= 0) {
            const auto& def = MobRegistry::get(mid);
            out += TextFormat("\n%s | %d HP", def.hostile ? "Hostil" : "Pasivo", def.health);
            out += "\nClic Izq en el mundo para invocar";
        }
        return out;
    }
    if (s.id == 254) {
        int iid = resolve_item_id(s);
        if (iid >= 0) {
            if (const Config::ArmorInfo* ainfo = Config::get_armor_info_by_item((uint8_t)iid)) {
                int cur_dur = (s.durability > 0) ? std::min(s.durability, ainfo->durability) : ainfo->durability;
                out = s.name;
                out += TextFormat("\nDefensa: +%d  |  Durabilidad: %d / %d", ainfo->defense, cur_dur, ainfo->durability);
                out += "\n[Clic Der. en mano / Shift+Clic: Equipar]";
                return out;
            }
        }
    }
    int heal = get_slot_heal_amount(s);
    if (heal > 0) {
        if (heal % 2 == 0) {
            out += TextFormat("\nRestaura: +%d Vida (%d corazones)", heal, heal / 2);
        } else {
            out += TextFormat("\nRestaura: +%d Vida (%.1f corazones)", heal, heal * 0.5f);
        }
        out += "\nMantén Clic Der 1.6s para comer";
    }
    if (s.id != 254 && Config::BLOCKS.count(s.id)) {
        const auto& b = Config::BLOCKS.at(s.id);
        if (b.light_emission > 0) {
            out += TextFormat("\nLuz emitida: %d", (int)b.light_emission);
        }
    }
    return out;
}

void UI::push_pickup_toast_block(uint8_t block_id, int count) {
    if (block_id == Config::AIR || count <= 0) return;
    std::string name = Config::BLOCKS.count(block_id) ? Config::BLOCKS.at(block_id).name : "Bloque";
    for (size_t i = 0; i < pickup_toasts.size(); ++i) {
        if (!pickup_toasts[i].is_tool && !pickup_toasts[i].is_item && pickup_toasts[i].id == block_id) {
            pickup_toasts[i].count += count;
            pickup_toasts[i].timer = 2.8f;
            pickup_toasts[i].pop_anim = 1.0f;
            PickupToast updated = pickup_toasts[i];
            pickup_toasts.erase(pickup_toasts.begin() + i);
            pickup_toasts.push_back(updated);
            return;
        }
    }
    PickupToast t;
    t.is_tool = false;
    t.is_item = false;
    t.id = block_id;
    t.label = name;
    t.count = count;
    t.timer = 2.8f;
    t.max_timer = 2.8f;
    t.pop_anim = 1.0f;
    pickup_toasts.push_back(t);
    if (pickup_toasts.size() > 5) pickup_toasts.erase(pickup_toasts.begin());
}

void UI::push_pickup_toast_item(uint8_t item_id, int count) {
    if (count <= 0) return;
    std::string name = Config::ITEMS.count(item_id) ? Config::ITEMS.at(item_id).name : "Objeto";
    for (size_t i = 0; i < pickup_toasts.size(); ++i) {
        if (!pickup_toasts[i].is_tool && pickup_toasts[i].is_item && pickup_toasts[i].id == item_id) {
            pickup_toasts[i].count += count;
            pickup_toasts[i].timer = 2.8f;
            pickup_toasts[i].pop_anim = 1.0f;
            PickupToast updated = pickup_toasts[i];
            pickup_toasts.erase(pickup_toasts.begin() + i);
            pickup_toasts.push_back(updated);
            return;
        }
    }
    PickupToast t;
    t.is_tool = false;
    t.is_item = true;
    t.id = item_id;
    t.label = name;
    t.count = count;
    t.timer = 2.8f;
    t.max_timer = 2.8f;
    t.pop_anim = 1.0f;
    pickup_toasts.push_back(t);
    if (pickup_toasts.size() > 5) pickup_toasts.erase(pickup_toasts.begin());
}

void UI::push_pickup_toast_tool(Config::ToolType type, Config::ToolTier tier) {
    std::string name;
    for (const auto& tool : Config::TOOLS) {
        if (tool.type == type && tool.tier == tier) {
            name = tool.name;
            break;
        }
    }
    if (name.empty()) {
        int ti = std::clamp((int)type, 0, (int)TOOL_COUNT - 1);
        int tr = std::clamp((int)tier, 0, (int)TIER_COUNT - 1);
        name = std::string(Config::TOOL_TYPE_NAMES[ti]) + " de " + Config::TIER_NAMES[tr];
    }
    PickupToast t;
    t.is_tool = true;
    t.is_item = false;
    t.tool_type = type;
    t.tool_tier = tier;
    t.label = name;
    t.count = 1;
    t.timer = 2.8f;
    t.max_timer = 2.8f;
    t.pop_anim = 1.0f;
    pickup_toasts.push_back(t);
    if (pickup_toasts.size() > 5) pickup_toasts.erase(pickup_toasts.begin());
}
