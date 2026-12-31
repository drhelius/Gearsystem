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

#include "mcp_debug_adapter.h"
#include "Input.h"
#include "log.h"
#include "../utils.h"
#include "../emu.h"
#include "../gui.h"
#include "../gui_actions.h"
#include "../gui_cheats.h"
#include "../gui_debug_disassembler.h"
#include "../gui_debug_memory.h"
#include "../gui_debug_memeditor.h"
#include "../gui_debug_rewind.h"
#include "../gui_debug_trace_logger.h"
#include "../gui_debug_profiler.h"
#include "../trace_logger_formatter.h"
#include "../config.h"
#include "../events.h"
#include "../rewind.h"
#include "../video_recorder.h"
#include <cstring>
#include <cctype>
#include <cmath>
#include <sstream>
#include <iomanip>
#include <vector>
#include <algorithm>

struct DisassemblerBookmark
{
    u16 address;
    char name[32];
};

static u32 GetMemoryAreaDisplayBase(int area)
{
    switch (area)
    {
        case MEMORY_EDITOR_ROM0_SEGA:
            return 0x0400;
        case MEMORY_EDITOR_ROM1:
            return 0x4000;
        case MEMORY_EDITOR_ROM2_CODEMASTERS:
        case MEMORY_EDITOR_ROM2:
            return 0x8000;
        case MEMORY_EDITOR_EXT_RAM:
            return 0xA000;
        case MEMORY_EDITOR_RAM:
            return 0xC000;
        case MEMORY_EDITOR_ROM1_8K:
            return 0x2000;
        case MEMORY_EDITOR_ROM2_8K:
            return 0x4000;
        case MEMORY_EDITOR_ROM3_8K:
            return 0x6000;
        case MEMORY_EDITOR_ROM4_8K:
            return 0x8000;
        case MEMORY_EDITOR_ROM5_8K:
            return 0xA000;
        default:
            return 0x0000;
    }
}

static bool NormalizeMemoryAreaAddress(const MemoryAreaInfo& info, u32 display_base, u32 address, u32* offset)
{
    if (!IsValidPointer(offset) || !IsValidPointer(info.data) || info.size == 0)
        return false;

    u64 display_start = display_base;
    u64 display_end = display_start + info.size;

    if ((u64)address >= display_start && (u64)address < display_end)
    {
        *offset = address - display_base;
        return true;
    }

    if (address < info.size)
    {
        *offset = address;
        return true;
    }

    return false;
}

static bool MemoryAreaContainsDisplayAddress(const MemoryAreaInfo& info, u32 display_base, u32 address)
{
    if (!IsValidPointer(info.data) || info.size == 0)
        return false;

    u64 display_start = display_base;
    u64 display_end = display_start + info.size;

    return (u64)address >= display_start && (u64)address < display_end;
}

void DebugAdapter::Pause()
{
    emu_debug_enable();
    emu_debug_break();
}

void DebugAdapter::Resume()
{
    if (config_debug.debug)
        emu_debug_continue();
    else
        emu_resume();
}

json DebugAdapter::PauseEmulation(const json& paused)
{
    if (emu_is_empty())
        return {{"error", "No media loaded"}};

    bool resume = paused.is_boolean() && !paused.get<bool>();

    if (resume)
        emu_resume();
    else if (paused.is_boolean())
        emu_pause();

    json result = {{"paused", emu_is_debug_idle() || emu_is_paused()}};

    if (resume && emu_is_debug_idle())
        result["note"] = "Stopped in the debugger, use debug_continue";

    return result;
}

void DebugAdapter::StepInto()
{
    emu_debug_enable();
    emu_debug_step_into();
}

void DebugAdapter::StepOver()
{
    emu_debug_enable();
    emu_debug_step_over();
}

void DebugAdapter::StepOut()
{
    emu_debug_enable();
    emu_debug_step_out();
}

void DebugAdapter::StepFrame(int frames)
{
    emu_debug_enable();
    emu_debug_step_frames(frames);
}

json DebugAdapter::Reset(const json& stop_at_start)
{
    OverrideStart(stop_at_start);
    emu_resume();
    emu_reset(gui_get_force_configuration());

    if (emu_get_start_paused() && !config_debug.debug)
        emu_pause();

    json result = {{"success", true}};
    FinishStart(stop_at_start, result);
    return result;
}

void DebugAdapter::OverrideStart(const json& stop_at_start)
{
    if (!stop_at_start.is_boolean())
        return;

    emu_debug_override_start(stop_at_start.get<bool>());
}

void DebugAdapter::FinishStart(const json& stop_at_start, json& result)
{
    emu_debug_clear_start_override();

    if (result.contains("error"))
        return;

    if (stop_at_start.is_boolean() && config_debug.debug)
        emu_resume();

    result["paused"] = emu_is_debug_idle() || emu_is_paused();
}

json DebugAdapter::GetDebugStatus()
{
    json result;

    if (!m_core)
    {
        result["error"] = "Core not initialized";
        return result;
    }

    bool is_paused = emu_is_debug_idle() || emu_is_paused();

    result["paused"] = is_paused;

    if (is_paused)
    {
        Processor* cpu = m_core->GetProcessor();
        u16 pc = cpu->GetState()->PC->GetValue();

        bool at_breakpoint = cpu->BreakpointHit();

        result["at_breakpoint"] = at_breakpoint;

        std::ostringstream pc_ss;
        pc_ss << std::hex << std::uppercase << std::setfill('0') << std::setw(4) << pc;
        result["pc"] = pc_ss.str();
    }
    else
    {
        result["at_breakpoint"] = false;
    }

    return result;
}

void DebugAdapter::SetBreakpoint(u16 address, int type, bool read, bool write, bool execute)
{
    Processor* cpu = m_core->GetProcessor();

    char buffer[16];
    snprintf(buffer, sizeof(buffer), "%04X", address);

    bool added;

    if (type == Processor::GS_BREAKPOINT_TYPE_ROMRAM && execute && !read && !write)
        added = cpu->AddBreakpoint(address);
    else
        added = cpu->AddBreakpoint(type, buffer, read, write, execute);

    if (added)
        emu_debug_enable();
}

void DebugAdapter::SetBreakpointRange(u16 start_address, u16 end_address, int type, bool read, bool write, bool execute)
{
    Processor* cpu = m_core->GetProcessor();

    char buffer[16];
    snprintf(buffer, sizeof(buffer), "%04X-%04X", start_address, end_address);

    if (cpu->AddBreakpoint(type, buffer, read, write, execute))
        emu_debug_enable();
}

void DebugAdapter::ClearBreakpointByAddress(u16 address, int type, u16 end_address)
{
    Processor* cpu = m_core->GetProcessor();
    std::vector<Processor::GS_Breakpoint>* breakpoints = cpu->GetBreakpoints();

    for (int i = (int)breakpoints->size() - 1; i >= 0; i--)
    {
        Processor::GS_Breakpoint& bp = (*breakpoints)[i];

        if (bp.type != type)
            continue;

        if (end_address > 0 && end_address >= address)
        {
            if (bp.range && bp.address1 == address && bp.address2 == end_address)
                breakpoints->erase(breakpoints->begin() + i);
        }
        else
        {
            if (!bp.range && bp.address1 == address)
                breakpoints->erase(breakpoints->begin() + i);
        }
    }
}

std::vector<BreakpointInfo> DebugAdapter::ListBreakpoints()
{
    std::vector<BreakpointInfo> result;
    Processor* cpu = m_core->GetProcessor();
    std::vector<Processor::GS_Breakpoint>* breakpoints = cpu->GetBreakpoints();

    for (const Processor::GS_Breakpoint& brk : *breakpoints)
    {
        BreakpointInfo info;
        info.enabled = brk.enabled;
        info.type = brk.type;
        info.address1 = brk.address1;
        info.address2 = brk.address2;
        info.read = brk.read;
        info.write = brk.write;
        info.execute = brk.execute;
        info.range = brk.range;
        info.type_name = GetBreakpointTypeName(brk.type);
        result.push_back(info);
    }

    return result;
}

void DebugAdapter::SetRegister(const std::string& name, u32 value)
{
    Processor* cpu = m_core->GetProcessor();
    Processor::ProcessorState* state = cpu->GetState();

    if (name == "AF")
        state->AF->SetValue((u16)value);
    else if (name == "BC")
        state->BC->SetValue((u16)value);
    else if (name == "DE")
        state->DE->SetValue((u16)value);
    else if (name == "HL")
        state->HL->SetValue((u16)value);
    else if (name == "AF'" || name == "AF2")
        state->AF2->SetValue((u16)value);
    else if (name == "BC'" || name == "BC2")
        state->BC2->SetValue((u16)value);
    else if (name == "DE'" || name == "DE2")
        state->DE2->SetValue((u16)value);
    else if (name == "HL'" || name == "HL2")
        state->HL2->SetValue((u16)value);
    else if (name == "IX")
        state->IX->SetValue((u16)value);
    else if (name == "IY")
        state->IY->SetValue((u16)value);
    else if (name == "SP")
        state->SP->SetValue((u16)value);
    else if (name == "PC")
        state->PC->SetValue((u16)value);
    else if (name == "WZ")
        state->WZ->SetValue((u16)value);
    else if (name == "A")
        state->AF->SetHigh((u8)value);
    else if (name == "F")
        state->AF->SetLow((u8)value);
    else if (name == "B")
        state->BC->SetHigh((u8)value);
    else if (name == "C")
        state->BC->SetLow((u8)value);
    else if (name == "D")
        state->DE->SetHigh((u8)value);
    else if (name == "E")
        state->DE->SetLow((u8)value);
    else if (name == "H")
        state->HL->SetHigh((u8)value);
    else if (name == "L")
        state->HL->SetLow((u8)value);
    else if (name == "I")
        *state->I = (u8)value;
    else if (name == "R")
        *state->R = (u8)value;
}

std::vector<MemoryAreaInfo> DebugAdapter::ListMemoryAreas()
{
    std::vector<MemoryAreaInfo> result;

    for (int i = 0; i < MEMORY_EDITOR_MAX; i++)
    {
        MemoryAreaInfo info = GetMemoryAreaInfo(i);
        if (info.data != NULL && info.size > 0)
        {
            result.push_back(info);
        }
    }

    return result;
}

std::vector<u8> DebugAdapter::ReadMemoryArea(int area, u32 offset, size_t size)
{
    std::vector<u8> result;
    MemoryAreaInfo info = GetMemoryAreaInfo(area);

    if (info.data == NULL || offset >= info.size)
        return result;

    u32 bytes_to_read = info.size - offset;
    if (size < bytes_to_read)
        bytes_to_read = (u32)size;

    for (u32 i = 0; i < bytes_to_read; i++)
    {
        result.push_back(info.data[offset + i]);
    }

    return result;
}

size_t DebugAdapter::WriteMemoryArea(int area, u32 offset, const std::vector<u8>& data)
{
    MemoryAreaInfo info = GetMemoryAreaInfo(area);

    if (info.data == NULL || offset >= info.size || data.size() > info.size - offset)
        return 0;

    for (size_t i = 0; i < data.size(); i++)
    {
        info.data[offset + i] = data[i];
    }

    return data.size();
}

std::vector<DisasmLine> DebugAdapter::GetDisassembly(u16 start_address, u16 end_address, int bank, bool resolve_symbols)
{
    std::vector<DisasmLine> result;
    Memory* memory = m_core->GetMemory();

    bool use_explicit_bank = (bank >= 0 && bank <= 0xFF);

    // Scan backwards to find any instruction that might span into our range
    u16 scan_start = start_address;
    const int MAX_INSTRUCTION_SIZE = 7;

    for (int lookback = 1; lookback < MAX_INSTRUCTION_SIZE && scan_start > 0; lookback++)
    {
        u16 check_addr = start_address - lookback;

        if (use_explicit_bank)
        {
            u16 start_offset = start_address & 0x1FFF;
            if (lookback > start_offset)
                break;
            check_addr = (start_address & 0xE000) | (start_offset - lookback);
        }

        GS_Disassembler_Record* record = NULL;

        if (use_explicit_bank)
        {
            record = memory->GetDisassemblerRecord(check_addr, (u8)bank);
        }
        else
        {
            record = memory->GetDisassemblerRecord(check_addr);
        }

        if (IsValidPointer(record) && record->name[0] != 0)
        {
            u16 instr_end = check_addr + record->size - 1;
            if (instr_end >= start_address)
            {
                scan_start = check_addr;
                break;
            }
        }
    }

    u32 addr = scan_start;

    while (addr <= (u32)end_address)
    {
        GS_Disassembler_Record* record = NULL;

        if (use_explicit_bank)
            record = memory->GetDisassemblerRecord((u16)addr, (u8)bank);
        else
            record = memory->GetDisassemblerRecord((u16)addr);

        if (IsValidPointer(record) && record->name[0] != 0)
        {
            DisasmLine line;
            line.address = (u16)addr;
            line.bank = (u8)record->bank;
            line.name = record->name;
            strip_color_tags(line.name);
            line.bytes = record->bytes;
            line.segment = record->segment;
            line.size = record->size;
            line.jump = record->jump;
            line.jump_address = record->jump_address;
            line.jump_bank = (u8)record->jump_bank;
            line.has_operand_address = record->has_operand_address;
            line.operand_address = record->operand_address;
            line.subroutine = record->subroutine;
            line.irq = record->irq;

            if (resolve_symbols)
            {
                std::string instr = line.name;
                if (!gui_debug_resolve_symbol(record, instr, "", ""))
                    gui_debug_resolve_label(record, instr, "", "");
                line.name = instr;
            }

            result.push_back(line);

            u32 next_addr;

            if (use_explicit_bank)
            {
                u16 offset_in_bank = (u16)addr & 0x1FFF;
                offset_in_bank += (u16)record->size;
                if (offset_in_bank >= 0x2000)
                {
                    break;
                }
                next_addr = ((u16)addr & 0xE000) | offset_in_bank;
            }
            else
            {
                next_addr = addr + (u32)record->size;
            }

            if ((record->size == 0) || (next_addr <= addr))
                next_addr = addr + 1;

            addr = next_addr;
        }
        else
        {
            addr++;
        }
    }

    return result;
}

const char* DebugAdapter::GetBreakpointTypeName(int type)
{
    switch (type)
    {
        case Processor::GS_BREAKPOINT_TYPE_ROMRAM:
            return "ROM/RAM";
        case Processor::GS_BREAKPOINT_TYPE_VRAM:
            return "VRAM";
        case Processor::GS_BREAKPOINT_TYPE_VDP_REGISTER:
            return "VDP REG";
        case Processor::GS_BREAKPOINT_TYPE_CRAM:
            return "CRAM";
        default:
            return "UNKNOWN";
    }
}

MemoryAreaInfo DebugAdapter::GetMemoryAreaInfo(int area)
{
    MemoryAreaInfo info;
    info.id = area;
    info.data = NULL;
    info.size = 0;

    Memory* memory = m_core->GetMemory();
    Cartridge* cart = m_core->GetCartridge();
    Video* video = m_core->GetVideo();
    MemoryRule* rule = memory->GetCurrentRule();
    bool codemasters_ram = cart->GetType() == Cartridge::CartridgeCodemastersMapper && IsValidPointer(rule->GetRamBanks());

    switch (area)
    {
        case MEMORY_EDITOR_FIXED_1K:
            info.name = "FIXED 1KB";
            info.data = memory->GetMemoryMap();
            info.size = 0x400;
            break;
        case MEMORY_EDITOR_ROM0_SEGA:
            info.name = "ROM0";
            if (!rule->Has8kBanks() && IsValidPointer(rule->GetPage(0)))
            {
                info.data = rule->GetPage(0) + 0x400;
                info.size = 0x4000 - 0x400;
            }
            break;
        case MEMORY_EDITOR_ROM0:
            info.name = "ROM0";
            info.data = rule->GetPage(0);
            info.size = rule->Has8kBanks() ? 0x2000 : 0x4000;
            break;
        case MEMORY_EDITOR_ROM1:
            info.name = "ROM1";
            info.data = rule->GetPage(1);
            info.size = rule->Has8kBanks() ? 0x2000 : 0x4000;
            break;
        case MEMORY_EDITOR_ROM2_CODEMASTERS:
            info.name = "ROM2";
            info.data = rule->GetPage(2);
            info.size = 0x2000;
            break;
        case MEMORY_EDITOR_EXT_RAM:
            info.name = "EXT RAM";
            info.data = rule->GetRamBanks();
            info.size = IsValidPointer(info.data) ? (u32)MIN(rule->GetCartRamSize(), (size_t)0x2000) : 0;
            break;
        case MEMORY_EDITOR_ROM2:
            info.name = "ROM2";
            info.data = rule->GetPage(2);
            info.size = (rule->Has8kBanks() || codemasters_ram) ? 0x2000 : 0x4000;
            break;
        case MEMORY_EDITOR_RAM:
            info.name = "RAM";
            info.data = memory->GetMemoryMap() + 0xC000;
            info.size = cart->IsSG1000() ? 0x400 : 0x4000;
            break;
        case MEMORY_EDITOR_VRAM:
            info.name = "VRAM";
            info.data = video->GetVRAM();
            info.size = 0x4000;
            break;
        case MEMORY_EDITOR_CRAM:
            info.name = "CRAM";
            info.data = video->GetCRAM();
            info.size = 0x40;
            break;
        case MEMORY_EDITOR_ROM0_8K:
        case MEMORY_EDITOR_ROM1_8K:
        case MEMORY_EDITOR_ROM2_8K:
        case MEMORY_EDITOR_ROM3_8K:
        case MEMORY_EDITOR_ROM4_8K:
        case MEMORY_EDITOR_ROM5_8K:
        {
            int page = area - MEMORY_EDITOR_ROM0_8K;
            char label[16];
            snprintf(label, 16, "ROM%d", page);
            info.name = label;
            if (rule->Has8kBanks())
            {
                info.data = rule->GetPage(page);
                info.size = 0x2000;
            }
            break;
        }
        case MEMORY_EDITOR_ROM:
            info.name = "FULL ROM";
            info.data = cart->GetROM();
            info.size = cart->GetROMSize();
            break;
        case MEMORY_EDITOR_BIOS:
            if (IsValidPointer(memory->GetBootrom()))
            {
                info.name = "BIOS";
                info.data = memory->GetBootrom();
                info.size = memory->GetBootromSize();
            }
            break;
        default:
            break;
    }

    return info;
}

json DebugAdapter::GetMediaInfo()
{
    json info;
    Cartridge* cart = m_core->GetCartridge();

    info["emulator"] = GS_TITLE;
    info["emulator_version"] = GS_VERSION;
    info["ready"] = cart->IsReady();
    info["file_path"] = cart->GetFilePath();
    info["file_name"] = cart->GetFileName();
    info["file_directory"] = cart->GetFileDirectory();

    std::ostringstream crc_ss;
    crc_ss << std::hex << std::uppercase << std::setfill('0') << std::setw(8) << cart->GetCRC();
    info["crc"] = crc_ss.str();

    info["is_game_gear"] = cart->IsGameGear();
    info["is_sg1000"] = cart->IsSG1000();
    info["is_pal"] = cart->IsPAL();

    info["rom_size"] = cart->GetROMSize();
    info["rom_bank_count"] = cart->GetROMBankCount();
    info["rom_bank_count_8k"] = cart->GetROMBankCount8k();
    info["softpatch_applied"] = cart->IsSoftpatchApplied();
    if (cart->IsSoftpatchApplied())
        info["softpatch_path"] = cart->GetSoftpatchPath();

    Cartridge::CartridgeTypes type = cart->GetType();
    const char* type_names[] = {
        "ROM Only", "Sega", "Codemasters", "SG-1000",
        "Korean", "Korean MSX SMS 8000", "Korean SMS 32KB 2000",
        "Korean MSX 32KB 2000", "Korean 2000 XOR 1F", "Korean MSX 8KB 0300",
        "Korean 0000 XOR FF", "Korean FFFF HiCom", "Korean FFFE",
        "Korean BFFC", "Korean FFF3 FFFC", "Korean MD FFF5",
        "Korean MD FFF0", "MSX", "Janggun", "Multi 4PAK All Action",
        "Jumbo Dahjee", "EEPROM 93C46", "Iratahack", "Not Supported"
    };
    int type_idx = (int)type;
    if (type_idx >= 0 && type_idx < (int)(sizeof(type_names) / sizeof(type_names[0])))
        info["cartridge_type"] = type_names[type_idx];
    else
        info["cartridge_type"] = "Unknown";

    Cartridge::CartridgeZones zone = cart->GetZone();
    const char* zone_names[] = { "Japan SMS", "Export SMS", "Japan GG", "Export GG", "International GG", "Unknown" };
    int zone_idx = (int)zone;
    if (zone_idx >= 0 && zone_idx < 6)
        info["cartridge_zone"] = zone_names[zone_idx];
    else
        info["cartridge_zone"] = "Unknown";

    if (cart->IsGameGear())
    {
        if (cart->GetGameGearASIC() == 1)
            info["cartridge_system"] = cart->IsGameGearInSMSMode() ? "Game Gear (1 ASIC) SMS Mode" : "Game Gear (1 ASIC)";
        else
            info["cartridge_system"] = cart->IsGameGearInSMSMode() ? "Game Gear (2 ASIC) SMS Mode" : "Game Gear (2 ASIC)";
    }
    else if (cart->IsSG1000())
        info["cartridge_system"] = "SG-1000";
    else
        info["cartridge_system"] = "Sega Master System";

    return info;
}

json DebugAdapter::ListRecentMedia()
{
    json result;
    json recent_media = json::array();

    for (int index = 0; index < config_max_recent_roms; index++)
    {
        const std::string& path = config_emulator.recent_roms[index];

        if (path.empty())
            continue;

        json entry;
        entry["index"] = index;
        entry["file_path"] = path;
        entry["file_name"] = get_filename(path.c_str());
        recent_media.push_back(entry);
    }

    result["count"] = recent_media.size();
    result["recent_media"] = recent_media;

    return result;
}

json DebugAdapter::GetZ80Status()
{
    json status;
    Processor* cpu = m_core->GetProcessor();
    Processor::ProcessorState* state = cpu->GetState();
    Memory* memory = m_core->GetMemory();

    std::ostringstream ss;
    ss << std::hex << std::uppercase << std::setfill('0');

    // Main register pairs
    ss << std::setw(4) << state->AF->GetValue();
    status["AF"] = ss.str(); ss.str("");

    ss << std::setw(4) << state->BC->GetValue();
    status["BC"] = ss.str(); ss.str("");

    ss << std::setw(4) << state->DE->GetValue();
    status["DE"] = ss.str(); ss.str("");

    ss << std::setw(4) << state->HL->GetValue();
    status["HL"] = ss.str(); ss.str("");

    // Shadow register pairs
    ss << std::setw(4) << state->AF2->GetValue();
    status["AF'"] = ss.str(); ss.str("");

    ss << std::setw(4) << state->BC2->GetValue();
    status["BC'"] = ss.str(); ss.str("");

    ss << std::setw(4) << state->DE2->GetValue();
    status["DE'"] = ss.str(); ss.str("");

    ss << std::setw(4) << state->HL2->GetValue();
    status["HL'"] = ss.str(); ss.str("");

    // Index, stack, PC
    ss << std::setw(4) << state->IX->GetValue();
    status["IX"] = ss.str(); ss.str("");

    ss << std::setw(4) << state->IY->GetValue();
    status["IY"] = ss.str(); ss.str("");

    ss << std::setw(4) << state->SP->GetValue();
    status["SP"] = ss.str(); ss.str("");

    ss << std::setw(4) << state->PC->GetValue();
    status["PC"] = ss.str(); ss.str("");

    ss << std::setw(4) << state->WZ->GetValue();
    status["WZ"] = ss.str(); ss.str("");

    // Individual 8-bit registers
    u8 a = state->AF->GetHigh();
    u8 f = state->AF->GetLow();

    ss << std::setw(2) << (int)a;
    status["A"] = ss.str(); ss.str("");

    ss << std::setw(2) << (int)f;
    status["F"] = ss.str(); ss.str("");

    ss << std::setw(2) << (int)state->BC->GetHigh();
    status["B"] = ss.str(); ss.str("");

    ss << std::setw(2) << (int)state->BC->GetLow();
    status["C"] = ss.str(); ss.str("");

    ss << std::setw(2) << (int)state->DE->GetHigh();
    status["D"] = ss.str(); ss.str("");

    ss << std::setw(2) << (int)state->DE->GetLow();
    status["E"] = ss.str(); ss.str("");

    ss << std::setw(2) << (int)state->HL->GetHigh();
    status["H"] = ss.str(); ss.str("");

    ss << std::setw(2) << (int)state->HL->GetLow();
    status["L"] = ss.str(); ss.str("");

    ss << std::setw(2) << (int)*state->I;
    status["I"] = ss.str(); ss.str("");

    ss << std::setw(2) << (int)*state->R;
    status["R"] = ss.str(); ss.str("");

    // Flags decoded from F register
    status["flag_S"] = (f & 0x80) != 0;
    status["flag_Z"] = (f & 0x40) != 0;
    status["flag_Y"] = (f & 0x20) != 0;
    status["flag_H"] = (f & 0x10) != 0;
    status["flag_X"] = (f & 0x08) != 0;
    status["flag_PV"] = (f & 0x04) != 0;
    status["flag_N"] = (f & 0x02) != 0;
    status["flag_C"] = (f & 0x01) != 0;

    // Physical PC and bank
    ss << std::setw(6) << memory->GetPhysicalAddress(state->PC->GetValue());
    status["physical_PC"] = ss.str(); ss.str("");

    ss << std::setw(2) << (int)memory->GetBank(state->PC->GetValue());
    status["bank"] = ss.str(); ss.str("");

    // Interrupt state
    status["IFF1"] = *state->IFF1;
    status["IFF2"] = *state->IFF2;
    status["IM"] = *state->InterruptMode;
    status["Halt"] = *state->Halt;
    status["INT"] = *state->INT;
    status["NMI"] = *state->NMI;

    return status;
}

json DebugAdapter::GetVDPRegisters()
{
    json registers = json::array();
    Video* video = m_core->GetVideo();
    u8* regs = video->GetRegisters();

    const char* reg_names[] = {
        "CONTROL 1", "CONTROL 2", "NAME TABLE",
        "COLOR TABLE", "PATTERN TABLE", "SPRITE ATTR",
        "SPRITE PAT", "BACKDROP COLOR", "H SCROLL",
        "V SCROLL", "V INTERRUPT"
    };

    for (int i = 0; i < 11; i++)
    {
        json reg = json::array();
        reg.push_back(i);

        std::ostringstream ss;
        ss << std::hex << std::uppercase << std::setfill('0') << std::setw(2) << (int)regs[i];
        reg.push_back(ss.str());
        reg.push_back(reg_names[i]);

        registers.push_back(reg);
    }

    // Decode some key bit fields
    json decoded;
    decoded["screen_enabled"] = (regs[1] & 0x40) != 0;
    decoded["vblank_irq_enabled"] = (regs[1] & 0x20) != 0;
    decoded["sprite_size_8x16"] = (regs[1] & 0x02) != 0;
    decoded["sprite_zoom"] = (regs[1] & 0x01) != 0;
    decoded["line_irq_enabled"] = (regs[0] & 0x10) != 0;
    decoded["shift_sprites_left_8"] = (regs[0] & 0x08) != 0;
    decoded["mask_left_column"] = (regs[0] & 0x20) != 0;
    decoded["h_scroll_lock_top"] = (regs[0] & 0x40) != 0;
    decoded["v_scroll_lock_right"] = (regs[0] & 0x80) != 0;

    json result;
    result["fields"] = json::array({"index", "value", "description"});
    result["registers"] = registers;
    result["decoded"] = decoded;

    return result;
}

json DebugAdapter::GetVDPStatus()
{
    json status;
    Video* video = m_core->GetVideo();

    u8 flags = video->GetStatusFlagsDebug();

    status["status_flags"] = flags;
    status["frame_interrupt"] = (flags & 0x80) != 0;
    status["sprite_overflow"] = (flags & 0x40) != 0;
    status["sprite_collision"] = (flags & 0x20) != 0;
    status["fifth_sprite"] = flags & 0x1F;

    status["v_counter"] = video->GetVCounter();
    status["h_counter"] = video->GetHCounter();
    status["extended_mode_224"] = video->IsExtendedMode224();
    status["sg1000_mode"] = video->IsSG1000Mode();
    status["tms9918_mode"] = video->GetTMS9918Mode();

    Cartridge* cart = m_core->GetCartridge();
    status["is_game_gear"] = cart->IsGameGear();
    status["is_pal"] = cart->IsPAL();

    return status;
}

json DebugAdapter::GetPSGStatus()
{
    json status;
    Audio* audio = m_core->GetAudio();
    Sms_Apu* psg = audio->GetPSG();
    Sms_Apu_State psg_state = psg->GetState();

    GS_RuntimeInfo runtime;
    m_core->GetRuntimeInfo(runtime);
    bool is_sg = m_core->GetCartridge()->IsSG1000();
    int master_clock = (runtime.region == Region_PAL) ? (is_sg ? GS_MASTER_CLOCK_PAL_SG1000 : GS_MASTER_CLOCK_PAL) : GS_MASTER_CLOCK_NTSC;

    std::ostringstream ss;
    ss << std::hex << std::uppercase << std::setfill('0');

    json channels = json::array();
    for (int c = 0; c < 4; c++)
    {
        Sms_Apu_State::Channel* ch = &psg_state.channels[c];
        json channel;

        channel["index"] = c;
        channel["type"] = (c < 3) ? "tone" : "noise";
        channel["volume_reg"] = ch->volume_reg;
        channel["mute"] = *ch->mute;

        if (ch->volume_reg == 15)
            channel["volume_info"] = "OFF";
        else if (ch->volume_reg == 0)
            channel["volume_info"] = "MAX";
        else
        {
            char buf[32];
            snprintf(buf, sizeof(buf), "-%.1f dB", ch->volume_reg * 2.0f);
            channel["volume_info"] = buf;
        }

        if (c < 3)
        {
            int raw_period = ch->period >> 4;
            channel["period"] = raw_period;
            channel["phase"] = ch->phase;

            if (raw_period > 0)
            {
                float freq_hz = (float)master_clock / (32.0f * raw_period);
                channel["frequency_hz"] = freq_hz;
            }
            else
            {
                channel["frequency_hz"] = 0.0f;
            }
        }
        else
        {
            static const char* noise_rate_names[4] = { "N/512", "N/1024", "N/2048", "Tone 3" };
            channel["noise_white"] = psg_state.noise_white;
            channel["noise_rate"] = psg_state.noise_rate;
            channel["noise_rate_name"] = noise_rate_names[psg_state.noise_rate];
            channel["noise_shifter"] = psg_state.noise_shifter;

            if (psg_state.noise_rate < 3)
            {
                static const int noise_dividers[3] = { 512, 1024, 2048 };
                float freq_hz = (float)master_clock / (float)noise_dividers[psg_state.noise_rate];
                channel["frequency_hz"] = freq_hz;
            }
            else
            {
                int ch3_raw = psg_state.channels[2].period >> 4;
                if (ch3_raw > 0)
                {
                    float freq_hz = (float)master_clock / (32.0f * ch3_raw);
                    channel["frequency_hz"] = freq_hz;
                }
            }
        }

        channels.push_back(channel);
    }

    status["channels"] = channels;
    status["latch"] = psg_state.latch;

    ss << std::setw(2) << psg_state.ggstereo;
    status["gg_stereo"] = ss.str(); ss.str("");

    status["noise_feedback"] = psg_state.noise_feedback;

    return status;
}

json DebugAdapter::GetYM2413Status()
{
    json status;
    YM2413_OPLL* opll = (YM2413_OPLL*)YM2413GetContextPtr();

    if (opll == NULL)
    {
        status["error"] = "YM2413 not available";
        return status;
    }

    GS_RuntimeInfo runtime;
    m_core->GetRuntimeInfo(runtime);
    bool is_sg = m_core->GetCartridge()->IsSG1000();
    int master_clock = (runtime.region == Region_PAL) ? (is_sg ? GS_MASTER_CLOCK_PAL_SG1000 : GS_MASTER_CLOCK_PAL) : GS_MASTER_CLOCK_NTSC;

    bool rhythm_mode = (opll->rhythm & 0x20) != 0;

    static const char* instrument_names[16] = {
        "User", "Violin", "Guitar", "Piano", "Flute", "Clarinet", "Oboe", "Trumpet",
        "Organ", "Horn", "Synthesizer", "Harpsichord", "Vibraphone", "Synth Bass", "Acoustic Bass", "Electric Guitar"
    };

    static const char* eg_state_names[6] = { "OFF", "REL", "SUS", "DEC", "ATT", "DMP" };
    static const uint8_t mul_tab[] = {1, 2, 4, 6, 8, 10, 12, 14, 16, 18, 20, 20, 24, 24, 30, 30};

    json channels = json::array();
    for (int c = 0; c < 9; c++)
    {
        YM2413_OPLL_CH* ch = &opll->P_CH[c];
        u8 instvol = opll->instvol_r[c];
        int inst = (instvol >> 4) & 0x0F;
        int vol = instvol & 0x0F;

        int fnum = ch->block_fnum & 0x1FF;
        int block = (ch->block_fnum >> 9) & 0x07;
        bool key_on = (ch->SLOT[1].key != 0);
        bool sustain = (ch->sus != 0);

        bool is_rhythm_ch = rhythm_mode && (c >= 6);

        json channel;
        channel["index"] = c;
        channel["instrument"] = inst;
        if (!is_rhythm_ch)
            channel["instrument_name"] = instrument_names[inst];
        channel["volume"] = vol;
        channel["key_on"] = key_on;
        channel["sustain"] = sustain;
        channel["f_number"] = fnum;
        channel["block"] = block;
        channel["is_rhythm"] = is_rhythm_ch;

        if (is_rhythm_ch)
        {
            if (c == 6) channel["rhythm_name"] = "Bass Drum";
            else if (c == 7) channel["rhythm_name"] = "HH / Snare";
            else channel["rhythm_name"] = "Tom / Cymbal";
        }

        float freq_hz = 0.0f;
        if (fnum > 0)
        {
            freq_hz = ((float)master_clock / 72.0f) * (float)fnum / (float)(1 << (19 - block));
        }
        channel["frequency_hz"] = freq_hz;

        // Per-slot info
        json slots = json::array();
        for (int s = 0; s < 2; s++)
        {
            YM2413_OPLL_SLOT* slot = &ch->SLOT[s];
            json slot_info;

            slot_info["type"] = (s == 0) ? "modulator" : "carrier";

            int eg_state = slot->state;
            if (eg_state < 0 || eg_state > 5) eg_state = 0;
            slot_info["eg_state"] = eg_state_names[eg_state];
            slot_info["eg_level"] = (int)(slot->volume >> 2);
            slot_info["TL"] = (int)(slot->TL >> 2);
            slot_info["ar"] = (int)(slot->ar >> 2);
            slot_info["dr"] = (int)(slot->dr >> 2);
            slot_info["rr"] = (int)(slot->rr >> 2);

            int sl_display = 0;
            for (int i = 0; i < 16; i++)
            {
                if (slot->sl == (unsigned int)(i * 0x20))
                {
                    sl_display = i;
                    break;
                }
            }
            slot_info["sl"] = sl_display;

            int mul_idx = 0;
            for (int i = 0; i < 16; i++)
            {
                if (slot->mul == mul_tab[i])
                {
                    mul_idx = i;
                    break;
                }
            }
            slot_info["mul"] = mul_idx;
            slot_info["KSR"] = slot->KSR ? true : false;
            slot_info["AM"] = (slot->AMmask != 0);
            slot_info["VIB"] = slot->vib ? true : false;
            slot_info["waveform"] = slot->wavetable ? "Half-Sine" : "Sine";
            slot_info["eg_type"] = slot->eg_type ? "Sustained" : "Percussive";
            slot_info["fb_shift"] = (s == 0) ? (int)slot->fb_shift : 0;

            slots.push_back(slot_info);
        }
        channel["slots"] = slots;

        channels.push_back(channel);
    }
    status["channels"] = channels;

    // Global info
    status["rhythm_mode"] = rhythm_mode;

    std::ostringstream ss;
    ss << std::hex << std::uppercase << std::setfill('0');

    ss << std::setw(2) << (int)opll->rhythm;
    status["rhythm_reg"] = ss.str(); ss.str("");

    if (rhythm_mode)
    {
        static const char* rhythm_names[5] = { "Bass Drum", "Snare Drum", "Tom-Tom", "Top Cymbal", "High Hat" };
        json drums = json::array();
        for (int d = 0; d < 5; d++)
        {
            json drum;
            drum["name"] = rhythm_names[d];
            drum["key_on"] = (opll->rhythm & (0x10 >> d)) != 0;
            drums.push_back(drum);
        }
        status["drums"] = drums;

        json drum_volumes;
        drum_volumes["bass_drum"] = (int)(opll->instvol_r[6] & 0x0F);
        drum_volumes["high_hat"] = (int)((opll->instvol_r[7] >> 4) & 0x0F);
        drum_volumes["snare_drum"] = (int)(opll->instvol_r[7] & 0x0F);
        drum_volumes["tom_tom"] = (int)((opll->instvol_r[8] >> 4) & 0x0F);
        drum_volumes["top_cymbal"] = (int)(opll->instvol_r[8] & 0x0F);
        status["drum_volumes"] = drum_volumes;
    }

    // User instrument
    json user_inst = json::array();
    for (int i = 0; i < 8; i++)
    {
        ss << std::setw(2) << (int)opll->inst_tab[0][i];
        user_inst.push_back(ss.str());
        ss.str("");
    }
    status["user_instrument"] = user_inst;

    ss << std::setw(2) << (int)opll->address;
    status["address_reg"] = ss.str(); ss.str("");

    ss << std::setw(2) << (int)opll->status;
    status["status_reg"] = ss.str(); ss.str("");

    ss << std::setw(6) << (opll->noise_rng & 0x7FFFFF);
    status["noise_rng"] = ss.str(); ss.str("");

    return status;
}

json DebugAdapter::GetSerialStatus()
{
    static const u32 baud_rates[4] = { 4800, 2400, 1200, 300 };
    static const char* rx_states[4] =
    {
        "idle", "confirm_start", "data", "stop"
    };

    LinkCableStatus link = emu_link_cable_get_status();
    GS_GearToGear_DebugState hardware = emu_geartogear_get_debug_state();
    GS_MarkIII_LinkDebugState markiii = emu_markiii_link_get_debug_state();

    const char* protocol = "none";
    if (link.protocol == LinkCableProtocolGearToGear)
        protocol = "game_gear_geartogear";
    else if (link.protocol == LinkCableProtocolMarkIII)
        protocol = "markiii_joyjoy";

    const char* remote_protocol = "none";
    if (link.remote_protocol == LinkCableProtocolGearToGear)
        remote_protocol = "game_gear_geartogear";
    else if (link.remote_protocol == LinkCableProtocolMarkIII)
        remote_protocol = "markiii_joyjoy";

    const char* selected_protocol = "none";
    if (m_core->GetLinkCableProtocol() == LinkCableProtocolGearToGear)
        selected_protocol = "game_gear_geartogear";
    else if (m_core->GetLinkCableProtocol() == LinkCableProtocolMarkIII)
        selected_protocol = "markiii_joyjoy";

    json status;
    std::ostringstream ss;
    ss << std::hex << std::uppercase << std::setfill('0');

    json registers;
    ss << std::setw(2) << (int)hardware.parallel_data;
    registers["PDR"] = ss.str(); ss.str("");
    ss << std::setw(2) << (int)hardware.direction_nint;
    registers["DDR_NINT"] = ss.str(); ss.str("");
    ss << std::setw(2) << (int)hardware.tx_data;
    registers["TX_DATA"] = ss.str(); ss.str("");
    ss << std::setw(2) << (int)hardware.rx_data;
    registers["RX_DATA"] = ss.str(); ss.str("");
    ss << std::setw(2) << (int)hardware.serial_control;
    registers["SCTRL"] = ss.str(); ss.str("");
    ss << std::setw(2) << (int)hardware.serial_status;
    registers["SSTATUS"] = ss.str(); ss.str("");
    status["registers"] = registers;
    status["native_game_gear"] = m_core->IsNativeGameGearMode();
    status["link_protocol"] = selected_protocol;

    u8 baud_index = (hardware.serial_control >> 6) & 0x03;
    json control;
    control["baud_rate"] = baud_rates[baud_index];
    control["serial_nmi_enabled"] = (hardware.serial_control & 0x08) != 0;
    control["transmitter_enabled"] = (hardware.serial_control & 0x10) != 0;
    control["receiver_enabled"] = (hardware.serial_control & 0x20) != 0;
    status["control"] = control;

    json serial_status;
    serial_status["tx_full"] = hardware.tx_busy;
    serial_status["rx_ready"] = hardware.rx_ready;
    serial_status["framing_error"] = hardware.frame_error;
    status["status"] = serial_status;

    json transmitter;
    ss << std::setw(2) << (int)hardware.tx_data;
    transmitter["data_latch"] = ss.str(); ss.str("");
    ss << std::setw(2) << (int)hardware.tx_frame_data;
    transmitter["frame_data"] = ss.str(); ss.str("");
    transmitter["active"] = hardware.tx_busy;
    transmitter["tx_pin_level"] = hardware.tx_line;
    transmitter["phase"] = hardware.tx_phase;
    transmitter["bit_cycles"] = hardware.tx_bit_cycles;
    transmitter["next_edge_cycle"] = hardware.tx_next_cycle;
    status["transmitter"] = transmitter;

    json receiver;
    receiver["state"] = hardware.rx_state < 4 ? rx_states[hardware.rx_state] : "unknown";
    receiver["state_value"] = hardware.rx_state;
    ss << std::setw(2) << (int)hardware.rx_shift;
    receiver["shift_data"] = ss.str(); ss.str("");
    ss << std::setw(2) << (int)hardware.rx_data;
    receiver["data_latch"] = ss.str(); ss.str("");
    receiver["bit_index"] = hardware.rx_bit;
    receiver["bit_cycles"] = hardware.rx_bit_cycles;
    receiver["next_sample_cycle"] = hardware.rx_next_cycle;
    receiver["rx_pin_level"] = (hardware.resolved_pins & 0x20) != 0;
    receiver["ready"] = hardware.rx_ready;
    receiver["framing_error"] = hardware.frame_error;
    status["receiver"] = receiver;

    json interrupt;
    interrupt["parallel_latch"] = hardware.parallel_nmi;
    interrupt["serial_latch"] = hardware.serial_nmi;
    interrupt["asserted"] = hardware.nmi_asserted;
    interrupt["parallel_armed"] = hardware.nint_armed;
    interrupt["parallel_arm_delay"] = hardware.nint_arm_delay;
    status["interrupt"] = interrupt;

    json wire;
    ss << std::setw(2) << (int)hardware.local_state.drive_mask;
    wire["local_drive_mask"] = ss.str(); ss.str("");
    ss << std::setw(2) << (int)hardware.local_state.levels;
    wire["local_levels"] = ss.str(); ss.str("");
    ss << std::setw(2) << (int)hardware.remote_state.drive_mask;
    wire["mapped_remote_drive_mask"] = ss.str(); ss.str("");
    ss << std::setw(2) << (int)hardware.remote_state.levels;
    wire["mapped_remote_levels"] = ss.str(); ss.str("");
    ss << std::setw(2) << (int)hardware.resolved_pins;
    wire["resolved_pins"] = ss.str(); ss.str("");
    ss << std::setw(2) << (int)hardware.contention_mask;
    wire["contention_mask"] = ss.str(); ss.str("");
    status["wire"] = wire;
    status["io_cycle"] = hardware.cycle;
    status["link_cycle"] = m_core->GetLinkCableCycles();

    json markiii_status;
    markiii_status["peripheral_attached"] = markiii.peripheral_attached;
    markiii_status["transport_active"] = markiii.transport_active;
    markiii_status["cable_connected"] = markiii.cable_connected;
    ss << std::setw(2) << (int)markiii.control;
    markiii_status["control"] = ss.str(); ss.str("");
    ss << std::setw(2) << (int)markiii.port_a;
    markiii_status["port_a"] = ss.str(); ss.str("");
    ss << std::setw(2) << (int)markiii.port_b;
    markiii_status["port_b"] = ss.str(); ss.str("");
    ss << std::setw(2) << (int)markiii.port_c;
    markiii_status["port_c"] = ss.str(); ss.str("");
    ss << std::setw(2) << (int)markiii.port_c_latch;
    markiii_status["port_c_latch"] = ss.str(); ss.str("");
    markiii_status["selected_row"] = markiii.selected_row;
    ss << std::setw(2) << (int)markiii.local_state.drive_mask;
    markiii_status["local_drive_mask"] = ss.str(); ss.str("");
    ss << std::setw(2) << (int)markiii.local_state.levels;
    markiii_status["local_levels"] = ss.str(); ss.str("");
    ss << std::setw(2) << (int)markiii.remote_state.drive_mask;
    markiii_status["remote_drive_mask"] = ss.str(); ss.str("");
    ss << std::setw(2) << (int)markiii.remote_state.levels;
    markiii_status["remote_levels"] = ss.str(); ss.str("");
    markiii_status["cycle"] = markiii.cycle;
    status["markiii"] = markiii_status;

    const char* mode = "disabled";
    if (link.mode == LinkCableModeConnected)
        mode = "connected";
    else if (link.mode == LinkCableModeFault)
        mode = "fault";

    json transport;
    transport["transport"] = "shared_memory";
    transport["mode"] = mode;
    transport["active"] = link.active;
    transport["cable_connected"] = link.cable_connected;
    transport["session"] = link.session;
    transport["local_peer_id"] = link.local_peer_id;
    transport["peer_count"] = link.peer_count;
    transport["pacing_mode"] = !link.cable_connected ? "local" : (link.pacing_peer ? "leader" : "follower");
    transport["local_hardware_ready"] = link.local_hardware_ready;
    transport["remote_hardware_ready"] = link.remote_hardware_ready;
    transport["protocol"] = protocol;
    transport["remote_protocol"] = remote_protocol;
    transport["local_anchor"] = link.local_anchor;
    transport["bus_anchor"] = link.bus_anchor;
    transport["bus_cycle"] = link.bus_cycle;
    transport["max_lead_cycles"] = LINK_CABLE_MAX_LEAD_CYCLES;
    transport["local_progress"] = link.local_progress;
    transport["local_promise"] = link.local_promise;
    transport["remote_progress"] = link.remote_progress;
    transport["remote_promise"] = link.remote_promise;
    transport["remote_generation"] = link.remote_generation;
    transport["events_published"] = link.events_published;
    transport["events_consumed"] = link.events_consumed;
    transport["state_ring_overruns"] = link.state_ring_overruns;
    transport["baseline_samples"] = link.baseline_samples;
    transport["fence_calls"] = link.fence_calls;
    transport["fence_waits"] = link.fence_waits;
    transport["fence_wait_us"] = link.fence_wait_us;
    transport["fence_wait_max_us"] = link.fence_wait_max_us;
    transport["sync_calls"] = link.sync_calls;
    transport["barrier_waits"] = link.barrier_waits;
    transport["barrier_wait_us"] = link.barrier_wait_us;
    transport["barrier_wait_max_us"] = link.barrier_wait_max_us;
    transport["barrier_wait_over_1ms"] = link.barrier_wait_over_1ms;
    transport["barrier_wait_over_10ms"] = link.barrier_wait_over_10ms;
    transport["barrier_wait_over_50ms"] = link.barrier_wait_over_50ms;
    transport["sync_gap_max_us"] = link.sync_gap_max_us;
    transport["sync_gap_over_50ms"] = link.sync_gap_over_50ms;
    transport["spin_iterations"] = link.spin_iterations;
    transport["sleep_calls"] = link.sleep_calls;
    transport["peer_detaches"] = link.peer_detaches;
    transport["peer_detach_max_age_us"] = link.peer_detach_max_age_us;
    transport["slot_reclaims"] = link.slot_reclaims;
    transport["seqlock_retries"] = link.seqlock_retries;
    transport["attachments"] = link.attachments;
    transport["last_error"] = link.last_error;
    status["link_cable"] = transport;

    return status;
}

json DebugAdapter::ResetLinkCableMetrics()
{
    emu_link_cable_reset_metrics();
    return {{"success", true}};
}

json DebugAdapter::GetScreenshot()
{
    json result;

    if (!m_core || !m_core->GetCartridge()->IsReady())
    {
        result["error"] = "No media loaded";
        return result;
    }

    GS_RuntimeInfo runtime;
    m_core->GetRuntimeInfo(runtime);

    unsigned char* png_buffer = NULL;
    int png_size = emu_get_screenshot_png(&png_buffer);

    if (png_size == 0 || !png_buffer)
    {
        result["error"] = "Failed to capture screenshot";
        return result;
    }

    std::string base64_png = base64_encode(png_buffer, png_size);
    free(png_buffer);

    result["__mcp_image"] = true;
    result["data"] = base64_png;
    result["mimeType"] = "image/png";
    result["width"] = runtime.screen_width;
    result["height"] = runtime.screen_height;

    return result;
}

static const char* const k_video_recording_ratios[] = { "screen", "square", "4:3", "16:9", "16:10" };
static const char* const k_video_recording_qualities[] = { "low", "medium", "high", "lossless", "lossless_compressed" };
static const int k_video_recording_ratio_count = sizeof(k_video_recording_ratios) / sizeof(k_video_recording_ratios[0]);
static const int k_video_recording_quality_count = sizeof(k_video_recording_qualities) / sizeof(k_video_recording_qualities[0]);

static int find_video_recording_option(const std::string& value, const char* const* options, int count)
{
    for (int i = 0; i < count; i++)
    {
        if (value == options[i])
            return i;
    }
    return -1;
}

json DebugAdapter::StartVideoRecording(const std::string& file_path, int scale, const std::string& aspect_ratio, const std::string& quality)
{
    json result;

    if (!m_core || !m_core->GetCartridge()->IsReady())
    {
        result["error"] = "No media loaded";
        Log("[MCP] StartVideoRecording failed: No media loaded");
        return result;
    }

    if (emu_is_video_recording())
    {
        result["error"] = "Video recording is already active";
        return result;
    }

    int ratio = aspect_ratio.empty() ? config_video.recording_ratio : find_video_recording_option(aspect_ratio, k_video_recording_ratios, k_video_recording_ratio_count);
    int quality_index = quality.empty() ? config_video.recording_quality : find_video_recording_option(quality, k_video_recording_qualities, k_video_recording_quality_count);

    if ((scale != 0) && ((scale < 1) || (scale > 20)))
    {
        result["error"] = "Invalid scale";
        return result;
    }

    if ((ratio < 0) || (quality_index < 0))
    {
        result["error"] = "Invalid aspect ratio or quality";
        return result;
    }

    if (scale != 0)
        config_video.recording_scale = scale;
    config_video.recording_ratio = ratio;
    config_video.recording_quality = quality_index;

    if (!gui_action_start_video_recording(file_path.empty() ? NULL : file_path.c_str()))
    {
        result["error"] = "Failed to start video recording";
        Log("[MCP] StartVideoRecording failed: %s", file_path.c_str());
        return result;
    }

    result["success"] = true;
    result["file_path"] = video_recorder_get_file_path();
    result["scale"] = config_video.recording_scale;
    result["aspect_ratio"] = k_video_recording_ratios[config_video.recording_ratio];
    result["quality"] = k_video_recording_qualities[config_video.recording_quality];

    return result;
}

json DebugAdapter::StopVideoRecording()
{
    json result;

    if (!gui_action_stop_video_recording())
    {
        const char* error = video_recorder_get_error();
        result["error"] = error ? error : "Video recording is not active";
        return result;
    }

    result["success"] = true;
    result["file_path"] = video_recorder_get_file_path();
    result["frames"] = video_recorder_get_frame_count();

    return result;
}

json DebugAdapter::StartLoadMedia(const std::string& file_path)
{
    json result;

    if (file_path.empty())
    {
        result["error"] = "File path is required";
        Log("[MCP] LoadMedia failed: File path is required");
        return result;
    }

    if (!gui_load_rom(file_path.c_str(), NULL, gui_RomLoadNoAutoState))
    {
        result["error"] = "Another media load is already in progress";
        Log("[MCP] LoadMedia failed: load already in progress");
        return result;
    }

    result["file_path"] = file_path;

    return result;
}

bool DebugAdapter::IsMediaLoading() const
{
    return gui_is_rom_loading() && emu_is_media_loading();
}

json DebugAdapter::FinishLoadMedia(const std::string& file_path)
{
    json result;

    if (gui_is_rom_loading() && !gui_finish_loading_rom())
    {
        result["error"] = "Failed to load media file";
        Log("[MCP] LoadMedia failed: %s", file_path.c_str());
        return result;
    }

    if (!m_core || !m_core->GetCartridge()->IsReady())
    {
        result["error"] = "Failed to load media file";
        Log("[MCP] LoadMedia failed: %s", file_path.c_str());
        return result;
    }

    result["success"] = true;
    result["file_path"] = file_path;
    result["rom_name"] = m_core->GetCartridge()->GetFileName();
    result["is_game_gear"] = m_core->GetCartridge()->IsGameGear();
    result["is_sg1000"] = m_core->GetCartridge()->IsSG1000();
    result["softpatch_applied"] = m_core->GetCartridge()->IsSoftpatchApplied();
    if (m_core->GetCartridge()->IsSoftpatchApplied())
        result["softpatch_path"] = m_core->GetCartridge()->GetSoftpatchPath();

    return result;
}

json DebugAdapter::LoadSymbols(const std::string& file_path)
{
    json result;

    if (file_path.empty())
    {
        result["error"] = "File path is required";
        Log("[MCP] LoadSymbols failed: File path is required");
        return result;
    }

    gui_debug_load_symbols_file(file_path.c_str());

    result["success"] = true;
    result["file_path"] = file_path;

    return result;
}

json DebugAdapter::ListSaveStateSlots()
{
    json result;
    json slots = json::array();
    json empty_slots = json::array();

    update_savestates_data();

    for (int i = 0; i < 5; i++)
    {
        json slot;
        slot["slot"] = i + 1;

        if (emu_savestates[i].rom_name[0] != 0)
        {
            slot["rom_name"] = emu_savestates[i].rom_name;
            slot["timestamp"] = emu_savestates[i].timestamp;
            slot["version"] = emu_savestates[i].version;
            slot["valid"] = (emu_savestates[i].version >= GS_SAVESTATE_MIN_VERSION && emu_savestates[i].version <= GS_SAVESTATE_VERSION);
            slot["has_screenshot"] = IsValidPointer(emu_savestates_screenshots[i].data);

            if (emu_savestates[i].emu_build[0] != 0)
                slot["emu_build"] = emu_savestates[i].emu_build;

            slots.push_back(slot);
        }
        else
        {
            empty_slots.push_back(i + 1);
        }
    }

    result["current_slot"] = config_emulator.save_slot + 1;
    result["empty_slots"] = empty_slots;
    result["slots"] = slots;

    return result;
}

json DebugAdapter::SelectSaveStateSlot(int slot)
{
    json result;

    if (slot < 1 || slot > 5)
    {
        result["error"] = "Invalid slot number (must be 1-5)";
        Log("[MCP] SelectSaveStateSlot failed: Invalid slot %d", slot);
        return result;
    }

    config_emulator.save_slot = slot - 1;

    result["success"] = true;
    result["slot"] = slot;

    return result;
}

json DebugAdapter::SaveState()
{
    json result;

    if (!m_core || !m_core->GetCartridge()->IsReady())
    {
        result["error"] = "No media loaded";
        Log("[MCP] SaveState failed: No media loaded");
        return result;
    }

    int slot = config_emulator.save_slot + 1;
    emu_save_state_slot(slot);

    result["success"] = true;
    result["slot"] = slot;
    result["rom_name"] = m_core->GetCartridge()->GetFileName();

    return result;
}

json DebugAdapter::LoadState()
{
    json result;

    if (!m_core || !m_core->GetCartridge()->IsReady())
    {
        result["error"] = "No media loaded";
        Log("[MCP] LoadState failed: No media loaded");
        return result;
    }

    int slot = config_emulator.save_slot + 1;

    update_savestates_data();

    if (emu_savestates[config_emulator.save_slot].rom_name[0] == 0)
    {
        result["error"] = "Save state slot is empty";
        Log("[MCP] LoadState failed: Slot %d is empty", slot);
        return result;
    }

    emu_load_state_slot(slot);

    result["success"] = true;
    result["slot"] = slot;

    return result;
}

json DebugAdapter::SaveStateFile(const std::string& file_path)
{
    json result;

    if (file_path.empty())
    {
        result["error"] = "File path is required";
        Log("[MCP] SaveStateFile failed: File path is required");
        return result;
    }

    if (!m_core || !m_core->GetCartridge()->IsReady())
    {
        result["error"] = "No media loaded";
        Log("[MCP] SaveStateFile failed: No media loaded");
        return result;
    }

    if (!m_core->SaveState(file_path.c_str(), -1, false))
    {
        result["error"] = "Failed to save state file";
        Log("[MCP] SaveStateFile failed: %s", file_path.c_str());
        return result;
    }

    result["success"] = true;
    result["file_path"] = file_path;

    return result;
}

json DebugAdapter::LoadStateFile(const std::string& file_path)
{
    json result;

    if (file_path.empty())
    {
        result["error"] = "File path is required";
        Log("[MCP] LoadStateFile failed: File path is required");
        return result;
    }

    if (!m_core || !m_core->GetCartridge()->IsReady())
    {
        result["error"] = "No media loaded";
        Log("[MCP] LoadStateFile failed: No media loaded");
        return result;
    }

    emu_link_cable_stop();
    if (!m_core->LoadState(file_path.c_str()))
    {
        result["error"] = "Failed to load state file";
        Log("[MCP] LoadStateFile failed: %s", file_path.c_str());
        return result;
    }

    emu_debug_state_restored();
    events_sync_input();
    rewind_reset();

    result["success"] = true;
    result["file_path"] = file_path;

    return result;
}

json DebugAdapter::SetFastForwardSpeed(int speed)
{
    json result;

    if (speed < 0 || speed > 4)
    {
        result["error"] = "Invalid speed (must be 0-4: 0=1.5x, 1=2x, 2=2.5x, 3=3x, 4=Unlimited)";
        Log("[MCP] SetFastForwardSpeed failed: Invalid speed %d", speed);
        return result;
    }

    config_emulator.ffwd_speed = speed;

    result["success"] = true;
    result["speed"] = speed;

    const char* speed_names[] = {"1.5x", "2x", "2.5x", "3x", "Unlimited"};
    result["speed_name"] = speed_names[speed];

    return result;
}

json DebugAdapter::ToggleFastForward(bool enabled)
{
    json result;

    config_emulator.ffwd = enabled;
    gui_action_ffwd();

    result["success"] = true;
    result["enabled"] = config_emulator.ffwd;
    result["speed"] = config_emulator.ffwd_speed;

    return result;
}

json DebugAdapter::GetRewindStatus()
{
    json result;

    result["enabled"] = config_rewind.enabled;
    result["snapshot_count"] = rewind_get_snapshot_count();
    result["capacity"] = rewind_get_capacity();
    result["frames_per_snapshot"] = rewind_get_frames_per_snapshot();
    result["buffer_seconds"] = config_rewind.buffer_seconds;

    int fps = rewind_get_frames_per_snapshot();
    if (fps < 1)
        fps = 1;

    result["buffered_seconds"] = (double)(rewind_get_snapshot_count() * fps) / 60.0;

    return result;
}

json DebugAdapter::RewindSeek(int snapshot)
{
    if (emu_link_cable_is_active())
        return {{"error", "Rewind is disabled while a link cable is active"}};

    bool paused = emu_is_paused() || emu_is_debug_idle();

    if (!paused)
        return {{"error", "Pause the emulator before seeking the rewind buffer"}};

    int count = rewind_get_snapshot_count();

    if (count == 0)
        return {{"error", "No rewind snapshots available"}};

    if (snapshot < 1 || snapshot > count)
        return {{"error", "Snapshot out of range (1-" + std::to_string(count) + ")"}};

    int age = count - snapshot;

    if (!gui_debug_rewind_seek(age))
        return {{"error", "Failed to load snapshot"}};

    Processor* cpu = m_core->GetProcessor();
    u16 pc = cpu->GetState()->PC->GetValue();

    std::ostringstream ss;
    ss << std::hex << std::uppercase << std::setfill('0') << std::setw(4) << pc;

    int fps = rewind_get_frames_per_snapshot();
    if (fps < 1)
        fps = 1;

    json result;
    result["success"] = true;
    result["snapshot"] = snapshot;
    result["total"] = count;
    result["age_seconds"] = (double)(age * fps) / 60.0;
    result["pc"] = ss.str();
    return result;
}

json DebugAdapter::ControllerButton(int player, const std::string& button, const std::string& action)
{
    json result;

    if (action != "press" && action != "release" && action != "press_and_release")
    {
        result["error"] = "Invalid action (must be: press, release, press_and_release)";
        return result;
    }

    if (player < 1 || player > 2)
    {
        result["error"] = "Invalid player number (must be 1-2)";
        return result;
    }
    GS_Joypads joypad = static_cast<GS_Joypads>(player - 1);

    std::string button_lower = button;
    std::transform(button_lower.begin(), button_lower.end(), button_lower.begin(), ::tolower);

    GS_Keys key = Key_None;
    if (button_lower == "up") key = Key_Up;
    else if (button_lower == "down") key = Key_Down;
    else if (button_lower == "left") key = Key_Left;
    else if (button_lower == "right") key = Key_Right;
    else if (button_lower == "1") key = Key_1;
    else if (button_lower == "2") key = Key_2;
    else if (button_lower == "start") key = Key_Start;
    else
    {
        result["error"] = "Invalid button name";
        return result;
    }

    if (action == "press")
    {
        emu_key_pressed(joypad, key);
    }
    else if (action == "release")
    {
        emu_key_released(joypad, key);
    }
    else if (action == "press_and_release")
    {
        emu_key_pressed(joypad, key);
        result["__delayed_release"] = true;
    }

    result["success"] = true;
    result["player"] = player;
    result["button"] = button;
    result["action"] = action;

    return result;
}

json DebugAdapter::MarkIIIKey(const std::string& key, const std::string& action)
{
    json result;

    if (action != "press" && action != "release")
    {
        result["error"] = "Invalid action (must be: press, release)";
        return result;
    }

    std::string key_lower = key;
    std::transform(key_lower.begin(), key_lower.end(), key_lower.begin(), ::tolower);

    GS_MarkIII_Key markiii_key;

    if (key_lower == "1")
        markiii_key = MarkIIIKey1;
    else if (key_lower == "2")
        markiii_key = MarkIIIKey2;
    else if (key_lower == "space")
        markiii_key = MarkIIIKeySpace;
    else if (key_lower == "return" || key_lower == "cr")
        markiii_key = MarkIIIKeyReturn;
    else
    {
        result["error"] = "Invalid Mark III key";
        return result;
    }

    if (action == "press")
    {
        if (!m_core || m_core->GetLinkCableProtocol() != LinkCableProtocolMarkIII)
        {
            result["error"] = "Mark III link keyboard is not active";
            return result;
        }

        emu_markiii_key_pressed(markiii_key);
    }
    else
    {
        emu_markiii_key_released(markiii_key);
    }

    result["success"] = true;
    result["key"] = key_lower;
    result["action"] = action;
    return result;
}

json DebugAdapter::GetInputState()
{
    static const char* button_names[] = {"up", "down", "left", "right", "1", "2", "start"};
    static const GS_Keys button_keys[] = {Key_Up, Key_Down, Key_Left, Key_Right, Key_1, Key_2, Key_Start};

    json players = json::array();
    Input* input = m_core->GetInput();

    for (int player = 0; player < 2; player++)
    {
        json pressed = json::array();
        GS_Joypads joypad = static_cast<GS_Joypads>(player);

        for (size_t i = 0; i < sizeof(button_keys) / sizeof(button_keys[0]); i++)
        {
            if (input->IsKeyPressed(joypad, button_keys[i]))
                pressed.push_back(button_names[i]);
        }

        players.push_back({{"player", player + 1}, {"pressed", pressed}});
    }

    return {{"players", players}};
}

json DebugAdapter::ListSprites()
{
    json result;

    if (!m_core || !m_core->GetCartridge()->IsReady())
    {
        result["error"] = "No media loaded";
        return result;
    }

    Video* video = m_core->GetVideo();
    u8* vram = video->GetVRAM();
    u8* regs = video->GetRegisters();

    bool isSG1000 = video->IsSG1000Mode();
    int sprite_width, sprite_height;
    emu_get_sprite_size(&sprite_width, &sprite_height);
    std::string sprite_size = std::to_string(sprite_width) + "x" + std::to_string(sprite_height);

    json sprites = json::array();

    if (isSG1000)
    {
        u16 sat_addr = (regs[5] & 0x7F) << 7;

        for (int s = 0; s < 32; s++)
        {
            u8 y = vram[sat_addr + s * 4];
            if (y == 0xD0) break;
            u8 x = vram[sat_addr + s * 4 + 1];
            u8 pattern = vram[sat_addr + s * 4 + 2];
            u8 color_ec = vram[sat_addr + s * 4 + 3];

            json sprite_info;
            sprite_info["index"] = s;
            sprite_info["x"] = (int)x;
            sprite_info["y"] = (int)y;
            sprite_info["pattern"] = (int)pattern;
            sprite_info["color"] = (int)(color_ec & 0x0F);
            sprite_info["early_clock"] = (color_ec & 0x80) != 0;
            sprite_info["size"] = sprite_size;

            sprites.push_back(sprite_info);
        }
    }
    else
    {
        u16 sat_addr = (regs[5] & 0x7E) << 7;

        for (int s = 0; s < 64; s++)
        {
            u8 y = vram[sat_addr + s];
            if (y == 0xD0 && !video->IsExtendedMode224()) break;

            u8 x = vram[sat_addr + 0x80 + s * 2];
            u8 pattern = vram[sat_addr + 0x80 + s * 2 + 1];

            json sprite_info;
            sprite_info["index"] = s;
            sprite_info["x"] = (int)x;
            sprite_info["y"] = (int)y + 1;
            sprite_info["pattern"] = (int)pattern;
            sprite_info["size"] = sprite_size;

            sprites.push_back(sprite_info);
        }
    }

    result["sprites"] = sprites;

    return result;
}

json DebugAdapter::GetSpriteImage(int sprite_index, bool checkerboard)
{
    json result;

    if (!m_core || !m_core->GetCartridge()->IsReady())
    {
        result["error"] = "No media loaded";
        return result;
    }

    int sprite_count = emu_get_sprite_count();

    if (sprite_index < 0 || sprite_index >= sprite_count)
    {
        result["error"] = "Invalid sprite index (must be 0-" + std::to_string(sprite_count - 1) + ")";
        return result;
    }

    unsigned char* png_buffer = NULL;
    int png_size = emu_get_sprite_png(sprite_index, checkerboard, &png_buffer);

    if (png_size == 0 || !png_buffer)
    {
        result["error"] = "Failed to capture sprite";
        return result;
    }

    int width, height;
    emu_get_sprite_size(&width, &height);

    std::string base64_png = base64_encode(png_buffer, png_size);
    free(png_buffer);

    result["__mcp_image"] = true;
    result["data"] = base64_png;
    result["mimeType"] = "image/png";
    result["width"] = width;
    result["height"] = height;
    result["sprite_index"] = sprite_index;

    return result;
}

// Disassembler operations

json DebugAdapter::RunToAddress(u16 address)
{
    json result;

    if (!m_core || !m_core->GetCartridge()->IsReady())
    {
        result["error"] = "No media loaded";
        return result;
    }

    emu_debug_enable();
    gui_debug_runto_address(address);

    result["success"] = true;
    result["address"] = address;

    return result;
}

json DebugAdapter::AddDisassemblerBookmark(u16 address, const std::string& name)
{
    json result;

    if (!m_core || !m_core->GetCartridge()->IsReady())
    {
        result["error"] = "No media loaded";
        return result;
    }

    gui_debug_add_disassembler_bookmark(address, name.c_str());

    result["success"] = true;
    result["address"] = address;
    result["name"] = name.empty() ? "auto-generated" : name;

    return result;
}

json DebugAdapter::RemoveDisassemblerBookmark(u16 address)
{
    json result;

    if (!m_core || !m_core->GetCartridge()->IsReady())
    {
        result["error"] = "No media loaded";
        return result;
    }

    gui_debug_remove_disassembler_bookmark(address);

    result["success"] = true;
    result["address"] = address;

    return result;
}

json DebugAdapter::AddSymbol(u8 bank, u16 address, const std::string& name)
{
    json result;

    if (!m_core || !m_core->GetCartridge()->IsReady())
    {
        result["error"] = "No media loaded";
        return result;
    }

    char symbol[128];
    snprintf(symbol, sizeof(symbol), "%02X:%04X %s", bank, address, name.c_str());
    gui_debug_add_symbol(symbol);

    result["success"] = true;
    result["bank"] = bank;
    result["address"] = address;
    result["name"] = name;

    return result;
}

json DebugAdapter::RemoveSymbol(u8 bank, u16 address)
{
    json result;

    if (!m_core || !m_core->GetCartridge()->IsReady())
    {
        result["error"] = "No media loaded";
        return result;
    }

    gui_debug_remove_symbol(bank, address);

    result["success"] = true;
    result["bank"] = bank;
    result["address"] = address;

    return result;
}

// Memory editor operations

json DebugAdapter::SelectMemoryRange(int editor, int start_address, int end_address)
{
    json result;

    if (!m_core || !m_core->GetCartridge()->IsReady())
    {
        result["error"] = "No media loaded";
        return result;
    }

    if (editor < 0 || editor >= MEMORY_EDITOR_MAX)
    {
        result["error"] = "Invalid editor number";
        return result;
    }

    MemoryAreaInfo info = GetMemoryAreaInfo(editor);
    if (!IsValidPointer(info.data) || info.size == 0)
    {
        result["error"] = "Memory area unavailable";
        return result;
    }

    u32 display_base = GetMemoryAreaDisplayBase(editor);
    u32 start_offset = 0;
    u32 end_offset = 0;
    if (!NormalizeMemoryAreaAddress(info, display_base, (u32)start_address, &start_offset) ||
        !NormalizeMemoryAreaAddress(info, display_base, (u32)end_address, &end_offset))
    {
        result["error"] = "Selection range outside memory area";
        return result;
    }

    if (start_offset > end_offset)
        std::swap(start_offset, end_offset);

    u32 display_start = display_base + start_offset;
    u32 display_end = display_base + end_offset;

    if (!gui_debug_memory_select_range(editor, (int)display_start, (int)display_end))
    {
        result["error"] = "Unable to apply memory selection";
        return result;
    }

    int actual_start = -1;
    int actual_end = -1;
    gui_debug_memory_get_selection(editor, &actual_start, &actual_end);
    if (actual_start < 0 || actual_end < actual_start || (u32)actual_end >= info.size)
    {
        result["error"] = "Unable to read applied memory selection";
        return result;
    }

    u32 actual_display_start = display_base + (u32)actual_start;
    u32 actual_display_end = display_base + (u32)actual_end;

    std::ostringstream start_ss, end_ss;
    start_ss << std::hex << std::uppercase << std::setfill('0') << std::setw(4) << actual_display_start;
    end_ss << std::hex << std::uppercase << std::setfill('0') << std::setw(4) << actual_display_end;

    result["success"] = true;
    result["area"] = editor;
    result["start_address"] = start_ss.str();
    result["end_address"] = end_ss.str();

    return result;
}

json DebugAdapter::SetMemorySelectionValue(int editor, u8 value)
{
    json result;

    if (!m_core || !m_core->GetCartridge()->IsReady())
    {
        result["error"] = "No media loaded";
        return result;
    }

    if (editor < 0 || editor >= MEMORY_EDITOR_MAX)
    {
        result["error"] = "Invalid editor number";
        return result;
    }

    gui_debug_memory_set_selection_value(editor, value);

    result["success"] = true;
    result["editor"] = editor;
    result["value"] = value;

    return result;
}

json DebugAdapter::AddMemoryBookmark(int editor, int address, const std::string& name)
{
    json result;

    if (!m_core || !m_core->GetCartridge()->IsReady())
    {
        result["error"] = "No media loaded";
        return result;
    }

    if (editor < 0 || editor >= MEMORY_EDITOR_MAX)
    {
        result["error"] = "Invalid editor number";
        return result;
    }

    gui_debug_memory_add_bookmark(editor, address, name.c_str());

    result["success"] = true;
    result["editor"] = editor;
    result["address"] = address;
    result["name"] = name.empty() ? "auto-generated" : name;

    return result;
}

json DebugAdapter::RemoveMemoryBookmark(int editor, int address)
{
    json result;

    if (!m_core || !m_core->GetCartridge()->IsReady())
    {
        result["error"] = "No media loaded";
        return result;
    }

    if (editor < 0 || editor >= MEMORY_EDITOR_MAX)
    {
        result["error"] = "Invalid editor number";
        return result;
    }

    gui_debug_memory_remove_bookmark(editor, address);

    result["success"] = true;
    result["editor"] = editor;
    result["address"] = address;

    return result;
}

json DebugAdapter::AddMemoryWatch(int editor, int address, const std::string& notes, int size)
{
    json result;

    if (!m_core || !m_core->GetCartridge()->IsReady())
    {
        result["error"] = "No media loaded";
        return result;
    }

    if (editor < 0 || editor >= MEMORY_EDITOR_MAX)
    {
        result["error"] = "Invalid editor number";
        return result;
    }

    MemoryAreaInfo info = GetMemoryAreaInfo(editor);
    u32 display_base = GetMemoryAreaDisplayBase(editor);
    if (!MemoryAreaContainsDisplayAddress(info, display_base, (u32)address))
    {
        result["error"] = "Watch address outside memory area";
        return result;
    }

    if (!gui_debug_memory_add_watch(editor, address, notes.c_str(), size))
    {
        result["error"] = "Unable to add memory watch";
        return result;
    }

    result["success"] = true;
    result["editor"] = editor;
    result["address"] = address;
    result["notes"] = notes;
    result["size"] = size;

    return result;
}

json DebugAdapter::RemoveMemoryWatch(int editor, int address)
{
    json result;

    if (!m_core || !m_core->GetCartridge()->IsReady())
    {
        result["error"] = "No media loaded";
        return result;
    }

    if (editor < 0 || editor >= MEMORY_EDITOR_MAX)
    {
        result["error"] = "Invalid editor number";
        return result;
    }

    gui_debug_memory_remove_watch(editor, address);

    result["success"] = true;
    result["editor"] = editor;
    result["address"] = address;

    return result;
}

json DebugAdapter::ListDisassemblerBookmarks()
{
    json result;

    if (!m_core || !m_core->GetCartridge()->IsReady())
    {
        result["error"] = "No media loaded";
        return result;
    }

    void* bookmarks_ptr = NULL;
    int count = gui_debug_get_disassembler_bookmarks(&bookmarks_ptr);

    std::vector<DisassemblerBookmark>* bookmarks = (std::vector<DisassemblerBookmark>*)bookmarks_ptr;

    json bookmarks_array = json::array();

    if (bookmarks)
    {
        for (const DisassemblerBookmark& bookmark : *bookmarks)
        {
            json bookmark_obj;

            std::ostringstream addr_ss;
            addr_ss << std::hex << std::uppercase << std::setfill('0') << std::setw(4) << bookmark.address;
            bookmark_obj["address"] = addr_ss.str();
            bookmark_obj["name"] = bookmark.name;

            bookmarks_array.push_back(bookmark_obj);
        }
    }

    result["bookmarks"] = bookmarks_array;
    result["count"] = count;

    return result;
}

json DebugAdapter::ListSymbols()
{
    json result;

    if (!m_core || !m_core->GetCartridge()->IsReady())
    {
        result["error"] = "No media loaded";
        return result;
    }

    void* symbols_ptr = NULL;
    gui_debug_get_symbols(&symbols_ptr);

    DebugSymbol*** fixed_symbols = (DebugSymbol***)symbols_ptr;

    json symbols_array = json::array();

    if (fixed_symbols)
    {
        for (int bank = 0; bank < 0x100; bank++)
        {
            if (!fixed_symbols[bank])
                continue;

            for (int address = 0; address < 0x10000; address++)
            {
                if (fixed_symbols[bank][address])
                {
                    json symbol_obj;

                    std::ostringstream bank_ss, addr_ss;
                    bank_ss << std::hex << std::uppercase << std::setfill('0') << std::setw(2) << bank;
                    addr_ss << std::hex << std::uppercase << std::setfill('0') << std::setw(4) << address;

                    symbol_obj["bank"] = bank_ss.str();
                    symbol_obj["address"] = addr_ss.str();
                    symbol_obj["name"] = fixed_symbols[bank][address]->text;

                    symbols_array.push_back(symbol_obj);
                }
            }
        }
    }

    result["symbols"] = symbols_array;
    result["count"] = symbols_array.size();

    return result;
}

json DebugAdapter::LookupSymbolByName(const std::string& name)
{
    json result;

    if (!m_core || !m_core->GetCartridge()->IsReady())
    {
        result["error"] = "No media loaded";
        return result;
    }

    std::vector<DebugSymbol*> symbols;
    gui_debug_find_symbols(name.c_str(), symbols);

    json matches = json::array();
    for (size_t i = 0; i < symbols.size(); i++)
    {
        std::ostringstream bank_ss, address_ss;
        bank_ss << std::hex << std::uppercase << std::setfill('0') << std::setw(2) << symbols[i]->bank;
        address_ss << std::hex << std::uppercase << std::setfill('0') << std::setw(4) << symbols[i]->address;

        matches.push_back({
            {"bank", bank_ss.str()},
            {"address", address_ss.str()},
            {"name", symbols[i]->text}
        });
    }

    result["matches"] = matches;
    result["count"] = matches.size();
    return result;
}

json DebugAdapter::LookupSymbolAtAddress(u8 bank, u16 address)
{
    json result;

    if (!m_core || !m_core->GetCartridge()->IsReady())
    {
        result["error"] = "No media loaded";
        return result;
    }

    std::ostringstream bank_ss, address_ss;
    bank_ss << std::hex << std::uppercase << std::setfill('0') << std::setw(2) << (int)bank;
    address_ss << std::hex << std::uppercase << std::setfill('0') << std::setw(4) << address;

    DebugSymbol* symbol = gui_debug_get_symbol(bank, address);
    result["found"] = IsValidPointer(symbol);
    result["bank"] = bank_ss.str();
    result["address"] = address_ss.str();

    if (IsValidPointer(symbol))
        result["name"] = symbol->text;

    return result;
}

json DebugAdapter::ListCallStack()
{
    json result;

    if (!m_core || !m_core->GetCartridge()->IsReady())
    {
        result["error"] = "No media loaded";
        return result;
    }

    Memory* memory = m_core->GetMemory();
    Processor* processor = m_core->GetProcessor();
    std::stack<Processor::GS_CallStackEntry> temp_stack = *processor->GetDisassemblerCallStack();

    void* symbols_ptr = NULL;
    gui_debug_get_symbols(&symbols_ptr);
    DebugSymbol*** fixed_symbols = (DebugSymbol***)symbols_ptr;

    json stack_array = json::array();

    while (!temp_stack.empty())
    {
        Processor::GS_CallStackEntry entry = temp_stack.top();
        temp_stack.pop();

        json entry_obj;

        std::ostringstream dest_ss, src_ss, back_ss;
        dest_ss << "$" << std::hex << std::uppercase << std::setfill('0') << std::setw(4) << entry.dest;
        src_ss << "$" << std::hex << std::uppercase << std::setfill('0') << std::setw(4) << entry.src;
        back_ss << "$" << std::hex << std::uppercase << std::setfill('0') << std::setw(4) << entry.back;

        entry_obj["function"] = dest_ss.str();
        entry_obj["source"] = src_ss.str();
        entry_obj["return"] = back_ss.str();

        GS_Disassembler_Record* record = memory->GetDisassemblerRecord(entry.dest);
        if (IsValidPointer(record) && record->name[0] != 0)
        {
            if (fixed_symbols && fixed_symbols[record->bank] && fixed_symbols[record->bank][entry.dest])
            {
                entry_obj["symbol"] = fixed_symbols[record->bank][entry.dest]->text;
            }
        }

        stack_array.push_back(entry_obj);
    }

    result["stack"] = stack_array;
    result["depth"] = stack_array.size();

    return result;
}

json DebugAdapter::ListMemoryBookmarks(int area)
{
    json result;

    if (!m_core || !m_core->GetCartridge()->IsReady())
    {
        result["error"] = "No media loaded";
        return result;
    }

    if (area < 0 || area >= MEMORY_EDITOR_MAX)
    {
        result["error"] = "Invalid area number";
        return result;
    }

    void* bookmarks_ptr = NULL;
    int count = gui_debug_memory_get_bookmarks(area, &bookmarks_ptr);

    std::vector<MemEditor::Bookmark>* bookmarks = (std::vector<MemEditor::Bookmark>*)bookmarks_ptr;

    json bookmarks_array = json::array();

    if (bookmarks)
    {
        for (const MemEditor::Bookmark& bookmark : *bookmarks)
        {
            json bookmark_obj;

            std::ostringstream addr_ss;
            addr_ss << std::hex << std::uppercase << std::setfill('0') << std::setw(4) << bookmark.address;
            bookmark_obj["address"] = addr_ss.str();
            bookmark_obj["name"] = bookmark.name;

            bookmarks_array.push_back(bookmark_obj);
        }
    }

    result["area"] = area;
    result["bookmarks"] = bookmarks_array;
    result["count"] = count;

    return result;
}

json DebugAdapter::ListMemoryWatches(int area)
{
    json result;

    if (!m_core || !m_core->GetCartridge()->IsReady())
    {
        result["error"] = "No media loaded";
        return result;
    }

    if (area < 0 || area >= MEMORY_EDITOR_MAX)
    {
        result["error"] = "Invalid area number";
        return result;
    }

    void* watches_ptr = NULL;
    int count = gui_debug_memory_get_watches(area, &watches_ptr);

    std::vector<MemEditor::Watch>* watches = (std::vector<MemEditor::Watch>*)watches_ptr;

    json watches_array = json::array();

    if (watches)
    {
        const char* size_names[] = {"8", "16", "24", "32"};
        const char* format_names[] = {"hex", "binary", "decimal_unsigned", "decimal_signed"};

        for (const MemEditor::Watch& watch : *watches)
        {
            json watch_obj;

            std::ostringstream addr_ss;
            addr_ss << std::hex << std::uppercase << std::setfill('0') << std::setw(4) << watch.address;
            watch_obj["address"] = addr_ss.str();
            watch_obj["notes"] = watch.notes;

            int size_idx = (watch.size >= 0 && watch.size <= 3) ? watch.size : 0;
            int fmt_idx = (watch.format >= 0 && watch.format <= 3) ? watch.format : 0;
            watch_obj["size"] = size_names[size_idx];
            watch_obj["format"] = format_names[fmt_idx];

            watches_array.push_back(watch_obj);
        }
    }

    result["area"] = area;
    result["watches"] = watches_array;
    result["count"] = count;

    return result;
}

json DebugAdapter::GetMemorySelection(int area)
{
    json result;

    if (!m_core || !m_core->GetCartridge()->IsReady())
    {
        result["error"] = "No media loaded";
        return result;
    }

    if (area < 0 || area >= MEMORY_EDITOR_MAX)
    {
        result["error"] = "Invalid area number";
        return result;
    }

    int start = -1;
    int end = -1;
    gui_debug_memory_get_selection(area, &start, &end);

    result["area"] = area;

    if (start >= 0 && end >= 0 && start <= end)
    {
        std::ostringstream start_ss, end_ss;
        start_ss << std::hex << std::uppercase << std::setfill('0') << std::setw(4) << start;
        end_ss << std::hex << std::uppercase << std::setfill('0') << std::setw(4) << end;

        result["selected"] = true;
        result["start"] = start_ss.str();
        result["end"] = end_ss.str();
        result["size"] = end - start + 1;
    }
    else
    {
        result["selected"] = false;
        result["size"] = 0;
    }

    return result;
}

json DebugAdapter::MemorySearchCapture(int area)
{
    json result;

    if (!m_core || !m_core->GetCartridge()->IsReady())
    {
        result["error"] = "No media loaded";
        return result;
    }

    if (area < 0 || area >= MEMORY_EDITOR_MAX)
    {
        result["error"] = "Invalid area number";
        return result;
    }

    gui_debug_memory_search_capture(area);

    result["success"] = true;
    result["area"] = area;

    return result;
}

json DebugAdapter::MemorySearch(int area, const std::string& op, const std::string& compare_type, int compare_value, const std::string& data_type)
{
    json result;

    if (!m_core || !m_core->GetCartridge()->IsReady())
    {
        result["error"] = "No media loaded";
        return result;
    }

    if (area < 0 || area >= MEMORY_EDITOR_MAX)
    {
        result["error"] = "Invalid area number";
        return result;
    }

    int op_index = 0;
    if (op == "<") op_index = 0;
    else if (op == ">") op_index = 1;
    else if (op == "==") op_index = 2;
    else if (op == "!=") op_index = 3;
    else if (op == "<=") op_index = 4;
    else if (op == ">=") op_index = 5;
    else
    {
        result["error"] = "Invalid operator";
        return result;
    }

    int compare_type_index = 0;
    if (compare_type == "previous") compare_type_index = 0;
    else if (compare_type == "value") compare_type_index = 1;
    else if (compare_type == "address") compare_type_index = 2;
    else
    {
        result["error"] = "Invalid compare_type";
        return result;
    }

    if (compare_type_index == 2)
    {
        MemoryAreaInfo info = GetMemoryAreaInfo(area);
        u32 display_base = GetMemoryAreaDisplayBase(area);
        u32 compare_offset = 0;
        if (!NormalizeMemoryAreaAddress(info, display_base, (u32)compare_value, &compare_offset))
        {
            result["error"] = "Compare address outside memory area";
            return result;
        }

        compare_value = (int)compare_offset;
    }

    int data_type_index = 0;
    if (data_type == "hex") data_type_index = 0;
    else if (data_type == "signed") data_type_index = 1;
    else if (data_type == "unsigned") data_type_index = 2;
    else
    {
        result["error"] = "Invalid data_type";
        return result;
    }

    void* results_ptr = NULL;
    int count = gui_debug_memory_search(area, op_index, compare_type_index, compare_value, data_type_index, &results_ptr);

    result["area"] = area;
    result["count"] = count;
    result["fields"] = json::array({"address", "value", "previous"});
    result["results"] = json::array();

    if (count > 0 && results_ptr != NULL)
    {
        std::vector<MemEditor::Search>* results = (std::vector<MemEditor::Search>*)results_ptr;

        int max_results = (count > 1000) ? 1000 : count;

        for (int i = 0; i < max_results; i++)
        {
            MemEditor::Search& search = (*results)[i];
            json item = json::array();

            std::ostringstream addr_ss;
            addr_ss << std::hex << std::uppercase << std::setfill('0') << std::setw(4) << search.address;

            item.push_back(addr_ss.str());
            item.push_back(search.value);
            item.push_back(search.prev_value);

            result["results"].push_back(item);
        }

        if (count > 1000)
        {
            result["total_matches"] = count;
        }
    }

    return result;
}

json DebugAdapter::MemoryFind(int area, const std::string& value, bool text, bool case_sensitive)
{
    json result;

    if (!m_core || !m_core->GetCartridge()->IsReady())
    {
        result["error"] = "No media loaded";
        return result;
    }

    if (area < 0 || area >= MEMORY_EDITOR_MAX)
    {
        result["error"] = "Invalid area number";
        return result;
    }

    if (value.empty())
    {
        result["error"] = text ? "text is empty" : "hex_bytes is empty";
        return result;
    }

    int addresses[100];
    int count = gui_debug_memory_find(area, value.c_str(), text, case_sensitive, addresses, 100);

    if (count < 0)
    {
        if (text)
            result["error"] = "text must not exceed 512 bytes";
        else
            result["error"] = "hex_bytes must contain valid hex byte pairs";
        return result;
    }

    result["area"] = area;
    result["count"] = count;
    result["addresses"] = json::array();

    int max_results = (count > 100) ? 100 : count;

    for (int i = 0; i < max_results; i++)
    {
        std::ostringstream addr_ss;
        addr_ss << std::hex << std::uppercase << std::setfill('0') << std::setw(4) << addresses[i];
        result["addresses"].push_back(addr_ss.str());
    }

    if (count > 100)
    {
        result["total_matches"] = count;
    }

    return result;
}

json DebugAdapter::GetTraceLog(s64 start, int count)
{
    json result;
    const char* stop_reason = gui_debug_trace_logger_get_stop_reason();
    result["enabled"] = gui_debug_trace_logger_is_enabled();

    if (IsValidPointer(stop_reason))
        result["stopped_by"] = stop_reason;


    TraceLogger* tl = m_core->GetTraceLogger();
    if (!tl)
    {
        result["error"] = "Trace logger not available";
        return result;
    }

    u32 retained = tl->GetCount();
    u64 total = tl->GetSequence();
    u64 oldest = total - retained;

    if (count < 1) count = 100;
    if (count > 1000) count = 1000;

    u64 actual_start;
    bool overrun = false;
    if (start < 0)
    {
        u64 tail = (u64)(-(start + 1)) + 1;
        actual_start = (total - oldest > tail) ? (total - tail) : oldest;
    }
    else
    {
        actual_start = (u64)start;
        if (actual_start < oldest)
        {
            actual_start = oldest;
            overrun = true;
        }
    }

    if (actual_start >= total)
    {
        result["total_entries"] = retained;
        result["total_logged"] = total;
        result["oldest_sequence"] = oldest;
        result["start"] = actual_start;
        result["next_sequence"] = actual_start;
        result["count"] = 0;
        result["overrun"] = overrun;
        result["lines"] = json::array();
        return result;
    }

    u32 actual_count = (u32)count;
    if ((u64)actual_count > total - actual_start)
        actual_count = (u32)(total - actual_start);
    u32 buffer_start = (u32)(actual_start - oldest);

    json lines = json::array();
    for (u32 i = 0; i < actual_count; i++)
    {
        const GS_Trace_Entry& entry = tl->GetEntry(buffer_start + i);
        char buf[GS_TRACE_FORMAT_BUFFER_SIZE];

        GS_Trace_Format_Options options = {};
        options.bank = true;
        options.registers = true;
        options.flags = true;
        options.bytes = true;
        options.cycles = true;
        if (buffer_start + i > 0)
            options.previous = &tl->GetEntry(buffer_start + i - 1);
        trace_logger_format_entry(entry, options, buf, sizeof(buf));
        lines.push_back(buf);
    }

    result["total_entries"] = retained;
    result["total_logged"] = total;
    result["oldest_sequence"] = oldest;
    result["start"] = actual_start;
    result["next_sequence"] = actual_start + actual_count;
    result["count"] = actual_count;
    result["overrun"] = overrun;
    result["lines"] = lines;
    return result;
}

json DebugAdapter::SetTraceLog(const json& arguments)
{
    static const char* const k_vblank_watch_operations[] = { "read", "write", "read_write" };
    json result;

    TraceLogger* tl = m_core->GetTraceLogger();
    if (!tl)
    {
        result["error"] = "Trace logger not available";
        return result;
    }

    bool enabled = arguments["enabled"].get<bool>();
    if (!enabled)
    {
        if (!gui_debug_trace_logger_stop())
            return {{"error", "Unable to stop trace logger cleanly"}};
        result["status"] = "stopped";
        result["total_entries"] = tl->GetCount();
        return result;
    }

    u32 flags = 0;
    u32 masks[TRACE_TYPE_COUNT] = {};
    json filters = arguments.contains("filters") ? arguments["filters"] : json::array({"cpu.instructions", "cpu.interrupts"});
    if (filters.empty())
        return {{"error", "filters must not be empty"}};
    for (size_t i = 0; i < filters.size(); i++)
    {
        for (size_t j = i + 1; j < filters.size(); j++)
        {
            if (filters[i] == filters[j])
                return {{"error", "filters must contain unique values"}};
        }
    }
    for (json::const_iterator it = filters.begin(); it != filters.end(); ++it)
    {
        std::string filter = it->get<std::string>();
        if (filter == "cpu.instructions") flags |= TRACE_FLAG_CPU;
        else if (filter == "cpu.interrupts") flags |= TRACE_FLAG_CPU_IRQ;
        else if (filter == "vdp.registers") { flags |= TRACE_FLAG_VDP; masks[TRACE_VDP] |= TRACE_VDP_EVENT_REGISTERS; }
        else if (filter == "vdp.interrupts") { flags |= TRACE_FLAG_VDP; masks[TRACE_VDP] |= TRACE_VDP_EVENT_INTERRUPTS; }
        else if (filter == "vdp.status") { flags |= TRACE_FLAG_VDP; masks[TRACE_VDP] |= TRACE_VDP_EVENT_STATUS; }
        else if (filter == "vdp.sprites") { flags |= TRACE_FLAG_VDP; masks[TRACE_VDP] |= TRACE_VDP_EVENT_SPRITES; }
        else if (filter == "vdp.sprite_budget") { flags |= TRACE_FLAG_VDP; masks[TRACE_VDP] |= TRACE_VDP_EVENT_SPRITE_BUDGET; }
        else if (filter == "vdp.sprite_limit") { flags |= TRACE_FLAG_VDP; masks[TRACE_VDP] |= TRACE_VDP_EVENT_SPRITE_LIMIT; }
        else if (filter == "vdp.missed_vblank") { flags |= TRACE_FLAG_VDP; masks[TRACE_VDP] |= TRACE_VDP_EVENT_MISSED_VBLANK; }
        else if (filter == "vdp.state") { flags |= TRACE_FLAG_VDP; masks[TRACE_VDP] |= TRACE_VDP_EVENT_STATE; }
        else if (filter == "vdp.data") { flags |= TRACE_FLAG_VDP; masks[TRACE_VDP] |= TRACE_VDP_EVENT_DATA; }
        else if (filter == "vdp.cram") { flags |= TRACE_FLAG_VDP; masks[TRACE_VDP] |= TRACE_VDP_EVENT_CRAM; }
        else if (filter == "input.reads") { flags |= TRACE_FLAG_INPUT; masks[TRACE_INPUT] |= TRACE_INPUT_EVENT_READS; }
        else if (filter == "input.changes") { flags |= TRACE_FLAG_INPUT; masks[TRACE_INPUT] |= TRACE_INPUT_EVENT_CHANGES; }
        else if (filter == "io.control") { flags |= TRACE_FLAG_IO; masks[TRACE_IO] |= TRACE_IO_EVENT_CONTROL; }
        else if (filter == "io.counters") { flags |= TRACE_FLAG_IO; masks[TRACE_IO] |= TRACE_IO_EVENT_COUNTERS; }
        else if (filter == "io.gamegear") { flags |= TRACE_FLAG_IO; masks[TRACE_IO] |= TRACE_IO_EVENT_GAMEGEAR; }
        else if (filter == "geartogear.cable")
        {
            flags |= TRACE_FLAG_GEARTOGEAR;
            masks[TRACE_GEARTOGEAR] |= TRACE_GEARTOGEAR_EVENT_CABLE;
        }
        else if (filter == "geartogear.transfers")
        {
            flags |= TRACE_FLAG_GEARTOGEAR;
            masks[TRACE_GEARTOGEAR] |= TRACE_GEARTOGEAR_EVENT_TRANSFERS;
        }
        else if (filter == "geartogear.interrupts")
        {
            flags |= TRACE_FLAG_GEARTOGEAR;
            masks[TRACE_GEARTOGEAR] |= TRACE_GEARTOGEAR_EVENT_INTERRUPTS;
        }
        else if (filter == "geartogear.wire")
        {
            flags |= TRACE_FLAG_GEARTOGEAR;
            masks[TRACE_GEARTOGEAR] |= TRACE_GEARTOGEAR_EVENT_WIRE;
        }
        else if (filter == "psg.tone") { flags |= TRACE_FLAG_PSG; masks[TRACE_PSG] |= TRACE_PSG_EVENT_TONE; }
        else if (filter == "psg.volume") { flags |= TRACE_FLAG_PSG; masks[TRACE_PSG] |= TRACE_PSG_EVENT_VOLUME; }
        else if (filter == "psg.noise") { flags |= TRACE_FLAG_PSG; masks[TRACE_PSG] |= TRACE_PSG_EVENT_NOISE; }
        else if (filter == "psg.stereo") { flags |= TRACE_FLAG_PSG; masks[TRACE_PSG] |= TRACE_PSG_EVENT_STEREO; }
        else if (filter == "ym2413.registers") { flags |= TRACE_FLAG_YM2413; masks[TRACE_YM2413] |= TRACE_YM2413_EVENT_REGISTERS; }
        else if (filter == "ym2413.mixer") { flags |= TRACE_FLAG_YM2413; masks[TRACE_YM2413] |= TRACE_YM2413_EVENT_MIXER; }
        else if (filter == "mapper.rom") { flags |= TRACE_FLAG_MAPPER; masks[TRACE_MAPPER] |= TRACE_MAPPER_EVENT_ROM; }
        else if (filter == "mapper.ram") { flags |= TRACE_FLAG_MAPPER; masks[TRACE_MAPPER] |= TRACE_MAPPER_EVENT_RAM; }
        else if (filter == "mapper.control") { flags |= TRACE_FLAG_MAPPER; masks[TRACE_MAPPER] |= TRACE_MAPPER_EVENT_CONTROL; }
        else if (filter == "mapper.eeprom") { flags |= TRACE_FLAG_MAPPER; masks[TRACE_MAPPER] |= TRACE_MAPPER_EVENT_EEPROM; }
        else if (filter == "mapper.flash") { flags |= TRACE_FLAG_MAPPER; masks[TRACE_MAPPER] |= TRACE_MAPPER_EVENT_FLASH; }
        else return {{"error", "unknown trace filter: " + filter}};
    }

    bool was_enabled = gui_debug_trace_logger_is_enabled();
    std::string output = arguments.value("output", "");
    int output_value;
    if (output.empty())
        output_value = was_enabled ? config_debug.trace_output : gui_TraceOutput_Memory;
    else if (output == "memory")
        output_value = gui_TraceOutput_Memory;
    else if (output == "disk")
        output_value = gui_TraceOutput_Disk;
    else
        return {{"error", "Invalid trace output"}};

    int memory_size_value = config_debug.trace_capacity;
    if (arguments.contains("memory_size"))
    {
        memory_size_value = gui_debug_trace_logger_memory_size_index(arguments["memory_size"].get<std::string>().c_str());
        if (memory_size_value < 0)
            return {{"error", "Invalid trace memory size"}};
    }

    int disk_size_value = config_debug.trace_disk_size;
    if (arguments.contains("disk_size"))
    {
        disk_size_value = gui_debug_trace_logger_disk_size_index(arguments["disk_size"].get<std::string>().c_str());
        if (disk_size_value < 0)
            return {{"error", "Invalid trace disk size"}};
    }

    int vblank_watch_address_value = config_debug.trace_vblank_watch_address;
    std::string vblank_watch_address = arguments.value("vblank_watch_address", "");
    if (!vblank_watch_address.empty())
    {
        u16 address = 0;
        if (!parse_hex_with_prefix(vblank_watch_address, &address))
            return {{"error", "Invalid vblank watch address"}};
        vblank_watch_address_value = address;
    }

    int vblank_watch_operation_value = config_debug.trace_vblank_watch_operation;
    std::string vblank_watch_operation = arguments.value("vblank_watch_operation", "");
    if (!vblank_watch_operation.empty())
    {
        vblank_watch_operation_value = -1;
        for (int i = 0; i < 3; i++)
        {
            if (vblank_watch_operation == k_vblank_watch_operations[i])
                vblank_watch_operation_value = i;
        }
        if (vblank_watch_operation_value < 0)
            return {{"error", "Invalid vblank watch operation"}};
    }

    std::string output_path = arguments.value("output_path", "");
    bool configuration_changed = output_value != config_debug.trace_output;
    if (output_value == gui_TraceOutput_Memory)
        configuration_changed = configuration_changed || memory_size_value != config_debug.trace_capacity;
    else
    {
        configuration_changed = configuration_changed || disk_size_value != config_debug.trace_disk_size;
        if (!output_path.empty())
            configuration_changed = configuration_changed || config_debug.trace_disk_dir_option != Directory_Location_Custom || output_path != config_debug.trace_disk_path;
    }

    if (was_enabled && configuration_changed && !gui_debug_trace_logger_stop())
        return {{"error", "Unable to stop trace logger cleanly"}};

    if (!gui_debug_trace_logger_is_enabled() &&
        !gui_debug_trace_logger_configure(output_value, memory_size_value, disk_size_value, output_path.c_str()))
        return {{"error", "Unable to configure trace logger"}};

    gui_debug_trace_logger_set_event_filters(masks);
    config_debug.trace_vblank_watch_address = vblank_watch_address_value;
    config_debug.trace_vblank_watch_operation = vblank_watch_operation_value;
    if (!gui_debug_trace_logger_start(flags))
        return {{"error", "Unable to start trace logger"}};

    result["status"] = "started";
    result["output"] = config_debug.trace_output == gui_TraceOutput_Disk ? "disk" : "memory";
    result["memory_size"] = gui_debug_trace_logger_memory_size_name(config_debug.trace_capacity);
    result["disk_size"] = gui_debug_trace_logger_disk_size_name(config_debug.trace_disk_size);
    result["filters"] = filters;
    if ((masks[TRACE_VDP] & TRACE_VDP_EVENT_MISSED_VBLANK) != 0)
    {
        char address[8];
        snprintf(address, sizeof(address), "%04X", config_debug.trace_vblank_watch_address);
        result["vblank_watch_address"] = address;
        result["vblank_watch_operation"] = k_vblank_watch_operations[config_debug.trace_vblank_watch_operation];
    }
    if (config_debug.trace_output == gui_TraceOutput_Disk)
        result["output_path"] = gui_debug_trace_logger_get_output_path();
    result["total_entries"] = tl->GetCount();
    return result;
}

struct ProfilerEntry
{
    u32 index;
    u64 key;
    std::string name;
    const char* symbol;
};

static const char* const k_profiler_type_names[] = { "root", "halt", "call", "irq" };

static bool profiler_entry_compare(const ProfilerEntry& a, const ProfilerEntry& b)
{
    if (a.key != b.key)
        return a.key > b.key;
    return a.index < b.index;
}

static double profiler_round(double value)
{
    return floor((value * 100.0) + 0.5) / 100.0;
}

json DebugAdapter::SetProfiler(const std::string& action)
{
    json result;

    Profiler* profiler = m_core->GetProfiler();
    if (!IsValidPointer(profiler))
    {
        result["error"] = "Profiler not available";
        return result;
    }

    if (action == "start")
    {
        emu_debug_enable();
        gui_debug_profiler_show(true);
    }
    else if (action == "stop")
        gui_debug_profiler_show(false);
    else if (action == "reset")
    {
        profiler->Reset();
        gui_debug_profiler_reset();
    }
    else
    {
        result["error"] = "Invalid profiler action";
        return result;
    }

    result["success"] = true;
    result["action"] = action;
    result["window_open"] = config_debug.show_profiler;
    return result;
}

json DebugAdapter::GetProfilerData(const std::string& sort, int count, const std::string& filter)
{
    json result;

    Profiler* profiler = m_core->GetProfiler();
    if (!IsValidPointer(profiler) || !IsValidPointer(profiler->GetFunctions()))
    {
        result["error"] = "Profiler not available";
        return result;
    }

    if (count < 1)
        count = 50;
    if (count > 1000)
        count = 1000;

    profiler->Sync();

    const GS_Profiler_Function* functions = profiler->GetFunctions();
    u32 function_count = profiler->GetFunctionCount();
    u64 total = profiler->GetTotalCycles();
    u32 frame_cycles = gui_debug_profiler_get_frame_cycles();
    double frames = (frame_cycles > 0) ? (double)total / (double)frame_cycles : 0.0;

    std::string filter_upper = filter;
    std::transform(filter_upper.begin(), filter_upper.end(), filter_upper.begin(), ::toupper);

    std::vector<ProfilerEntry> entries;

    for (u32 i = 0; i < function_count; i++)
    {
        const GS_Profiler_Function& function = functions[i];
        bool pseudo = (function.type == PROFILER_FUNCTION_ROOT) || (function.type == PROFILER_FUNCTION_HALT);

        ProfilerEntry entry;
        entry.index = i;
        entry.key = 0;
        entry.symbol = "none";

        if (function.type == PROFILER_FUNCTION_ROOT)
            entry.name = "[Root]";
        else if (function.type == PROFILER_FUNCTION_HALT)
            entry.name = "[HALT]";
        else
        {
            bool is_manual = false;
            const char* name = gui_debug_get_symbol_name(function.bank, function.address, &is_manual);
            if (IsValidPointer(name))
            {
                entry.name = name;
                entry.symbol = is_manual ? "manual" : "auto";
            }
        }

        if (!filter_upper.empty())
        {
            std::string name_upper = entry.name;
            std::transform(name_upper.begin(), name_upper.end(), name_upper.begin(), ::toupper);

            char address[8];
            snprintf(address, sizeof(address), "%04X", function.address);

            bool name_match = (name_upper.find(filter_upper) != std::string::npos);
            bool address_match = !pseudo && (std::string(address).find(filter_upper) != std::string::npos);

            if (!name_match && !address_match)
                continue;
        }

        if (sort == "exclusive")
            entry.key = function.exclusive_cycles;
        else if (sort == "calls")
            entry.key = function.calls;
        else if (sort == "average")
            entry.key = (function.completed > 0) ? function.inclusive_cycles / function.completed : 0;
        else if (sort == "max")
            entry.key = (function.completed > 0) ? function.max_cycles : 0;
        else
            entry.key = function.inclusive_cycles;

        entries.push_back(entry);
    }

    std::sort(entries.begin(), entries.end(), profiler_entry_compare);

    json functions_array = json::array();

    for (size_t i = 0; (i < entries.size()) && (i < (size_t)count); i++)
    {
        const GS_Profiler_Function& function = functions[entries[i].index];
        bool root = (function.type == PROFILER_FUNCTION_ROOT);
        bool pseudo = root || (function.type == PROFILER_FUNCTION_HALT);
        json item;
        char text[16];

        item["name"] = entries[i].name;
        item["type"] = k_profiler_type_names[function.type];

        if (!pseudo)
        {
            item["symbol"] = entries[i].symbol;
            snprintf(text, sizeof(text), "%02X", function.bank);
            item["bank"] = text;
            snprintf(text, sizeof(text), "%04X", function.address);
            item["address"] = text;
        }

        if (!root)
        {
            item["calls"] = function.calls;
            item["calls_per_frame"] = (frames > 0.0) ? profiler_round((double)function.calls / frames) : 0.0;
            item["inclusive_cycles"] = function.inclusive_cycles;
            item["inclusive_percent"] = (total > 0) ? profiler_round(((double)function.inclusive_cycles * 100.0) / (double)total) : 0.0;
        }

        item["exclusive_cycles"] = function.exclusive_cycles;
        item["exclusive_percent"] = (total > 0) ? profiler_round(((double)function.exclusive_cycles * 100.0) / (double)total) : 0.0;

        if (!root && (function.completed > 0))
        {
            item["average_cycles"] = function.inclusive_cycles / function.completed;
            item["min_cycles"] = function.min_cycles;
            item["max_cycles"] = function.max_cycles;
        }

        functions_array.push_back(item);
    }

    result["collecting"] = profiler->IsEnabled();
    result["window_open"] = config_debug.show_profiler;
    result["total_cycles"] = total;
    result["frame_cycles"] = frame_cycles;
    result["frames"] = profiler_round(frames);
    result["function_count"] = function_count - 2;
    result["sort"] = sort;
    result["count"] = functions_array.size();
    result["functions"] = functions_array;

    return result;
}

static json cheat_to_json(int index, const gui_CheatEntry* entry)
{
    json cheat;
    cheat["index"] = index;
    cheat["code"] = entry->code;
    cheat["description"] = entry->description;
    cheat["enabled"] = entry->enabled;
    cheat["valid"] = gui_cheats_is_valid(entry->code);
    return cheat;
}

json DebugAdapter::ListCheats()
{
    json result;
    json cheats = json::array();
    int count = gui_cheats_get_count();

    for (int i = 0; i < count; i++)
        cheats.push_back(cheat_to_json(i, gui_cheats_get(i)));

    result["count"] = count;
    result["max"] = GUI_CHEATS_MAX;
    result["cheats"] = cheats;

    return result;
}

json DebugAdapter::AddCheat(const std::string& code, const std::string& description)
{
    json result;
    gui_CheatEntry entry;

    if (!m_core || emu_is_media_loading() || !m_core->GetCartridge()->IsReady())
    {
        result["error"] = "No media loaded";
        return result;
    }

    if ((code.length() >= sizeof(entry.code)) || !gui_cheats_is_valid(code.c_str()))
    {
        result["error"] = "Invalid cheat code. Use XXX-XXX, XXX-XXX-XXX, 00AAAADD, or AAAA:DD, join codes with +";
        return result;
    }

    int index = gui_cheats_add(code.c_str(), description.c_str());

    if (index < 0)
    {
        result["error"] = "Maximum number of cheats reached";
        return result;
    }

    result = cheat_to_json(index, gui_cheats_get(index));
    result["success"] = true;

    return result;
}

json DebugAdapter::RemoveCheat(int index)
{
    json result;

    if (!gui_cheats_remove(index))
    {
        result["error"] = "Invalid cheat index";
        return result;
    }

    result["success"] = true;
    result["count"] = gui_cheats_get_count();

    return result;
}
