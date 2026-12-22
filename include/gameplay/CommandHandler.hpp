#pragma once
#include <string>
#include <vector>
#include <raylib.h>
#include "ui/Chat.hpp"
#include "ui/UI.hpp"

class MobSystem;
class CozySystem;

namespace CommandHandler {
    struct CompletionResult {
        std::string prefix;                  // texto previo al token que se autocompleta
        std::vector<std::string> candidates; // opciones coincidentes para ciclar con Tab
    };

    CompletionResult get_completions(const std::string& input);
    void process(Chat& chat, float& day_time, Camera3D& camera, bool& spectator_mode, bool& creative_mode, bool& is_flying, float& player_vel_y, UI& ui, bool& show_chunks, MobSystem* mobs = nullptr, CozySystem* cozy = nullptr);
}
