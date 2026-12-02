#pragma once

class MenuManager;

namespace MenuMain {
    void load_panorama();
    void unload_panorama();
    void draw_panorama_background();
    void update(MenuManager& manager);
    void draw(MenuManager& manager);
}
