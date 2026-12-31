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

#define EMU_IMPORT
#include "emu.h"

#include <thread>
#include <atomic>
#include <string.h>
#include <math.h>
#include "gearsystem.h"
#include "GameGearIOPorts.h"
#include "sound_queue.h"
#include "config.h"
#include "rewind.h"
#include "runahead.h"
#include "video_recorder.h"
#include "ogl_renderer.h"
#include "events.h"
#include "gui_debug_trace_logger.h"
#include "mcp/mcp_manager.h"
#include "link_cable/link_cable_manager.h"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#if defined(_WIN32)
#define STBIW_WINDOWS_UTF8
#endif
#include "stb_image_write.h"

static GearsystemCore* gearsystem;
static s16* audio_buffer;
static bool host_audio_enabled;
static McpManager* mcp_manager;
static LinkCableManager* link_cable_manager;
static bool link_cable_transport_active;
static bool link_cable_connected;
static bool link_cable_hardware_suspended;
static GS_LinkCable_Protocol link_cable_protocol;
static Uint64 rewind_last_counter = 0;
static double rewind_pop_accumulator = 0.0;
static bool video_recording_output = false;

enum Loading_State
{
    Loading_State_None = 0,
    Loading_State_Loading,
    Loading_State_Finished
};

static bool debug_start_override = false;
static bool debug_start_override_paused = false;

static std::atomic<int> loading_state(Loading_State_None);
static std::thread loading_thread;
static bool loading_thread_active;
static bool loading_result;
static char loading_file_path[4096];
static bool loading_softpatching;
static Cartridge::ForceConfiguration loading_config;
static int emu_debug_halt_step_frames_pending;
static const int kDebugHaltStepMaxFrames = 4;

u16* debug_background_buffer;
u16* debug_tile_buffer;
u16* debug_sprite_buffers[64];
static bool debug_sprite_opaque[64][16 * 16];

static void save_ram(void);
static void load_ram(void);
static void reset_mcp_audio(void);
static void reset_buffers(void);
static void set_debug_start_state(void);
static const char* get_mapper(Cartridge::CartridgeTypes type);
static const char* get_zone(Cartridge::CartridgeZones zone);
static const char* get_configurated_dir(int option, const char* path); 
static void init_debug(void);
static void destroy_debug(void);
static void update_debug(void);
static void update_debug_background(void);
static void update_debug_tiles(void);
static void update_debug_sprites(void);
static void update_debug_background_buffer_smsgg(void);
static void update_debug_tile_buffer_smsgg(void);
static void update_debug_sprite_buffers_smsgg(void);
static void update_debug_background_buffer_sg1000(void);
static void update_debug_tile_buffer_sg1000(void);
static void update_debug_sprite_buffers_sg1000(void);
static void draw_sprite_checkerboard(const u8* source, u8* destination, int width, int height, int cell_size);
static void debug_step_instruction(void);
static void get_video_recording_size(const GS_RuntimeInfo& runtime, int* width, int* height);
static void reset_rewind_timing(void);
static int get_rewind_pop_budget(void);
static void link_cable_publish_callback(u64 cycle, const GS_LinkCable_WireState* state, void* user_data);
static bool link_cable_sample_callback(u64 cycle, GS_LinkCable_WireState* state, void* user_data);
static bool link_cable_poll_callback(u64 through_cycle, GS_LinkCable_WireEvent* event, void* user_data);
static void link_cable_fence_callback(u64 cycle, void* user_data);
static void link_cable_sync_callback(u64 cycle, u32 lead_cycles, void* user_data);
static void link_cable_suspend_hardware(void);
static void link_cable_resume_hardware(void);

bool emu_init(bool host_audio)
{
    emu_frame_buffer = new u8[SYSTEM_TEXTURE_WIDTH * SYSTEM_TEXTURE_HEIGHT * 4];
    audio_buffer = new s16[GS_AUDIO_BUFFER_SIZE];

    init_debug();
    reset_buffers();

    gearsystem = new GearsystemCore();
    gearsystem->Init();

    link_cable_manager = new LinkCableManager();
    link_cable_manager->SetNormalBarrierStallUs((u32)config_emulator.link_cable_stall_us);
    link_cable_transport_active = false;
    link_cable_connected = false;
    link_cable_hardware_suspended = false;
    link_cable_protocol = LinkCableProtocolNone;
    gearsystem->SetLinkCableCallbacks(link_cable_publish_callback, link_cable_sample_callback,
        link_cable_poll_callback, link_cable_fence_callback, link_cable_sync_callback, link_cable_manager);

    host_audio_enabled = host_audio;
    if (host_audio_enabled)
        sound_queue_init();

    for (int i = 0; i < 5; i++)
        InitPointer(emu_savestates_screenshots[i].data);

    emu_audio_sync = true;
    emu_audio_rate_control = false;
    emu_audio_ratio = 1.0f;
    emu_debug_disable_breakpoints = false;
    emu_debug_irq_breakpoints = false;
    emu_debug_command = Debug_Command_None;
    emu_debug_halt_step_frames_pending = 0;
    emu_debug_pc_changed = false;
    emu_debug_step_frames_pending = 0;
    emu_frame_counter = 0;
    emu_video_frame_counter = 0;
    emu_debug_tile_palette = 0;
    emu_debug_tile_color_mode = true;
    emu_debug_sprite_patterns_16 = true;

    mcp_manager = new McpManager();
    mcp_manager->Init(gearsystem);

    rewind_init();
    runahead_init();

    return true;
}

void emu_destroy(void)
{
    if (loading_thread_active)
    {
        loading_thread.join();
        loading_thread_active = false;
    }
    loading_state.store(Loading_State_None);

    emu_stop_video_recording();
    save_ram();
    rewind_destroy();
    runahead_destroy();
    emu_link_cable_stop();
    SafeDelete(link_cable_manager);
    SafeDelete(mcp_manager);
    SafeDeleteArray(audio_buffer);
    sound_queue_destroy();
    SafeDelete(gearsystem);
    SafeDeleteArray(emu_frame_buffer);
    destroy_debug();

    for (int i = 0; i < 5; i++)
        SafeDeleteArray(emu_savestates_screenshots[i].data);
}

static void load_media_thread_func(void)
{
    loading_result = gearsystem->LoadROM(loading_file_path, &loading_config, loading_softpatching);
    loading_state.store(Loading_State_Finished);
}

void emu_load_media_async(const char* file_path, Cartridge::ForceConfiguration config)
{
    if (loading_state.load() != Loading_State_None)
        return;

    link_cable_suspend_hardware();
    gui_debug_trace_logger_reset("media_change");

    emu_debug_command = Debug_Command_None;
    reset_buffers();

    save_ram();

    strncpy(loading_file_path, file_path, sizeof(loading_file_path) - 1);
    loading_file_path[sizeof(loading_file_path) - 1] = '\0';
    loading_result = false;
    loading_softpatching = config_emulator.softpatching;
    loading_config = config;
    loading_state.store(Loading_State_Loading);
    if (loading_thread_active)
        loading_thread.join();
    loading_thread = std::thread(load_media_thread_func);
    loading_thread_active = true;
}

bool emu_is_media_loading(void)
{
    return loading_state.load() == Loading_State_Loading;
}

bool emu_finish_media_loading(void)
{
    if (loading_state.load() != Loading_State_Finished)
        return false;

    if (loading_thread_active)
    {
        loading_thread.join();
        loading_thread_active = false;
    }

    loading_state.store(Loading_State_None);
    link_cable_resume_hardware();

    if (!loading_result)
        return false;

    emu_audio_reset();
    load_ram();

    if (config_debug.debug && (config_debug.dis_look_ahead_count > 0))
        gearsystem->GetProcessor()->DisassembleAhead(config_debug.dis_look_ahead_count);

    update_savestates_data();
    rewind_reset();
    set_debug_start_state();

    return true;
}

void emu_reset_rewind_timing(void)
{
    reset_rewind_timing();
}

void emu_update(void)
{
    emu_link_cable_pump();

    if (loading_state.load() != Loading_State_None)
        return;

    emu_mcp_pump_commands();

    if (loading_state.load() != Loading_State_None)
        return;

    if (emu_is_empty())
        return;

    int sampleCount = 0;
    bool frame_executed = false;
    bool frame_completed = false;

    if (!emu_link_cable_is_active() && rewind_is_active())
    {
        int to_pop = get_rewind_pop_budget();

        for (int i = 0; i < to_pop; i++)
        {
            if (!rewind_pop())
                break;
            emu_video_frame_counter++;
        }

        int silence_count = GS_AUDIO_QUEUE_SIZE;
        memset(audio_buffer, 0, silence_count * sizeof(s16));
        sound_queue_write(audio_buffer, silence_count, false);
        return;
    }

    reset_rewind_timing();

    if (config_debug.debug)
    {
        bool breakpoint_hit = false;
        GearsystemCore::GS_Debug_Run debug_run;
        debug_run.step_debugger = (emu_debug_command == Debug_Command_Step);
        debug_run.stop_on_breakpoint = !emu_debug_disable_breakpoints && (emu_debug_halt_step_frames_pending == 0);
        debug_run.stop_on_run_to_breakpoint = true;
        debug_run.stop_on_irq = emu_debug_irq_breakpoints && (emu_debug_halt_step_frames_pending == 0);

        bool executed = (emu_debug_command != Debug_Command_None) && !gearsystem->IsPaused();

        if (executed)
        {
            Debug_Command debug_command = emu_debug_command;

            if (debug_command == Debug_Command_Step)
                gearsystem->GetProcessor()->ClearRunToBreakpoint();

            rewind_commit_seek();
            breakpoint_hit = gearsystem->RunToVBlank(emu_frame_buffer, audio_buffer, &sampleCount, &debug_run);
            frame_executed = true;

            if (!breakpoint_hit && (debug_command == Debug_Command_StepFrame || debug_command == Debug_Command_Continue))
                frame_completed = true;
        }

        if (executed && (breakpoint_hit || emu_debug_command == Debug_Command_StepFrame || emu_debug_command == Debug_Command_Step))
        {
            emu_debug_pc_changed = true;

            if (config_debug.dis_look_ahead_count > 0)
                gearsystem->GetProcessor()->DisassembleAhead(config_debug.dis_look_ahead_count);
        }

        if (executed && emu_debug_halt_step_frames_pending > 0)
        {
            if (breakpoint_hit)
                emu_debug_halt_step_frames_pending = 0;
            else if (emu_debug_command == Debug_Command_Continue)
            {
                emu_debug_halt_step_frames_pending--;

                if (emu_debug_halt_step_frames_pending == 0)
                {
                    emu_debug_command = Debug_Command_None;
                    emu_debug_pc_changed = true;

                    if (config_debug.dis_look_ahead_count > 0)
                        gearsystem->GetProcessor()->DisassembleAhead(config_debug.dis_look_ahead_count);
                }
            }
        }

        if (breakpoint_hit)
        {
            emu_debug_command = Debug_Command_None;
            emu_debug_step_frames_pending = 0;
        }

        if (executed && emu_debug_command == Debug_Command_StepFrame && emu_debug_step_frames_pending > 0)
        {
            emu_debug_step_frames_pending--;
            if (emu_debug_step_frames_pending > 0)
                emu_debug_command = Debug_Command_StepFrame;
            else
                emu_debug_command = Debug_Command_None;
        }
        else if (executed && emu_debug_command != Debug_Command_Continue)
            emu_debug_command = Debug_Command_None;

        if (executed && emu_debug_command == Debug_Command_None)
            gearsystem->GetProcessor()->ClearRunToBreakpoint();

        update_debug();
    }
    else
    {
        if (!gearsystem->IsPaused())
        {
            rewind_commit_seek();

            int runahead = emu_link_cable_is_active() ? 0 : runahead_get_frames();
            if (runahead > 0)
                runahead_run(runahead, emu_frame_buffer, audio_buffer, &sampleCount);
            else
                gearsystem->RunToVBlank(emu_frame_buffer, audio_buffer, &sampleCount);

            frame_executed = true;
            frame_completed = true;
        }
    }

    if (frame_executed)
    {
        if (frame_completed)
        {
            emu_frame_counter++;
            emu_video_frame_counter++;
        }
        if (!emu_link_cable_is_active())
            rewind_push();

        if (emu_mcp_is_running())
            mcp_manager->GetAudio().Push(audio_buffer, sampleCount, emu_frame_counter, frame_completed);

        if (video_recorder_is_recording())
        {
            video_recorder_add_audio(audio_buffer, sampleCount);
            if (frame_completed)
            {
                if (video_recording_output)
                    emu_video_recording_frame_pending = true;
                else
                {
                    GS_RuntimeInfo runtime;
                    emu_get_runtime(runtime);
                    video_recorder_add_video(emu_frame_buffer, runtime.screen_width, runtime.screen_height, 4);
                }
            }
        }
    }

    if ((sampleCount > 0) && !gearsystem->IsPaused())
    {
        bool sync_audio = emu_audio_sync &&
            (!emu_link_cable_is_active() ||
                !emu_link_cable_is_cable_connected() ||
                emu_link_cable_is_pacing_peer());
        sound_queue_write(audio_buffer, sampleCount, sync_audio, emu_audio_rate_control, emu_audio_ratio, !emu_audio_sync);
    }
    else if (gearsystem->IsPaused())
    {
        int silence_count = GS_AUDIO_QUEUE_SIZE;
        memset(audio_buffer, 0, silence_count * sizeof(s16));
        sound_queue_write(audio_buffer, silence_count, false);
    }
}

static void reset_rewind_timing(void)
{
    rewind_last_counter = 0;
    rewind_pop_accumulator = 0.0;
}

static int get_rewind_pop_budget(void)
{
    Uint64 now = SDL_GetPerformanceCounter();

    if (rewind_last_counter == 0)
    {
        rewind_last_counter = now;
        return 0;
    }

    double elapsed = (double)(now - rewind_last_counter) / (double)SDL_GetPerformanceFrequency();
    rewind_last_counter = now;

    if (elapsed < 0.0)
        elapsed = 0.0;
    else if (elapsed > 0.25)
        elapsed = 0.25;

    int frames_per_snapshot = rewind_get_frames_per_snapshot();
    if (frames_per_snapshot < 1)
        frames_per_snapshot = 1;

    double snapshots_per_second = (60.0 * (double)config_rewind.speed) / (double)frames_per_snapshot;
    rewind_pop_accumulator += elapsed * snapshots_per_second;

    int to_pop = (int)rewind_pop_accumulator;
    if (to_pop > 0)
        rewind_pop_accumulator -= (double)to_pop;

    return to_pop;
}

void emu_key_pressed(GS_Joypads pad, GS_Keys key)
{
    gearsystem->KeyPressed(pad, key);
}

void emu_key_released(GS_Joypads pad, GS_Keys key)
{
    gearsystem->KeyReleased(pad, key);
}

void emu_set_reset(bool pressed)
{
    gearsystem->SetReset(pressed);
}

void emu_set_phaser(int x, int y)
{
    gearsystem->SetPhaser(x, y);
}

void emu_set_phaser_offset(int x, int y)
{
    gearsystem->SetPhaserOffset(x, y);
}

void emu_enable_phaser(bool enable)
{
    gearsystem->EnablePhaser(enable);
}

void emu_enable_phaser_crosshair(bool enable, int shape, int color)
{
    gearsystem->EnablePhaserCrosshair(enable, (Video::LightPhaserCrosshairShape)shape, (Video::LightPhaserCrosshairColor)color);
}

void emu_set_paddle(float x)
{
    gearsystem->SetPaddle(x);
}

void emu_enable_paddle(bool enable)
{
    gearsystem->EnablePaddle(enable);
}

void emu_move_sports_pad(float x, float y)
{
    gearsystem->MoveSportsPad(Joypad_1, x, y);
}

void emu_enable_sports_pad(bool enable)
{
    gearsystem->EnableSportsPad(Joypad_1, enable);
}

void emu_pause(void)
{
    gearsystem->Pause(true);
}

void emu_resume(void)
{
    gearsystem->Pause(false);
}

bool emu_is_paused(void)
{
    return gearsystem->IsPaused();
}

bool emu_is_debug_idle(void)
{
    return config_debug.debug && (emu_debug_command == Debug_Command_None);
}

bool emu_is_empty(void)
{
    if (loading_state.load() != Loading_State_None)
        return true;
    return !gearsystem->GetCartridge()->IsReady();
}

void emu_save_persistent_data(void)
{
    save_ram();
}

void emu_reset(Cartridge::ForceConfiguration config, bool save_persistent_data)
{
    if (loading_state.load() != Loading_State_None)
        return;

    gui_debug_trace_logger_reset("reset");
    set_debug_start_state();
    emu_debug_halt_step_frames_pending = 0;
    emu_debug_step_frames_pending = 0;
    emu_debug_pc_changed = true;
    emu_frame_counter = 0;
    reset_buffers();
    reset_rewind_timing();
    emu_audio_reset();
    if (save_persistent_data)
        emu_save_persistent_data();
    link_cable_suspend_hardware();
    gearsystem->ResetROM(&config);
    load_ram();
    link_cable_resume_hardware();
    rewind_reset();
}

void emu_audio_mute(bool mute)
{
    gearsystem->GetAudio()->Mute(mute);
}

void emu_audio_set_master_volume(float volume)
{
    gearsystem->GetAudio()->SetMasterVolume(volume);
}

void emu_audio_reset(void)
{
    if (sound_queue_is_open())
        sound_queue_flush();
    else
        emu_audio_restart();
}

void emu_audio_restart(void)
{
    if (!host_audio_enabled)
        return;

    sound_queue_stop();
    sound_queue_start(GS_AUDIO_SAMPLE_RATE, 2, GS_AUDIO_QUEUE_SIZE, config_audio.buffer_count);
}

void emu_audio_psg_volume(float volume)
{
    gearsystem->GetAudio()->SetPSGVolume(volume);
}

void emu_audio_fm_volume(float volume)
{
    gearsystem->GetAudio()->SetFMVolume(volume);
}

bool emu_is_audio_open(void)
{
    return sound_queue_is_open();
}

void emu_save_ram(const char* file_path)
{
    if (!emu_is_empty())
        gearsystem->SaveRam(file_path, true);
}

void emu_load_ram(const char* file_path, Cartridge::ForceConfiguration config)
{
    if (!emu_is_empty())
    {
        reset_mcp_audio();

        emu_link_cable_stop();
        gui_debug_trace_logger_reset("media_change");
        save_ram();
        gearsystem->ResetROM(&config);
        gearsystem->LoadRam(file_path, true);
        rewind_reset();
    }
}

bool emu_save_state_slot(int index)
{
    if (emu_is_empty())
        return false;

    const char* dir = get_configurated_dir(config_emulator.savestates_dir_option, config_emulator.savestates_path.c_str());
    bool saved = gearsystem->SaveState(dir, index, true);
    if (index > 0)
        update_savestates_data();
    return saved;
}

bool emu_load_state_slot(int index)
{
    if (emu_is_empty())
        return false;

    const char* dir = get_configurated_dir(config_emulator.savestates_dir_option, config_emulator.savestates_path.c_str());
    GS_SaveState_Header header = {};
    if (index == 0 && !gearsystem->GetSaveStateHeader(index, dir, &header))
        return false;

    emu_link_cable_stop();
    if (!gearsystem->LoadState(dir, index))
        return false;

    if (index == 0 && emu_is_paused() && header.screenshot_size > 0)
    {
        GS_RuntimeInfo runtime;
        gearsystem->GetRuntimeInfo(runtime);
        if (header.screenshot_width == runtime.screen_width && header.screenshot_height == runtime.screen_height &&
            header.screenshot_size == (u32)(runtime.screen_width * runtime.screen_height * 4))
        {
            GS_SaveState_Screenshot screenshot = {};
            screenshot.data = emu_frame_buffer;
            screenshot.size = header.screenshot_size;
            gearsystem->GetSaveStateScreenshot(index, dir, &screenshot);
        }
    }

    emu_debug_state_restored();
    events_sync_input();
    rewind_reset();
    return true;
}

bool emu_save_state_file(const char* file_path)
{
    if (emu_is_empty())
        return false;

    return gearsystem->SaveState(file_path, -1, true);
}

bool emu_load_state_file(const char* file_path)
{
    if (emu_is_empty())
        return false;

    emu_link_cable_stop();

    if (!gearsystem->LoadState(file_path))
        return false;

    emu_debug_state_restored();
    events_sync_input();
    rewind_reset();
    return true;
}

void update_savestates_data(void)
{
    emu_savestates_generation++;

    for (int i = 0; i < 5; i++)
    {
        emu_savestates[i].rom_name[0] = 0;
        SafeDeleteArray(emu_savestates_screenshots[i].data);
        emu_savestates_screenshots[i].width = 0;
        emu_savestates_screenshots[i].height = 0;
        emu_savestates_screenshots[i].size = 0;
    }

    if (emu_is_empty())
        return;

    for (int i = 0; i < 5; i++)
    {
        const char* dir = get_configurated_dir(config_emulator.savestates_dir_option, config_emulator.savestates_path.c_str());

        if (!gearsystem->GetSaveStateHeader(i + 1, dir, &emu_savestates[i]))
            continue;

        if (emu_savestates[i].screenshot_size > 0)
        {
            emu_savestates_screenshots[i].data = new u8[emu_savestates[i].screenshot_size];
            emu_savestates_screenshots[i].size = emu_savestates[i].screenshot_size;
            bool loaded = gearsystem->GetSaveStateScreenshot(i + 1, dir, &emu_savestates_screenshots[i]);
            size_t expected_size = (size_t)emu_savestates_screenshots[i].width * emu_savestates_screenshots[i].height * 4;

            if (!loaded || (emu_savestates_screenshots[i].size != expected_size))
                SafeDeleteArray(emu_savestates_screenshots[i].data);
        }
    }
}

void emu_add_cheat(const char* cheat)
{
    gearsystem->SetCheat(cheat);
}

void emu_clear_cheats()
{
    gearsystem->ClearCheats();
}

void emu_get_runtime(GS_RuntimeInfo& runtime)
{
    gearsystem->GetRuntimeInfo(runtime);
}

double emu_get_frame_rate(void)
{
    if (!IsValidPointer(gearsystem))
        return 60.0;

    GS_RuntimeInfo runtime;
    emu_get_runtime(runtime);

    return runtime.fps;
}

void emu_get_info(char* info, int buffer_size)
{
    if (!emu_is_empty())
    {
        Cartridge* cart = gearsystem->GetCartridge();
        GS_RuntimeInfo runtime;
        gearsystem->GetRuntimeInfo(runtime);

        const char* filename = cart->GetFileName();
        int crc = cart->GetCRC();
        const char* system = "Master System";
        if (cart->IsGameGear())
        {
            if (cart->GetGameGearASIC() == 1)
                system = cart->IsGameGearInSMSMode() ? "Game Gear (1 ASIC) SMS Mode" : "Game Gear (1 ASIC)";
            else
                system = cart->IsGameGearInSMSMode() ? "Game Gear (2 ASIC) SMS Mode" : "Game Gear (2 ASIC)";
        }
        else if (cart->IsSG1000II())
            system = "SG-1000 II";
        else if (cart->IsSG1000())
            system = "SG-1000";
        const char* pal = cart->IsPAL() ? "PAL" : "NTSC";
        const char* checksum = cart->IsValidROM() ? "VALID" : "FAILED";
        const char* is_in_database = cart->IsInGameDatabase() ? "YES" : "NO";
        const char* battery = gearsystem->GetMemory()->GetCurrentRule()->PersistedRAM() ? "YES" : "NO";
        int rom_banks = cart->GetROMBankCount();
        const char* mapper = get_mapper(cart->GetType());
        const char* zone = get_zone(cart->GetZone());

        snprintf(info, buffer_size, "File Name: %s\nCRC: %08X\nInternal DB: %s\nMapper: %s\nRegion: %s\nSystem: %s\nRefresh Rate: %s\nCartridge Header: %s\nROM Banks: %d\nBattery: %s\nScreen Resolution: %dx%d", filename, crc, is_in_database, mapper, zone, system, pal, checksum, rom_banks, battery, runtime.screen_width, runtime.screen_height);
    }
    else
    {
        snprintf(info, buffer_size, "There is no ROM loaded!");
    }
}

GearsystemCore* emu_get_core(void)
{
    return gearsystem;
}

void emu_debug_state_restored(void)
{
    reset_mcp_audio();

    emu_get_core()->GetProcessor()->ResetDebuggerExecutionState();
    emu_debug_command = Debug_Command_None;
    emu_debug_step_frames_pending = 0;
    emu_debug_halt_step_frames_pending = 0;
    emu_debug_pc_changed = true;
}

void emu_debug_step_over(void)
{
    emu_debug_step_frames_pending = 0;
    emu_debug_halt_step_frames_pending = 0;
    Processor* processor = emu_get_core()->GetProcessor();
    Processor::ProcessorState* proc_state = processor->GetState();
    Memory* memory = emu_get_core()->GetMemory();
    u16 pc = proc_state->PC->GetValue();
    GS_Disassembler_Record* record = memory->GetDisassemblerRecord(pc);

    if (IsValidPointer(record) && record->subroutine)
    {
        u16 return_address = pc + record->size;
        processor->AddRunToBreakpoint(return_address);
        emu_debug_command = Debug_Command_Continue;
    }
    else
    {
        debug_step_instruction();
        return;
    }

    gearsystem->Pause(false);
}

void emu_debug_step_into(void)
{
    debug_step_instruction();
}

void emu_debug_step_out(void)
{
    emu_debug_step_frames_pending = 0;
    emu_debug_halt_step_frames_pending = 0;
    Processor* processor = emu_get_core()->GetProcessor();
    std::stack<Processor::GS_CallStackEntry>* call_stack = processor->GetDisassemblerCallStack();

    if (call_stack->size() > 0)
    {
        Processor::GS_CallStackEntry entry = call_stack->top();
        u16 return_address = entry.back;
        processor->AddRunToBreakpoint(return_address);
        emu_debug_command = Debug_Command_Continue;
    }
    else
    {
        debug_step_instruction();
        return;
    }

    gearsystem->Pause(false);
}

void emu_debug_step_frame(void)
{
    emu_debug_step_frames(1);
}

void emu_debug_step_frames(int frames)
{
    if (frames < 1)
        frames = 1;

    gearsystem->Pause(false);
    gearsystem->GetProcessor()->ClearRunToBreakpoint();
    emu_debug_halt_step_frames_pending = 0;
    emu_debug_step_frames_pending += frames;
    emu_debug_command = Debug_Command_StepFrame;
}

void emu_debug_break(void)
{
    gearsystem->Pause(false);
    gearsystem->GetProcessor()->ClearRunToBreakpoint();
    emu_debug_step_frames_pending = 0;
    emu_debug_halt_step_frames_pending = 0;
    if (emu_debug_command == Debug_Command_Continue || emu_debug_command == Debug_Command_StepFrame)
    {
        emu_debug_command = Debug_Command_Step;
    }
}

void emu_debug_continue(void)
{
    gearsystem->Pause(false);
    emu_debug_step_frames_pending = 0;
    emu_debug_halt_step_frames_pending = 0;
    emu_debug_command = Debug_Command_Continue;
}

void emu_debug_enable(void)
{
    if (config_debug.debug)
        return;

    config_debug.debug = true;
    emu_debug_step_frames_pending = 0;
    emu_set_overscan(config_debug.overscan);
    emu_set_hide_left_bar(config_debug.hide_left_bar);

    if (emu_is_paused())
    {
        gearsystem->Pause(false);
        emu_debug_command = Debug_Command_None;
    }
    else
        emu_debug_command = Debug_Command_Continue;
}

void emu_debug_override_start(bool paused)
{
    debug_start_override = true;
    debug_start_override_paused = paused;
}

void emu_debug_clear_start_override(void)
{
    debug_start_override = false;
}

bool emu_get_start_paused(void)
{
    return debug_start_override ? debug_start_override_paused : config_emulator.start_paused;
}

static void set_debug_start_state(void)
{
    bool paused = emu_get_start_paused();

    emu_debug_command = (config_debug.debug && !paused) ? Debug_Command_Continue : Debug_Command_None;
    emu_debug_step_frames_pending = 0;
    emu_debug_halt_step_frames_pending = 0;
}

void emu_set_disassembler_syntax(int syntax)
{
#if !defined(GS_DISABLE_DISASSEMBLER)
    if (IsValidPointer(gearsystem))
        gearsystem->GetProcessor()->SetDisassemblerSyntax((GS_Disassembler_Syntax)syntax);
#else
    UNUSED(syntax);
#endif
}

void emu_load_bootrom_sms(const char* file_path)
{
    gearsystem->GetMemory()->LoadBootromSMS(file_path);
}

void emu_load_bootrom_gg(const char* file_path)
{
    gearsystem->GetMemory()->LoadBootromGG(file_path);
}

void emu_enable_bootrom_sms(bool enable)
{
    gearsystem->GetMemory()->EnableBootromSMS(enable);
}

void emu_enable_bootrom_gg(bool enable)
{
    gearsystem->GetMemory()->EnableBootromGG(enable);
}

void emu_set_media_slot(int slot)
{
    Memory::MediaSlots media_slot = Memory::CartridgeSlot;

    switch (slot)
    {
        case 1:
            media_slot = Memory::CardSlot;
            break;
        case 2:
            media_slot = Memory::ExpansionSlot;
            break;
        case 3:
            media_slot = Memory::NoSlot;
            break;
        default:
            media_slot = Memory::CartridgeSlot;
    }

    gearsystem->GetMemory()->SetMediaSlot(media_slot);
}

void emu_set_3d_glasses_config(int config, bool swap_eyes)
{
    GearsystemCore::GlassesConfig glasses = GearsystemCore::GlassesBothEyes;

    switch (config)
    {
        case 1:
            glasses = GearsystemCore::GlassesLeftEye;
            break;
        case 2:
            glasses = GearsystemCore::GlassesRightEye;
            break;
        case 3:
            glasses = GearsystemCore::GlassesSideBySideFull;
            break;
        case 4:
            glasses = GearsystemCore::GlassesSideBySideHalf;
            break;
        case 5:
            glasses = GearsystemCore::GlassesAnaglyph;
            break;
        default:
            glasses = GearsystemCore::GlassesBothEyes;
    }
    gearsystem->SetGlassesConfig(glasses, swap_eyes);

    if (!emu_is_empty() && gearsystem->IsPaused())
        gearsystem->RenderFrameBuffer(emu_frame_buffer);
}

void emu_set_overscan(int overscan)
{
    switch (overscan)
    {
        case 0:
            gearsystem->GetVideo()->SetOverscan(Video::OverscanDisabled);
            break;
        case 1:
            gearsystem->GetVideo()->SetOverscan(Video::OverscanTopBottom);
            break;
        case 2:
            gearsystem->GetVideo()->SetOverscan(Video::OverscanFull284);
            break;
        case 3:
            gearsystem->GetVideo()->SetOverscan(Video::OverscanFull320);
            break;
        default:
            gearsystem->GetVideo()->SetOverscan(Video::OverscanDisabled);
    }

    if (!emu_is_empty() && gearsystem->IsPaused())
        gearsystem->RenderFrameBuffer(emu_frame_buffer);
}

void emu_set_hide_left_bar(int hide_left_bar)
{
    switch (hide_left_bar)
    {
        case 0:
            gearsystem->GetVideo()->SetHideLeftBar(Video::HideLeftBarNo);
            break;
        case 1:
            gearsystem->GetVideo()->SetHideLeftBar(Video::HideLeftBarAuto);
            break;
        case 2:
            gearsystem->GetVideo()->SetHideLeftBar(Video::HideLeftBarAlways);
            break;
        default:
            gearsystem->GetVideo()->SetHideLeftBar(Video::HideLeftBarNo);
    }
}

void emu_video_no_sprite_limit(bool enabled)
{
    gearsystem->GetVideo()->SetNoSpriteLimit(enabled);
}

void emu_disable_ym2413(bool disable)
{
    gearsystem->GetAudio()->DisableYM2413(disable);
}

bool emu_save_screenshot(const char* file_path)
{
    if (!gearsystem->GetCartridge()->IsReady())
        return false;

    GS_RuntimeInfo runtime;
    emu_get_runtime(runtime);

    if (!stbi_write_png(file_path, runtime.screen_width, runtime.screen_height, 4, emu_frame_buffer,
        runtime.screen_width * 4))
        return false;

    Log("Screenshot saved to %s", file_path);
    return true;
}

int emu_get_screenshot_png(unsigned char** out_buffer)
{
    if (!gearsystem->GetCartridge()->IsReady())
        return 0;

    GS_RuntimeInfo runtime;
    emu_get_runtime(runtime);

    int stride = runtime.screen_width * 4;
    int len = 0;

    *out_buffer = stbi_write_png_to_mem(emu_frame_buffer, stride, 
                                         runtime.screen_width, runtime.screen_height, 
                                         4, &len);

    return len;
}

int emu_get_sprite_count(void)
{
    return gearsystem->GetVideo()->IsSG1000Mode() ? 32 : 64;
}

void emu_get_sprite_size(int* width, int* height)
{
    Video* video = gearsystem->GetVideo();
    u8* regs = video->GetRegisters();
    bool sprites_16 = IsSetBit(regs[1], 1);
    bool isSG1000 = video->IsSG1000Mode();

    if (isSG1000)
    {
        *width = sprites_16 ? 16 : 8;
        *height = sprites_16 ? 16 : 8;
    }
    else
    {
        *width = 8;
        *height = sprites_16 ? 16 : 8;
    }
}

int emu_get_sprite_png(int sprite_index, bool checkerboard, unsigned char** out_buffer)
{
    if (!gearsystem->GetCartridge()->IsReady())
        return 0;

    if (sprite_index < 0 || sprite_index >= emu_get_sprite_count())
        return 0;

    update_debug_sprites();

    int width, height;
    emu_get_sprite_size(&width, &height);

    u8* buffer = emu_debug_sprite_buffers[sprite_index];

    if (!buffer)
        return 0;

    u8 checker_buffer[16 * 16 * 4];

    if (checkerboard)
    {
        draw_sprite_checkerboard(buffer, checker_buffer, 16, 16, EMU_DEBUG_CHECKER_SIZE(width));
        buffer = checker_buffer;
    }

    int len = 0;
    *out_buffer = stbi_write_png_to_mem(buffer, 16 * 4, width, height, 4, &len);

    return len;
}

bool emu_save_sprite(const char* file_path, int index, bool checkerboard)
{
    if (!gearsystem->GetCartridge()->IsReady())
        return false;

    if (index < 0 || index >= emu_get_sprite_count())
        return false;

    update_debug_sprites();

    int width, height;
    emu_get_sprite_size(&width, &height);

    u8* buffer = emu_debug_sprite_buffers[index];
    u8 checker_buffer[16 * 16 * 4];

    if (checkerboard)
    {
        draw_sprite_checkerboard(buffer, checker_buffer, 16, 16, EMU_DEBUG_CHECKER_SIZE(width));
        buffer = checker_buffer;
    }

    if (!stbi_write_png(file_path, width, height, 4, buffer, 16 * 4))
        return false;

    Log("Sprite saved to %s", file_path);
    return true;
}

bool emu_save_background(const char* file_path)
{
    if (!gearsystem->GetCartridge()->IsReady())
        return false;

    update_debug_background();

    if (!stbi_write_png(file_path, 256, 256, 4, emu_debug_background_buffer, 256 * 4))
        return false;

    Log("Background saved to %s", file_path);
    return true;
}

bool emu_save_tiles(const char* file_path)
{
    if (!gearsystem->GetCartridge()->IsReady())
        return false;

    update_debug_tiles();

    bool isSG1000 = gearsystem->GetVideo()->IsSG1000Mode();
    int lines = isSG1000 ? 32 : 16;
    int width = 32 * 8;
    int height = lines * 8;

    if (!stbi_write_png(file_path, width, height, 4, emu_debug_tile_buffer, width * 4))
        return false;

    Log("Pattern table saved to %s", file_path);
    return true;
}

static void save_ram(void)
{
    const char* dir = get_configurated_dir(config_emulator.savefiles_dir_option, config_emulator.savefiles_path.c_str());
    gearsystem->SaveRam(dir);
}

static void load_ram(void)
{
    const char* dir = get_configurated_dir(config_emulator.savefiles_dir_option, config_emulator.savefiles_path.c_str());
    gearsystem->LoadRam(dir);
}

static void reset_mcp_audio(void)
{
    if (emu_mcp_is_running())
        mcp_manager->GetAudio().Reset();
}

static void reset_buffers(void)
{
    reset_mcp_audio();

    for (int i = 0; i < SYSTEM_TEXTURE_WIDTH * SYSTEM_TEXTURE_HEIGHT * 4; i++)
        emu_frame_buffer[i] = 0;

    for (int i = 0; i < GS_AUDIO_BUFFER_SIZE; i++)
        audio_buffer[i] = 0;

}

static const char* get_configurated_dir(int location, const char* path)
{
    switch ((Directory_Location)location)
    {
        default:
        case Directory_Location_Default:
            return config_root_path;
        case Directory_Location_ROM:
            return NULL;
        case Directory_Location_Custom:
            return path;
    }
}

static const char* get_mapper(Cartridge::CartridgeTypes type)
{
    switch (type)
    {
    case Cartridge::CartridgeRomOnlyMapper:
        return "ROM Only";
        break;
    case Cartridge::CartridgeSegaMapper:
        return "SEGA";
        break;
    case Cartridge::CartridgeCodemastersMapper:
        return "Codemasters";
        break;
    case Cartridge::CartridgeSG1000Mapper:
        return "SG-1000";
        break;
    case Cartridge::CartridgeKoreanMapper:
        return "Korean";
        break;
    case Cartridge::CartridgeKoreanMSXSMS8000Mapper:
        return "Korean MSX/SMS 8000";
        break;
    case Cartridge::CartridgeKoreanSMS32KB2000Mapper:
        return "Korean SMS 32KB 2000";
        break;
    case Cartridge::CartridgeKoreanMSX32KB2000Mapper:
        return "Korean MSX 32KB 2000";
        break;
    case Cartridge::CartridgeKorean2000XOR1FMapper:
        return "Korean 2000 XOR 1F";
        break;
    case Cartridge::CartridgeKoreanMSX8KB0300Mapper:
        return "Korean MSX 8KB 0300";
        break;
    case Cartridge::CartridgeKorean0000XORFFMapper:
        return "Korean 0000 XOR FF";
        break;
    case Cartridge::CartridgeKoreanFFFFHiComMapper:
        return "Korean FFFF HiCom";
        break;
    case Cartridge::CartridgeKoreanFFFEMapper:
        return "Korean FFFE";
        break;
    case Cartridge::CartridgeKoreanBFFCMapper:
        return "Korean BFFC";
        break;
    case Cartridge::CartridgeKoreanFFF3FFFCMapper:
        return "Korean FFF3 FFFC";
        break;
    case Cartridge::CartridgeKoreanMDFFF5Mapper:
        return "Korean MD FFF5";
        break;
    case Cartridge::CartridgeKoreanMDFFF0Mapper:
        return "Korean MD FFF0";
        break;
    case Cartridge::CartridgeMSXMapper:
        return "MSX";
        break;
    case Cartridge::CartridgeJanggunMapper:
        return "Janggun";
        break;
    case Cartridge::CartridgeJumboDahjeeMapper:
        return "Jumbo Dahjee";
        break;
    case Cartridge::CartridgeEeprom93C46Mapper:
        return "EEPROM 93C46";
        break;
    case Cartridge::CartridgeNotSupported:
        return "Not Supported";
        break;
    default:
        return "Undefined";
        break;
    }
}

static const char* get_zone(Cartridge::CartridgeZones zone)
{
    switch (zone)
    {
    case Cartridge::CartridgeJapanSMS:
        return "Japan";
        break;
    case Cartridge::CartridgeExportSMS:
        return "Export";
        break;
    case Cartridge::CartridgeJapanGG:
        return "Game Gear Japan";
        break;
    case Cartridge::CartridgeExportGG:
        return "Game Gear Export";
        break;
    case Cartridge::CartridgeInternationalGG:
        return "Game Gear International";
        break;
    case Cartridge::CartridgeUnknownZone:
        return "Unknown";
        break;
    default:
        return "Undefined";
        break;
    }
}

static void init_debug(void)
{
    emu_debug_background_buffer = new u8[256 * 256 * 4];
    emu_debug_tile_buffer = new u8[32 * 32 * 64 * 4];
    debug_background_buffer = new u16[256 * 256];
    debug_tile_buffer = new u16[32 * 32 * 64];

    for (int i=0,j=0; i < (32 * 32 * 64); i++,j+=4)
    {
        debug_tile_buffer[i] = 0;
        emu_debug_tile_buffer[j] = 0;
        emu_debug_tile_buffer[j+1] = 0;
        emu_debug_tile_buffer[j+2] = 0;
        emu_debug_tile_buffer[j+3] = 0;
    }

    for (int s = 0; s < 64; s++)
    {
        emu_debug_sprite_buffers[s] = new u8[16 * 16 * 4];
        debug_sprite_buffers[s] = new u16[16 * 16];

        for (int i=0,j=0; i < (16 * 16); i++,j+=4)
        {
            debug_sprite_buffers[s][i] = 0;
            emu_debug_sprite_buffers[s][j] = 0;
            emu_debug_sprite_buffers[s][j+1] = 0;
            emu_debug_sprite_buffers[s][j+2] = 0;
            emu_debug_sprite_buffers[s][j+3] = 0;
        }
    }

    for (int i=0,j=0; i < (256 * 256); i++,j+=4)
    {
        debug_background_buffer[i] = 0;
        emu_debug_background_buffer[j] = 0;
        emu_debug_background_buffer[j+1] = 0;
        emu_debug_background_buffer[j+2] = 0;
        emu_debug_background_buffer[j+3] = 0;
    }
}

static void destroy_debug(void) 
{
    SafeDeleteArray(emu_debug_background_buffer);
    SafeDeleteArray(emu_debug_tile_buffer);
    SafeDeleteArray(debug_background_buffer);
    SafeDeleteArray(debug_tile_buffer);

    for (int s = 0; s < 64; s++)
    {
        SafeDeleteArray(emu_debug_sprite_buffers[s]);
        SafeDeleteArray(debug_sprite_buffers[s]);
    }
}

static void update_debug_background(void)
{
    if (gearsystem->GetVideo()->IsSG1000Mode())
        update_debug_background_buffer_sg1000();
    else
        update_debug_background_buffer_smsgg();

    Video* video = gearsystem->GetVideo();
    video->Render32bit(debug_background_buffer, emu_debug_background_buffer, GS_PIXEL_RGBA8888, 256 * 256);
}

static void update_debug_tiles(void)
{
    if (gearsystem->GetVideo()->IsSG1000Mode())
        update_debug_tile_buffer_sg1000();
    else
        update_debug_tile_buffer_smsgg();

    Video* video = gearsystem->GetVideo();
    video->Render32bit(debug_tile_buffer, emu_debug_tile_buffer, GS_PIXEL_RGBA8888, 32 * 32 * 64);
}

static void update_debug_sprites(void)
{
    for (int s = 0; s < 64; s++)
        memset(debug_sprite_buffers[s], 0, 16 * 16 * sizeof(u16));

    memset(debug_sprite_opaque, 0, sizeof(debug_sprite_opaque));

    if (gearsystem->GetVideo()->IsSG1000Mode())
        update_debug_sprite_buffers_sg1000();
    else
        update_debug_sprite_buffers_smsgg();

    Video* video = gearsystem->GetVideo();
    for (int s = 0; s < 64; s++)
    {
        video->Render32bit(debug_sprite_buffers[s], emu_debug_sprite_buffers[s], GS_PIXEL_RGBA8888, 16 * 16);

        for (int i = 0; i < (16 * 16); i++)
        {
            if (!debug_sprite_opaque[s][i])
                memset(&emu_debug_sprite_buffers[s][i << 2], 0, 4);
        }
    }
}

static void update_debug(void)
{
    if (config_debug.show_video_nametable)
        update_debug_background();
    if (config_debug.show_video_tiles)
        update_debug_tiles();
    if (config_debug.show_video_sprites)
        update_debug_sprites();
}

static void debug_step_instruction(void)
{
    emu_debug_step_frames_pending = 0;
    Processor* processor = emu_get_core()->GetProcessor();
    u16 pc = processor->GetState()->PC->GetValue();

    emu_debug_halt_step_frames_pending = 0;

    if (processor->Halted() || (emu_get_core()->GetMemory()->DebugRetrieve(pc) == 0x76))
    {
        processor->AddRunToBreakpoint(pc + 1);
        emu_debug_halt_step_frames_pending = kDebugHaltStepMaxFrames;
        emu_debug_command = Debug_Command_Continue;
    }
    else
        emu_debug_command = Debug_Command_Step;

    gearsystem->Pause(false);
}

static void update_debug_background_buffer_smsgg(void)
{
    Video* video = gearsystem->GetVideo();
    u8* regs = video->GetRegisters();
    u8* vram = video->GetVRAM();

    for (int y = 0; y < 256; y++)
    {
        int width_y = (y * 256);
        int tile_y = y / 8;
        int offset_y = y & 0x7;

        for (int x = 0; x < 256; x++)
        {
            int tile_x = x / 8;
            int offset_x = x & 0x7;
            int pixel = width_y + x;

            int name_table_addr = (regs[2] & (video->IsExtendedMode224() ? 0x0C : 0x0E)) << 10;
            if (video->IsExtendedMode224())
                name_table_addr |= 0x700;
            u16 map_addr = name_table_addr + (64 * tile_y) + (tile_x * 2);

            u16 tile_info_lo = vram[map_addr];
            u16 tile_info_hi = vram[map_addr + 1];

            int tile_number = ((tile_info_hi & 1) << 8) | tile_info_lo;
            bool tile_hflip = IsSetBit((u8)tile_info_hi, 1);
            bool tile_vflip = IsSetBit((u8)tile_info_hi, 2);
            int tile_palette = IsSetBit((u8)tile_info_hi, 3) ? 16 : 0;
            int final_offset_y = offset_y;
            if (!tile_hflip)
                offset_x = 7 - offset_x;
            if (tile_vflip)
                final_offset_y = 7 - offset_y;

            int tile_data_addr = (tile_number * 32) + (4 * final_offset_y);
            int color_index = ((vram[tile_data_addr] >> offset_x) & 1) | (((vram[tile_data_addr + 1] >> offset_x) & 1) << 1) | (((vram[tile_data_addr + 2] >> offset_x) & 1) << 2) | (((vram[tile_data_addr + 3] >> offset_x) & 1) << 3);

            debug_background_buffer[pixel] = video->ColorFromPalette(color_index + tile_palette);
        }
    }
}

static void update_debug_background_buffer_sg1000(void)
{
    Video* video = gearsystem->GetVideo();
    u8* vram = video->GetVRAM();
    u8* regs = video->GetRegisters();
    int mode = video->GetTMS9918Mode();

    int pattern_table_addr = 0;
    int color_table_addr = 0;
    int name_table_addr = (regs[2] & 0x0F) << 10;
    int region = (regs[4] & 0x03) << 8;
    int backdrop_color = regs[7] & 0x0F;

    if (mode == 2)
    {
        pattern_table_addr = (regs[4] & 0x04) << 11;
        color_table_addr = (regs[3] & 0x80) << 6;
    }
    else
    {
        pattern_table_addr = (regs[4] & 0x07) << 11;
        color_table_addr = regs[3] << 6;
    }

    for (int y = 0; y < 256; y++)
    {
        int width_y = (y * 256);
        int tile_y = y / 8;
        int offset_y = y & 0x7;

        for (int x = 0; x < 256; x++)
        {
            int tile_x = x / 8;
            int offset_x = 7 - (x & 0x7);
            int pixel = width_y + x;

            int tile_number = (tile_y * 32) + tile_x;

            int name_tile_addr = name_table_addr + tile_number;

            int name_tile = 0;

            if (mode == 2)
                name_tile = vram[name_tile_addr] | (region & 0x300 & tile_number);
            else
                name_tile = vram[name_tile_addr];

            u8 pattern_line = vram[pattern_table_addr + (name_tile << 3) + offset_y];

            u8 color_line = 0;

            if (mode == 2)
                color_line = vram[color_table_addr + (name_tile << 3) + offset_y];
            else
                color_line = vram[color_table_addr + (name_tile >> 3)];

            int bg_color = color_line & 0x0F;
            int fg_color = color_line >> 4;
            int final_color = IsSetBit(pattern_line, offset_x) ? fg_color : bg_color;

            debug_background_buffer[pixel] = (final_color > 0) ? final_color : backdrop_color;
        }
    }
}

static void update_debug_tile_buffer_smsgg(void)
{
    Video* video = gearsystem->GetVideo();
    u8* vram = video->GetVRAM();

    for (int y = 0; y < 128; y++)
    {
        int width_y = (y * 256);
        int tile_y = y / 8;
        int offset_y = y & 0x7;

        for (int x = 0; x < 256; x++)
        {
            int tile_x = x / 8;
            int offset_x = 7 - (x & 0x7);
            int pixel = width_y + x;

            int tile_number = (tile_y * 32) + tile_x;
            int tile_palette = emu_debug_tile_palette * 16;

            int tile_data_addr = (tile_number * 32) + (4 * offset_y);
            int color_index = ((vram[tile_data_addr] >> offset_x) & 1) | (((vram[tile_data_addr + 1] >> offset_x) & 1) << 1) | (((vram[tile_data_addr + 2] >> offset_x) & 1) << 2) | (((vram[tile_data_addr + 3] >> offset_x) & 1) << 3);

            debug_tile_buffer[pixel] = video->ColorFromPalette(color_index + tile_palette);
        }
    }
}

int emu_get_sg1000_pattern_table_address(int section)
{
    Video* video = gearsystem->GetVideo();
    u8* regs = video->GetRegisters();
    bool graphics_ii = video->GetTMS9918Mode() == 2;

    if (graphics_ii && (section == 3))
        return (regs[6] & 0x07) << 11;

    int base = (regs[4] & (graphics_ii ? 0x04 : 0x07)) << 11;
    return (base + section * 0x800) & 0x3FFF;
}

static void update_debug_tile_buffer_sg1000(void)
{
    Video* video = gearsystem->GetVideo();
    u8* vram = video->GetVRAM();
    u8* regs = video->GetRegisters();
    bool graphics_ii = video->GetTMS9918Mode() == 2;
    int color_table_addr = (regs[3] & 0x80) << 6;
    int backdrop_color = regs[7] & 0x0F;
    if (backdrop_color == 0)
        backdrop_color = 1;

    for (int section = 0; section < 4; section++)
    {
        int pattern_table_addr = emu_get_sg1000_pattern_table_address(section);
        bool color = graphics_ii && (section < 3) && emu_debug_tile_color_mode;
        bool sprites_16 = graphics_ii && (section == 3) && emu_debug_sprite_patterns_16;

        for (int tile = 0; tile < 256; tile++)
        {
            int x = (tile % 32) * 8;
            int y = (tile / 32) * 8;
            if (sprites_16)
            {
                x = ((tile / 4) % 16) * 16 + ((tile >> 1) & 1) * 8;
                y = (tile / 64) * 16 + (tile & 1) * 8;
            }

            for (int line = 0; line < 8; line++)
            {
                int offset = tile * 8 + line;
                u8 pattern = vram[pattern_table_addr + offset];
                int fg_color = 15;
                int bg_color = 0;
                if (color)
                {
                    u8 colors = vram[color_table_addr + section * 0x800 + offset];
                    fg_color = colors >> 4;
                    bg_color = colors & 0x0F;
                    if (fg_color == 0)
                        fg_color = backdrop_color;
                    if (bg_color == 0)
                        bg_color = backdrop_color;
                }

                int pixel = (section * 64 + y + line) * 256 + x;
                for (int bit = 0; bit < 8; bit++)
                    debug_tile_buffer[pixel + bit] = IsSetBit(pattern, 7 - bit) ? fg_color : bg_color;
            }
        }
    }
}

static void update_debug_sprite_buffers_smsgg(void)
{
    GearsystemCore* core = emu_get_core();
    Video* video = core->GetVideo();
    u8* regs = video->GetRegisters();
    u8* vram = video->GetVRAM();
    GS_RuntimeInfo runtime;
    emu_get_runtime(runtime);

    bool sprites_16 = IsSetBit(regs[1], 1);
    u16 sprite_table_address = (regs[5] << 7) & 0x3F00;
    u16 sprite_table_address_2 = sprite_table_address + 0x80;
    u16 sprite_tiles_address = (regs[6] << 11) & 0x2000;
    int sprite_height = sprites_16 ? 16 : 8;

    for (int s = 0; s < 64; s++)
    {
        u16 sprite_info_address = sprite_table_address_2 + (s << 1);
        int tile = vram[sprite_info_address + 1];
        tile &= sprites_16 ? 0xFE : 0xFF;
        int tile_addr = sprite_tiles_address + (tile << 5);

        int padding = 0;
        for (int pixel = 0; pixel < (8 * sprite_height); pixel++)
        {
            if ((pixel != 0) && (pixel % 8 == 0))
                padding += 8;

            int pixel_x = 7 - (pixel & 0x7);
            int pixel_y = pixel / 8;

            u16 line_addr = tile_addr + (4 * pixel_y);

            int color_index = ((vram[line_addr] >> pixel_x) & 1) | (((vram[line_addr + 1] >> pixel_x) & 1) << 1) | (((vram[line_addr + 2] >> pixel_x) & 1) << 2) | (((vram[line_addr + 3] >> pixel_x) & 1) << 3);

            debug_sprite_buffers[s][pixel + padding] = video->ColorFromPalette(color_index + 16);
            debug_sprite_opaque[s][pixel + padding] = (color_index != 0);
        }
    }
}

static void update_debug_sprite_buffers_sg1000(void)
{
    GearsystemCore* core = emu_get_core();
    Video* video = core->GetVideo();
    u8* regs = video->GetRegisters();
    u8* vram = video->GetVRAM();
    GS_RuntimeInfo runtime;
    emu_get_runtime(runtime);

    int sprite_size = IsSetBit(regs[1], 1) ? 16 : 8;
    u16 sprite_attribute_addr = (regs[5] & 0x7F) << 7;
    u16 sprite_pattern_addr = (regs[6] & 0x07) << 11;

    for (int s = 0; s < 32; s++)
    {
        int sprite_attribute_offset = sprite_attribute_addr + (s << 2);
        int sprite_color = vram[sprite_attribute_offset + 3] & 0x0F;
        int sprite_tile = vram[sprite_attribute_offset + 2];
        sprite_tile &= (sprite_size == 16) ? 0xFC : 0xFF;

        for (int pixel_y = 0; pixel_y < sprite_size; pixel_y++)
        {
            int sprite_line_addr = sprite_pattern_addr + (sprite_tile << 3) + pixel_y;

            for (int pixel_x = 0; pixel_x < 16; pixel_x++)
            {
                if ((sprite_size == 8) && (pixel_x == 8))
                    break;

                int pixel = (pixel_y * 16) + pixel_x;

                bool sprite_pixel = false;

                if (pixel_x < 8)
                    sprite_pixel = IsSetBit(vram[sprite_line_addr], 7 - pixel_x);
                else
                    sprite_pixel = IsSetBit(vram[sprite_line_addr + 16], 15 - pixel_x);

                debug_sprite_buffers[s][pixel] = sprite_pixel ? sprite_color : 0;
                debug_sprite_opaque[s][pixel] = sprite_pixel && (sprite_color != 0);
            }
        }
    }
}

static void draw_sprite_checkerboard(const u8* source, u8* destination, int width, int height, int cell_size)
{
    for (int y = 0; y < height; y++)
    {
        for (int x = 0; x < width; x++)
        {
            int index = ((y * width) + x) << 2;

            if (source[index + 3] != 0)
            {
                memcpy(destination + index, source + index, 4);
                continue;
            }

            bool dark = (((x / cell_size) + (y / cell_size)) & 1) != 0;
            memset(destination + index, dark ? EMU_DEBUG_CHECKER_DARK : EMU_DEBUG_CHECKER_LIGHT, 3);
            destination[index + 3] = 255;
        }
    }
}

bool emu_start_vgm_recording(const char* file_path)
{
    if (!gearsystem->GetCartridge()->IsReady())
        return false;

    if (gearsystem->GetAudio()->IsVgmRecording())
    {
        emu_stop_vgm_recording();
    }

    GS_RuntimeInfo runtime;
    gearsystem->GetRuntimeInfo(runtime);

    Cartridge* cartridge = gearsystem->GetCartridge();
    bool is_pal = (runtime.region == Region_PAL);
    bool is_sg = cartridge->IsSG1000();
    int clock_rate = is_pal ? (is_sg ? GS_MASTER_CLOCK_PAL_SG1000 : GS_MASTER_CLOCK_PAL) : GS_MASTER_CLOCK_NTSC;
    bool has_ym2413 = (gearsystem->GetAudio()->YM2413Read() != 0xFF);
    VgmMetadata metadata;
    metadata.system_name = "Sega Master System";
    if (cartridge->IsGameGear())
        metadata.system_name = "Sega Game Gear";
    else if (cartridge->IsSG1000II())
        metadata.system_name = "Sega SG-1000 II";
    else if (is_sg)
        metadata.system_name = "Sega SG-1000";

    metadata.game_name = cartridge->IsInGameDatabase() ? cartridge->GetGameDatabaseName() : cartridge->GetFileName();
    metadata.comment = "Created with " GS_TITLE " " GS_VERSION;

    if (!gearsystem->GetAudio()->StartVgmRecording(file_path, clock_rate, is_pal, has_ym2413, metadata))
        return false;

    Log("VGM recording started: %s", file_path);
    return true;
}

void emu_stop_vgm_recording(void)
{
    if (gearsystem->GetAudio()->IsVgmRecording())
    {
        gearsystem->GetAudio()->StopVgmRecording();
        Log("VGM recording stopped");
    }
}

bool emu_is_vgm_recording(void)
{
    return gearsystem->GetAudio()->IsVgmRecording();
}

bool emu_start_video_recording(const char* file_path)
{
    if (!gearsystem->GetCartridge()->IsReady())
        return false;

    if (video_recorder_is_recording() && !emu_stop_video_recording())
        return false;

    GS_RuntimeInfo runtime;
    emu_get_runtime(runtime);

    int width = 0;
    int height = 0;
    video_recording_output = ogl_renderer_get_output_size(&width, &height) && (width > 1) && (height > 1);
    emu_video_recording_frame_pending = false;

    if (video_recording_output)
    {
        width &= ~1;
        height &= ~1;
    }
    else
        get_video_recording_size(runtime, &width, &height);

    if (!video_recorder_start(file_path, width, height, emu_get_frame_rate(), GS_AUDIO_SAMPLE_RATE, (Video_Recorder_Quality)config_video.recording_quality))
        return false;

    Log("Video recording started: %s (%dx%d%s)", file_path, width, height, video_recording_output ? ", shader output" : "");
    return true;
}

bool emu_stop_video_recording(void)
{
    if (!video_recorder_is_recording())
        return false;

    ogl_renderer_flush_recording();
    if (!video_recorder_stop())
        return false;

    Log("Video recording stopped");
    return true;
}

bool emu_is_video_recording(void)
{
    return video_recorder_is_recording();
}

static void get_video_recording_size(const GS_RuntimeInfo& runtime, int* width, int* height)
{
    int selected_ratio = config_debug.debug ? 0 : config_video.ratio;
    float ratio = 0.0f;

    if (config_video.recording_ratio > 0)
        selected_ratio = config_video.recording_ratio - 1;

    switch (selected_ratio)
    {
        case 1:
            ratio = 4.0f / 3.0f;
            break;
        case 2:
            ratio = 16.0f / 9.0f;
            break;
        case 3:
            ratio = 16.0f / 10.0f;
            break;
        default:
            ratio = (float)runtime.screen_width / (float)runtime.screen_height;
    }

    if ((runtime.side_by_side == SideBySide_Full) && (selected_ratio != 0))
        ratio *= 2.0f;
    else if ((runtime.side_by_side == SideBySide_Half) && (selected_ratio == 0))
        ratio *= 0.5f;

    *height = runtime.screen_height * config_video.recording_scale;
    *width = (int)roundf((float)*height * ratio);
    *width += *width & 1;
    *height += *height & 1;
}

void emu_mcp_set_transport(int mode, int tcp_port, const char* tcp_address)
{
    if (mcp_manager)
    mcp_manager->SetTransportMode((McpTransportMode)mode, tcp_port, tcp_address);
}

void emu_mcp_start(void)
{
    if (mcp_manager)
        mcp_manager->Start();
}

void emu_mcp_stop(void)
{
    if (mcp_manager)
        mcp_manager->Stop();
}

bool emu_mcp_is_running(void)
{
    return mcp_manager && mcp_manager->IsRunning();
}

int emu_mcp_get_transport_mode(void)
{
    return mcp_manager ? mcp_manager->GetTransportMode() : -1;
}

const char* emu_mcp_get_http_address(void)
{
    return mcp_manager ? mcp_manager->GetTcpAddress() : "";
}

int emu_mcp_get_http_port(void)
{
    return mcp_manager ? mcp_manager->GetTcpPort() : 0;
}

void emu_mcp_pump_commands(void)
{
    if (mcp_manager && mcp_manager->IsRunning())
        mcp_manager->PumpCommands(gearsystem);
}

bool emu_link_cable_connect(int session)
{
    if (!link_cable_manager || !gearsystem)
        return false;

    if (session < 1 || session > 255)
    {
        Error("Link cable session must be between 1 and 255");
        return false;
    }

    config_emulator.ffwd = false;
    config_audio.sync = true;

    rewind_reset();

    link_cable_manager->SetNormalBarrierStallUs((u32)config_emulator.link_cable_stall_us);
    u64 cycle = gearsystem->GetLinkCableCycles();

    bool started = link_cable_manager->Connect((u8)session, cycle);

    emu_link_cable_pump();

    return started;
}

void emu_link_cable_stop(void)
{
    u64 cycle = gearsystem ? gearsystem->GetLinkCableCycles() : 0;

    if (link_cable_manager)
        link_cable_manager->Stop();

    if (gearsystem)
        gearsystem->SetLinkCableProtocol(LinkCableProtocolNone, cycle);

    link_cable_connected = false;
    link_cable_transport_active = false;
    link_cable_protocol = LinkCableProtocolNone;
    events_release_markiii_input();
}

void emu_markiii_key_pressed(GS_MarkIII_Key key)
{
    if (gearsystem && !link_cable_hardware_suspended)
        gearsystem->MarkIIIKeyPressed(key);
}

void emu_markiii_key_released(GS_MarkIII_Key key)
{
    if (gearsystem && !link_cable_hardware_suspended)
        gearsystem->MarkIIIKeyReleased(key);
}

void emu_link_cable_pump(void)
{
    if (!link_cable_manager || !gearsystem)
        return;

    u64 cycle = gearsystem->GetLinkCableCycles();
    link_cable_manager->Pump(cycle);

    if (link_cable_hardware_suspended)
        return;

    bool active = link_cable_manager->IsActive();
    GS_LinkCable_Protocol protocol = active ? emu_link_cable_get_protocol() : LinkCableProtocolNone;

    if (protocol != link_cable_protocol)
    {
        events_release_markiii_input();
        gearsystem->SetLinkCableProtocol(protocol, cycle);
        link_cable_connected = false;
        link_cable_transport_active = false;
        link_cable_protocol = protocol;
    }

    bool emulation_running = !gearsystem->IsPaused() &&
        (!config_debug.debug || emu_debug_command != Debug_Command_None);
    bool hardware_ready = protocol != LinkCableProtocolNone && emulation_running;
    link_cable_manager->SetHardwareReady(hardware_ready, cycle, protocol);
    active = link_cable_manager->IsActive();

    bool local_changed = link_cable_manager->ConsumeLocalAttachmentChanged();
    bool remote_changed = link_cable_manager->ConsumeRemoteIdentityChanged();
    bool transport_active = active && link_cable_manager->IsHardwareReady();
    bool cable_connected = link_cable_manager->IsCableConnected();

    if (!active)
    {
        if (link_cable_connected)
            gearsystem->SetLinkCableConnected(false, cycle);
        if (link_cable_transport_active)
            gearsystem->SetLinkCableTransportActive(false, cycle);
        if (link_cable_protocol != LinkCableProtocolNone)
            gearsystem->SetLinkCableProtocol(LinkCableProtocolNone, cycle);

        link_cable_connected = false;
        link_cable_transport_active = false;
        link_cable_protocol = LinkCableProtocolNone;
        return;
    }

    if ((local_changed || remote_changed) && link_cable_connected)
    {
        gearsystem->SetLinkCableConnected(false, cycle);
        link_cable_connected = false;
    }

    if (transport_active != link_cable_transport_active || local_changed)
    {
        gearsystem->SetLinkCableTransportActive(transport_active, cycle);
        link_cable_transport_active = transport_active;
    }

    if (cable_connected != link_cable_connected)
    {
        gearsystem->SetLinkCableConnected(cable_connected, cycle);
        link_cable_connected = cable_connected;
    }
}

GS_LinkCable_Protocol emu_link_cable_get_protocol(void)
{
    if (!gearsystem || link_cable_hardware_suspended)
        return LinkCableProtocolNone;

    if (config_emulator.link_cable_protocol == 0)
        return gearsystem->GetDetectedLinkCableProtocol();

    GS_LinkCable_Protocol protocol = (GS_LinkCable_Protocol)config_emulator.link_cable_protocol;
    return protocol == gearsystem->GetSupportedLinkCableProtocol() ? protocol : LinkCableProtocolNone;
}

bool emu_link_cable_is_active(void)
{
    return link_cable_manager && link_cable_manager->IsActive();
}

bool emu_link_cable_is_cable_connected(void)
{
    return link_cable_manager && link_cable_manager->IsCableConnected();
}

bool emu_link_cable_is_pacing_peer(void)
{
    return link_cable_manager && link_cable_manager->IsPacingPeer();
}

LinkCableStatus emu_link_cable_get_status(void)
{
    if (link_cable_manager)
        return link_cable_manager->GetStatus();

    LinkCableStatus status = {};
    status.mode = LinkCableModeDisabled;
    return status;
}

GS_GearToGear_DebugState emu_geartogear_get_debug_state(void)
{
    GS_GearToGear_DebugState state = {};

    if (gearsystem && !link_cable_hardware_suspended && gearsystem->GetGameGearIOPorts())
        state = gearsystem->GetGameGearIOPorts()->GetGearToGearDebugState();

    return state;
}

GS_MarkIII_LinkDebugState emu_markiii_link_get_debug_state(void)
{
    GS_MarkIII_LinkDebugState state = {};

    if (gearsystem && !link_cable_hardware_suspended && gearsystem->GetMarkIIILink())
        state = gearsystem->GetMarkIIILink()->GetDebugState();

    return state;
}

void emu_link_cable_reset_metrics(void)
{
    if (link_cable_manager)
        link_cable_manager->ResetMetrics();
}

void emu_link_cable_set_normal_barrier_stall_us(u32 stall_us)
{
    if (link_cable_manager)
        link_cable_manager->SetNormalBarrierStallUs(stall_us);
}

static void link_cable_suspend_hardware(void)
{
    u64 cycle = gearsystem->GetLinkCableCycles();
    link_cable_manager->SetHardwareReady(false, cycle, LinkCableProtocolNone);
    gearsystem->SetLinkCableProtocol(LinkCableProtocolNone, cycle);
    events_release_markiii_input();

    link_cable_connected = false;
    link_cable_transport_active = false;
    link_cable_protocol = LinkCableProtocolNone;
    link_cable_hardware_suspended = true;
}

static void link_cable_resume_hardware(void)
{
    link_cable_hardware_suspended = false;
    emu_link_cable_pump();
}

static void link_cable_publish_callback(u64 cycle, const GS_LinkCable_WireState* state, void* user_data)
{
    LinkCableManager* manager = (LinkCableManager*)user_data;

    if (manager && state)
        manager->PublishState(cycle, *state);
}

static bool link_cable_sample_callback(u64 cycle, GS_LinkCable_WireState* state, void* user_data)
{
    LinkCableManager* manager = (LinkCableManager*)user_data;
    return manager && state ? manager->SampleRemoteState(cycle, *state) : false;
}

static bool link_cable_poll_callback(u64 through_cycle, GS_LinkCable_WireEvent* event, void* user_data)
{
    LinkCableManager* manager = (LinkCableManager*)user_data;
    return manager && event ? manager->PollRemoteEvent(through_cycle, *event) : false;
}

static void link_cable_fence_callback(u64 cycle, void* user_data)
{
    LinkCableManager* manager = (LinkCableManager*)user_data;

    if (manager)
        manager->Fence(cycle);
}

static void link_cable_sync_callback(u64 cycle, u32 lead_cycles, void* user_data)
{
    LinkCableManager* manager = (LinkCableManager*)user_data;

    if (manager)
        manager->Synchronize(cycle, lead_cycles);
}
