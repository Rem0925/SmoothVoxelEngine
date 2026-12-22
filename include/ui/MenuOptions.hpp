#pragma once

class MenuManager;

namespace MenuOptions {
    void load_settings();
    void save_settings();
    bool is_rebinding();
    void cancel_rebind();
    void update(MenuManager& manager);
    void draw(MenuManager& manager);
}
