#pragma once

class MenuManager;

namespace MenuOptions {
    void load_settings();
    void save_settings();
    void update(MenuManager& manager);
    void draw(MenuManager& manager);
}
