#include "ui/MenuManager.hpp"
#include "ui/MenuMain.hpp"
#include "ui/MenuWorlds.hpp"
#include "ui/MenuPause.hpp"
#include "ui/MenuOptions.hpp"
#include "ui/MenuResourcePacks.hpp"
#include <raylib.h>

void MenuManager::open_main() {
    in_world = false;
    root_menu = MENU_MAIN;
    state = MENU_MAIN;
    wants_play_world = false;
    wants_return_to_main_menu = false;
    wants_quit = false;
    EnableCursor();
}

void MenuManager::open_pause() {
    in_world = true;
    root_menu = MENU_PAUSED;
    state = MENU_PAUSED;
    wants_return_to_main_menu = false;
    wants_quit = false;
}

void MenuManager::close() {
    state = MENU_CLOSED;
    DisableCursor();
}

void MenuManager::go_back() {
    switch (state) {
        case MENU_WORLD_CREATE:
            state = MENU_WORLD_SELECT;
            break;
        case MENU_WORLD_SELECT:
            state = MENU_MAIN;
            break;
        case MENU_RESOURCE_PACKS:
            MenuResourcePacks::save_selection();
            state = MENU_OPTIONS;
            opened_packs_from_options = false;
            break;
        case MENU_OPTIONS:
            MenuOptions::save_settings();
            state = root_menu;
            break;
        case MENU_PAUSED:
            state = MENU_CLOSED;
            DisableCursor();
            break;
        case MENU_MAIN:
        default:
            break;
    }
}

void MenuManager::update() {
    switch (state) {
        case MENU_MAIN:           MenuMain::update(*this); break;
        case MENU_WORLD_SELECT:   MenuWorlds::update_select(*this); break;
        case MENU_WORLD_CREATE:   MenuWorlds::update_create(*this); break;
        case MENU_PAUSED:         MenuPause::update(*this); break;
        case MENU_OPTIONS:        MenuOptions::update(*this); break;
        case MENU_RESOURCE_PACKS: MenuResourcePacks::update(); break;
        default: break;
    }
}

void MenuManager::draw() {
    switch (state) {
        case MENU_MAIN:           MenuMain::draw(*this); break;
        case MENU_WORLD_SELECT:   MenuWorlds::draw_select(*this); break;
        case MENU_WORLD_CREATE:   MenuWorlds::draw_create(*this); break;
        case MENU_PAUSED:         MenuPause::draw(*this); break;
        case MENU_OPTIONS:        MenuOptions::draw(*this); break;
        case MENU_RESOURCE_PACKS: MenuResourcePacks::draw(*this); break;
        default: break;
    }
}
