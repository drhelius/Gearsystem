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

#include <algorithm>
#include <cassert>
#include <ctype.h>
#include "Processor.h"
#include "TraceLogger.h"
#include "opcode_timing.h"
#if !defined(GS_DISABLE_DISASSEMBLER) || defined(GS_DEBUG)
#include "opcode_names.h"
#endif
#include "IOPorts.h"
#include "common.h"

Processor::Processor(Memory* pMemory)
{
    m_pMemory = pMemory;
    m_pMemory->SetProcessor(this);
    InitPointer(m_pIOPorts);
    InitPointer(m_pTraceLogger);
    InitPointer(m_pProfiler);
    InitOPCodeTable();
    m_bIFF1 = false;
    m_bIFF2 = false;
    m_bHalt = false;
    m_bBranchTaken = false;
    m_iTStates = 0;
    m_iInjectedTStates = 0;
    m_bAfterEI = false;
    m_Q = 0;
    m_QTemp = 0;
    m_iInterruptMode = 0;
    m_bINTRequested = false;
    m_bNMIRequested = false;
    m_bPrefixedCBOpcode = false;
    m_PrefixedCBValue = 0;
    m_bInputLastCycle = false;
    m_iHaltCycle = 0;
    m_bCycleAccurateHalt = false;
    m_ProActionReplayList.clear();
    m_breakpoints_enabled = false;
    m_breakpoints_irq_enabled = false;
    m_vblank_watch_read = false;
    m_vblank_watch_write = false;
    m_vblank_watch_address = 0;
    ResetVBlankWatch();
    RefreshMemoryHooks();
    m_cpu_breakpoint_hit = false;
    m_memory_breakpoint_hit = false;
    m_run_to_breakpoint_hit = false;
    m_run_to_breakpoint_requested = false;
    m_disassembler_syntax = GS_Disassembler_Syntax_Gearsystem;
    m_debug_next_irq = 1;

    m_ProcessorState.AF = &AF;
    m_ProcessorState.BC = &BC;
    m_ProcessorState.DE = &DE;
    m_ProcessorState.HL = &HL;
    m_ProcessorState.AF2 = &AF2;
    m_ProcessorState.BC2 = &BC2;
    m_ProcessorState.DE2 = &DE2;
    m_ProcessorState.HL2 = &HL2;
    m_ProcessorState.IX = &IX;
    m_ProcessorState.IY = &IY;
    m_ProcessorState.SP = &SP;
    m_ProcessorState.PC = &PC;
    m_ProcessorState.WZ = &WZ;
    m_ProcessorState.I = &I;
    m_ProcessorState.R = &R;
    m_ProcessorState.IFF1 = &m_bIFF1;
    m_ProcessorState.IFF2 = &m_bIFF2;
    m_ProcessorState.Halt = &m_bHalt;
    m_ProcessorState.NMI = &m_bNMIRequested;
    m_ProcessorState.INT = &m_bINTRequested;
    m_ProcessorState.InterruptMode = &m_iInterruptMode;
}

Processor::~Processor()
{
}

void Processor::SetDisassemblerSyntax(GS_Disassembler_Syntax syntax)
{
    if (syntax < GS_Disassembler_Syntax_Gearsystem || syntax >= GS_Disassembler_Syntax_Count)
        syntax = GS_Disassembler_Syntax_Gearsystem;

    m_disassembler_syntax = syntax;
}

void Processor::Init()
{
    Reset();
}

void Processor::Reset(bool cycleAccurateHalt)
{
    m_bIFF1 = false;
    m_bIFF2 = false;
    m_bHalt = false;
    m_bBranchTaken = false;
    m_iTStates = 0;
    m_iInjectedTStates = 0;
    m_bAfterEI = false;
    m_iInterruptMode = 0;
    PC.SetValue(0x0000);
    SP.SetValue(0xDFF0);
    IX.SetValue(0xFFFF);
    IY.SetValue(0xFFFF);
    AF.SetValue(0x0040);  // Zero flag set
    BC.SetValue(0x0000);
    DE.SetValue(0x0000);
    HL.SetValue(0x0000);
    AF2.SetValue(0x0000);
    BC2.SetValue(0x0000);
    DE2.SetValue(0x0000);
    HL2.SetValue(0x0000);
    WZ.SetValue(0x0000);
    I = 0x00;
    R = 0x00;
    m_Q = 0;
    m_QTemp = 0;
    m_bINTRequested = false;
    m_bNMIRequested = false;
    m_bPrefixedCBOpcode = false;
    m_PrefixedCBValue = 0;
    m_bInputLastCycle = false;
    m_iHaltCycle = 0;
    m_bCycleAccurateHalt = cycleAccurateHalt;
    m_ProActionReplayList.clear();
    m_cpu_breakpoint_hit = false;
    m_memory_breakpoint_hit = false;
    m_run_to_breakpoint_hit = false;
    m_run_to_breakpoint_requested = false;
    ClearDisassemblerCallStack();
    m_debug_next_irq = 1;
    ResetVBlankWatch();
}

void Processor::SetIOPOrts(IOPorts* pIOPorts)
{
    m_pIOPorts = pIOPorts;
}

IOPorts* Processor::GetIOPOrts()
{
    return m_pIOPorts;
}

u32 Processor::RunFor(u32 tstates)
{
    u32 executed = 0;

    while (executed < tstates)
    {
        m_iTStates = 0;
#if !defined(GS_DISABLE_DISASSEMBLER)
        m_cpu_breakpoint_hit = false;
        m_memory_breakpoint_hit = false;
        m_run_to_breakpoint_hit = false;
#endif

        if (!m_bInputLastCycle)
        {
            if (m_bNMIRequested)
            {
                LeaveHalt();
                m_bNMIRequested = false;
                m_bIFF1 = false;
#if !defined(GS_DISABLE_DISASSEMBLER)
                u16 pc = PC.GetValue();
#endif
                StackPush(&PC);
                PC.SetValue(0x0066);
                m_iTStates += 11;
                IncreaseR();
                WZ.SetValue(PC.GetValue());
#if !defined(GS_DISABLE_DISASSEMBLER)
                m_debug_next_irq = 2;
                PushCallStack(pc, 0x0066, pc, 0, 0, true);
                TraceIRQEvent(pc, 0x0066, 2);
#endif
                DisassembleNextOPCode();
                return m_iTStates;
            }
            else if (m_bIFF1 && m_bINTRequested && !m_bAfterEI)
            {
                LeaveHalt();
                m_bIFF1 = false;
                m_bIFF2 = false;
#if !defined(GS_DISABLE_DISASSEMBLER)
                u16 pc = PC.GetValue();
#endif
                // The interrupt acknowledge bus floats high, so IM 0 receives RST 38h.
                u16 interrupt_vector = 0x0038;
                u32 interrupt_tstates = 13;

                if (m_iInterruptMode == 2)
                {
                    u16 vector_address = (I << 8) | 0x00FF;
                    u8 l = m_pMemory->Read(vector_address);
                    u8 h = m_pMemory->Read(static_cast<u16> (vector_address + 1));
                    interrupt_vector = (h << 8) | l;
                    interrupt_tstates = 19;
                }

                StackPush(&PC);
                PC.SetValue(interrupt_vector);
                m_iTStates += interrupt_tstates;
                IncreaseR();
                WZ.SetValue(PC.GetValue());
                UpdateProActionReplay();
#if !defined(GS_DISABLE_DISASSEMBLER)
                m_debug_next_irq = 3;
                PushCallStack(pc, interrupt_vector, pc, m_pMemory->GetBank(interrupt_vector), 0, true);
                TraceIRQEvent(pc, interrupt_vector, 3);
#endif
                DisassembleNextOPCode();
                return m_iTStates;
            }

            m_bAfterEI = false;
        }

        if (m_bHalt && m_bCycleAccurateHalt)
        {
            m_iHaltCycle = (m_iHaltCycle + 1) & 3;
            if (m_iHaltCycle == 0)
                IncreaseR();
            m_iTStates = 1;
            executed += 1;
            return 1;
        }

        if (!m_bInputLastCycle && !m_bHalt)
            TraceInstructionEvent(PC.GetValue());

        if (m_bInputLastCycle)
            ExecuteInputLastCycle();
        else
            ExecuteOPCode();
        DisassembleNextOPCode();

        executed += m_iTStates;

        if (m_iInjectedTStates > 0)
        {
            executed += m_iInjectedTStates;
            m_iInjectedTStates = 0;
        }
    }

    return executed;
}

void Processor::LogInstructionEvent(u16 pc)
{
#if !defined(GS_DISABLE_DISASSEMBLER)
    GS_Disassembler_Record* record = m_pMemory->GetOrCreateDisassemblerRecord(pc);
    bool changed = !IsValidPointer(record) || record->size <= 0;

    if (!changed)
    {
        int size = std::min(record->size, (int)sizeof(record->opcodes));
        for (int i = 0; i < size; i++)
        {
            if (record->opcodes[i] != m_pMemory->DebugRetrieve((u16)(pc + i)))
            {
                changed = true;
                break;
            }
        }
    }

    if (changed && IsValidPointer(record))
        PopulateDisassemblerRecord(record, pc);

    GS_Trace_Entry e = {};
    e.type = TRACE_CPU;
    e.cpu.pc = pc;
    e.cpu.bank = m_pMemory->GetBank(pc);
    e.cpu.af = AF.GetValue();
    e.cpu.bc = BC.GetValue();
    e.cpu.de = DE.GetValue();
    e.cpu.hl = HL.GetValue();
    e.cpu.ix = IX.GetValue();
    e.cpu.iy = IY.GetValue();
    e.cpu.sp = SP.GetValue();
    e.cpu.i = I;
    e.cpu.r = R;
    e.cpu.im = (u8)m_iInterruptMode;
    e.cpu.size = IsValidPointer(record) ? (u8)std::min(record->size, (int)sizeof(e.cpu.opcodes)) : 1;

    for (u8 i = 0; i < sizeof(e.cpu.opcodes); i++)
        e.cpu.opcodes[i] = m_pMemory->DebugRetrieve((u16)(pc + i));

    if (IsValidPointer(record))
        strncpy_fit(e.cpu.name, record->name, sizeof(e.cpu.name));

    m_pTraceLogger->TraceLog(e);
#else
    UNUSED(pc);
#endif
}

void Processor::LogIRQEvent(u16 pc, u16 vector, u8 irq_type)
{
#if !defined(GS_DISABLE_DISASSEMBLER)
    GS_Trace_Entry e = {};
    e.type = TRACE_CPU_IRQ;
    e.irq.pc = pc;
    e.irq.vector = vector;
    e.irq.type = irq_type;
    m_pTraceLogger->TraceLog(e);
#else
    UNUSED(pc);
    UNUSED(vector);
    UNUSED(irq_type);
#endif
}

u32 Processor::RunInstruction()
{
    u32 executed = 0;

    do
    {
        executed += RunFor(1);
    }
    while (m_bInputLastCycle);

    return executed;
}

void Processor::InjectTStates(u32 tstates)
{
    m_iInjectedTStates += tstates;
}

void Processor::RequestINT(bool assert)
{
    m_bINTRequested = assert;
}

void Processor::RequestNMI()
{
    m_bNMIRequested = true;
}

void Processor::SetTraceLogger(TraceLogger* pTraceLogger)
{
    m_pTraceLogger = pTraceLogger;
}

void Processor::SetProfiler(Profiler* pProfiler)
{
    m_pProfiler = pProfiler;
}

void Processor::ProfilerEnter(u16 address, u32 pending_cycles, bool irq)
{
#if !defined(GS_DISABLE_DISASSEMBLER)
    u32 key = (address < 0xC000) ? m_pMemory->GetPhysicalAddress(address) : (PROFILER_RAM_KEY | address);
    m_pProfiler->Enter(key, address, m_pMemory->GetBank(address), SP.GetValue(), irq, pending_cycles);
#else
    UNUSED(address);
    UNUSED(pending_cycles);
    UNUSED(irq);
#endif
}

void Processor::ExecuteOPCode()
{
    u8 opcode = FetchOPCode();

    switch (opcode)
    {
        case 0xDD:
        case 0xFD:
        {
            int more_prefixes = false;
            while ((opcode == 0xDD) || (opcode == 0xFD))
            {
                m_CurrentPrefix = opcode;
                opcode = FetchOPCode();
                if (more_prefixes)
                    m_iTStates += 4;
                more_prefixes = true;
                IncreaseR();
            }
            break;
        }
        default:
        {
            m_CurrentPrefix = 0x00;
            break;
        }
    }

    switch (opcode)
    {
        case 0xCB:
        {
            IncreaseR();

            if (IsPrefixedInstruction())
            {
                m_bPrefixedCBOpcode = true;
                m_PrefixedCBValue = m_pMemory->Read(PC.GetValue());
                PC.Increment();
            }
            else
                IncreaseR();

            opcode = FetchOPCode();

            m_OPCodesCB[opcode](this);

            if (IsPrefixedInstruction())
            {
                m_iTStates += kOPCodeXYCBTStates[opcode];
                m_bPrefixedCBOpcode = false;
            }
            else
                m_iTStates += kOPCodeCBTStates[opcode];

            break;
        }
        case 0xED:
        {
            IncreaseR();
            IncreaseR();

            if (IsPrefixedInstruction())
                m_iTStates += 4;
            m_CurrentPrefix = 0x00;
            opcode = FetchOPCode();

            m_OPCodesED[opcode](this);

            m_iTStates += kOPCodeEDTStates[opcode];
            break;
        }
        default:
        {
            if (!m_bInputLastCycle)
                IncreaseR();

            m_OPCodes[opcode](this);

            if (IsPrefixedInstruction())
                m_iTStates += kOPCodeXYTStates[opcode];
            else
                m_iTStates += kOPCodeTStates[opcode];

            if (m_bBranchTaken)
            {
                m_bBranchTaken = false;
                m_iTStates += kOPCodeTStatesBranched[opcode];
            }
            break;
        }
    }
}

void Processor::InvalidOPCode()
{
#ifdef GS_DEBUG
    u16 opcode_address = PC.GetValue() - 1;
    u16 prefix_address = PC.GetValue() - 2;
    u8 opcode = m_pMemory->Read(opcode_address);
    u8 prefix = m_pMemory->Read(prefix_address);

    switch (prefix)
    {
        case 0xCB:
        {
            Debug("--> ** INVALID CB OP Code (%X) at $%.4X -- %s", opcode, opcode_address, kOPCodeCBNames[opcode]);
            break;
        }
        case 0xED:
        {
            Debug("--> ** INVALID ED OP Code (%X) at $%.4X -- %s", opcode, opcode_address, kOPCodeEDNames[opcode]);
            break;
        }
        default:
        {
            Debug("--> ** INVALID OP Code (%X) at $%.4X -- %s", opcode, opcode_address, kOPCodeNames[opcode]);
        }
    }
#endif
}

void Processor::UndocumentedOPCode()
{
#ifdef GS_DEBUG
    u16 opcode_address = PC.GetValue() - 1;
    u8 opcode = m_pMemory->Read(opcode_address);

    Debug("--> ** UNDOCUMENTED OP Code (%X) at $%.4X -- %s", opcode, opcode_address, kOPCodeNames[opcode]);
#endif
}

void Processor::DisassembleNextOPCode()
{
#if !defined(GS_DISABLE_DISASSEMBLER)

    CheckBreakpoints();

    u16 address = PC.GetValue();
    GS_Disassembler_Record* record = m_pMemory->GetOrCreateDisassemblerRecord(address);

    assert(IsValidPointer(record));

    int opcode_size = record->size;

    bool changed = (opcode_size == 0);

    if (!changed)
    {
        int maxSize = std::min(opcode_size, 4);
        for (int i = 0; i < maxSize; i++)
        {
            u8 mem_byte = m_pMemory->DebugRetrieve(address + i);
            if (record->opcodes[i] != mem_byte)
            {
                changed = true;
                break;
            }
        }
    }

    if (!changed && record->size != 0)
    {
        if (m_debug_next_irq > 0)
        {
            record->irq = m_debug_next_irq;
            m_debug_next_irq = 0;
        }
        return;
    }

    PopulateDisassemblerRecord(record, address);
#endif
}

void Processor::FormatDisassemblerDataBytes(char* text, size_t text_size, const u8* bytes, int size)
{
    const char* directive = (m_disassembler_syntax == GS_Disassembler_Syntax_WLADX) ? ".db" : "db";

    int pos = snprintf(text, text_size, "{n}%s ", directive);
    for (int i = 0; i < size && pos > 0 && pos < (int)text_size; i++)
        pos += snprintf(text + pos, text_size - pos, "%s{o}$%02X", (i == 0) ? "" : ",", bytes[i]);
}

void Processor::SetDisassemblerOperandText(GS_Disassembler_Record* record, const char* text)
{
    if (!IsValidPointer(text) || (text[0] == 0))
        return;

    const char* match = record->name;
    const char* last_match = NULL;
    while ((match = strstr(match, text)) != NULL)
    {
        last_match = match;
        match++;
    }

    if (IsValidPointer(last_match))
    {
        record->operand_offset = (int)(last_match - record->name);
        record->operand_length = (int)strlen(text);
    }
}

void Processor::SetDisassemblerOperand(GS_Disassembler_Record* record, u16 address, bool is_zp, const char* text)
{
    record->has_operand_address = true;
    record->operand_address = address;
    record->operand_is_zp = is_zp;
    SetDisassemblerOperandText(record, text);
}

void Processor::PopulateDisassemblerRecord(GS_Disassembler_Record* record, u16 address, bool preview)
{
#if !defined(GS_DISABLE_DISASSEMBLER)

    record->address = m_pMemory->GetPhysicalAddress(address);
    record->bank = m_pMemory->GetBank(address);
    record->name[0] = 0;
    record->bytes[0] = 0;
    record->segment[0] = 0;
    record->size = 0;
    record->jump = false;
    record->jump_address = 0;
    record->jump_bank = 0;
    record->subroutine = false;
    record->irq = 0;
    record->has_operand_address = false;
    record->operand_address = 0;
    record->operand_is_zp = false;
    record->operand_offset = 0;
    record->operand_length = 0;

    if (!preview && m_debug_next_irq > 0)
    {
        record->irq = m_debug_next_irq;
        m_debug_next_irq = 0;
    }

    std::vector<u8> bytes;
    u16 opcode_temp_addr = address;
    u8 opcode_temp = preview ? record->opcodes[0] : m_pMemory->DebugRetrieve(opcode_temp_addr);
    u8 ddfd_mod = 0;
    int first = 0;

    while ((opcode_temp == 0xDD) || (opcode_temp == 0xFD))
    {
        ddfd_mod = opcode_temp;
        bytes.push_back(opcode_temp);
        opcode_temp_addr++;
        first++;
        if (preview && first >= (int)sizeof(record->opcodes))
            return;
        opcode_temp = preview ? record->opcodes[first] : m_pMemory->DebugRetrieve(opcode_temp_addr);
    }

    for (int i = 0; i < 5; i++)
    {
        if (preview)
            bytes.push_back(first + i < (int)sizeof(record->opcodes) ? record->opcodes[first + i] : 0);
        else
            bytes.push_back(m_pMemory->DebugRetrieve(opcode_temp_addr + i));
    }

    u8 opcode = bytes[first];
    stOPCodeInfo info;

    bool prefixed = false;

    if (opcode == 0xCB)
    {
        prefixed = true;
        if (ddfd_mod == 0xDD)
        {
            opcode = bytes[first + 2];
            info = kOPCodeDDCBNames[opcode];
        }
        else if (ddfd_mod == 0xFD)
        {
            opcode = bytes[first + 2];
            info = kOPCodeFDCBNames[opcode];
        }
        else
        {
            opcode = bytes[first + 1];
            info = kOPCodeCBNames[opcode];
        }
    }
    else if (opcode == 0xED)
    {
        prefixed = true;
        opcode = bytes[first + 1];
        info = kOPCodeEDNames[opcode];
    }
    else
    {
        if (ddfd_mod == 0xDD)
            info = kOPCodeDDNames[opcode];
        else if (ddfd_mod == 0xFD)
            info = kOPCodeFDNames[opcode];
        else
            info = kOPCodeNames[opcode];
    }

    if (first > 0 && bytes[first] == 0xED)
        record->size = info.size + first;
    else
        record->size = info.size + (first > 1 ? (first - 1) : 0);

    if (preview && record->size > (int)sizeof(record->opcodes))
    {
        record->size = 0;
        return;
    }

    int pos = 0;
    for (int i = 0; i < (int)bytes.size(); i++)
    {
        if (i < record->size)
        {
            static const char hex_chars[] = "0123456789ABCDEF";
            u8 byte = bytes[i];
            record->bytes[pos++] = hex_chars[byte >> 4];
            record->bytes[pos++] = hex_chars[byte & 0x0F];
            record->bytes[pos++] = ' ';
        }

        if (i < 7)
            record->opcodes[i] = bytes[i];
    }
    record->bytes[pos] = 0;

    if (!preview)
        InvalidateOverlappingRecords(address, (u8)record->size);

    int name_first = first + (prefixed ? 1 : 0);
    const char* format = info.name[m_disassembler_syntax];

    switch (info.type)
    {
        case GS_OPCode_Type_Implied:
            strcpy(record->name, format);
            break;
        case GS_OPCode_Type_Index:
            snprintf(record->name, sizeof(record->name), format, (s8)bytes[name_first]);
            break;
        case GS_OPCode_Type_1b:
        {
            snprintf(record->name, sizeof(record->name), format, bytes[name_first + 1]);
            char operand_text[8];
            snprintf(operand_text, sizeof(operand_text), "$%02X", bytes[name_first + 1]);
            SetDisassemblerOperandText(record, operand_text);
            break;
        }
        case GS_OPCode_Type_2b:
        {
            u16 operand = (bytes[name_first + 2] << 8) | bytes[name_first + 1];
            record->has_operand_address = true;
            record->operand_address = operand;
            if (!prefixed && (opcode == 0xC3 || opcode == 0xCD || (opcode & 0xC7) == 0xC2 || (opcode & 0xC7) == 0xC4))
            {
                record->jump = true;
                record->jump_address = operand;
                record->jump_bank = m_pMemory->GetBank(operand);
            }
            snprintf(record->name, sizeof(record->name), format, operand);
            char operand_text[8];
            snprintf(operand_text, sizeof(operand_text), "$%04X", operand);
            SetDisassemblerOperand(record, operand, false, operand_text);
            break;
        }
        case GS_OPCode_Type_Indexed:
            snprintf(record->name, sizeof(record->name), format, (s8)bytes[name_first + 1]);
            break;
        case GS_OPCode_Type_Relative:
        {
            u16 jump_address = address + record->size + (s8)bytes[name_first + 1];
            record->has_operand_address = true;
            record->operand_address = jump_address;
            record->jump = true;
            record->jump_address = jump_address;
            record->jump_bank = m_pMemory->GetBank(jump_address);
            if (m_disassembler_syntax == GS_Disassembler_Syntax_Gearsystem)
            {
                snprintf(record->name, sizeof(record->name), format, jump_address, (s8)bytes[name_first + 1]);
                char operand_text[8];
                snprintf(operand_text, sizeof(operand_text), "$%04X", jump_address);
                SetDisassemblerOperandText(record, operand_text);
            }
            else
            {
                snprintf(record->name, sizeof(record->name), format, bytes[name_first + 1]);
                char operand_text[16];
                if (m_disassembler_syntax == GS_Disassembler_Syntax_TNIASM)
                    snprintf(operand_text, sizeof(operand_text), "($+2+$%02X)", bytes[name_first + 1]);
                else if (m_disassembler_syntax == GS_Disassembler_Syntax_Z88DK)
                    snprintf(operand_text, sizeof(operand_text), "$+2+$%02X", bytes[name_first + 1]);
                else
                    snprintf(operand_text, sizeof(operand_text), "$%02X", bytes[name_first + 1]);
                SetDisassemblerOperandText(record, operand_text);
            }
            break;
        }
        case GS_OPCode_Type_Indexed_1b:
            snprintf(record->name, sizeof(record->name), format, (s8)bytes[name_first + 1], bytes[name_first + 2]);
            break;
        case GS_OPCode_Type_Data:
            if (m_disassembler_syntax == GS_Disassembler_Syntax_Gearsystem)
                strcpy(record->name, format);
            else
                FormatDisassemblerDataBytes(record->name, sizeof(record->name), bytes.data(), record->size);
            break;
        default:
            strcpy(record->name, "PARSE ERROR");
    }

    // Subroutine detection: CALL nn, CALL cc,nn, RST xx
    if (!prefixed)
    {
        // CALL nn (0xCD), CALL cc,nn (0xC4,0xCC,0xD4,0xDC,0xE4,0xEC,0xF4,0xFC)
        if (opcode == 0xCD || (opcode & 0xC7) == 0xC4)
        {
            record->subroutine = true;
        }
        // RST xx (0xC7,0xCF,0xD7,0xDF,0xE7,0xEF,0xF7,0xFF)
        if ((opcode & 0xC7) == 0xC7)
        {
            u16 rst_address = opcode & 0x38;
            record->subroutine = true;
            record->jump = true;
            record->jump_address = rst_address;
            record->jump_bank = m_pMemory->GetBank(rst_address);
        }
    }

    if (record->irq > 0 && record->irq < 4)
    {
        static const char* k_irq_auto_symbol_format[4] = {
            "????_%02X_%04X", "RESET_%02X_%04X", "NMI_%02X_%04X",
            "INT_%02X_%04X"
        };
        snprintf(record->auto_symbol, 64, k_irq_auto_symbol_format[record->irq], record->bank, address);
    }

    if (!preview && record->jump)
    {
        GS_Disassembler_Record* target = m_pMemory->GetOrCreateDisassemblerRecord(record->jump_address);
        if (IsValidPointer(target))
        {
            if (record->subroutine)
            {
                snprintf(target->auto_symbol, 64, "SUB_%02X_%04X", record->jump_bank, record->jump_address);
            }
            else if (strncmp(target->auto_symbol, "SUB_", 4) != 0)
            {
                snprintf(target->auto_symbol, 64, "TAG_%02X_%04X", record->jump_bank, record->jump_address);
            }
        }
    }

    // Segment detection
    if (m_pMemory->GetCurrentSlot() == Memory::BiosSlot && address < 0xC000)
    {
        strncpy_fit(record->segment, "BIOS ", sizeof(record->segment));
    }
    else if (address < 0xC000)
    {
        strncpy_fit(record->segment, "ROM  ", sizeof(record->segment));
    }
    else
    {
        strncpy_fit(record->segment, "RAM  ", sizeof(record->segment));
    }

#else
    UNUSED(record);
    UNUSED(address);
    UNUSED(preview);
#endif
}

void Processor::InvalidateOverlappingRecords(u16 address, u8 opcode_size)
{
#if !defined(GS_DISABLE_DISASSEMBLER)
    for (int back = 1; back < 7; ++back)
    {
        int prev_start = (int)address - back;
        if (prev_start < 0)
            continue;

        GS_Disassembler_Record* prev = m_pMemory->GetDisassemblerRecord((u16)prev_start);
        if (!IsValidPointer(prev) || prev->size == 0)
            continue;

        int distance = address - prev_start;
        if (prev->size > distance)
        {
            prev->size = 0;
            prev->name[0] = 0;
            prev->bytes[0] = 0;
        }
    }

    if (opcode_size > 1)
    {
        for (int fwd = 1; fwd < opcode_size; ++fwd)
        {
            u16 fwd_addr = address + fwd;
            GS_Disassembler_Record* fwd_record = m_pMemory->GetDisassemblerRecord(fwd_addr);
            if (!IsValidPointer(fwd_record) || fwd_record->size == 0)
                continue;

            fwd_record->size = 0;
            fwd_record->name[0] = 0;
            fwd_record->bytes[0] = 0;
        }
    }
#else
    UNUSED(address);
    UNUSED(opcode_size);
#endif
}

void Processor::DisassembleAhead(int count)
{
    DisassembleAhead(PC.GetValue(), count, 0);
}

void Processor::DisassembleAhead(u16 start_address, int count, int depth)
{
#if !defined(GS_DISABLE_DISASSEMBLER)
    if (depth > 3)
        return;

    u16 address = start_address;
    int disassembled = 0;

    while (disassembled < count && address < 0xFFFF)
    {
        GS_Disassembler_Record* record = m_pMemory->GetOrCreateDisassemblerRecord(address);

        if (!IsValidPointer(record))
            break;

        int prev_size = record->size;
        bool changed = (prev_size == 0);

        if (!changed)
        {
            int maxSize = std::min(prev_size, 4);
            for (int i = 0; i < maxSize; i++)
            {
                u8 mem_byte = m_pMemory->DebugRetrieve(address + i);
                if (record->opcodes[i] != mem_byte)
                {
                    changed = true;
                    break;
                }
            }
        }

        if (changed || record->size == 0)
        {
            int saved_irq = m_debug_next_irq;
            m_debug_next_irq = 0;
            PopulateDisassemblerRecord(record, address);
            m_debug_next_irq = saved_irq;
        }

        if (record->jump)
        {
            u16 jump_bank = m_pMemory->GetBank(record->jump_address);
            if (jump_bank != 0xFF)
                DisassembleAhead(record->jump_address, count / 2, depth + 1);
        }

        if (record->size == 0)
            break;

        if ((u32)address + record->size > 0xFFFF)
            break;

        address += record->size;
        disassembled++;

        // Stop at unconditional control flow (end of block)
        // RET=0xC9, JP nn=0xC3, JR=0x18, HALT=0x76, JP (HL)=0xE9
        u8 first_byte = record->opcodes[0];
        if (first_byte == 0xC9 || first_byte == 0xC3 || first_byte == 0x18 || first_byte == 0x76 || first_byte == 0xE9)
            break;
        // DD E9=JP (IX), FD E9=JP (IY)
        if ((first_byte == 0xDD || first_byte == 0xFD) && record->size >= 2 && record->opcodes[1] == 0xE9)
            break;
        // RETI=ED4D, RETN=ED45, undocumented RETN*=ED55/5D/65/6D/75/7D
        if (first_byte == 0xED && record->size >= 2)
        {
            u8 second_byte = record->opcodes[1];
            if (second_byte == 0x45 || second_byte == 0x4D ||
                second_byte == 0x55 || second_byte == 0x5D ||
                second_byte == 0x65 || second_byte == 0x6D ||
                second_byte == 0x75 || second_byte == 0x7D)
                break;
        }
    }
#else
    UNUSED(start_address);
    UNUSED(count);
    UNUSED(depth);
#endif
}

void Processor::CheckBreakpoints()
{
#if !defined(GS_DISABLE_DISASSEMBLER)

    m_cpu_breakpoint_hit = (m_breakpoints_irq_enabled && m_debug_next_irq > 0);
    m_run_to_breakpoint_hit = false;

    if (m_run_to_breakpoint_requested)
    {
        if (PC.GetValue() == m_run_to_breakpoint.address1)
        {
            m_run_to_breakpoint_hit = true;
            m_run_to_breakpoint_requested = false;
            return;
        }
    }

    if (!m_breakpoints_enabled)
        return;

    for (int i = 0; i < (int)m_breakpoints.size(); i++)
    {
        GS_Breakpoint* brk = &m_breakpoints[i];

        if (!brk->enabled)
            continue;
        if (!brk->execute)
            continue;
        if (brk->type != GS_BREAKPOINT_TYPE_ROMRAM)
            continue;

        if (brk->range)
        {
            if (PC.GetValue() >= brk->address1 && PC.GetValue() <= brk->address2)
            {
                m_cpu_breakpoint_hit = true;
                m_run_to_breakpoint_requested = false;
                return;
            }
        }
        else
        {
            if (PC.GetValue() == brk->address1)
            {
                m_cpu_breakpoint_hit = true;
                m_run_to_breakpoint_requested = false;
                return;
            }
        }
    }

#endif
}

bool Processor::BreakpointHit()
{
    return (m_cpu_breakpoint_hit || m_memory_breakpoint_hit);
}

bool Processor::MemoryBreakpointHit()
{
    return m_memory_breakpoint_hit;
}

bool Processor::RunToBreakpointHit()
{
    return m_run_to_breakpoint_hit;
}

bool Processor::Halted()
{
    return m_bHalt;
}

void Processor::EnableBreakpoints(bool enable, bool irqs)
{
    m_breakpoints_enabled = enable;
    m_breakpoints_irq_enabled = irqs;
    RefreshMemoryHooks();
}

void Processor::ResetBreakpoints()
{
    m_breakpoints.clear();
}

void Processor::SetVBlankWatch(bool read, bool write, u16 address)
{
    if ((m_vblank_watch_read == read) && (m_vblank_watch_write == write) &&
        (m_vblank_watch_address == address))
        return;

    m_vblank_watch_read = read;
    m_vblank_watch_write = write;
    m_vblank_watch_address = address;
    ResetVBlankWatch();
    RefreshMemoryHooks();
}

u32 Processor::UpdateVBlankWatch()
{
    if (!m_vblank_watch_read && !m_vblank_watch_write)
        return 0;

    bool missed = m_vblank_watch_armed && !m_vblank_watch_hit;
    m_vblank_watch_armed = true;
    m_vblank_watch_hit = false;
    m_vblank_watch_misses = missed ? m_vblank_watch_misses + 1 : 0;

    return m_vblank_watch_misses;
}

void Processor::RefreshMemoryHooks()
{
    m_memory_hooks_read = m_vblank_watch_read || m_breakpoints_enabled;
    m_memory_hooks_write = m_vblank_watch_write || m_breakpoints_enabled;
}

void Processor::ResetVBlankWatch()
{
    m_vblank_watch_hit = false;
    m_vblank_watch_armed = false;
    m_vblank_watch_misses = 0;
}

bool Processor::AddBreakpoint(int type, char* text, bool read, bool write, bool execute)
{
    int input_len = (int)strlen(text);
    GS_Breakpoint brk;
    brk.enabled = true;
    brk.type = type;
    brk.address1 = 0;
    brk.address2 = 0;
    brk.range = false;
    brk.read = read;
    brk.write = write;
    brk.execute = execute;

    if (!read && !write && !execute)
        return false;

    if ((input_len == 9) && (text[4] == '-'))
    {
        // format: AAAA-BBBB
        if (parse_hex_string(text, 4, &brk.address1) &&
            parse_hex_string(text + 5, 4, &brk.address2))
        {
            brk.range = true;
        }
        else
        {
            return false;
        }
    }
    else if ((input_len > 0) && (input_len <= 4))
    {
        // format: AAAA
        if (!parse_hex_string(text, input_len, &brk.address1))
        {
            return false;
        }
    }
    else
    {
        return false;
    }

    u16 max_address = 0xFFFF;
    if (type == GS_BREAKPOINT_TYPE_VRAM)
        max_address = 0x3FFF;
    else if (type == GS_BREAKPOINT_TYPE_VDP_REGISTER)
        max_address = 0x000A;
    else if (type == GS_BREAKPOINT_TYPE_CRAM)
        max_address = 0x003F;

    if (brk.address1 > max_address)
        return false;
    if (brk.range && (brk.address2 > max_address))
        return false;

    bool found = false;

    for (long unsigned int b = 0; b < m_breakpoints.size(); b++)
    {
        GS_Breakpoint* item = &m_breakpoints[b];

        if (item->type != brk.type)
            continue;

        if (brk.range)
        {
            if (item->range && (item->address1 == brk.address1) && (item->address2 == brk.address2))
            {
                found = true;
                break;
            }
        }
        else
        {
            if (!item->range && (item->address1 == brk.address1))
            {
                found = true;
                break;
            }
        }
    }

    if (!found)
        m_breakpoints.push_back(brk);

    return true;
}

bool Processor::AddBreakpoint(u16 address)
{
    char text[6];
    snprintf(text, 6, "%04X", address);
    return AddBreakpoint(GS_BREAKPOINT_TYPE_ROMRAM, text, false, false, true);
}

void Processor::AddRunToBreakpoint(u16 address)
{
    m_run_to_breakpoint.enabled = true;
    m_run_to_breakpoint.type = GS_BREAKPOINT_TYPE_ROMRAM;
    m_run_to_breakpoint.address1 = address;
    m_run_to_breakpoint.address2 = 0;
    m_run_to_breakpoint.range = false;
    m_run_to_breakpoint.read = false;
    m_run_to_breakpoint.write = false;
    m_run_to_breakpoint.execute = true;
    m_run_to_breakpoint_requested = true;
}

void Processor::ClearRunToBreakpoint()
{
    m_run_to_breakpoint_requested = false;
}

void Processor::RemoveBreakpoint(int type, u16 address)
{
    for (long unsigned int b = 0; b < m_breakpoints.size(); b++)
    {
        GS_Breakpoint* item = &m_breakpoints[b];

        if (!item->range && (item->address1 == address) && (item->type == type))
        {
            m_breakpoints.erase(m_breakpoints.begin() + b);
            break;
        }
    }
}

bool Processor::IsBreakpoint(int type, u16 address)
{
    for (long unsigned int b = 0; b < m_breakpoints.size(); b++)
    {
        GS_Breakpoint* item = &m_breakpoints[b];

        if (!item->range && (item->address1 == address) && (item->type == type))
        {
            return true;
        }
    }

    return false;
}

void Processor::ResetDebuggerExecutionState()
{
    ClearDisassemblerCallStack();
    m_run_to_breakpoint_requested = false;
    m_cpu_breakpoint_hit = false;
    m_memory_breakpoint_hit = false;
    m_run_to_breakpoint_hit = false;
    m_debug_next_irq = 0;

    if (IsValidPointer(m_pProfiler))
        m_pProfiler->ResetStack();
}

void Processor::ClearDisassemblerCallStack()
{
    while(!m_disassembler_call_stack.empty())
        m_disassembler_call_stack.pop();
}

void Processor::CheckMemoryBreakpoints(int type, u16 address, bool read)
{
#if !defined(GS_DISABLE_DISASSEMBLER)

    if (!m_breakpoints_enabled)
        return;

    for (int i = 0; i < (int)m_breakpoints.size(); i++)
    {
        GS_Breakpoint* brk = &m_breakpoints[i];

        if (!brk->enabled)
            continue;
        if (brk->type != type)
            continue;
        if (read && !brk->read)
            continue;
        if (!read && !brk->write)
            continue;

        if (brk->range)
        {
            if (address >= brk->address1 && address <= brk->address2)
            {
                m_memory_breakpoint_hit = true;
                m_run_to_breakpoint_requested = false;
                return;
            }
        }
        else
        {
            if (address == brk->address1)
            {
                m_memory_breakpoint_hit = true;
                m_run_to_breakpoint_requested = false;
                return;
            }
        }
    }
#else
    UNUSED(type);
    UNUSED(address);
    UNUSED(read);
#endif
}

void Processor::SaveState(std::ostream& stream)
{
    using namespace std;

    u16 af = AF.GetValue();
    u16 bc = BC.GetValue();
    u16 de = DE.GetValue();
    u16 hl = HL.GetValue();
    u16 af2 = AF2.GetValue();
    u16 bc2 = BC2.GetValue();
    u16 de2 = DE2.GetValue();
    u16 hl2 = HL2.GetValue();
    u16 sp = SP.GetValue();
    u16 pc = PC.GetValue();
    u16 ix = IX.GetValue();
    u16 iy = IY.GetValue();
    u16 wz = WZ.GetValue();
    u8 i = I;
    u8 r = R;

    stream.write(reinterpret_cast<const char*> (&af), sizeof(af));
    stream.write(reinterpret_cast<const char*> (&bc), sizeof(bc));
    stream.write(reinterpret_cast<const char*> (&de), sizeof(de));
    stream.write(reinterpret_cast<const char*> (&hl), sizeof(hl));
    stream.write(reinterpret_cast<const char*> (&af2), sizeof(af2));
    stream.write(reinterpret_cast<const char*> (&bc2), sizeof(bc2));
    stream.write(reinterpret_cast<const char*> (&de2), sizeof(de2));
    stream.write(reinterpret_cast<const char*> (&hl2), sizeof(hl2));
    stream.write(reinterpret_cast<const char*> (&sp), sizeof(sp));
    stream.write(reinterpret_cast<const char*> (&pc), sizeof(pc));
    stream.write(reinterpret_cast<const char*> (&ix), sizeof(ix));
    stream.write(reinterpret_cast<const char*> (&iy), sizeof(iy));
    stream.write(reinterpret_cast<const char*> (&wz), sizeof(wz));
    stream.write(reinterpret_cast<const char*> (&i), sizeof(i));
    stream.write(reinterpret_cast<const char*> (&r), sizeof(r));

    stream.write(reinterpret_cast<const char*> (&m_bIFF1), sizeof(m_bIFF1));
    stream.write(reinterpret_cast<const char*> (&m_bIFF2), sizeof(m_bIFF2));
    stream.write(reinterpret_cast<const char*> (&m_bHalt), sizeof(m_bHalt));
    stream.write(reinterpret_cast<const char*> (&m_bBranchTaken), sizeof(m_bBranchTaken));
    stream.write(reinterpret_cast<const char*> (&m_iTStates), sizeof(m_iTStates));
    stream.write(reinterpret_cast<const char*> (&m_bAfterEI), sizeof(m_bAfterEI));
    stream.write(reinterpret_cast<const char*> (&m_iInterruptMode), sizeof(m_iInterruptMode));
    stream.write(reinterpret_cast<const char*> (&m_CurrentPrefix), sizeof(m_CurrentPrefix));
    stream.write(reinterpret_cast<const char*> (&m_bINTRequested), sizeof(m_bINTRequested));
    stream.write(reinterpret_cast<const char*> (&m_bNMIRequested), sizeof(m_bNMIRequested));
    stream.write(reinterpret_cast<const char*> (&m_bPrefixedCBOpcode), sizeof(m_bPrefixedCBOpcode));
    stream.write(reinterpret_cast<const char*> (&m_PrefixedCBValue), sizeof(m_PrefixedCBValue));
    stream.write(reinterpret_cast<const char*> (&m_bInputLastCycle), sizeof(m_bInputLastCycle));
    stream.write(reinterpret_cast<const char*> (&m_Q), sizeof(m_Q));
    stream.write(reinterpret_cast<const char*> (&m_QTemp), sizeof(m_QTemp));
    stream.write(reinterpret_cast<const char*> (&m_iHaltCycle), sizeof(m_iHaltCycle));
}

void Processor::LoadState(std::istream& stream, int version)
{
    using namespace std;

    u16 af, bc, de, hl, af2, bc2, de2, hl2, sp, pc, ix, iy, wz;
    u8 i, r;

    stream.read(reinterpret_cast<char*> (&af), sizeof(af));
    stream.read(reinterpret_cast<char*> (&bc), sizeof(bc));
    stream.read(reinterpret_cast<char*> (&de), sizeof(de));
    stream.read(reinterpret_cast<char*> (&hl), sizeof(hl));
    stream.read(reinterpret_cast<char*> (&af2), sizeof(af2));
    stream.read(reinterpret_cast<char*> (&bc2), sizeof(bc2));
    stream.read(reinterpret_cast<char*> (&de2), sizeof(de2));
    stream.read(reinterpret_cast<char*> (&hl2), sizeof(hl2));
    stream.read(reinterpret_cast<char*> (&sp), sizeof(sp));
    stream.read(reinterpret_cast<char*> (&pc), sizeof(pc));
    stream.read(reinterpret_cast<char*> (&ix), sizeof(ix));
    stream.read(reinterpret_cast<char*> (&iy), sizeof(iy));
    stream.read(reinterpret_cast<char*> (&wz), sizeof(wz));
    stream.read(reinterpret_cast<char*> (&i), sizeof(i));
    stream.read(reinterpret_cast<char*> (&r), sizeof(r));

    AF.SetValue(af);
    BC.SetValue(bc);
    DE.SetValue(de);
    HL.SetValue(hl);
    AF2.SetValue(af2);
    BC2.SetValue(bc2);
    DE2.SetValue(de2);
    HL2.SetValue(hl2);
    SP.SetValue(sp);
    PC.SetValue(pc);
    IX.SetValue(ix);
    IY.SetValue(iy);
    WZ.SetValue(wz);
    I = i;
    R = r;

    stream.read(reinterpret_cast<char*> (&m_bIFF1), sizeof(m_bIFF1));
    stream.read(reinterpret_cast<char*> (&m_bIFF2), sizeof(m_bIFF2));
    stream.read(reinterpret_cast<char*> (&m_bHalt), sizeof(m_bHalt));
    stream.read(reinterpret_cast<char*> (&m_bBranchTaken), sizeof(m_bBranchTaken));
    stream.read(reinterpret_cast<char*> (&m_iTStates), sizeof(m_iTStates));
    stream.read(reinterpret_cast<char*> (&m_bAfterEI), sizeof(m_bAfterEI));
    stream.read(reinterpret_cast<char*> (&m_iInterruptMode), sizeof(m_iInterruptMode));
    stream.read(reinterpret_cast<char*> (&m_CurrentPrefix), sizeof(m_CurrentPrefix));
    stream.read(reinterpret_cast<char*> (&m_bINTRequested), sizeof(m_bINTRequested));
    stream.read(reinterpret_cast<char*> (&m_bNMIRequested), sizeof(m_bNMIRequested));
    stream.read(reinterpret_cast<char*> (&m_bPrefixedCBOpcode), sizeof(m_bPrefixedCBOpcode));
    stream.read(reinterpret_cast<char*> (&m_PrefixedCBValue), sizeof(m_PrefixedCBValue));
    stream.read(reinterpret_cast<char*> (&m_bInputLastCycle), sizeof(m_bInputLastCycle));

    if (version >= 106)
    {
        stream.read(reinterpret_cast<char*> (&m_Q), sizeof(m_Q));
        stream.read(reinterpret_cast<char*> (&m_QTemp), sizeof(m_QTemp));
    }
    else
    {
        m_Q = 0;
        m_QTemp = 0;
    }

    m_iHaltCycle = 0;
    if (version >= 111)
        stream.read(reinterpret_cast<char*> (&m_iHaltCycle), sizeof(m_iHaltCycle));

    ResetVBlankWatch();
}

void Processor::SetProActionReplayCheat(const char* szCheat)
{
    std::string code(szCheat);
    for (std::string::iterator p = code.begin(); code.end() != p; ++p)
        *p = toupper(*p);

    if ((code.length() == 8) || (code.length() == 9))
    {
        int offset = 0;
        if (code.length() == 8)
        {
            offset = 1;
        }

        ProActionReplayCode par;

        par.value = (AsHex(code[7-offset]) << 4 | AsHex(code[8-offset])) & 0xFF;
        par.address = ((AsHex(code[2]) << 12) | (AsHex(code[3]) << 8) | (AsHex(code[5-offset]) << 4) | AsHex(code[6-offset])) & 0xFFFF;

        m_ProActionReplayList.push_back(par);
    }
}

void Processor::ClearProActionReplayCheats()
{
    m_ProActionReplayList.clear();
}

void Processor::UpdateProActionReplay()
{
    std::list<ProActionReplayCode>::iterator it;

    for (it = m_ProActionReplayList.begin(); it != m_ProActionReplayList.end(); it++)
    {
        m_pMemory->Write(it->address, it->value);
    }
}

Processor::ProcessorState* Processor::GetState()
{
    return &m_ProcessorState;
}

void Processor::InitOPCodeTable()
{
    m_OPCodes[0x00] = &Processor::OPCodeThunk<&Processor::OPCode0x00>;
    m_OPCodes[0x01] = &Processor::OPCodeThunk<&Processor::OPCode0x01>;
    m_OPCodes[0x02] = &Processor::OPCodeThunk<&Processor::OPCode0x02>;
    m_OPCodes[0x03] = &Processor::OPCodeThunk<&Processor::OPCode0x03>;
    m_OPCodes[0x04] = &Processor::OPCodeThunk<&Processor::OPCode0x04>;
    m_OPCodes[0x05] = &Processor::OPCodeThunk<&Processor::OPCode0x05>;
    m_OPCodes[0x06] = &Processor::OPCodeThunk<&Processor::OPCode0x06>;
    m_OPCodes[0x07] = &Processor::OPCodeThunk<&Processor::OPCode0x07>;
    m_OPCodes[0x08] = &Processor::OPCodeThunk<&Processor::OPCode0x08>;
    m_OPCodes[0x09] = &Processor::OPCodeThunk<&Processor::OPCode0x09>;
    m_OPCodes[0x0A] = &Processor::OPCodeThunk<&Processor::OPCode0x0A>;
    m_OPCodes[0x0B] = &Processor::OPCodeThunk<&Processor::OPCode0x0B>;
    m_OPCodes[0x0C] = &Processor::OPCodeThunk<&Processor::OPCode0x0C>;
    m_OPCodes[0x0D] = &Processor::OPCodeThunk<&Processor::OPCode0x0D>;
    m_OPCodes[0x0E] = &Processor::OPCodeThunk<&Processor::OPCode0x0E>;
    m_OPCodes[0x0F] = &Processor::OPCodeThunk<&Processor::OPCode0x0F>;

    m_OPCodes[0x10] = &Processor::OPCodeThunk<&Processor::OPCode0x10>;
    m_OPCodes[0x11] = &Processor::OPCodeThunk<&Processor::OPCode0x11>;
    m_OPCodes[0x12] = &Processor::OPCodeThunk<&Processor::OPCode0x12>;
    m_OPCodes[0x13] = &Processor::OPCodeThunk<&Processor::OPCode0x13>;
    m_OPCodes[0x14] = &Processor::OPCodeThunk<&Processor::OPCode0x14>;
    m_OPCodes[0x15] = &Processor::OPCodeThunk<&Processor::OPCode0x15>;
    m_OPCodes[0x16] = &Processor::OPCodeThunk<&Processor::OPCode0x16>;
    m_OPCodes[0x17] = &Processor::OPCodeThunk<&Processor::OPCode0x17>;
    m_OPCodes[0x18] = &Processor::OPCodeThunk<&Processor::OPCode0x18>;
    m_OPCodes[0x19] = &Processor::OPCodeThunk<&Processor::OPCode0x19>;
    m_OPCodes[0x1A] = &Processor::OPCodeThunk<&Processor::OPCode0x1A>;
    m_OPCodes[0x1B] = &Processor::OPCodeThunk<&Processor::OPCode0x1B>;
    m_OPCodes[0x1C] = &Processor::OPCodeThunk<&Processor::OPCode0x1C>;
    m_OPCodes[0x1D] = &Processor::OPCodeThunk<&Processor::OPCode0x1D>;
    m_OPCodes[0x1E] = &Processor::OPCodeThunk<&Processor::OPCode0x1E>;
    m_OPCodes[0x1F] = &Processor::OPCodeThunk<&Processor::OPCode0x1F>;

    m_OPCodes[0x20] = &Processor::OPCodeThunk<&Processor::OPCode0x20>;
    m_OPCodes[0x21] = &Processor::OPCodeThunk<&Processor::OPCode0x21>;
    m_OPCodes[0x22] = &Processor::OPCodeThunk<&Processor::OPCode0x22>;
    m_OPCodes[0x23] = &Processor::OPCodeThunk<&Processor::OPCode0x23>;
    m_OPCodes[0x24] = &Processor::OPCodeThunk<&Processor::OPCode0x24>;
    m_OPCodes[0x25] = &Processor::OPCodeThunk<&Processor::OPCode0x25>;
    m_OPCodes[0x26] = &Processor::OPCodeThunk<&Processor::OPCode0x26>;
    m_OPCodes[0x27] = &Processor::OPCodeThunk<&Processor::OPCode0x27>;
    m_OPCodes[0x28] = &Processor::OPCodeThunk<&Processor::OPCode0x28>;
    m_OPCodes[0x29] = &Processor::OPCodeThunk<&Processor::OPCode0x29>;
    m_OPCodes[0x2A] = &Processor::OPCodeThunk<&Processor::OPCode0x2A>;
    m_OPCodes[0x2B] = &Processor::OPCodeThunk<&Processor::OPCode0x2B>;
    m_OPCodes[0x2C] = &Processor::OPCodeThunk<&Processor::OPCode0x2C>;
    m_OPCodes[0x2D] = &Processor::OPCodeThunk<&Processor::OPCode0x2D>;
    m_OPCodes[0x2E] = &Processor::OPCodeThunk<&Processor::OPCode0x2E>;
    m_OPCodes[0x2F] = &Processor::OPCodeThunk<&Processor::OPCode0x2F>;

    m_OPCodes[0x30] = &Processor::OPCodeThunk<&Processor::OPCode0x30>;
    m_OPCodes[0x31] = &Processor::OPCodeThunk<&Processor::OPCode0x31>;
    m_OPCodes[0x32] = &Processor::OPCodeThunk<&Processor::OPCode0x32>;
    m_OPCodes[0x33] = &Processor::OPCodeThunk<&Processor::OPCode0x33>;
    m_OPCodes[0x34] = &Processor::OPCodeThunk<&Processor::OPCode0x34>;
    m_OPCodes[0x35] = &Processor::OPCodeThunk<&Processor::OPCode0x35>;
    m_OPCodes[0x36] = &Processor::OPCodeThunk<&Processor::OPCode0x36>;
    m_OPCodes[0x37] = &Processor::OPCodeThunk<&Processor::OPCode0x37>;
    m_OPCodes[0x38] = &Processor::OPCodeThunk<&Processor::OPCode0x38>;
    m_OPCodes[0x39] = &Processor::OPCodeThunk<&Processor::OPCode0x39>;
    m_OPCodes[0x3A] = &Processor::OPCodeThunk<&Processor::OPCode0x3A>;
    m_OPCodes[0x3B] = &Processor::OPCodeThunk<&Processor::OPCode0x3B>;
    m_OPCodes[0x3C] = &Processor::OPCodeThunk<&Processor::OPCode0x3C>;
    m_OPCodes[0x3D] = &Processor::OPCodeThunk<&Processor::OPCode0x3D>;
    m_OPCodes[0x3E] = &Processor::OPCodeThunk<&Processor::OPCode0x3E>;
    m_OPCodes[0x3F] = &Processor::OPCodeThunk<&Processor::OPCode0x3F>;

    m_OPCodes[0x40] = &Processor::OPCodeThunk<&Processor::OPCode0x40>;
    m_OPCodes[0x41] = &Processor::OPCodeThunk<&Processor::OPCode0x41>;
    m_OPCodes[0x42] = &Processor::OPCodeThunk<&Processor::OPCode0x42>;
    m_OPCodes[0x43] = &Processor::OPCodeThunk<&Processor::OPCode0x43>;
    m_OPCodes[0x44] = &Processor::OPCodeThunk<&Processor::OPCode0x44>;
    m_OPCodes[0x45] = &Processor::OPCodeThunk<&Processor::OPCode0x45>;
    m_OPCodes[0x46] = &Processor::OPCodeThunk<&Processor::OPCode0x46>;
    m_OPCodes[0x47] = &Processor::OPCodeThunk<&Processor::OPCode0x47>;
    m_OPCodes[0x48] = &Processor::OPCodeThunk<&Processor::OPCode0x48>;
    m_OPCodes[0x49] = &Processor::OPCodeThunk<&Processor::OPCode0x49>;
    m_OPCodes[0x4A] = &Processor::OPCodeThunk<&Processor::OPCode0x4A>;
    m_OPCodes[0x4B] = &Processor::OPCodeThunk<&Processor::OPCode0x4B>;
    m_OPCodes[0x4C] = &Processor::OPCodeThunk<&Processor::OPCode0x4C>;
    m_OPCodes[0x4D] = &Processor::OPCodeThunk<&Processor::OPCode0x4D>;
    m_OPCodes[0x4E] = &Processor::OPCodeThunk<&Processor::OPCode0x4E>;
    m_OPCodes[0x4F] = &Processor::OPCodeThunk<&Processor::OPCode0x4F>;

    m_OPCodes[0x50] = &Processor::OPCodeThunk<&Processor::OPCode0x50>;
    m_OPCodes[0x51] = &Processor::OPCodeThunk<&Processor::OPCode0x51>;
    m_OPCodes[0x52] = &Processor::OPCodeThunk<&Processor::OPCode0x52>;
    m_OPCodes[0x53] = &Processor::OPCodeThunk<&Processor::OPCode0x53>;
    m_OPCodes[0x54] = &Processor::OPCodeThunk<&Processor::OPCode0x54>;
    m_OPCodes[0x55] = &Processor::OPCodeThunk<&Processor::OPCode0x55>;
    m_OPCodes[0x56] = &Processor::OPCodeThunk<&Processor::OPCode0x56>;
    m_OPCodes[0x57] = &Processor::OPCodeThunk<&Processor::OPCode0x57>;
    m_OPCodes[0x58] = &Processor::OPCodeThunk<&Processor::OPCode0x58>;
    m_OPCodes[0x59] = &Processor::OPCodeThunk<&Processor::OPCode0x59>;
    m_OPCodes[0x5A] = &Processor::OPCodeThunk<&Processor::OPCode0x5A>;
    m_OPCodes[0x5B] = &Processor::OPCodeThunk<&Processor::OPCode0x5B>;
    m_OPCodes[0x5C] = &Processor::OPCodeThunk<&Processor::OPCode0x5C>;
    m_OPCodes[0x5D] = &Processor::OPCodeThunk<&Processor::OPCode0x5D>;
    m_OPCodes[0x5E] = &Processor::OPCodeThunk<&Processor::OPCode0x5E>;
    m_OPCodes[0x5F] = &Processor::OPCodeThunk<&Processor::OPCode0x5F>;

    m_OPCodes[0x60] = &Processor::OPCodeThunk<&Processor::OPCode0x60>;
    m_OPCodes[0x61] = &Processor::OPCodeThunk<&Processor::OPCode0x61>;
    m_OPCodes[0x62] = &Processor::OPCodeThunk<&Processor::OPCode0x62>;
    m_OPCodes[0x63] = &Processor::OPCodeThunk<&Processor::OPCode0x63>;
    m_OPCodes[0x64] = &Processor::OPCodeThunk<&Processor::OPCode0x64>;
    m_OPCodes[0x65] = &Processor::OPCodeThunk<&Processor::OPCode0x65>;
    m_OPCodes[0x66] = &Processor::OPCodeThunk<&Processor::OPCode0x66>;
    m_OPCodes[0x67] = &Processor::OPCodeThunk<&Processor::OPCode0x67>;
    m_OPCodes[0x68] = &Processor::OPCodeThunk<&Processor::OPCode0x68>;
    m_OPCodes[0x69] = &Processor::OPCodeThunk<&Processor::OPCode0x69>;
    m_OPCodes[0x6A] = &Processor::OPCodeThunk<&Processor::OPCode0x6A>;
    m_OPCodes[0x6B] = &Processor::OPCodeThunk<&Processor::OPCode0x6B>;
    m_OPCodes[0x6C] = &Processor::OPCodeThunk<&Processor::OPCode0x6C>;
    m_OPCodes[0x6D] = &Processor::OPCodeThunk<&Processor::OPCode0x6D>;
    m_OPCodes[0x6E] = &Processor::OPCodeThunk<&Processor::OPCode0x6E>;
    m_OPCodes[0x6F] = &Processor::OPCodeThunk<&Processor::OPCode0x6F>;

    m_OPCodes[0x70] = &Processor::OPCodeThunk<&Processor::OPCode0x70>;
    m_OPCodes[0x71] = &Processor::OPCodeThunk<&Processor::OPCode0x71>;
    m_OPCodes[0x72] = &Processor::OPCodeThunk<&Processor::OPCode0x72>;
    m_OPCodes[0x73] = &Processor::OPCodeThunk<&Processor::OPCode0x73>;
    m_OPCodes[0x74] = &Processor::OPCodeThunk<&Processor::OPCode0x74>;
    m_OPCodes[0x75] = &Processor::OPCodeThunk<&Processor::OPCode0x75>;
    m_OPCodes[0x76] = &Processor::OPCodeThunk<&Processor::OPCode0x76>;
    m_OPCodes[0x77] = &Processor::OPCodeThunk<&Processor::OPCode0x77>;
    m_OPCodes[0x78] = &Processor::OPCodeThunk<&Processor::OPCode0x78>;
    m_OPCodes[0x79] = &Processor::OPCodeThunk<&Processor::OPCode0x79>;
    m_OPCodes[0x7A] = &Processor::OPCodeThunk<&Processor::OPCode0x7A>;
    m_OPCodes[0x7B] = &Processor::OPCodeThunk<&Processor::OPCode0x7B>;
    m_OPCodes[0x7C] = &Processor::OPCodeThunk<&Processor::OPCode0x7C>;
    m_OPCodes[0x7D] = &Processor::OPCodeThunk<&Processor::OPCode0x7D>;
    m_OPCodes[0x7E] = &Processor::OPCodeThunk<&Processor::OPCode0x7E>;
    m_OPCodes[0x7F] = &Processor::OPCodeThunk<&Processor::OPCode0x7F>;

    m_OPCodes[0x80] = &Processor::OPCodeThunk<&Processor::OPCode0x80>;
    m_OPCodes[0x81] = &Processor::OPCodeThunk<&Processor::OPCode0x81>;
    m_OPCodes[0x82] = &Processor::OPCodeThunk<&Processor::OPCode0x82>;
    m_OPCodes[0x83] = &Processor::OPCodeThunk<&Processor::OPCode0x83>;
    m_OPCodes[0x84] = &Processor::OPCodeThunk<&Processor::OPCode0x84>;
    m_OPCodes[0x85] = &Processor::OPCodeThunk<&Processor::OPCode0x85>;
    m_OPCodes[0x86] = &Processor::OPCodeThunk<&Processor::OPCode0x86>;
    m_OPCodes[0x87] = &Processor::OPCodeThunk<&Processor::OPCode0x87>;
    m_OPCodes[0x88] = &Processor::OPCodeThunk<&Processor::OPCode0x88>;
    m_OPCodes[0x89] = &Processor::OPCodeThunk<&Processor::OPCode0x89>;
    m_OPCodes[0x8A] = &Processor::OPCodeThunk<&Processor::OPCode0x8A>;
    m_OPCodes[0x8B] = &Processor::OPCodeThunk<&Processor::OPCode0x8B>;
    m_OPCodes[0x8C] = &Processor::OPCodeThunk<&Processor::OPCode0x8C>;
    m_OPCodes[0x8D] = &Processor::OPCodeThunk<&Processor::OPCode0x8D>;
    m_OPCodes[0x8E] = &Processor::OPCodeThunk<&Processor::OPCode0x8E>;
    m_OPCodes[0x8F] = &Processor::OPCodeThunk<&Processor::OPCode0x8F>;

    m_OPCodes[0x90] = &Processor::OPCodeThunk<&Processor::OPCode0x90>;
    m_OPCodes[0x91] = &Processor::OPCodeThunk<&Processor::OPCode0x91>;
    m_OPCodes[0x92] = &Processor::OPCodeThunk<&Processor::OPCode0x92>;
    m_OPCodes[0x93] = &Processor::OPCodeThunk<&Processor::OPCode0x93>;
    m_OPCodes[0x94] = &Processor::OPCodeThunk<&Processor::OPCode0x94>;
    m_OPCodes[0x95] = &Processor::OPCodeThunk<&Processor::OPCode0x95>;
    m_OPCodes[0x96] = &Processor::OPCodeThunk<&Processor::OPCode0x96>;
    m_OPCodes[0x97] = &Processor::OPCodeThunk<&Processor::OPCode0x97>;
    m_OPCodes[0x98] = &Processor::OPCodeThunk<&Processor::OPCode0x98>;
    m_OPCodes[0x99] = &Processor::OPCodeThunk<&Processor::OPCode0x99>;
    m_OPCodes[0x9A] = &Processor::OPCodeThunk<&Processor::OPCode0x9A>;
    m_OPCodes[0x9B] = &Processor::OPCodeThunk<&Processor::OPCode0x9B>;
    m_OPCodes[0x9C] = &Processor::OPCodeThunk<&Processor::OPCode0x9C>;
    m_OPCodes[0x9D] = &Processor::OPCodeThunk<&Processor::OPCode0x9D>;
    m_OPCodes[0x9E] = &Processor::OPCodeThunk<&Processor::OPCode0x9E>;
    m_OPCodes[0x9F] = &Processor::OPCodeThunk<&Processor::OPCode0x9F>;

    m_OPCodes[0xA0] = &Processor::OPCodeThunk<&Processor::OPCode0xA0>;
    m_OPCodes[0xA1] = &Processor::OPCodeThunk<&Processor::OPCode0xA1>;
    m_OPCodes[0xA2] = &Processor::OPCodeThunk<&Processor::OPCode0xA2>;
    m_OPCodes[0xA3] = &Processor::OPCodeThunk<&Processor::OPCode0xA3>;
    m_OPCodes[0xA4] = &Processor::OPCodeThunk<&Processor::OPCode0xA4>;
    m_OPCodes[0xA5] = &Processor::OPCodeThunk<&Processor::OPCode0xA5>;
    m_OPCodes[0xA6] = &Processor::OPCodeThunk<&Processor::OPCode0xA6>;
    m_OPCodes[0xA7] = &Processor::OPCodeThunk<&Processor::OPCode0xA7>;
    m_OPCodes[0xA8] = &Processor::OPCodeThunk<&Processor::OPCode0xA8>;
    m_OPCodes[0xA9] = &Processor::OPCodeThunk<&Processor::OPCode0xA9>;
    m_OPCodes[0xAA] = &Processor::OPCodeThunk<&Processor::OPCode0xAA>;
    m_OPCodes[0xAB] = &Processor::OPCodeThunk<&Processor::OPCode0xAB>;
    m_OPCodes[0xAC] = &Processor::OPCodeThunk<&Processor::OPCode0xAC>;
    m_OPCodes[0xAD] = &Processor::OPCodeThunk<&Processor::OPCode0xAD>;
    m_OPCodes[0xAE] = &Processor::OPCodeThunk<&Processor::OPCode0xAE>;
    m_OPCodes[0xAF] = &Processor::OPCodeThunk<&Processor::OPCode0xAF>;

    m_OPCodes[0xB0] = &Processor::OPCodeThunk<&Processor::OPCode0xB0>;
    m_OPCodes[0xB1] = &Processor::OPCodeThunk<&Processor::OPCode0xB1>;
    m_OPCodes[0xB2] = &Processor::OPCodeThunk<&Processor::OPCode0xB2>;
    m_OPCodes[0xB3] = &Processor::OPCodeThunk<&Processor::OPCode0xB3>;
    m_OPCodes[0xB4] = &Processor::OPCodeThunk<&Processor::OPCode0xB4>;
    m_OPCodes[0xB5] = &Processor::OPCodeThunk<&Processor::OPCode0xB5>;
    m_OPCodes[0xB6] = &Processor::OPCodeThunk<&Processor::OPCode0xB6>;
    m_OPCodes[0xB7] = &Processor::OPCodeThunk<&Processor::OPCode0xB7>;
    m_OPCodes[0xB8] = &Processor::OPCodeThunk<&Processor::OPCode0xB8>;
    m_OPCodes[0xB9] = &Processor::OPCodeThunk<&Processor::OPCode0xB9>;
    m_OPCodes[0xBA] = &Processor::OPCodeThunk<&Processor::OPCode0xBA>;
    m_OPCodes[0xBB] = &Processor::OPCodeThunk<&Processor::OPCode0xBB>;
    m_OPCodes[0xBC] = &Processor::OPCodeThunk<&Processor::OPCode0xBC>;
    m_OPCodes[0xBD] = &Processor::OPCodeThunk<&Processor::OPCode0xBD>;
    m_OPCodes[0xBE] = &Processor::OPCodeThunk<&Processor::OPCode0xBE>;
    m_OPCodes[0xBF] = &Processor::OPCodeThunk<&Processor::OPCode0xBF>;

    m_OPCodes[0xC0] = &Processor::OPCodeThunk<&Processor::OPCode0xC0>;
    m_OPCodes[0xC1] = &Processor::OPCodeThunk<&Processor::OPCode0xC1>;
    m_OPCodes[0xC2] = &Processor::OPCodeThunk<&Processor::OPCode0xC2>;
    m_OPCodes[0xC3] = &Processor::OPCodeThunk<&Processor::OPCode0xC3>;
    m_OPCodes[0xC4] = &Processor::OPCodeThunk<&Processor::OPCode0xC4>;
    m_OPCodes[0xC5] = &Processor::OPCodeThunk<&Processor::OPCode0xC5>;
    m_OPCodes[0xC6] = &Processor::OPCodeThunk<&Processor::OPCode0xC6>;
    m_OPCodes[0xC7] = &Processor::OPCodeThunk<&Processor::OPCode0xC7>;
    m_OPCodes[0xC8] = &Processor::OPCodeThunk<&Processor::OPCode0xC8>;
    m_OPCodes[0xC9] = &Processor::OPCodeThunk<&Processor::OPCode0xC9>;
    m_OPCodes[0xCA] = &Processor::OPCodeThunk<&Processor::OPCode0xCA>;
    m_OPCodes[0xCB] = &Processor::OPCodeThunk<&Processor::OPCode0xCB>;
    m_OPCodes[0xCC] = &Processor::OPCodeThunk<&Processor::OPCode0xCC>;
    m_OPCodes[0xCD] = &Processor::OPCodeThunk<&Processor::OPCode0xCD>;
    m_OPCodes[0xCE] = &Processor::OPCodeThunk<&Processor::OPCode0xCE>;
    m_OPCodes[0xCF] = &Processor::OPCodeThunk<&Processor::OPCode0xCF>;

    m_OPCodes[0xD0] = &Processor::OPCodeThunk<&Processor::OPCode0xD0>;
    m_OPCodes[0xD1] = &Processor::OPCodeThunk<&Processor::OPCode0xD1>;
    m_OPCodes[0xD2] = &Processor::OPCodeThunk<&Processor::OPCode0xD2>;
    m_OPCodes[0xD3] = &Processor::OPCodeThunk<&Processor::OPCode0xD3>;
    m_OPCodes[0xD4] = &Processor::OPCodeThunk<&Processor::OPCode0xD4>;
    m_OPCodes[0xD5] = &Processor::OPCodeThunk<&Processor::OPCode0xD5>;
    m_OPCodes[0xD6] = &Processor::OPCodeThunk<&Processor::OPCode0xD6>;
    m_OPCodes[0xD7] = &Processor::OPCodeThunk<&Processor::OPCode0xD7>;
    m_OPCodes[0xD8] = &Processor::OPCodeThunk<&Processor::OPCode0xD8>;
    m_OPCodes[0xD9] = &Processor::OPCodeThunk<&Processor::OPCode0xD9>;
    m_OPCodes[0xDA] = &Processor::OPCodeThunk<&Processor::OPCode0xDA>;
    m_OPCodes[0xDB] = &Processor::OPCodeThunk<&Processor::OPCode0xDB>;
    m_OPCodes[0xDC] = &Processor::OPCodeThunk<&Processor::OPCode0xDC>;
    m_OPCodes[0xDD] = &Processor::OPCodeThunk<&Processor::OPCode0xDD>;
    m_OPCodes[0xDE] = &Processor::OPCodeThunk<&Processor::OPCode0xDE>;
    m_OPCodes[0xDF] = &Processor::OPCodeThunk<&Processor::OPCode0xDF>;

    m_OPCodes[0xE0] = &Processor::OPCodeThunk<&Processor::OPCode0xE0>;
    m_OPCodes[0xE1] = &Processor::OPCodeThunk<&Processor::OPCode0xE1>;
    m_OPCodes[0xE2] = &Processor::OPCodeThunk<&Processor::OPCode0xE2>;
    m_OPCodes[0xE3] = &Processor::OPCodeThunk<&Processor::OPCode0xE3>;
    m_OPCodes[0xE4] = &Processor::OPCodeThunk<&Processor::OPCode0xE4>;
    m_OPCodes[0xE5] = &Processor::OPCodeThunk<&Processor::OPCode0xE5>;
    m_OPCodes[0xE6] = &Processor::OPCodeThunk<&Processor::OPCode0xE6>;
    m_OPCodes[0xE7] = &Processor::OPCodeThunk<&Processor::OPCode0xE7>;
    m_OPCodes[0xE8] = &Processor::OPCodeThunk<&Processor::OPCode0xE8>;
    m_OPCodes[0xE9] = &Processor::OPCodeThunk<&Processor::OPCode0xE9>;
    m_OPCodes[0xEA] = &Processor::OPCodeThunk<&Processor::OPCode0xEA>;
    m_OPCodes[0xEB] = &Processor::OPCodeThunk<&Processor::OPCode0xEB>;
    m_OPCodes[0xEC] = &Processor::OPCodeThunk<&Processor::OPCode0xEC>;
    m_OPCodes[0xED] = &Processor::OPCodeThunk<&Processor::OPCode0xED>;
    m_OPCodes[0xEE] = &Processor::OPCodeThunk<&Processor::OPCode0xEE>;
    m_OPCodes[0xEF] = &Processor::OPCodeThunk<&Processor::OPCode0xEF>;

    m_OPCodes[0xF0] = &Processor::OPCodeThunk<&Processor::OPCode0xF0>;
    m_OPCodes[0xF1] = &Processor::OPCodeThunk<&Processor::OPCode0xF1>;
    m_OPCodes[0xF2] = &Processor::OPCodeThunk<&Processor::OPCode0xF2>;
    m_OPCodes[0xF3] = &Processor::OPCodeThunk<&Processor::OPCode0xF3>;
    m_OPCodes[0xF4] = &Processor::OPCodeThunk<&Processor::OPCode0xF4>;
    m_OPCodes[0xF5] = &Processor::OPCodeThunk<&Processor::OPCode0xF5>;
    m_OPCodes[0xF6] = &Processor::OPCodeThunk<&Processor::OPCode0xF6>;
    m_OPCodes[0xF7] = &Processor::OPCodeThunk<&Processor::OPCode0xF7>;
    m_OPCodes[0xF8] = &Processor::OPCodeThunk<&Processor::OPCode0xF8>;
    m_OPCodes[0xF9] = &Processor::OPCodeThunk<&Processor::OPCode0xF9>;
    m_OPCodes[0xFA] = &Processor::OPCodeThunk<&Processor::OPCode0xFA>;
    m_OPCodes[0xFB] = &Processor::OPCodeThunk<&Processor::OPCode0xFB>;
    m_OPCodes[0xFC] = &Processor::OPCodeThunk<&Processor::OPCode0xFC>;
    m_OPCodes[0xFD] = &Processor::OPCodeThunk<&Processor::OPCode0xFD>;
    m_OPCodes[0xFE] = &Processor::OPCodeThunk<&Processor::OPCode0xFE>;
    m_OPCodes[0xFF] = &Processor::OPCodeThunk<&Processor::OPCode0xFF>;


    m_OPCodesCB[0x00] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x00>;
    m_OPCodesCB[0x01] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x01>;
    m_OPCodesCB[0x02] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x02>;
    m_OPCodesCB[0x03] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x03>;
    m_OPCodesCB[0x04] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x04>;
    m_OPCodesCB[0x05] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x05>;
    m_OPCodesCB[0x06] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x06>;
    m_OPCodesCB[0x07] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x07>;
    m_OPCodesCB[0x08] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x08>;
    m_OPCodesCB[0x09] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x09>;
    m_OPCodesCB[0x0A] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x0A>;
    m_OPCodesCB[0x0B] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x0B>;
    m_OPCodesCB[0x0C] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x0C>;
    m_OPCodesCB[0x0D] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x0D>;
    m_OPCodesCB[0x0E] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x0E>;
    m_OPCodesCB[0x0F] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x0F>;

    m_OPCodesCB[0x10] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x10>;
    m_OPCodesCB[0x11] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x11>;
    m_OPCodesCB[0x12] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x12>;
    m_OPCodesCB[0x13] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x13>;
    m_OPCodesCB[0x14] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x14>;
    m_OPCodesCB[0x15] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x15>;
    m_OPCodesCB[0x16] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x16>;
    m_OPCodesCB[0x17] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x17>;
    m_OPCodesCB[0x18] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x18>;
    m_OPCodesCB[0x19] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x19>;
    m_OPCodesCB[0x1A] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x1A>;
    m_OPCodesCB[0x1B] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x1B>;
    m_OPCodesCB[0x1C] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x1C>;
    m_OPCodesCB[0x1D] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x1D>;
    m_OPCodesCB[0x1E] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x1E>;
    m_OPCodesCB[0x1F] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x1F>;

    m_OPCodesCB[0x20] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x20>;
    m_OPCodesCB[0x21] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x21>;
    m_OPCodesCB[0x22] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x22>;
    m_OPCodesCB[0x23] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x23>;
    m_OPCodesCB[0x24] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x24>;
    m_OPCodesCB[0x25] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x25>;
    m_OPCodesCB[0x26] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x26>;
    m_OPCodesCB[0x27] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x27>;
    m_OPCodesCB[0x28] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x28>;
    m_OPCodesCB[0x29] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x29>;
    m_OPCodesCB[0x2A] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x2A>;
    m_OPCodesCB[0x2B] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x2B>;
    m_OPCodesCB[0x2C] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x2C>;
    m_OPCodesCB[0x2D] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x2D>;
    m_OPCodesCB[0x2E] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x2E>;
    m_OPCodesCB[0x2F] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x2F>;

    m_OPCodesCB[0x30] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x30>;
    m_OPCodesCB[0x31] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x31>;
    m_OPCodesCB[0x32] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x32>;
    m_OPCodesCB[0x33] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x33>;
    m_OPCodesCB[0x34] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x34>;
    m_OPCodesCB[0x35] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x35>;
    m_OPCodesCB[0x36] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x36>;
    m_OPCodesCB[0x37] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x37>;
    m_OPCodesCB[0x38] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x38>;
    m_OPCodesCB[0x39] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x39>;
    m_OPCodesCB[0x3A] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x3A>;
    m_OPCodesCB[0x3B] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x3B>;
    m_OPCodesCB[0x3C] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x3C>;
    m_OPCodesCB[0x3D] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x3D>;
    m_OPCodesCB[0x3E] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x3E>;
    m_OPCodesCB[0x3F] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x3F>;

    m_OPCodesCB[0x40] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x40>;
    m_OPCodesCB[0x41] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x41>;
    m_OPCodesCB[0x42] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x42>;
    m_OPCodesCB[0x43] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x43>;
    m_OPCodesCB[0x44] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x44>;
    m_OPCodesCB[0x45] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x45>;
    m_OPCodesCB[0x46] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x46>;
    m_OPCodesCB[0x47] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x47>;
    m_OPCodesCB[0x48] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x48>;
    m_OPCodesCB[0x49] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x49>;
    m_OPCodesCB[0x4A] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x4A>;
    m_OPCodesCB[0x4B] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x4B>;
    m_OPCodesCB[0x4C] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x4C>;
    m_OPCodesCB[0x4D] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x4D>;
    m_OPCodesCB[0x4E] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x4E>;
    m_OPCodesCB[0x4F] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x4F>;

    m_OPCodesCB[0x50] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x50>;
    m_OPCodesCB[0x51] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x51>;
    m_OPCodesCB[0x52] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x52>;
    m_OPCodesCB[0x53] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x53>;
    m_OPCodesCB[0x54] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x54>;
    m_OPCodesCB[0x55] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x55>;
    m_OPCodesCB[0x56] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x56>;
    m_OPCodesCB[0x57] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x57>;
    m_OPCodesCB[0x58] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x58>;
    m_OPCodesCB[0x59] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x59>;
    m_OPCodesCB[0x5A] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x5A>;
    m_OPCodesCB[0x5B] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x5B>;
    m_OPCodesCB[0x5C] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x5C>;
    m_OPCodesCB[0x5D] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x5D>;
    m_OPCodesCB[0x5E] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x5E>;
    m_OPCodesCB[0x5F] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x5F>;

    m_OPCodesCB[0x60] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x60>;
    m_OPCodesCB[0x61] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x61>;
    m_OPCodesCB[0x62] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x62>;
    m_OPCodesCB[0x63] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x63>;
    m_OPCodesCB[0x64] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x64>;
    m_OPCodesCB[0x65] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x65>;
    m_OPCodesCB[0x66] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x66>;
    m_OPCodesCB[0x67] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x67>;
    m_OPCodesCB[0x68] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x68>;
    m_OPCodesCB[0x69] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x69>;
    m_OPCodesCB[0x6A] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x6A>;
    m_OPCodesCB[0x6B] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x6B>;
    m_OPCodesCB[0x6C] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x6C>;
    m_OPCodesCB[0x6D] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x6D>;
    m_OPCodesCB[0x6E] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x6E>;
    m_OPCodesCB[0x6F] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x6F>;

    m_OPCodesCB[0x70] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x70>;
    m_OPCodesCB[0x71] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x71>;
    m_OPCodesCB[0x72] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x72>;
    m_OPCodesCB[0x73] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x73>;
    m_OPCodesCB[0x74] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x74>;
    m_OPCodesCB[0x75] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x75>;
    m_OPCodesCB[0x76] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x76>;
    m_OPCodesCB[0x77] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x77>;
    m_OPCodesCB[0x78] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x78>;
    m_OPCodesCB[0x79] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x79>;
    m_OPCodesCB[0x7A] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x7A>;
    m_OPCodesCB[0x7B] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x7B>;
    m_OPCodesCB[0x7C] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x7C>;
    m_OPCodesCB[0x7D] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x7D>;
    m_OPCodesCB[0x7E] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x7E>;
    m_OPCodesCB[0x7F] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x7F>;

    m_OPCodesCB[0x80] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x80>;
    m_OPCodesCB[0x81] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x81>;
    m_OPCodesCB[0x82] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x82>;
    m_OPCodesCB[0x83] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x83>;
    m_OPCodesCB[0x84] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x84>;
    m_OPCodesCB[0x85] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x85>;
    m_OPCodesCB[0x86] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x86>;
    m_OPCodesCB[0x87] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x87>;
    m_OPCodesCB[0x88] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x88>;
    m_OPCodesCB[0x89] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x89>;
    m_OPCodesCB[0x8A] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x8A>;
    m_OPCodesCB[0x8B] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x8B>;
    m_OPCodesCB[0x8C] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x8C>;
    m_OPCodesCB[0x8D] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x8D>;
    m_OPCodesCB[0x8E] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x8E>;
    m_OPCodesCB[0x8F] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x8F>;

    m_OPCodesCB[0x90] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x90>;
    m_OPCodesCB[0x91] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x91>;
    m_OPCodesCB[0x92] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x92>;
    m_OPCodesCB[0x93] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x93>;
    m_OPCodesCB[0x94] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x94>;
    m_OPCodesCB[0x95] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x95>;
    m_OPCodesCB[0x96] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x96>;
    m_OPCodesCB[0x97] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x97>;
    m_OPCodesCB[0x98] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x98>;
    m_OPCodesCB[0x99] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x99>;
    m_OPCodesCB[0x9A] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x9A>;
    m_OPCodesCB[0x9B] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x9B>;
    m_OPCodesCB[0x9C] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x9C>;
    m_OPCodesCB[0x9D] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x9D>;
    m_OPCodesCB[0x9E] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x9E>;
    m_OPCodesCB[0x9F] = &Processor::OPCodeThunk<&Processor::OPCodeCB0x9F>;

    m_OPCodesCB[0xA0] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xA0>;
    m_OPCodesCB[0xA1] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xA1>;
    m_OPCodesCB[0xA2] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xA2>;
    m_OPCodesCB[0xA3] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xA3>;
    m_OPCodesCB[0xA4] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xA4>;
    m_OPCodesCB[0xA5] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xA5>;
    m_OPCodesCB[0xA6] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xA6>;
    m_OPCodesCB[0xA7] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xA7>;
    m_OPCodesCB[0xA8] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xA8>;
    m_OPCodesCB[0xA9] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xA9>;
    m_OPCodesCB[0xAA] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xAA>;
    m_OPCodesCB[0xAB] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xAB>;
    m_OPCodesCB[0xAC] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xAC>;
    m_OPCodesCB[0xAD] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xAD>;
    m_OPCodesCB[0xAE] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xAE>;
    m_OPCodesCB[0xAF] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xAF>;

    m_OPCodesCB[0xB0] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xB0>;
    m_OPCodesCB[0xB1] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xB1>;
    m_OPCodesCB[0xB2] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xB2>;
    m_OPCodesCB[0xB3] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xB3>;
    m_OPCodesCB[0xB4] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xB4>;
    m_OPCodesCB[0xB5] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xB5>;
    m_OPCodesCB[0xB6] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xB6>;
    m_OPCodesCB[0xB7] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xB7>;
    m_OPCodesCB[0xB8] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xB8>;
    m_OPCodesCB[0xB9] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xB9>;
    m_OPCodesCB[0xBA] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xBA>;
    m_OPCodesCB[0xBB] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xBB>;
    m_OPCodesCB[0xBC] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xBC>;
    m_OPCodesCB[0xBD] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xBD>;
    m_OPCodesCB[0xBE] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xBE>;
    m_OPCodesCB[0xBF] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xBF>;

    m_OPCodesCB[0xC0] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xC0>;
    m_OPCodesCB[0xC1] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xC1>;
    m_OPCodesCB[0xC2] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xC2>;
    m_OPCodesCB[0xC3] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xC3>;
    m_OPCodesCB[0xC4] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xC4>;
    m_OPCodesCB[0xC5] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xC5>;
    m_OPCodesCB[0xC6] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xC6>;
    m_OPCodesCB[0xC7] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xC7>;
    m_OPCodesCB[0xC8] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xC8>;
    m_OPCodesCB[0xC9] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xC9>;
    m_OPCodesCB[0xCA] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xCA>;
    m_OPCodesCB[0xCB] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xCB>;
    m_OPCodesCB[0xCC] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xCC>;
    m_OPCodesCB[0xCD] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xCD>;
    m_OPCodesCB[0xCE] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xCE>;
    m_OPCodesCB[0xCF] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xCF>;

    m_OPCodesCB[0xD0] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xD0>;
    m_OPCodesCB[0xD1] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xD1>;
    m_OPCodesCB[0xD2] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xD2>;
    m_OPCodesCB[0xD3] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xD3>;
    m_OPCodesCB[0xD4] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xD4>;
    m_OPCodesCB[0xD5] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xD5>;
    m_OPCodesCB[0xD6] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xD6>;
    m_OPCodesCB[0xD7] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xD7>;
    m_OPCodesCB[0xD8] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xD8>;
    m_OPCodesCB[0xD9] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xD9>;
    m_OPCodesCB[0xDA] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xDA>;
    m_OPCodesCB[0xDB] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xDB>;
    m_OPCodesCB[0xDC] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xDC>;
    m_OPCodesCB[0xDD] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xDD>;
    m_OPCodesCB[0xDE] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xDE>;
    m_OPCodesCB[0xDF] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xDF>;

    m_OPCodesCB[0xE0] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xE0>;
    m_OPCodesCB[0xE1] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xE1>;
    m_OPCodesCB[0xE2] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xE2>;
    m_OPCodesCB[0xE3] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xE3>;
    m_OPCodesCB[0xE4] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xE4>;
    m_OPCodesCB[0xE5] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xE5>;
    m_OPCodesCB[0xE6] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xE6>;
    m_OPCodesCB[0xE7] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xE7>;
    m_OPCodesCB[0xE8] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xE8>;
    m_OPCodesCB[0xE9] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xE9>;
    m_OPCodesCB[0xEA] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xEA>;
    m_OPCodesCB[0xEB] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xEB>;
    m_OPCodesCB[0xEC] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xEC>;
    m_OPCodesCB[0xED] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xED>;
    m_OPCodesCB[0xEE] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xEE>;
    m_OPCodesCB[0xEF] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xEF>;

    m_OPCodesCB[0xF0] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xF0>;
    m_OPCodesCB[0xF1] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xF1>;
    m_OPCodesCB[0xF2] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xF2>;
    m_OPCodesCB[0xF3] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xF3>;
    m_OPCodesCB[0xF4] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xF4>;
    m_OPCodesCB[0xF5] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xF5>;
    m_OPCodesCB[0xF6] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xF6>;
    m_OPCodesCB[0xF7] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xF7>;
    m_OPCodesCB[0xF8] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xF8>;
    m_OPCodesCB[0xF9] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xF9>;
    m_OPCodesCB[0xFA] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xFA>;
    m_OPCodesCB[0xFB] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xFB>;
    m_OPCodesCB[0xFC] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xFC>;
    m_OPCodesCB[0xFD] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xFD>;
    m_OPCodesCB[0xFE] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xFE>;
    m_OPCodesCB[0xFF] = &Processor::OPCodeThunk<&Processor::OPCodeCB0xFF>;

    for (int i = 0x00; i < 0x40; i++)
    {
        m_OPCodesED[i] = &Processor::OPCodeThunk<&Processor::InvalidOPCode>;
    }

    m_OPCodesED[0x40] = &Processor::OPCodeThunk<&Processor::OPCodeED0x40>;
    m_OPCodesED[0x41] = &Processor::OPCodeThunk<&Processor::OPCodeED0x41>;
    m_OPCodesED[0x42] = &Processor::OPCodeThunk<&Processor::OPCodeED0x42>;
    m_OPCodesED[0x43] = &Processor::OPCodeThunk<&Processor::OPCodeED0x43>;
    m_OPCodesED[0x44] = &Processor::OPCodeThunk<&Processor::OPCodeED0x44>;
    m_OPCodesED[0x45] = &Processor::OPCodeThunk<&Processor::OPCodeED0x45>;
    m_OPCodesED[0x46] = &Processor::OPCodeThunk<&Processor::OPCodeED0x46>;
    m_OPCodesED[0x47] = &Processor::OPCodeThunk<&Processor::OPCodeED0x47>;
    m_OPCodesED[0x48] = &Processor::OPCodeThunk<&Processor::OPCodeED0x48>;
    m_OPCodesED[0x49] = &Processor::OPCodeThunk<&Processor::OPCodeED0x49>;
    m_OPCodesED[0x4A] = &Processor::OPCodeThunk<&Processor::OPCodeED0x4A>;
    m_OPCodesED[0x4B] = &Processor::OPCodeThunk<&Processor::OPCodeED0x4B>;
    m_OPCodesED[0x4C] = &Processor::OPCodeThunk<&Processor::OPCodeED0x4C>;
    m_OPCodesED[0x4D] = &Processor::OPCodeThunk<&Processor::OPCodeED0x4D>;
    m_OPCodesED[0x4E] = &Processor::OPCodeThunk<&Processor::OPCodeED0x4E>;
    m_OPCodesED[0x4F] = &Processor::OPCodeThunk<&Processor::OPCodeED0x4F>;

    m_OPCodesED[0x50] = &Processor::OPCodeThunk<&Processor::OPCodeED0x50>;
    m_OPCodesED[0x51] = &Processor::OPCodeThunk<&Processor::OPCodeED0x51>;
    m_OPCodesED[0x52] = &Processor::OPCodeThunk<&Processor::OPCodeED0x52>;
    m_OPCodesED[0x53] = &Processor::OPCodeThunk<&Processor::OPCodeED0x53>;
    m_OPCodesED[0x54] = &Processor::OPCodeThunk<&Processor::OPCodeED0x54>;
    m_OPCodesED[0x55] = &Processor::OPCodeThunk<&Processor::OPCodeED0x55>;
    m_OPCodesED[0x56] = &Processor::OPCodeThunk<&Processor::OPCodeED0x56>;
    m_OPCodesED[0x57] = &Processor::OPCodeThunk<&Processor::OPCodeED0x57>;
    m_OPCodesED[0x58] = &Processor::OPCodeThunk<&Processor::OPCodeED0x58>;
    m_OPCodesED[0x59] = &Processor::OPCodeThunk<&Processor::OPCodeED0x59>;
    m_OPCodesED[0x5A] = &Processor::OPCodeThunk<&Processor::OPCodeED0x5A>;
    m_OPCodesED[0x5B] = &Processor::OPCodeThunk<&Processor::OPCodeED0x5B>;
    m_OPCodesED[0x5C] = &Processor::OPCodeThunk<&Processor::OPCodeED0x5C>;
    m_OPCodesED[0x5D] = &Processor::OPCodeThunk<&Processor::OPCodeED0x5D>;
    m_OPCodesED[0x5E] = &Processor::OPCodeThunk<&Processor::OPCodeED0x5E>;
    m_OPCodesED[0x5F] = &Processor::OPCodeThunk<&Processor::OPCodeED0x5F>;

    m_OPCodesED[0x60] = &Processor::OPCodeThunk<&Processor::OPCodeED0x60>;
    m_OPCodesED[0x61] = &Processor::OPCodeThunk<&Processor::OPCodeED0x61>;
    m_OPCodesED[0x62] = &Processor::OPCodeThunk<&Processor::OPCodeED0x62>;
    m_OPCodesED[0x63] = &Processor::OPCodeThunk<&Processor::OPCodeED0x63>;
    m_OPCodesED[0x64] = &Processor::OPCodeThunk<&Processor::OPCodeED0x64>;
    m_OPCodesED[0x65] = &Processor::OPCodeThunk<&Processor::OPCodeED0x65>;
    m_OPCodesED[0x66] = &Processor::OPCodeThunk<&Processor::OPCodeED0x66>;
    m_OPCodesED[0x67] = &Processor::OPCodeThunk<&Processor::OPCodeED0x67>;
    m_OPCodesED[0x68] = &Processor::OPCodeThunk<&Processor::OPCodeED0x68>;
    m_OPCodesED[0x69] = &Processor::OPCodeThunk<&Processor::OPCodeED0x69>;
    m_OPCodesED[0x6A] = &Processor::OPCodeThunk<&Processor::OPCodeED0x6A>;
    m_OPCodesED[0x6B] = &Processor::OPCodeThunk<&Processor::OPCodeED0x6B>;
    m_OPCodesED[0x6C] = &Processor::OPCodeThunk<&Processor::OPCodeED0x6C>;
    m_OPCodesED[0x6D] = &Processor::OPCodeThunk<&Processor::OPCodeED0x6D>;
    m_OPCodesED[0x6E] = &Processor::OPCodeThunk<&Processor::OPCodeED0x6E>;
    m_OPCodesED[0x6F] = &Processor::OPCodeThunk<&Processor::OPCodeED0x6F>;

    m_OPCodesED[0x70] = &Processor::OPCodeThunk<&Processor::OPCodeED0x70>;
    m_OPCodesED[0x71] = &Processor::OPCodeThunk<&Processor::OPCodeED0x71>;
    m_OPCodesED[0x72] = &Processor::OPCodeThunk<&Processor::OPCodeED0x72>;
    m_OPCodesED[0x73] = &Processor::OPCodeThunk<&Processor::OPCodeED0x73>;
    m_OPCodesED[0x74] = &Processor::OPCodeThunk<&Processor::OPCodeED0x74>;
    m_OPCodesED[0x75] = &Processor::OPCodeThunk<&Processor::OPCodeED0x75>;
    m_OPCodesED[0x76] = &Processor::OPCodeThunk<&Processor::OPCodeED0x76>;
    m_OPCodesED[0x77] = &Processor::OPCodeThunk<&Processor::InvalidOPCode>;
    m_OPCodesED[0x78] = &Processor::OPCodeThunk<&Processor::OPCodeED0x78>;
    m_OPCodesED[0x79] = &Processor::OPCodeThunk<&Processor::OPCodeED0x79>;
    m_OPCodesED[0x7A] = &Processor::OPCodeThunk<&Processor::OPCodeED0x7A>;
    m_OPCodesED[0x7B] = &Processor::OPCodeThunk<&Processor::OPCodeED0x7B>;
    m_OPCodesED[0x7C] = &Processor::OPCodeThunk<&Processor::OPCodeED0x7C>;
    m_OPCodesED[0x7D] = &Processor::OPCodeThunk<&Processor::OPCodeED0x7D>;
    m_OPCodesED[0x7E] = &Processor::OPCodeThunk<&Processor::OPCodeED0x7E>;

    for (int i = 0x7F; i < 0xA0; i++)
    {
        m_OPCodesED[i] = &Processor::OPCodeThunk<&Processor::InvalidOPCode>;
    }

    m_OPCodesED[0xA0] = &Processor::OPCodeThunk<&Processor::OPCodeED0xA0>;
    m_OPCodesED[0xA1] = &Processor::OPCodeThunk<&Processor::OPCodeED0xA1>;
    m_OPCodesED[0xA2] = &Processor::OPCodeThunk<&Processor::OPCodeED0xA2>;
    m_OPCodesED[0xA3] = &Processor::OPCodeThunk<&Processor::OPCodeED0xA3>;
    m_OPCodesED[0xA4] = &Processor::OPCodeThunk<&Processor::InvalidOPCode>;
    m_OPCodesED[0xA5] = &Processor::OPCodeThunk<&Processor::InvalidOPCode>;
    m_OPCodesED[0xA6] = &Processor::OPCodeThunk<&Processor::InvalidOPCode>;
    m_OPCodesED[0xA7] = &Processor::OPCodeThunk<&Processor::InvalidOPCode>;
    m_OPCodesED[0xA8] = &Processor::OPCodeThunk<&Processor::OPCodeED0xA8>;
    m_OPCodesED[0xA9] = &Processor::OPCodeThunk<&Processor::OPCodeED0xA9>;
    m_OPCodesED[0xAA] = &Processor::OPCodeThunk<&Processor::OPCodeED0xAA>;
    m_OPCodesED[0xAB] = &Processor::OPCodeThunk<&Processor::OPCodeED0xAB>;
    m_OPCodesED[0xAC] = &Processor::OPCodeThunk<&Processor::InvalidOPCode>;
    m_OPCodesED[0xAD] = &Processor::OPCodeThunk<&Processor::InvalidOPCode>;
    m_OPCodesED[0xAE] = &Processor::OPCodeThunk<&Processor::InvalidOPCode>;
    m_OPCodesED[0xAF] = &Processor::OPCodeThunk<&Processor::InvalidOPCode>;

    m_OPCodesED[0xB0] = &Processor::OPCodeThunk<&Processor::OPCodeED0xB0>;
    m_OPCodesED[0xB1] = &Processor::OPCodeThunk<&Processor::OPCodeED0xB1>;
    m_OPCodesED[0xB2] = &Processor::OPCodeThunk<&Processor::OPCodeED0xB2>;
    m_OPCodesED[0xB3] = &Processor::OPCodeThunk<&Processor::OPCodeED0xB3>;
    m_OPCodesED[0xB4] = &Processor::OPCodeThunk<&Processor::InvalidOPCode>;
    m_OPCodesED[0xB5] = &Processor::OPCodeThunk<&Processor::InvalidOPCode>;
    m_OPCodesED[0xB6] = &Processor::OPCodeThunk<&Processor::InvalidOPCode>;
    m_OPCodesED[0xB7] = &Processor::OPCodeThunk<&Processor::InvalidOPCode>;
    m_OPCodesED[0xB8] = &Processor::OPCodeThunk<&Processor::OPCodeED0xB8>;
    m_OPCodesED[0xB9] = &Processor::OPCodeThunk<&Processor::OPCodeED0xB9>;
    m_OPCodesED[0xBA] = &Processor::OPCodeThunk<&Processor::OPCodeED0xBA>;
    m_OPCodesED[0xBB] = &Processor::OPCodeThunk<&Processor::OPCodeED0xBB>;

    for (int i = 0xBC; i <= 0xFF; i++)
    {
        m_OPCodesED[i] = &Processor::OPCodeThunk<&Processor::InvalidOPCode>;
    }
}
