#include "ui/Chat.hpp"
#include "ui/KenneyUI.hpp"
#include "gameplay/CommandHandler.hpp"
#include <algorithm>

void Chat::tick(float dt) {
    for (auto& msg : history) {
        if (msg.time_visible > 0) {
            msg.time_visible -= dt;
        }
    }
}

void Chat::refresh_completions() {
    auto res = CommandHandler::get_completions(current_input);
    tab_prefix = std::move(res.prefix);
    tab_candidates = std::move(res.candidates);
    tab_index = -1;
    last_input = current_input;
}

void Chat::update() {
    if (!is_open) return;

    bool input_changed = (current_input != last_input);

    // Get char input
    int key = GetCharPressed();
    while (key > 0) {
        if ((key >= 32) && (key <= 125)) {
            current_input += (char)key;
            input_changed = true;
        }
        key = GetCharPressed();
    }

    if ((IsKeyPressed(KEY_BACKSPACE) || IsKeyPressedRepeat(KEY_BACKSPACE)) && !current_input.empty()) {
        current_input.pop_back();
        input_changed = true;
    }

    // Historial con flechas arriba/abajo
    if (IsKeyPressed(KEY_UP)) {
        if (!input_history.empty()) {
            if (history_index < (int)input_history.size() - 1) {
                history_index++;
                current_input = input_history[input_history.size() - 1 - history_index];
                input_changed = true;
            }
        }
    }
    if (IsKeyPressed(KEY_DOWN)) {
        if (history_index > 0) {
            history_index--;
            current_input = input_history[input_history.size() - 1 - history_index];
            input_changed = true;
        } else if (history_index == 0) {
            history_index = -1;
            current_input = "";
            input_changed = true;
        }
    }

    if (input_changed) {
        refresh_completions();
    }

    // Autocompletar con Tab / Shift+Tab
    if (IsKeyPressed(KEY_TAB)) {
        if (tab_candidates.empty()) {
            refresh_completions();
        }
        if (!tab_candidates.empty()) {
            bool shift = IsKeyDown(KEY_LEFT_SHIFT) || IsKeyDown(KEY_RIGHT_SHIFT);
            int cnt = (int)tab_candidates.size();
            if (tab_index < 0) {
                tab_index = shift ? (cnt - 1) : 0;
            } else {
                tab_index = (tab_index + (shift ? (cnt - 1) : 1)) % cnt;
            }
            current_input = tab_prefix + tab_candidates[tab_index];
            last_input = current_input;

            // Si hay una sola coincidencia y tiene sub-argumentos, abrirlos de inmediato
            if (cnt == 1) {
                auto sub = CommandHandler::get_completions(current_input + " ");
                if (!sub.candidates.empty()) {
                    current_input += ' ';
                    refresh_completions();
                }
            }
        }
    }

    if (IsKeyPressed(KEY_ENTER)) {
        if (!current_input.empty()) {
            // Guardar en historial
            input_history.push_back(current_input);
            history_index = -1;
            
            if (current_input[0] == '/') {
                pending_command = current_input;
            } else {
                add_message("<Player> " + current_input);
            }
            current_input = "";
        }
        tab_prefix.clear();
        tab_candidates.clear();
        tab_index = -1;
        last_input.clear();
        toggle(); // Close chat after sending
    }
}

void Chat::draw() {
    int screen_w = GetScreenWidth();
    int screen_h = GetScreenHeight();
    
    int chat_x = 10;
    int chat_y = screen_h - 40; // Just above hotbar
    int hist_y = chat_y - 42;

    if (is_open) {
        std::string prompt = "> " + current_input + "_";
        float input_w = std::clamp((float)KenneyUI::measure_text(prompt.c_str(), 18.0f, false) + 36.0f, 420.0f, (float)(screen_w - 20));
        KenneyUI::draw_pixel_input({ (float)chat_x, (float)(chat_y - 12), input_w, 32.0f }, true);
        KenneyUI::draw_text_shadow(prompt.c_str(), (float)(chat_x + 8), (float)(chat_y - 5), 18.0f, WHITE, false, 1);

        // Panel desplegable de sugerencias de autocompletado
        if (!tab_candidates.empty()) {
            const int total = (int)tab_candidates.size();
            const int max_vis = std::min(total, 8);
            const int row_h = 22;
            const int header_h = 20;
            int win_start = 0;
            if (total > max_vis && tab_index >= 0) {
                win_start = std::clamp(tab_index - max_vis / 2, 0, total - max_vis);
            }

            float pop_w = 240.0f;
            for (int i = win_start; i < win_start + max_vis; ++i) {
                float cw = (float)KenneyUI::measure_text(tab_candidates[i].c_str(), 16.0f, false) + 24.0f;
                if (cw > pop_w) pop_w = cw;
            }
            pop_w = std::min(pop_w, (float)(screen_w - 20));

            int pop_h = header_h + max_vis * row_h + 6;
            int pop_y = (chat_y - 16) - pop_h;

            DrawRectangle(chat_x, pop_y, (int)pop_w, pop_h, Color{ 14, 18, 28, 225 });
            DrawRectangleLines(chat_x, pop_y, (int)pop_w, pop_h, Color{ 82, 97, 102, 255 });

            std::string hdr = (total > max_vis)
                ? TextFormat("Tab: completar (%d/%d)", (tab_index >= 0 ? tab_index + 1 : 1), total)
                : "Tab: completar";
            KenneyUI::draw_text_shadow(hdr.c_str(), (float)(chat_x + 8), (float)(pop_y + 3), 13.0f, Color{ 161, 191, 193, 255 }, false, 1);

            for (int v = 0; v < max_vis; ++v) {
                int idx = win_start + v;
                int ry = pop_y + header_h + v * row_h;
                bool sel = (idx == tab_index);
                if (sel) {
                    DrawRectangle(chat_x + 2, ry, (int)pop_w - 4, row_h, Color{ 58, 69, 86, 240 });
                }
                Color tc = sel ? Color{ 250, 213, 96, 255 } : Color{ 220, 232, 240, 255 };
                KenneyUI::draw_text_shadow(tab_candidates[idx].c_str(), (float)(chat_x + 10), (float)(ry + 3), 16.0f, tc, false, 1);
            }

            hist_y = pop_y - 26;
        }
    }

    // Draw history
    for (int i = (int)history.size() - 1; i >= 0; --i) {
        if (is_open || history[i].time_visible > 0) {
            float alpha = is_open ? 1.0f : std::min(1.0f, history[i].time_visible);
            int tw = KenneyUI::measure_text(history[i].text.c_str(), 17.0f, false);
            DrawRectangle(chat_x, hist_y - 2, tw + 14, 22, Color{ 14, 18, 28, (unsigned char)(145.0f * alpha) });
            KenneyUI::draw_text_shadow(history[i].text.c_str(), (float)(chat_x + 6), (float)hist_y, 17.0f, Fade(WHITE, alpha), false, 1);
            hist_y -= 24;
            if (hist_y < 100) break; // Limit height
        }
    }
}

void Chat::toggle() {
    is_open = !is_open;
    if (is_open) {
        EnableCursor();
        // Clear queue to avoid capturing the key that opened the chat
        while (GetCharPressed() > 0) {} 
    } else {
        tab_prefix.clear();
        tab_candidates.clear();
        tab_index = -1;
        last_input.clear();
        DisableCursor();
    }
}

void Chat::add_message(const std::string& msg) {
    history.push_back({msg, 5.0f}); // visible for 5 seconds
}

void Chat::clear() {
    is_open = false;
    current_input.clear();
    history.clear();
    input_history.clear();
    history_index = -1;
    tab_prefix.clear();
    tab_candidates.clear();
    tab_index = -1;
    last_input.clear();
    pending_command.clear();
}

std::string Chat::get_pending_command() {
    std::string cmd = pending_command;
    pending_command = "";
    return cmd;
}
