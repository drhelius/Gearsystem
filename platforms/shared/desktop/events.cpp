/*
 * Gearsystem - Sega Master System / Game Gear Emulator
 * Copyright (C) 2013  Ignacio Sanchez

 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * any later version.

 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU General Public License for more details.

 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see http://www.gnu.org/licenses/
 *
 */

#include <SDL3/SDL.h>
#include "gearsystem.h"
#include "config.h"
#include "gui.h"
#include "gui_actions.h"
#include "emu.h"
#include "application.h"
#include "gamepad.h"

#define EVENTS_IMPORT
#include "events.h"

static unsigned rewind_held = 0;
static bool input_updated = false;
static Uint16 input_last_state[GS_MAX_GAMEPADS] = { };
static u8 markiii_input_last_state = 0;

static bool events_check_hotkey(const SDL_Event* event, const config_Hotkey& hotkey, bool allow_repeat);
static bool events_match_hotkey_scancode(const SDL_Event* event, const config_Hotkey& hotkey);
static const bool* input_get_keyboard_state(void);
static Uint16 input_build_state(int controller);
static Uint16 input_filter_opposing_directions(int controller, Uint16 state);
static void input_apply_state(int controller, Uint16 before, Uint16 now);
static bool input_check_reset(int controller);
static void markiii_input_update(bool sync = false);
static u8 markiii_input_build_state(void);
static void markiii_input_apply_state(u8 before, u8 now);

void events_set_shortcut(int controller, int hotkey, bool pressed)
{
    if (hotkey == config_HotkeyIndex_Rewind)
    {
        unsigned source = 1u << (controller + 1);
        unsigned previous = rewind_held;
        rewind_held = pressed ? previous | source : previous & ~source;

        if (!previous && rewind_held)
            gui_action_rewind_pressed();
        else if (previous && !rewind_held)
            gui_action_rewind_released();
        return;
    }

    if (!pressed)
        return;

    for (int i = 0; i < GUI_HOTKEY_MAP_COUNT; i++)
    {
        if (gui_hotkey_map[i].config_index == hotkey)
        {
            gui_shortcut(gui_hotkey_map[i].shortcut);
            return;
        }
    }
}

void events_release_rewind(void)
{
    if (rewind_held)
    {
        rewind_held = 0;
        gui_action_rewind_released();
    }
}

void events_shortcuts(const SDL_Event* event)
{
    if (event->type == SDL_EVENT_KEY_UP)
    {
        if (events_match_hotkey_scancode(event, config_hotkeys[config_HotkeyIndex_Rewind]))
            events_set_shortcut(-1, config_HotkeyIndex_Rewind, false);
        return;
    }

    if (event->type != SDL_EVENT_KEY_DOWN)
        return;

    if (events_check_hotkey(event, config_hotkeys[config_HotkeyIndex_Rewind], false))
    {
        events_set_shortcut(-1, config_HotkeyIndex_Rewind, true);
        return;
    }

    // Check special case hotkeys first
    if (events_check_hotkey(event, config_hotkeys[config_HotkeyIndex_Quit], false))
    {
        application_trigger_quit();
        return;
    }

    // Check all hotkeys mapped to gui shortcuts
    for (int i = 0; i < GUI_HOTKEY_MAP_COUNT; i++)
    {
        if (events_check_hotkey(event, config_hotkeys[gui_hotkey_map[i].config_index], gui_hotkey_map[i].allow_repeat))
        {
            gui_shortcut(gui_hotkey_map[i].shortcut);
            return;
        }
    }

    // Fixed hotkeys for debug copy/paste/select operations
    int key = event->key.scancode;
    SDL_Keymod mods = event->key.mod;

    if (event->key.repeat == 0 && key == SDL_SCANCODE_A && (mods & CONFIG_PRIMARY_KMOD))
    {
        gui_shortcut(gui_ShortcutDebugSelectAll);
        return;
    }

    if (event->key.repeat == 0 && key == SDL_SCANCODE_C && (mods & CONFIG_PRIMARY_KMOD))
    {
        gui_shortcut(gui_ShortcutDebugCopy);
        return;
    }

    if (event->key.repeat == 0 && key == SDL_SCANCODE_V && (mods & CONFIG_PRIMARY_KMOD))
    {
        gui_shortcut(gui_ShortcutDebugPaste);
        return;
    }

    // ESC to exit fullscreen
    if (event->key.repeat == 0 && key == SDL_SCANCODE_ESCAPE)
    {
        if (config_emulator.fullscreen && !config_emulator.always_show_menu && !emu_is_video_recording())
        {
            config_emulator.fullscreen = false;
            application_trigger_fullscreen(false);
        }
    }
}

void events_handle_emu_event(const SDL_Event* event)
{
    if (gui_in_use)
        return;

    switch (event->type)
    {
        case SDL_EVENT_MOUSE_MOTION:
        {
            if (config_emulator.paddle_control && (event->motion.xrel != 0.0f))
            {
                int sen = config_emulator.paddle_sensitivity;
                if (sen < 1)
                    sen = 1;

                float relx = event->motion.xrel * ((float)sen / 6.0f);
                emu_set_paddle(relx);
            }

            if (config_emulator.sports_pad && ((event->motion.xrel != 0.0f) || (event->motion.yrel != 0.0f)))
            {
                int sen = config_emulator.sports_pad_sensitivity;
                if (sen < 1)
                    sen = 1;

                float sensitivity = (float)sen / 25.0f;
                emu_move_sports_pad(event->motion.xrel * sensitivity, event->motion.yrel * sensitivity);
            }

            break;
        }
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        {
            bool captured = config_emulator.capture_mouse && !config_emulator.light_phaser;

            if ((config_emulator.light_phaser || config_emulator.paddle_control || config_emulator.sports_pad) &&
                (captured || gui_main_window_hovered))
            {
                if (event->button.button == SDL_BUTTON_LEFT)
                    emu_key_pressed(Joypad_1, Key_1);
                else if (config_emulator.sports_pad && (event->button.button == SDL_BUTTON_RIGHT))
                    emu_key_pressed(Joypad_1, Key_2);
            }
            break;
        }
        case SDL_EVENT_MOUSE_BUTTON_UP:
        {
            if (config_emulator.light_phaser || config_emulator.paddle_control || config_emulator.sports_pad)
            {
                if (event->button.button == SDL_BUTTON_LEFT)
                    emu_key_released(Joypad_1, Key_1);
                else if (config_emulator.sports_pad && (event->button.button == SDL_BUTTON_RIGHT))
                    emu_key_released(Joypad_1, Key_2);
            }

            break;
        }
    }
}

void events_emu(void)
{
    if (input_updated)
        return;

    if (gui_in_use)
    {
        events_release_markiii_input();
        return;
    }

    input_updated = true;

    SDL_PumpEvents();

    const int max_controller = 2;
    bool reset_pressed = false;

    for (int controller = 0; controller < max_controller; controller++)
    {
        Uint16 now = input_filter_opposing_directions(controller, input_build_state(controller));
        Uint16 before = input_last_state[controller];

        if (now != before)
            input_apply_state(controller, before, now);

        input_last_state[controller] = now;

        reset_pressed |= input_check_reset(controller);
    }

    emu_set_reset(reset_pressed);

    markiii_input_update();
}

void events_sync_input(void)
{
    SDL_PumpEvents();

    static const Uint16 all_keys = Key_Left | Key_Right | Key_Up | Key_Down | Key_1 | Key_2 | Key_Start;
    bool reset_pressed = false;

    for (int controller = 0; controller < 2; controller++)
    {
        Uint16 now = input_filter_opposing_directions(controller, input_build_state(controller));
        input_apply_state(controller, all_keys, 0);
        input_apply_state(controller, 0, now);
        input_last_state[controller] = now;
        reset_pressed |= input_check_reset(controller);
    }

    emu_set_reset(reset_pressed);

    markiii_input_update(true);
}

void events_reset_input(void)
{
    input_updated = false;
}

void events_release_markiii_input(void)
{
    markiii_input_apply_state(markiii_input_last_state, 0);
    markiii_input_last_state = 0;
}

bool events_input_updated(void)
{
    return input_updated;
}

static const bool* input_get_keyboard_state(void)
{
    const bool* keyboard_state = SDL_GetKeyboardState(NULL);
    GearsystemCore* core = emu_get_core();

    if (!core || core->GetLinkCableProtocol() != LinkCableProtocolMarkIII)
        return keyboard_state;

    static bool filtered_state[SDL_SCANCODE_COUNT];
    memcpy(filtered_state, keyboard_state, sizeof(filtered_state));

    filtered_state[SDL_SCANCODE_1] = false;
    filtered_state[SDL_SCANCODE_2] = false;
    filtered_state[SDL_SCANCODE_SPACE] = false;
    filtered_state[SDL_SCANCODE_RETURN] = false;
    filtered_state[SDL_SCANCODE_KP_ENTER] = false;

    return filtered_state;
}

static Uint16 input_build_state(int controller)
{
    if (controller < 0 || controller >= 2)
        return 0;

    SDL_Keymod mods = SDL_GetModState();

    if (mods & (SDL_KMOD_CTRL | SDL_KMOD_SHIFT | SDL_KMOD_ALT | SDL_KMOD_GUI))
        return 0;

    const bool* keyboard_state = input_get_keyboard_state();
    Uint16 ret = 0;

    if (keyboard_state[config_input[controller].key_left])
        ret |= Key_Left;
    if (keyboard_state[config_input[controller].key_right])
        ret |= Key_Right;
    if (keyboard_state[config_input[controller].key_up])
        ret |= Key_Up;
    if (keyboard_state[config_input[controller].key_down])
        ret |= Key_Down;
    if (keyboard_state[config_input[controller].key_1])
        ret |= Key_1;
    if (keyboard_state[config_input[controller].key_2])
        ret |= Key_2;
    if (keyboard_state[config_input[controller].key_start])
        ret |= Key_Start;

    SDL_Gamepad* sdl_controller = gamepad_controller[controller];

    if (IsValidPointer(sdl_controller) && config_input[controller].gamepad)
    {
        if (gamepad_get_button(sdl_controller, config_input[controller].gamepad_1))
            ret |= Key_1;
        if (gamepad_get_button(sdl_controller, config_input[controller].gamepad_2))
            ret |= Key_2;
        if (gamepad_get_button(sdl_controller, config_input[controller].gamepad_start))
            ret |= Key_Start;

        // Use D-Pad
        if (config_input[controller].gamepad_directional == 0 ||
            config_input[controller].gamepad_directional == 2)
        {
            if (SDL_GetGamepadButton(sdl_controller, SDL_GAMEPAD_BUTTON_DPAD_LEFT))
                ret |= Key_Left;
            if (SDL_GetGamepadButton(sdl_controller, SDL_GAMEPAD_BUTTON_DPAD_RIGHT))
                ret |= Key_Right;
            if (SDL_GetGamepadButton(sdl_controller, SDL_GAMEPAD_BUTTON_DPAD_UP))
                ret |= Key_Up;
            if (SDL_GetGamepadButton(sdl_controller, SDL_GAMEPAD_BUTTON_DPAD_DOWN))
                ret |= Key_Down;
        }
        // Use analog sticks
        if (config_input[controller].gamepad_directional == 1 ||
            config_input[controller].gamepad_directional == 2)
        {
            const int STICK_DEAD_ZONE = 8000;
            const int rawx = SDL_GetGamepadAxis(sdl_controller, (SDL_GamepadAxis)config_input[controller].gamepad_x_axis);
            const int rawy = SDL_GetGamepadAxis(sdl_controller, (SDL_GamepadAxis)config_input[controller].gamepad_y_axis);

            const int x = config_input[controller].gamepad_invert_x_axis ? -rawx : rawx;
            const int y = config_input[controller].gamepad_invert_y_axis ? -rawy : rawy;

            if (x < -STICK_DEAD_ZONE)
                ret |= Key_Left;
            else if (x > STICK_DEAD_ZONE)
                ret |= Key_Right;

            if (y < -STICK_DEAD_ZONE)
                ret |= Key_Up;
            else if (y > STICK_DEAD_ZONE)
                ret |= Key_Down;
        }
    }

    return ret;
}

static Uint16 input_filter_opposing_directions(int controller, Uint16 state)
{
    if (config_input[controller].allow_up_down)
        return state;

    Uint16 previous = input_last_state[controller];

    if ((state & Key_Up) && (state & Key_Down))
    {
        if (previous & Key_Up)
            state = (Uint16)(state & ~Key_Down);
        else if (previous & Key_Down)
            state = (Uint16)(state & ~Key_Up);
        else
            state = (Uint16)(state & ~Key_Down);
    }

    if ((state & Key_Left) && (state & Key_Right))
    {
        if (previous & Key_Left)
            state = (Uint16)(state & ~Key_Right);
        else if (previous & Key_Right)
            state = (Uint16)(state & ~Key_Left);
        else
            state = (Uint16)(state & ~Key_Right);
    }

    return state;
}

static void input_apply_state(int controller, Uint16 before, Uint16 now)
{
    Uint16 pressed  = now & (Uint16)(~before);
    Uint16 released = before & (Uint16)(~now);

    if ((pressed | released) == 0)
        return;

    static const Uint16 keys[7] = {
        Key_Left, Key_Right, Key_Up, Key_Down,
        Key_1, Key_2, Key_Start
    };

    for (unsigned i = 0; i < 7; i++)
    {
        Uint16 key = keys[i];
        if (pressed & key)  emu_key_pressed((GS_Joypads)controller, (GS_Keys)key);
        if (released & key) emu_key_released((GS_Joypads)controller, (GS_Keys)key);
    }
}

static bool input_check_reset(int controller)
{
    const bool* keyboard_state = SDL_GetKeyboardState(NULL);
    if (config_input[controller].key_reset != SDL_SCANCODE_UNKNOWN && keyboard_state[config_input[controller].key_reset])
        return true;

    SDL_Gamepad* sdl_controller = gamepad_controller[controller];
    if (IsValidPointer(sdl_controller) && config_input[controller].gamepad &&
        gamepad_get_button(sdl_controller, config_input[controller].gamepad_reset))
        return true;

    return false;
}

static void markiii_input_update(bool sync)
{
    u8 state = markiii_input_build_state();

    if (sync)
        events_release_markiii_input();

    markiii_input_apply_state(markiii_input_last_state, state);
    markiii_input_last_state = state;
}

static u8 markiii_input_build_state(void)
{
    GearsystemCore* core = emu_get_core();

    if (!core || core->GetLinkCableProtocol() != LinkCableProtocolMarkIII)
        return 0;

    SDL_Keymod mods = SDL_GetModState();

    if (mods & (SDL_KMOD_CTRL | SDL_KMOD_SHIFT | SDL_KMOD_ALT | SDL_KMOD_GUI))
        return 0;

    const bool* keyboard_state = SDL_GetKeyboardState(NULL);
    u8 state = 0;

    if (keyboard_state[SDL_SCANCODE_1])
        state |= 0x01;
    if (keyboard_state[SDL_SCANCODE_2])
        state |= 0x02;
    if (keyboard_state[SDL_SCANCODE_SPACE])
        state |= 0x04;
    if (keyboard_state[SDL_SCANCODE_RETURN] || keyboard_state[SDL_SCANCODE_KP_ENTER])
        state |= 0x08;

    return state;
}

static void markiii_input_apply_state(u8 before, u8 now)
{
    u8 pressed = now & (u8)~before;
    u8 released = before & (u8)~now;

    if ((pressed | released) == 0)
        return;

    static const u8 masks[4] = { 0x01, 0x02, 0x04, 0x08 };
    static const GS_MarkIII_Key keys[4] =
    {
        MarkIIIKey1, MarkIIIKey2, MarkIIIKeySpace, MarkIIIKeyReturn
    };

    for (int i = 0; i < 4; i++)
    {
        if (pressed & masks[i])
            emu_markiii_key_pressed(keys[i]);
        if (released & masks[i])
            emu_markiii_key_released(keys[i]);
    }
}

static bool events_check_hotkey(const SDL_Event* event, const config_Hotkey& hotkey, bool allow_repeat)
{
    if (event->type != SDL_EVENT_KEY_DOWN)
        return false;

    if (!allow_repeat && event->key.repeat != 0)
        return false;

    if (event->key.scancode != hotkey.key)
        return false;

    SDL_Keymod mods = event->key.mod;
    SDL_Keymod expected = hotkey.mod;

    SDL_Keymod mods_normalized = (SDL_Keymod)0;
    if (mods & (SDL_KMOD_LCTRL | SDL_KMOD_RCTRL)) mods_normalized = (SDL_Keymod)(mods_normalized | SDL_KMOD_CTRL);
    if (mods & (SDL_KMOD_LSHIFT | SDL_KMOD_RSHIFT)) mods_normalized = (SDL_Keymod)(mods_normalized | SDL_KMOD_SHIFT);
    if (mods & (SDL_KMOD_LALT | SDL_KMOD_RALT)) mods_normalized = (SDL_Keymod)(mods_normalized | SDL_KMOD_ALT);
    if (mods & (SDL_KMOD_LGUI | SDL_KMOD_RGUI)) mods_normalized = (SDL_Keymod)(mods_normalized | SDL_KMOD_GUI);

    SDL_Keymod expected_normalized = (SDL_Keymod)0;
    if (expected & (SDL_KMOD_LCTRL | SDL_KMOD_RCTRL | SDL_KMOD_CTRL)) expected_normalized = (SDL_Keymod)(expected_normalized | SDL_KMOD_CTRL);
    if (expected & (SDL_KMOD_LSHIFT | SDL_KMOD_RSHIFT | SDL_KMOD_SHIFT)) expected_normalized = (SDL_Keymod)(expected_normalized | SDL_KMOD_SHIFT);
    if (expected & (SDL_KMOD_LALT | SDL_KMOD_RALT | SDL_KMOD_ALT)) expected_normalized = (SDL_Keymod)(expected_normalized | SDL_KMOD_ALT);
    if (expected & (SDL_KMOD_LGUI | SDL_KMOD_RGUI | SDL_KMOD_GUI)) expected_normalized = (SDL_Keymod)(expected_normalized | SDL_KMOD_GUI);

    return mods_normalized == expected_normalized;
}

static bool events_match_hotkey_scancode(const SDL_Event* event, const config_Hotkey& hotkey)
{
    if (event->type != SDL_EVENT_KEY_UP)
        return false;

    return event->key.scancode == hotkey.key;
}
