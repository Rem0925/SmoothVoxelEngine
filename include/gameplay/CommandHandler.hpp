#pragma once
#include <string>
#include <raylib.h>
#include "ui/Chat.hpp"
#include "ui/UI.hpp"

class MobSystem;
class CozySystem;

namespace CommandHandler {
    void process(Chat& chat, float& day_time, Camera3D& camera, bool& spectator_mode, bool& creative_mode, bool& is_flying, float& player_vel_y, UI& ui, bool& show_chunks, MobSystem* mobs = nullptr, CozySystem* cozy = nullptr);
}
