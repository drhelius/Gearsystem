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

#ifndef EMU_H
#define EMU_H

#include "gearsystem.h"
#include "link_cable/link_cable_manager.h"

#ifdef EMU_IMPORT
    #define EXTERN
#else
    #define EXTERN extern
#endif

#define EMU_DEBUG_CHECKER_SIZE(width) (((width) < 16) ? 2 : 4)
#define EMU_DEBUG_CHECKER_LIGHT 0x90
#define EMU_DEBUG_CHECKER_DARK 0x60

enum Debug_Command
{
    Debug_Command_Continue,
    Debug_Command_Step,
    Debug_Command_StepFrame,
    Debug_Command_None
};

enum Directory_Location
{
    Directory_Location_Default = 0,
    Directory_Location_ROM = 1,
    Directory_Location_Custom = 2
};

EXTERN u8* emu_frame_buffer;
EXTERN GS_SaveState_Header emu_savestates[5];
EXTERN GS_SaveState_Screenshot emu_savestates_screenshots[5];
EXTERN u32 emu_savestates_generation;
EXTERN u8* emu_debug_sprite_buffers[64];
EXTERN u8* emu_debug_background_buffer;
EXTERN u8* emu_debug_tile_buffer;
EXTERN Debug_Command emu_debug_command;
EXTERN bool emu_debug_pc_changed;
EXTERN int emu_debug_step_frames_pending;
EXTERN u64 emu_frame_counter;
EXTERN u64 emu_video_frame_counter;
EXTERN bool emu_video_recording_frame_pending;
EXTERN int emu_debug_tile_palette;
EXTERN bool emu_debug_tile_color_mode;
EXTERN bool emu_debug_sprite_patterns_16;
EXTERN bool emu_audio_sync;
EXTERN bool emu_audio_rate_control;
EXTERN float emu_audio_ratio;
EXTERN bool emu_debug_disable_breakpoints;
EXTERN bool emu_debug_irq_breakpoints;

EXTERN bool emu_init(bool host_audio = true);
EXTERN void emu_destroy(void);
EXTERN void emu_update(void);
EXTERN void emu_load_media_async(const char* file_path, Cartridge::ForceConfiguration config);
EXTERN bool emu_is_media_loading(void);
EXTERN bool emu_finish_media_loading(void);
EXTERN void emu_reset_rewind_timing(void);
EXTERN void emu_key_pressed(GS_Joypads pad, GS_Keys key);
EXTERN void emu_key_released(GS_Joypads pad, GS_Keys key);
EXTERN void emu_set_reset(bool pressed);
EXTERN void emu_set_phaser(int x, int y);
EXTERN void emu_set_phaser_offset(int x, int y);
EXTERN void emu_enable_phaser(bool enable);
EXTERN void emu_enable_phaser_crosshair(bool enable, int shape, int color);
EXTERN void emu_set_paddle(float x);
EXTERN void emu_enable_paddle(bool enable);
EXTERN void emu_move_sports_pad(float x, float y);
EXTERN void emu_enable_sports_pad(bool enable);
EXTERN void emu_pause(void);
EXTERN void emu_resume(void);
EXTERN bool emu_is_paused(void);
EXTERN bool emu_is_debug_idle(void);
EXTERN bool emu_is_empty(void);
EXTERN void emu_save_persistent_data(void);
EXTERN void emu_reset(Cartridge::ForceConfiguration config, bool save_persistent_data = true);
EXTERN void emu_audio_mute(bool mute);
EXTERN void emu_audio_set_master_volume(float volume);
EXTERN void emu_audio_reset(void);
EXTERN void emu_audio_restart(void);
EXTERN void emu_audio_psg_volume(float volume);
EXTERN void emu_audio_fm_volume(float volume);
EXTERN bool emu_is_audio_open(void);
EXTERN void emu_save_ram(const char* file_path);
EXTERN void emu_load_ram(const char* file_path, Cartridge::ForceConfiguration config);
EXTERN bool emu_save_state_slot(int index);
EXTERN bool emu_load_state_slot(int index);
EXTERN bool emu_save_state_file(const char* file_path);
EXTERN bool emu_load_state_file(const char* file_path);
EXTERN void update_savestates_data(void);
EXTERN void emu_add_cheat(const char* cheat);
EXTERN void emu_clear_cheats();
EXTERN void emu_get_runtime(GS_RuntimeInfo& runtime);
EXTERN double emu_get_frame_rate(void);
EXTERN void emu_get_info(char* info, int buffer_size);
EXTERN GearsystemCore* emu_get_core(void);
EXTERN void emu_debug_state_restored(void);
EXTERN void emu_debug_step_over(void);
EXTERN void emu_debug_step_into(void);
EXTERN void emu_debug_step_out(void);
EXTERN void emu_debug_step_frame(void);
EXTERN void emu_debug_step_frames(int frames);
EXTERN void emu_debug_break(void);
EXTERN void emu_debug_continue(void);
EXTERN void emu_debug_enable(void);
EXTERN void emu_debug_override_start(bool paused);
EXTERN void emu_debug_clear_start_override(void);
EXTERN bool emu_get_start_paused(void);
EXTERN void emu_set_disassembler_syntax(int syntax);
EXTERN void emu_load_bootrom_sms(const char* file_path);
EXTERN void emu_load_bootrom_gg(const char* file_path);
EXTERN void emu_enable_bootrom_sms(bool enable);
EXTERN void emu_enable_bootrom_gg(bool enable);
EXTERN void emu_set_media_slot(int slot);
EXTERN void emu_set_3d_glasses_config(int config, bool swap_eyes);
EXTERN void emu_set_overscan(int overscan);
EXTERN void emu_set_hide_left_bar(int hide_left_bar);
EXTERN void emu_video_no_sprite_limit(bool enabled);
EXTERN void emu_disable_ym2413(bool disable);
EXTERN bool emu_save_screenshot(const char* file_path);
EXTERN int emu_get_screenshot_png(unsigned char** out_buffer);
EXTERN int emu_get_sprite_count(void);
EXTERN void emu_get_sprite_size(int* width, int* height);
EXTERN int emu_get_sprite_png(int sprite_index, bool checkerboard, unsigned char** out_buffer);
EXTERN bool emu_save_sprite(const char* file_path, int index, bool checkerboard);
EXTERN bool emu_save_background(const char* file_path);
EXTERN bool emu_save_tiles(const char* file_path);
EXTERN int emu_get_sg1000_pattern_table_address(int section);
EXTERN bool emu_start_vgm_recording(const char* file_path);
EXTERN void emu_stop_vgm_recording(void);
EXTERN bool emu_is_vgm_recording(void);
EXTERN bool emu_start_video_recording(const char* file_path);
EXTERN bool emu_stop_video_recording(void);
EXTERN bool emu_is_video_recording(void);
EXTERN void emu_mcp_set_transport(int mode, int tcp_port, const char* tcp_address);
EXTERN void emu_mcp_start(void);
EXTERN void emu_mcp_stop(void);
EXTERN bool emu_mcp_is_running(void);
EXTERN int emu_mcp_get_transport_mode(void);
EXTERN const char* emu_mcp_get_http_address(void);
EXTERN int emu_mcp_get_http_port(void);
EXTERN void emu_mcp_pump_commands(void);
EXTERN bool emu_link_cable_connect(int session);
EXTERN void emu_link_cable_stop(void);
EXTERN void emu_link_cable_pump(void);
EXTERN GS_LinkCable_Protocol emu_link_cable_get_protocol(void);
EXTERN bool emu_link_cable_is_active(void);
EXTERN bool emu_link_cable_is_cable_connected(void);
EXTERN bool emu_link_cable_is_pacing_peer(void);
EXTERN LinkCableStatus emu_link_cable_get_status(void);
EXTERN GS_GearToGear_DebugState emu_geartogear_get_debug_state(void);
EXTERN GS_MarkIII_LinkDebugState emu_markiii_link_get_debug_state(void);
EXTERN void emu_link_cable_reset_metrics(void);
EXTERN void emu_link_cable_set_normal_barrier_stall_us(u32 stall_us);
EXTERN void emu_markiii_key_pressed(GS_MarkIII_Key key);
EXTERN void emu_markiii_key_released(GS_MarkIII_Key key);

#undef EMU_IMPORT
#undef EXTERN
#endif /* EMU_H */
