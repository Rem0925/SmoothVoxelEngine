#pragma once
#include <raylib.h>
#include <string>
#include "core/Config.hpp"

enum MenuState {
    MENU_CLOSED,
    MENU_MAIN,
    MENU_WORLD_SELECT,
    MENU_WORLD_CREATE,
    MENU_PAUSED,
    MENU_OPTIONS,
    MENU_RESOURCE_PACKS
};

class MenuManager {
public:
    MenuState state = MENU_MAIN;
    MenuState root_menu = MENU_MAIN;
    bool opened_packs_from_options = false;
    bool in_world = false;

    bool wants_play_world = false;
    std::string selected_world_dir;
    int selected_world_seed = Config::DEFAULT_WORLD_SEED;
    bool selected_world_creative = false;
    bool wants_return_to_main_menu = false;
    bool wants_quit = false;

    void open_main();
    void open_pause();
    void close();
    void go_back();

    bool is_paused() const { return state != MENU_CLOSED; }

    void update();
    void draw();
};
