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

#include "Video.h"
#include "Memory.h"
#include "Processor.h"
#include "Cartridge.h"
#include "TraceLogger.h"

Video::Video(Memory* pMemory, Processor* pProcessor, Cartridge* pCartridge)
{
    m_pMemory = pMemory;
    m_pProcessor = pProcessor;
    m_pCartridge = pCartridge;
    InitPointer(m_pInfoBuffer);
    InitPointer(m_pFrameBuffer);
    InitPointer(m_pVdpVRAM);
    InitPointer(m_pVdpCRAM);
    InitPointer(m_pTraceLogger);
    m_bGGPaletteExternalAccess = false;
    m_bFirstByteInSequence = false;
    for (int i = 0; i < 16; i++)
        m_VdpRegister[i] = 0;
    m_VdpCode = 0;
    m_VdpBuffer = 0;
#if !defined(GS_DISABLE_DISASSEMBLER)
    m_VdpBufferAddress = 0;
#endif
    m_VdpAddress = 0;
    m_iVCounter = 0;
    m_iHCounter = 0;
    m_iCycleCounter = 0;
    m_iNextEventCycle = 0;
    m_VdpStatus = 0;
    m_iVdpRegister10Counter = 0;
    m_ScrollX = 0;
    m_ScrollY = 0;
    m_bGameGear = false;
    m_bGameGearSMSMode = false;
    m_iGameGearASIC = 0;
    m_iLinesPerFrame = 0;
    m_bPAL = false;
    m_Phaser.x = 0;
    m_Phaser.y = 0;
    m_Phaser.enabled = false;
    m_Phaser.detected = false;
    m_LineEvents.hint = false;
    m_LineEvents.scrollx = false;
    m_LineEvents.vcounter = false;
    m_LineEvents.vint = false;
    m_LineEvents.vintFlag = false;
    m_bExtendedMode224 = false;
    m_iRenderLine = 0;
    m_iScreenWidth = 0;
    m_bTMS9918 = false;
    m_iTMS9918Mode = 0;
    m_bDisplayEnabled = false;
    m_bSpriteOvrRequest = false;
    m_bNoSpriteLimit = false;
    m_bLineInterruptPending = false;
    m_bSpriteCollisionRequest = false;
    m_iSpriteCollisionX = 0;
    m_Overscan = OverscanDisabled;
    m_HideLeftBar = HideLeftBarNo;
    m_iHideLeftBarOffset = 0;
    m_bLightPhaserCrosshair = false;
    m_LightPhaserCrosshairShape = LightPhaserCrosshairCross;
    m_LightPhaserCrosshairColor = LightPhaserCrosshairWhite;
}

Video::~Video()
{
    SafeDeleteArray(m_pInfoBuffer);
    SafeDeleteArray(m_pFrameBuffer);
    SafeDeleteArray(m_pVdpVRAM);
    SafeDeleteArray(m_pVdpCRAM);
}

void Video::Init()
{
    m_pFrameBuffer = new u16[GS_RESOLUTION_MAX_WIDTH_WITH_OVERSCAN * GS_RESOLUTION_MAX_HEIGHT_WITH_OVERSCAN];
    m_pInfoBuffer = new u8[GS_RESOLUTION_MAX_WIDTH * GS_LINES_PER_FRAME_PAL];
    m_pVdpVRAM = new u8[0x4000];
    m_pVdpCRAM = new u8[0x40];
    InitPalettes(kSG1000_palette_888_normal,
        m_SG1000_palette_565_rgb_normal,
        m_SG1000_palette_555_rgb_normal,
        m_SG1000_palette_565_bgr_normal,
        m_SG1000_palette_555_bgr_normal);
    InitPalettes(kSG1000_palette_888_sg1000ii,
        m_SG1000_palette_565_rgb_sg1000ii,
        m_SG1000_palette_555_rgb_sg1000ii,
        m_SG1000_palette_565_bgr_sg1000ii,
        m_SG1000_palette_555_bgr_sg1000ii);
    InitPalettes(kSG1000_palette_888_sms,
        m_SG1000_palette_565_rgb_sms,
        m_SG1000_palette_555_rgb_sms,
        m_SG1000_palette_565_bgr_sms,
        m_SG1000_palette_555_bgr_sms);
    InitOutputPalettes();
    InitBitplaneLUT();
    Reset(false, false);
}

void Video::SetTraceLogger(TraceLogger* pTraceLogger)
{
    m_pTraceLogger = pTraceLogger;
}

void Video::LogVDPEvent(u8 event, u8 raw, u8 effective, u16 auxiliary, u8 reg, u8 status_before, u8 status_after, u16 address)
{
#if !defined(GS_DISABLE_DISASSEMBLER)
    if (event == TRACE_VDP_CRAM_WRITE)
    {
        effective = m_pVdpCRAM[address & ((m_bGameGear && !m_bGameGearSMSMode) ? 0x3F : 0x1F)];
        if (m_bGameGear && !m_bGameGearSMSMode)
        {
            u16 color_addr = address & 0x3E;
            auxiliary = m_pVdpCRAM[color_addr] | ((m_pVdpCRAM[color_addr + 1] & 0x0F) << 8);
        }
        else
            auxiliary = raw & 0x3F;
    }
    else if (event == TRACE_VDP_DATA_WRITE)
        effective = m_pVdpVRAM[address & 0x3FFF];
    GS_Trace_Entry e = {};
    e.type = TRACE_VDP;
    e.vdp.event = event;
    e.vdp.reg = reg;
    e.vdp.raw = raw;
    e.vdp.effective = effective;
    e.vdp.code = m_VdpCode;
    e.vdp.status_before = status_before;
    e.vdp.status_after = status_after;
    e.vdp.address = address == 0xFFFF ? m_VdpAddress : address;
    e.vdp.line = (u16)m_iRenderLine;
    e.vdp.hpos = (u16)m_iCycleCounter;
    e.vdp.auxiliary = auxiliary;
    m_pTraceLogger->TraceLog(e);
#else
    UNUSED(event);
    UNUSED(raw);
    UNUSED(effective);
    UNUSED(auxiliary);
    UNUSED(reg);
    UNUSED(status_before);
    UNUSED(status_after);
    UNUSED(address);
#endif
}

void Video::LogSpriteBudget(int line)
{
#if !defined(GS_DISABLE_DISASSEMBLER)
    bool trace_budget = m_pTraceLogger->IsEventEnabled(TRACE_VDP, TRACE_VDP_SPRITE_BUDGET);
    bool trace_limit = m_pTraceLogger->IsEventEnabled(TRACE_VDP, TRACE_VDP_SPRITE_LIMIT);

    if (!trace_budget && !trace_limit)
        return;

    int requested = 0;
    int max_sprites;

    if (m_bTMS9918)
    {
        max_sprites = 4;
        int sprite_size = IsSetBit(m_VdpRegister[1], 1) ? 16 : 8;
        if (IsSetBit(m_VdpRegister[1], 0))
            sprite_size *= 2;
        u16 sprite_attribute_addr = (m_VdpRegister[5] & 0x7F) << 7;

        for (int sprite = 0; sprite < 32; sprite++)
        {
            int sprite_y = m_pVdpVRAM[sprite_attribute_addr + (sprite << 2)];

            if (sprite_y == 0xD0)
                break;

            sprite_y = (sprite_y + 1) & 0xFF;

            if (sprite_y >= 0xE0)
                sprite_y = -(0x100 - sprite_y);

            if ((sprite_y <= line) && ((sprite_y + sprite_size) > line))
                requested++;
        }
    }
    else
    {
        if (line >= (m_bExtendedMode224 ? 224 : 192))
            return;

        max_sprites = 8;
        u16 sprite_table_address = (m_VdpRegister[5] << 7) & 0x3F00;
        int sprite_height = IsSetBit(m_VdpRegister[1], 1) ? 16 : 8;
        if (IsSetBit(m_VdpRegister[1], 0))
            sprite_height <<= 1;

        for (int sprite = 0; sprite < 64; sprite++)
        {
            int sprite_y = m_pVdpVRAM[sprite_table_address + sprite];

            if (!m_bExtendedMode224 && (sprite_y == 0xD0))
                break;

            sprite_y++;
            int sprite_y_offscreen = ((sprite_y > 240) && (sprite_y <= 256)) ? sprite_y - 256 : sprite_y;

            if (((line >= sprite_y) && (line < (sprite_y + sprite_height))) ||
                ((line >= sprite_y_offscreen) && (line < (sprite_y_offscreen + sprite_height))))
                requested++;
        }
    }

    bool limit = requested > max_sprites;

    if (!trace_budget && !limit)
        return;

    GS_Trace_Entry e = {};
    e.type = TRACE_VDP;
    e.vdp.raw = (u8)max_sprites;
    e.vdp.effective = (u8)(m_bNoSpriteLimit ? requested : MIN(requested, max_sprites));
    e.vdp.auxiliary = (u16)requested;
    e.vdp.line = (u16)line;
    e.vdp.hpos = (u16)m_iCycleCounter;

    if (trace_budget)
    {
        e.vdp.event = TRACE_VDP_SPRITE_BUDGET;
        m_pTraceLogger->TraceLog(e);
    }

    if (trace_limit && limit)
    {
        e.vdp.event = TRACE_VDP_SPRITE_LIMIT;
        m_pTraceLogger->TraceLog(e);
    }
#else
    UNUSED(line);
#endif
}

void Video::LogMissedVBlank()
{
#if !defined(GS_DISABLE_DISASSEMBLER)
    u32 misses = m_pProcessor->UpdateVBlankWatch();

    if (misses == 0)
        return;

    GS_Trace_Entry e = {};
    e.type = TRACE_VDP;
    e.vdp.event = TRACE_VDP_MISSED_VBLANK;
    e.vdp.address = m_pProcessor->GetVBlankWatchAddress();
    e.vdp.raw = (m_pProcessor->GetVBlankWatchAccess(true) ? 0x01 : 0x00) |
        (m_pProcessor->GetVBlankWatchAccess(false) ? 0x02 : 0x00);
    e.vdp.auxiliary = (u16)MIN(misses, 0xFFFFU);
    e.vdp.line = (u16)m_iRenderLine;
    e.vdp.hpos = (u16)m_iCycleCounter;
    m_pTraceLogger->TraceLog(e);
#endif
}

void Video::SetNoSpriteLimit(bool noSpriteLimit)
{
    m_bNoSpriteLimit = noSpriteLimit;
}

void Video::Reset(bool bGameGear, bool bPAL, int iGGASIC, bool bGameGearSMSMode)
{
    m_bGameGear = bGameGear;
    m_bGameGearSMSMode = bGameGearSMSMode;
    m_iGameGearASIC = iGGASIC;
    m_bPAL = bPAL;
    m_iLinesPerFrame = bPAL ? GS_LINES_PER_FRAME_PAL : GS_LINES_PER_FRAME_NTSC;
    m_bFirstByteInSequence = true;
    m_VdpBuffer = 0;
    m_iVCounter = m_iLinesPerFrame - 1;
    m_iHCounter = 0;
    m_VdpCode = 0;
    m_VdpBuffer = 0;
#if !defined(GS_DISABLE_DISASSEMBLER)
    m_VdpBufferAddress = 0;
#endif
    m_VdpAddress = 0;
    m_VdpStatus = 0;
    m_ScrollX = 0;
    m_ScrollY = 0;

    for (int i = 0; i < (GS_RESOLUTION_MAX_WIDTH_WITH_OVERSCAN * GS_RESOLUTION_MAX_HEIGHT_WITH_OVERSCAN); i++)
        m_pFrameBuffer[i] = 0;
    for (int i = 0; i < (GS_RESOLUTION_MAX_WIDTH * GS_LINES_PER_FRAME_PAL); i++)
        m_pInfoBuffer[i] = 0;
    for (int i = 0; i < 0x4000; i++)
        m_pVdpVRAM[i] = 0;
    for (int i = 0; i < 0x40; i++)
        m_pVdpCRAM[i] = 0;

    RebuildGGPalette();

    m_VdpRegister[0] = 0x36;
    m_VdpRegister[1] = (m_pCartridge->GetFeatures() & GS_DB_FEATURE_INITIAL_VINT) ? 0xA0 : 0x80;
    m_VdpRegister[2] = 0xFF; // Screen Map Table Base
    m_VdpRegister[3] = 0xFF; // Always $FF
    m_VdpRegister[4] = 0xFF; // Always $FF
    m_VdpRegister[5] = 0xFF; // Sprite Table Base
    m_VdpRegister[6] = 0xFB; // Sprite Pattern Table Base
    m_VdpRegister[7] = 0x00; // Border color #0
    m_VdpRegister[8] = 0x00; // Scroll-X
    m_VdpRegister[9] = 0x00; // Scroll-Y
    m_VdpRegister[10] = 0xFF; // H-line interrupt ($FF=OFF)

    m_bDisplayEnabled = false;
    m_bSpriteOvrRequest = false;
    m_bLineInterruptPending = false;
    m_bSpriteCollisionRequest = false;
    m_iSpriteCollisionX = 0;

    for (int i = 11; i < 16; i++)
        m_VdpRegister[i] = 0;

    m_bExtendedMode224 = false;

    m_Phaser.x = 0;
    m_Phaser.y = 0;
    m_Phaser.enabled = false;
    m_Phaser.detected = false;

    m_LineEvents.hint = false;
    m_LineEvents.scrollx = false;
    m_LineEvents.vcounter = false;
    m_LineEvents.vint = false;
    m_LineEvents.vintFlag = false;
    m_LineEvents.render = false;
    m_LineEvents.display = false;
    m_LineEvents.spriteovr = false;

    m_iCycleCounter = 0;
    m_iNextEventCycle = 0;
    m_iVdpRegister10Counter = m_VdpRegister[10];
    m_iRenderLine = 0;

    m_iScreenWidth = (m_bGameGear && !m_bGameGearSMSMode) ? GS_RESOLUTION_GG_WIDTH : GS_RESOLUTION_SMS_WIDTH;

    m_bTMS9918 = false;
    m_iTMS9918Mode = 0;

    if (m_bGameGear)
    {
        if (m_iGameGearASIC == 1)
        {
            m_Timing[TIMING_VINT] = 26;
            m_Timing[TIMING_XSCROLL] = 16;
            m_Timing[TIMING_HINT] = 28;
            m_Timing[TIMING_VCOUNT] = 27;
            m_Timing[TIMING_FLAG_VINT] = 27;
            m_Timing[TIMING_RENDER] = 186;
            m_Timing[TIMING_DISPLAY] = 20;
            m_Timing[TIMING_SPRITEOVR] = 27;
        }
        else
        {
            m_Timing[TIMING_VINT] = 26;
            m_Timing[TIMING_XSCROLL] = 16;
            m_Timing[TIMING_HINT] = 30;
            m_Timing[TIMING_VCOUNT] = 28;
            m_Timing[TIMING_FLAG_VINT] = 27;
            m_Timing[TIMING_RENDER] = 186;
            m_Timing[TIMING_DISPLAY] = 20;
            m_Timing[TIMING_SPRITEOVR] = 27;
        }
    }
    else
    {
        m_Timing[TIMING_VINT] = 25;
        m_Timing[TIMING_XSCROLL] = 14;
        m_Timing[TIMING_HINT] = 27;
        m_Timing[TIMING_VCOUNT] = 25;
        m_Timing[TIMING_FLAG_VINT] = 25;
        m_Timing[TIMING_RENDER] = 195;
        m_Timing[TIMING_DISPLAY] = 37;
        m_Timing[TIMING_SPRITEOVR] = 25;
    }

    for (int i = 0; i < 64; i++)
    {
        m_NextLineSprites[i] = -1;
    }
}

void Video::RebuildGGPalette()
{
    for (int i = 0; i < 32; i++)
        UpdateGGPalette(i);
}

void Video::UpdateNextEventCycle()
{
    if (m_Phaser.enabled && !m_bGameGear)
    {
        m_iNextEventCycle = 0;
        return;
    }

    int next = GS_CYCLES_PER_LINE;

    if (!m_LineEvents.vint && (m_Timing[TIMING_VINT] < next))
        next = m_Timing[TIMING_VINT];
    if (!m_LineEvents.display && (m_Timing[TIMING_DISPLAY] < next))
        next = m_Timing[TIMING_DISPLAY];
    if (!m_LineEvents.scrollx && (m_Timing[TIMING_XSCROLL] < next))
        next = m_Timing[TIMING_XSCROLL];
    if (!m_LineEvents.hint && (m_Timing[TIMING_HINT] < next))
        next = m_Timing[TIMING_HINT];
    if (!m_LineEvents.vcounter && (m_Timing[TIMING_VCOUNT] < next))
        next = m_Timing[TIMING_VCOUNT];
    if (!m_LineEvents.vintFlag && (m_Timing[TIMING_FLAG_VINT] < next))
        next = m_Timing[TIMING_FLAG_VINT];
    if (!m_LineEvents.spriteovr && !m_bTMS9918 && (m_Timing[TIMING_SPRITEOVR] < next))
        next = m_Timing[TIMING_SPRITEOVR];
    if (!m_LineEvents.render && (m_Timing[TIMING_RENDER] < next))
        next = m_Timing[TIMING_RENDER];

    if (m_bSpriteCollisionRequest && !m_LineEvents.render)
    {
        int col_cycle = (m_bGameGear ? 22 : 20) + ((m_iSpriteCollisionX * 228) / 256);
        if (col_cycle < next)
            next = col_cycle;
    }

    m_iNextEventCycle = next;
}

bool Video::TickEvents()
{
    int max_height = m_bExtendedMode224 ? 224 : 192;
    bool return_vblank = false;

    ///// PHASER /////
    if (m_Phaser.enabled && !m_Phaser.detected && !m_bGameGear)
    {
        CheckPhaser();
    }

    ///// VINT /////
    if (!m_LineEvents.vint && (m_iCycleCounter > m_Timing[TIMING_VINT]))
    {
        m_LineEvents.vint = true;
        if ((m_iRenderLine == (max_height + 1)) && (IsSetBit(m_VdpRegister[1], 5)))
        {
            m_pProcessor->RequestINT(true);
#if !defined(GS_DISABLE_DISASSEMBLER)
            TraceVDPEvent(TRACE_VDP_VINT_REQUEST, 0, 1);
#endif
        }
    }

    ///// DISPLAY ON/OFF /////
    if (!m_LineEvents.display && (m_iCycleCounter >= m_Timing[TIMING_DISPLAY]))
    {
        m_LineEvents.display = true;
        m_bDisplayEnabled = IsSetBit(m_VdpRegister[1], 6);
#if !defined(GS_DISABLE_DISASSEMBLER)
        TraceVDPEvent(TRACE_VDP_DISPLAY_LATCH, m_VdpRegister[1], m_bDisplayEnabled ? 1 : 0);
#endif
    }

    ///// SCROLLX /////
    if (!m_LineEvents.scrollx && (m_iCycleCounter >= m_Timing[TIMING_XSCROLL]))
    {
        m_LineEvents.scrollx = true;
        m_ScrollX = m_VdpRegister[8];   // latch scroll X
#if !defined(GS_DISABLE_DISASSEMBLER)
        TraceVDPEvent(TRACE_VDP_SCROLL_X_LATCH, m_VdpRegister[8], m_ScrollX);
#endif
    }

    ///// HINT /////
    if (!m_LineEvents.hint && (m_iCycleCounter >= m_Timing[TIMING_HINT]))
    {
        m_LineEvents.hint = true;
        if (m_iRenderLine <= max_height)
        {
            if (m_iVdpRegister10Counter == 0)
            {
                m_iVdpRegister10Counter = m_VdpRegister[10];
                if (!m_bTMS9918)
                {
                    m_bLineInterruptPending = true;
                    if (IsSetBit(m_VdpRegister[0], 4))
                    {
                        m_pProcessor->RequestINT(true);
#if !defined(GS_DISABLE_DISASSEMBLER)
                        TraceVDPEvent(TRACE_VDP_HINT_REQUEST, 0, 1, (u16)m_iVdpRegister10Counter);
#endif
                    }
                }
            }
            else
            {
                m_iVdpRegister10Counter--;
            }
        }
        else
            m_iVdpRegister10Counter = m_VdpRegister[10];
    }

    ///// VCOUNT /////
    if (!m_LineEvents.vcounter && (m_iCycleCounter >= m_Timing[TIMING_VCOUNT]))
    {
        m_LineEvents.vcounter = true;
        m_iVCounter++;
        if (m_iVCounter >= m_iLinesPerFrame)
        {
            m_ScrollY = m_VdpRegister[9];   // latch scroll Y
            m_iVCounter = 0;
#if !defined(GS_DISABLE_DISASSEMBLER)
            TraceVDPEvent(TRACE_VDP_SCROLL_Y_LATCH, m_VdpRegister[9], m_ScrollY);
#endif
        }
    }

    ///// FLAG VINT /////
    if (!m_LineEvents.vintFlag && (m_iCycleCounter >= m_Timing[TIMING_FLAG_VINT]))
    {
        m_LineEvents.vintFlag = true;
        if (m_iRenderLine == (max_height + 1))
        {
#if !defined(GS_DISABLE_DISASSEMBLER)
            TraceMissedVBlank();
            u8 status_before = m_VdpStatus;
#endif
            m_VdpStatus = SetBit(m_VdpStatus, 7);
#if !defined(GS_DISABLE_DISASSEMBLER)
            TraceVDPEvent(TRACE_VDP_VINT_FLAG, 0, 1, 0, 0, status_before, m_VdpStatus);
#endif
        }
    }

    ///// SPRITE COLLISION /////
    if (m_bSpriteCollisionRequest && !m_LineEvents.render)
    {
        int col_offset = m_bGameGear ? 22 : 20;
        int col_cycle = col_offset + ((m_iSpriteCollisionX * 228) / 256);

        if (m_iCycleCounter >= col_cycle)
        {
            m_bSpriteCollisionRequest = false;
#if !defined(GS_DISABLE_DISASSEMBLER)
            u8 status_before = m_VdpStatus;
#endif
            m_VdpStatus = SetBit(m_VdpStatus, 5);
#if !defined(GS_DISABLE_DISASSEMBLER)
            TraceVDPEvent(TRACE_VDP_SPRITE_COLLISION, (u8)m_iSpriteCollisionX, 1, (u16)m_iSpriteCollisionX, 0, status_before, m_VdpStatus);
#endif
        }
    }

    ///// SPRITE OVR /////
    if (!m_LineEvents.spriteovr && (m_iCycleCounter >= m_Timing[TIMING_SPRITEOVR]) && !m_bTMS9918)
    {
        m_LineEvents.spriteovr = true;

        if (m_bSpriteOvrRequest)
        {
            m_bSpriteOvrRequest = false;
#if !defined(GS_DISABLE_DISASSEMBLER)
            u8 status_before = m_VdpStatus;
#endif
            m_VdpStatus = SetBit(m_VdpStatus, 6);
#if !defined(GS_DISABLE_DISASSEMBLER)
            TraceVDPEvent(TRACE_VDP_SPRITE_OVERFLOW, 0, 1, 0, 0, status_before, m_VdpStatus);
#endif
        }
    }

    ///// RENDER /////
    if (!m_LineEvents.render && (m_iCycleCounter >= m_Timing[TIMING_RENDER]))
    {
        if (m_iRenderLine == 0)
        {
            m_iHideLeftBarOffset = 0;

            if ((m_HideLeftBar != HideLeftBarNo) && (!m_bGameGear) && (!m_bTMS9918) && ((m_Overscan == OverscanDisabled) || (m_Overscan == OverscanTopBottom)))
            {
                if (m_HideLeftBar == HideLeftBarAlways)
                    m_iHideLeftBarOffset = 8;
                else if (m_HideLeftBar == HideLeftBarAuto)
                    m_iHideLeftBarOffset = IsSetBit(m_VdpRegister[0], 5) ? 8 : 0;
            }
        }

        m_LineEvents.render = true;
        ScanLine(m_iRenderLine);
    }

    ///// END OF LINE /////
    if (m_iCycleCounter >= GS_CYCLES_PER_LINE)
    {
        if (m_iRenderLine == (max_height - 1))
        {
            return_vblank = true;
        }
        m_iRenderLine++;
        m_iRenderLine %= m_iLinesPerFrame;
        m_iCycleCounter -= GS_CYCLES_PER_LINE;
        m_LineEvents.hint = false;
        m_LineEvents.scrollx = false;
        m_LineEvents.vcounter = false;
        m_LineEvents.vint = false;
        m_LineEvents.vintFlag = false;
        m_LineEvents.render = false;
        m_LineEvents.display = false;
        m_LineEvents.spriteovr = false;
        m_Phaser.detected = false;
    }

    UpdateNextEventCycle();

    return return_vblank;
}

void Video::LatchHCounter()
{
    m_iHCounter = kVdpHCounter[m_iCycleCounter % GS_CYCLES_PER_LINE];
#if !defined(GS_DISABLE_DISASSEMBLER)
    TraceVDPEvent(TRACE_VDP_TIMING, 0, (u8)m_iHCounter);
#endif
}

u8 Video::GetVCounter()
{
    if (m_bPAL)
    {
        if (m_bExtendedMode224)
        {
            // 224 lines
            if (m_iVCounter > 0x102)
                return m_iVCounter - 0x39;
            else if (m_iVCounter > 0xFF)
                return m_iVCounter - 0x100;
            else
                return m_iVCounter;
        }
        else
        {
            // 192 lines
            if (m_iVCounter > 0xF2)
                return m_iVCounter - 0x39;
            else
                return m_iVCounter;
        }
    }
    // NTSC
    else
    {
        if (m_bExtendedMode224)
        {
            // 224 lines
            if (m_iVCounter > 0xEA)
                return m_iVCounter - 0x06;
            else
                return m_iVCounter;
        }
        else
        {
            // 192 lines
            if (m_iVCounter > 0xDA)
                return m_iVCounter - 0x06;
            else
                return m_iVCounter;
        }
    }
}

u8 Video::GetHCounter()
{
    return m_iHCounter;
}

u8 Video::GetDataPort()
{
#if !defined(GS_DISABLE_DISASSEMBLER)
    u16 returned_address = m_VdpBufferAddress;
#endif
    m_bFirstByteInSequence = true;
    u8 ret = m_VdpBuffer;
#if !defined(GS_DISABLE_DISASSEMBLER)
    m_VdpBufferAddress = m_VdpAddress;
#endif
    m_VdpBuffer = m_pVdpVRAM[m_VdpAddress];
#if !defined(GS_DISABLE_DISASSEMBLER)
    m_pProcessor->CheckMemoryBreakpoints(Processor::GS_BREAKPOINT_TYPE_VRAM, m_VdpAddress, true);
#endif
    m_VdpAddress = (m_VdpAddress + 1) & 0x3FFF;
#if !defined(GS_DISABLE_DISASSEMBLER)
    TraceVDPEvent(TRACE_VDP_DATA_READ, ret, ret, 0, 0, 0, 0, returned_address);
#endif
    return ret;
}

u8 Video::GetStatusFlags()
{
    u8 ret = m_VdpStatus | (m_bTMS9918 ? 0 : 0x1F);
    m_bFirstByteInSequence = true;
    m_VdpStatus = 0x00;
    m_bLineInterruptPending = false;
    if (IsSetBit(ret, 7))
        m_LineEvents.vint = true;
    m_pProcessor->RequestINT(false);
    u8 status_before = ret & (m_bTMS9918 ? 0xFF : 0xE0);
    TraceVDPEvent(TRACE_VDP_STATUS_READ, status_before, ret, 0, 0, status_before, m_VdpStatus);
    return ret;
}

u8 Video::GetStatusFlagsDebug()
{
    return m_VdpStatus | (m_bTMS9918 ? 0 : 0x1F);
}

bool Video::IsExtendedMode224()
{
    return m_bExtendedMode224;
}

bool Video::IsSG1000Mode()
{
    return m_bTMS9918;
}

void Video::WriteData(u8 data)
{
    m_bFirstByteInSequence = true;
#if !defined(GS_DISABLE_DISASSEMBLER)
    m_VdpBufferAddress = m_VdpAddress;
#endif
    m_VdpBuffer = data;

    if (m_VdpCode == 0x03)
    {
        u16 cram_addr = m_VdpAddress & ((m_bGameGear && !m_bGameGearSMSMode) ? 0x3F : 0x1F);
        m_pVdpCRAM[cram_addr] = data;
        if (m_bGameGear && !m_bGameGearSMSMode)
            UpdateGGPalette(cram_addr >> 1);
#if !defined(GS_DISABLE_DISASSEMBLER)
        m_pProcessor->CheckMemoryBreakpoints(Processor::GS_BREAKPOINT_TYPE_CRAM, cram_addr, false);
#endif
        TraceVDPEvent(TRACE_VDP_CRAM_WRITE, data, 0, 0, 0, 0, 0, cram_addr);
    }
    else
    {
        m_pVdpVRAM[m_VdpAddress] = data;
#if !defined(GS_DISABLE_DISASSEMBLER)
        m_pProcessor->CheckMemoryBreakpoints(Processor::GS_BREAKPOINT_TYPE_VRAM, m_VdpAddress, false);
#endif
        TraceVDPEvent(TRACE_VDP_DATA_WRITE, data, 0, 0, 0, 0, 0, m_VdpAddress);
    }
    m_VdpAddress = (m_VdpAddress + 1) & 0x3FFF;
}

void Video::WriteControl(u8 data)
{
    if (m_bFirstByteInSequence)
    {
        m_bFirstByteInSequence = false;
        m_VdpAddress = (m_VdpAddress & 0x3F00) | data;
#if !defined(GS_DISABLE_DISASSEMBLER)
        TraceVDPEvent(TRACE_VDP_CONTROL, data, 0, 1);
#endif
    }
    else
    {
        m_bFirstByteInSequence = true;

        m_VdpCode = (data >> 6) & 0x03;
        m_VdpAddress = ((data & 0x3F) << 8) | (m_VdpAddress & 0x00FF);
    #if !defined(GS_DISABLE_DISASSEMBLER)
        TraceVDPEvent(TRACE_VDP_CONTROL, data, m_VdpCode, 2);
    #endif

        switch (data & 0xC0)
        {
            case 0x00:
            {
#if !defined(GS_DISABLE_DISASSEMBLER)
                m_VdpBufferAddress = m_VdpAddress;
#endif
                m_VdpBuffer = m_pVdpVRAM[m_VdpAddress];
#if !defined(GS_DISABLE_DISASSEMBLER)
                m_pProcessor->CheckMemoryBreakpoints(Processor::GS_BREAKPOINT_TYPE_VRAM, m_VdpAddress, true);
#endif
                m_VdpAddress = (m_VdpAddress + 1) & 0x3FFF;
                break;
            }
            case 0x80:
            {
                u8 reg = data & 0x0F;
                u8 value = (m_VdpAddress & 0x00FF);
#if !defined(GS_DISABLE_DISASSEMBLER)
                bool previous_vint_irq = IsSetBit(m_VdpStatus, 7) && IsSetBit(m_VdpRegister[1], 5);
                bool previous_hint_irq = !m_bTMS9918 && m_bLineInterruptPending && IsSetBit(m_VdpRegister[0], 4);
#endif

                if (reg == 1 && m_pCartridge->IsSG1000() && !m_pCartridge->IsSG1000II())
                {
                    u8 old_bit7 = m_VdpRegister[1] & 0x80;
                    u8 new_bit7 = value & 0x80;

                    if (old_bit7 != new_bit7)
                    {
                        u8 temp[0x4000];
                        memcpy(temp, m_pVdpVRAM, 0x4000);

                        for (int i = 0; i < 0x4000; i += 2)
                        {
                            int new_addr;
                            if (new_bit7)
                            {
                                // 4K -> 16K
                                new_addr = (i & 0x3F) | ((i & 0x3F80) >> 1) | ((i & 0x40) << 7);
                            }
                            else
                            {
                                // 16K -> 4K
                                new_addr = (i & 0x3F) | ((i & 0x1FC0) << 1) | ((i & 0x2000) >> 7);
                            }
                            *(u16 *)(m_pVdpVRAM + new_addr) = *(u16 *)(temp + i);
                        }
                    }
                }

                m_VdpRegister[reg] = value;
#if !defined(GS_DISABLE_DISASSEMBLER)
                m_pProcessor->CheckMemoryBreakpoints(Processor::GS_BREAKPOINT_TYPE_VDP_REGISTER, reg, false);
                TraceVDPEvent(TRACE_VDP_REG_WRITE, value, m_VdpRegister[reg], 0, reg);
#endif

                if (reg < 2)
                {
#if !defined(GS_DISABLE_DISASSEMBLER)
                    int previous_mode = m_iTMS9918Mode;
#endif
                    m_bExtendedMode224 = ((m_VdpRegister[0] & 0x06) == 0x06) && ((m_VdpRegister[1] & 0x18) == 0x10);
                    m_iTMS9918Mode = CalculateVideoMode();
                    m_bTMS9918 = !m_bGameGear && (m_iTMS9918Mode != 4);
                    m_iNextEventCycle = 0;
#if !defined(GS_DISABLE_DISASSEMBLER)
                    if (previous_mode != m_iTMS9918Mode)
                        TraceVDPEvent(TRACE_VDP_MODE_CHANGE, (u8)previous_mode, (u8)m_iTMS9918Mode);
#endif

                    bool vint_irq = IsSetBit(m_VdpStatus, 7) && IsSetBit(m_VdpRegister[1], 5);
                    bool hint_irq = !m_bTMS9918 && m_bLineInterruptPending && IsSetBit(m_VdpRegister[0], 4);
                    m_pProcessor->RequestINT(vint_irq || hint_irq);
#if !defined(GS_DISABLE_DISASSEMBLER)
                    if ((previous_vint_irq || previous_hint_irq) != (vint_irq || hint_irq))
                    {
                        u8 event = (vint_irq || (!hint_irq && previous_vint_irq)) ?
                            TRACE_VDP_VINT_REQUEST : TRACE_VDP_HINT_REQUEST;
                        TraceVDPEvent(event, 0, (vint_irq || hint_irq) ? 1 : 0);
                    }
#endif
                }
                else if (reg > 10)
                {
                    Debug("--> ** Attempting to write on VDP REG %d: %X", reg, data);
                }
                break;
            }
        }
    }
}

void Video::ScanLine(int line)
{
    if (m_bGameGear && !m_bGameGearSMSMode && m_bGGPaletteExternalAccess)
        RebuildGGPalette();

    int max_height = m_bExtendedMode224 ? 224 : 192;
    int next_line = line + 1;
    next_line %= m_iLinesPerFrame;

    if (!m_bTMS9918)
    {
        ParseSpritesSMSGG(next_line);
        TraceSpriteBudget(next_line);
    }

    if (m_bDisplayEnabled)
    {
        // DISPLAY ON
        if (m_bTMS9918)
        {
            if (line < max_height)
            {
                RenderBackgroundTMS9918(line);
                RenderSpritesTMS9918(line);
                TraceSpriteBudget(line);
            }
        }
        else
        {
            RenderBackgroundSMSGG(line);
            RenderSpritesSMSGG(next_line);
        }
    }
    else
    {
        // DISPLAY OFF
        if (line < max_height)
        {
            u16 color = 0;
            if (m_bTMS9918)
                color = m_VdpRegister[7] & 0x0F;
            else
                color = CachedColorFromPalette((m_VdpRegister[7] & 0x0F) + 16);

            int line_width = line * m_iScreenWidth;

            for (int scx = 0; scx < m_iScreenWidth; scx++)
            {
                int pixel = line_width + scx;
                m_pFrameBuffer[pixel] = color;
                m_pInfoBuffer[pixel] = 0;
            }
        }
    }
}

void Video::RenderBackgroundSMSGG(int line)
{
    int y_offset = m_bExtendedMode224 ? GS_RESOLUTION_GG_Y_OFFSET_EXTENDED : GS_RESOLUTION_GG_Y_OFFSET;
    bool game_gear = m_bGameGear && !m_bGameGearSMSMode;
    int scy_adjust = game_gear ? y_offset : 0;
    int scy = line;
    int line_width_info = line * (m_iScreenWidth - m_iHideLeftBarOffset);
    int line_width_screen = (line - scy_adjust) * (m_iScreenWidth - m_iHideLeftBarOffset);
    int origin_x = m_ScrollX;
    if ((line < 16) && IsSetBit(m_VdpRegister[0], 6))
        origin_x = 0;
    int origin_y = m_ScrollY;

    u16 map_address = (m_VdpRegister[2] & (m_bExtendedMode224 ? 0x0C : 0x0E)) << 10;
    int map_y = scy + origin_y;

    if (m_bExtendedMode224)
    {
        map_address |= 0x700;
        map_y &= 0xFF;
    }
    else if (map_y >= 224)
            map_y -= 224;

    int tile_y = map_y >> 3;
    int tile_y_offset = map_y & 7;

    int scx_begin = game_gear ? GS_RESOLUTION_GG_X_OFFSET : m_iHideLeftBarOffset;
    int scx_end = scx_begin + m_iScreenWidth - m_iHideLeftBarOffset;
    int max_height = m_bExtendedMode224 ? 224 : 192;
    bool mask_left = IsSetBit(m_VdpRegister[0], 5);
    bool lock_right = IsSetBit(m_VdpRegister[0], 7);
    bool render_line = !game_gear || ((line >= y_offset) && (line < (y_offset + GS_RESOLUTION_GG_HEIGHT)));

    if ((line >= max_height) || !render_line)
    {
        for (int scx = scx_begin; scx < scx_end; scx++)
            m_pInfoBuffer[line_width_info + scx - scx_begin] = 0;
        return;
    }

    u16* frame_buffer = m_pFrameBuffer;
    u8* info_buffer = m_pInfoBuffer;
    u8* vram = m_pVdpVRAM;
    u16 palette[32];

    for (int i = 0; i < 32; i++)
        palette[i] = CachedColorFromPalette(i);

    int scx = scx_begin;
    while (scx < scx_end)
    {
        int scx_diff = scx - scx_begin;
        int pixel_screen = line_width_screen + scx_diff;
        int pixel_info = line_width_info + scx_diff;

        if (mask_left && (scx < 8))
        {
            int span = MIN(8 - scx, scx_end - scx);
            int palette_color = (m_VdpRegister[7] & 0x0F) + 16;

            for (int pixel = 0; pixel < span; pixel++)
            {
                frame_buffer[pixel_screen] = palette[palette_color];
                info_buffer[pixel_info] = 0;
                pixel_screen++;
                pixel_info++;
            }

            scx += span;
            continue;
        }

        int current_tile_y = tile_y;
        int current_tile_y_offset = tile_y_offset;

        if (lock_right && (scx >= 192))
        {
            current_tile_y = scy >> 3;
            current_tile_y_offset = scy & 7;
        }

        u8 map_x = scx - origin_x;
        int tile_x = map_x >> 3;
        int tile_x_offset = map_x & 7;
        int span = 8 - tile_x_offset;

        if (lock_right && (scx < 192) && ((scx + span) > 192))
            span = 192 - scx;
        if ((scx + span) > scx_end)
            span = scx_end - scx;

        int tile_addr = map_address + (((current_tile_y << 5) + tile_x) << 1);
        int tile_index = vram[tile_addr];
        int tile_info = vram[tile_addr + 1];
        if (IsSetBit(tile_info, 0))
            tile_index = (tile_index | 0x0100) & 0x1FF;

        bool hflip = IsSetBit(tile_info, 1);
        bool vflip = IsSetBit(tile_info, 2);
        int palette_offset = IsSetBit(tile_info, 3) ? 16 : 0;
        bool priority = IsSetBit(tile_info, 4);

        int tile_data_addr = tile_index << 5;
        tile_data_addr += ((vflip ? 7 - current_tile_y_offset : current_tile_y_offset) << 2);

        u32 pixels = m_BitplaneLUT[vram[tile_data_addr]] |
                (m_BitplaneLUT[vram[tile_data_addr + 1]] << 1) |
                (m_BitplaneLUT[vram[tile_data_addr + 2]] << 2) |
                (m_BitplaneLUT[vram[tile_data_addr + 3]] << 3);
        int tile_pixel_x = hflip ? tile_x_offset : 7 - tile_x_offset;
        int tile_pixel_step = hflip ? 1 : -1;

        for (int pixel = 0; pixel < span; pixel++)
        {
            int palette_color = (int)((pixels >> (tile_pixel_x << 2)) & 0x0F) + palette_offset;
            bool final_priority = priority && ((palette_color - palette_offset) != 0);

            if (((info_buffer[pixel_info] & 0x01) == 0) || final_priority)
                frame_buffer[pixel_screen] = palette[palette_color];

            info_buffer[pixel_info] = 0;

            pixel_screen++;
            pixel_info++;
            tile_pixel_x += tile_pixel_step;
        }

        scx += span;
    }
}

void Video::ParseSpritesSMSGG(int line)
{
    u16 sprite_table_address = (m_VdpRegister[5] << 7) & 0x3F00;
    int buffer_index = 0;
    int max_height = m_bExtendedMode224 ? 224 : 192;
    int max_sprites = m_bNoSpriteLimit ? 64 : 8;

    for (int sprite = 0; sprite < 64; sprite++)
    {
        int sprite_index = sprite_table_address + sprite;

        if (!m_bExtendedMode224 && (m_pVdpVRAM[sprite_index] == 0xD0))
        {
            break;
        }

        int sprite_y = m_pVdpVRAM[sprite_index] + 1;
        int sprite_height = IsSetBit(m_VdpRegister[1], 1) ? 16 : 8;
        bool sprite_zoom = IsSetBit(m_VdpRegister[1], 0);
        if (sprite_zoom)
            sprite_height <<= 1;
        int sprite_y2 = sprite_y + sprite_height;

        int sprite_y_offscreen = ((sprite_y > 240) && (sprite_y <= 256)) ? sprite_y - 256 : sprite_y;
        int sprite_y_offscreen2 = sprite_y_offscreen + sprite_height;

        if (((line >= sprite_y) && (line < sprite_y2)) || ((line >= sprite_y_offscreen) && (line < sprite_y_offscreen2)))
        {
            if (buffer_index > 7)
            {
                if (line < max_height)
                    m_bSpriteOvrRequest = true;
                if (!m_bNoSpriteLimit)
                    break;
            }

            if (buffer_index < max_sprites)
            {
                m_NextLineSprites[buffer_index] = sprite;
                buffer_index++;
            }
        }
    }

    for (int i = buffer_index; i < max_sprites; i++)
    {
        m_NextLineSprites[i] = -1;
    }
}

void Video::RenderSpritesSMSGG(int line)
{
    int max_height = m_bExtendedMode224 ? 224 : 192;

    if ((line >= max_height) && (line < 240))
        return;

    int y_offset = m_bExtendedMode224 ? GS_RESOLUTION_GG_Y_OFFSET_EXTENDED : GS_RESOLUTION_GG_Y_OFFSET;
    u16 sprite_table_address = (m_VdpRegister[5] << 7) & 0x3F00;
    u16 sprite_table_address_2 = sprite_table_address + 0x80;
    int sprite_collision = false;
    int sprite_collision_x = 0;
    int scy_adjust = (m_bGameGear && !m_bGameGearSMSMode) ? y_offset : 0;
    int line_width_info = line * (m_iScreenWidth - m_iHideLeftBarOffset);
    int line_width_screen = (line - scy_adjust) * (m_iScreenWidth - m_iHideLeftBarOffset);
    int sprite_width = 8;
    bool sprite_height_16 = IsSetBit(m_VdpRegister[1], 1);
    bool sprite_zoom = IsSetBit(m_VdpRegister[1], 0);
    if (sprite_zoom)
    {
        sprite_width <<= 1;
    }
    int sprite_shift = IsSetBit(m_VdpRegister[0], 3) ? 8 : 0;
    u16 sprite_tiles_address = (m_VdpRegister[6] << 11) & 0x2000;

    int render_sprite_count = m_bNoSpriteLimit ? 64 : 8;

    int scx_begin = (m_bGameGear && !m_bGameGearSMSMode) ? GS_RESOLUTION_GG_X_OFFSET : m_iHideLeftBarOffset;
    int scx_end = scx_begin + (m_iScreenWidth - m_iHideLeftBarOffset);

    for (int i = render_sprite_count - 1; i >= 0; i--)
    {
        int sprite = m_NextLineSprites[i];

        if (sprite < 0)
            continue;

        u16 sprite_info_address = sprite_table_address_2 + (sprite << 1);
        int sprite_index = sprite_table_address + sprite;

        int sprite_y = m_pVdpVRAM[sprite_index] + 1;

        if ((sprite_y > 240) && (sprite_y <= 256) && (line < max_height))
        {
            sprite_y -= 256;
        }

        int sprite_x = m_pVdpVRAM[sprite_info_address] - sprite_shift;
        if (sprite_x >= GS_RESOLUTION_MAX_WIDTH)
            continue;

        int sprite_tile = m_pVdpVRAM[sprite_info_address + 1];
        sprite_tile &= sprite_height_16 ? 0xFE : 0xFF;
        int sprite_tile_addr = sprite_tiles_address + (sprite_tile << 5) +  (((line - sprite_y) >> (sprite_zoom ? 1 : 0)) << 2);

        for (int tile_x = 0; tile_x < sprite_width; tile_x++)
        {
            int sprite_pixel_x = sprite_x + tile_x;
            if (sprite_pixel_x >= scx_end)
                break;
            if (sprite_pixel_x < scx_begin)
                continue;
            if (IsSetBit(m_VdpRegister[0], 5) && (sprite_pixel_x < 8))
                continue;

            int x_diff = sprite_pixel_x - scx_begin;
            int pixel_screen = line_width_screen + x_diff;
            int pixel_info = line_width_info + x_diff;

            int tile_x_adjusted = tile_x >> (sprite_zoom ? 1 : 0);
            int tile_pixel_x = 0;

            if (tile_x_adjusted < 8)
                tile_pixel_x = 7 - tile_x_adjusted;
            else
                tile_pixel_x = 15 - tile_x_adjusted;

            int palette_color = ((m_pVdpVRAM[sprite_tile_addr] >> tile_pixel_x) & 0x01) +
                    (((m_pVdpVRAM[sprite_tile_addr + 1] >> tile_pixel_x) & 0x01) << 1) +
                    (((m_pVdpVRAM[sprite_tile_addr + 2] >> tile_pixel_x) & 0x01) << 2) +
                    (((m_pVdpVRAM[sprite_tile_addr + 3] >> tile_pixel_x) & 0x01) << 3);
            if (palette_color == 0)
                continue;

            palette_color += 16;

            if (m_bGameGear && !m_bGameGearSMSMode)
            {
                if ((line >= y_offset) && (line < (y_offset + GS_RESOLUTION_GG_HEIGHT)))
                    m_pFrameBuffer[pixel_screen] = CachedColorFromPalette(palette_color);
            }
            else
            {
                if (line < max_height)
                    m_pFrameBuffer[pixel_screen] = CachedColorFromPalette(palette_color);
            }

            if ((m_pInfoBuffer[pixel_info] & 0x01) != 0)
            {
                if (!sprite_collision)
                {
                    sprite_collision = true;
                    sprite_collision_x = sprite_pixel_x;
                }
            }

            m_pInfoBuffer[pixel_info] |= 0x01;
        }
    }

    if (sprite_collision)
    {
        m_bSpriteCollisionRequest = true;
        m_iSpriteCollisionX = sprite_collision_x;
    }
}

void Video::RenderBackgroundTMS9918(int line)
{
    int line_offset = line * m_iScreenWidth;

    int name_table_addr = m_VdpRegister[2] << 10;
    int color_table_addr = m_VdpRegister[3] << 6;
    int pattern_table_addr = m_VdpRegister[4] << 11;
    int region_mask = ((m_VdpRegister[4] & 0x03) << 8) | 0xFF;
    int color_mask = ((m_VdpRegister[3] & 0x7F) << 3) | 0x07;
    int backdrop_color = m_VdpRegister[7] & 0x0F;
    backdrop_color = (backdrop_color > 0) ? backdrop_color : 1;

    int tile_y = line >> 3;
    int tile_y_offset = line & 7;
    int region = 0;

    switch (m_iTMS9918Mode)
    {
        case 1:
        {
            int fg_color = (m_VdpRegister[7] >> 4) & 0x0F;
            int bg_color = backdrop_color;
            fg_color = (fg_color > 0) ? fg_color : backdrop_color;

            for (int i = 0; i < 8; i++)
            {
                int pixel = line_offset + i;
                m_pFrameBuffer[pixel] = bg_color;
                m_pFrameBuffer[pixel + 248] = bg_color;
                m_pInfoBuffer[pixel] = 0x00;
                m_pInfoBuffer[pixel + 248] = 0x00;
            }

            for (int tile_x = 0; tile_x < 40; tile_x++)
            {
                int tile_number = (tile_y * 40) + tile_x;
                int name_tile_addr = name_table_addr + tile_number;
                int name_tile = m_pVdpVRAM[name_tile_addr];
                u8 pattern_line = m_pVdpVRAM[pattern_table_addr + (name_tile << 3) + tile_y_offset];

                int screen_offset = line_offset + (tile_x * 6) + 8;

                for (int tile_pixel = 0; tile_pixel < 6; tile_pixel++)
                {
                    int pixel = screen_offset + tile_pixel;
                    m_pFrameBuffer[pixel] = IsSetBit(pattern_line, 7 - tile_pixel) ? fg_color : bg_color;
                    m_pInfoBuffer[pixel] = 0x00;
                }
            }
            return;
        }
        case 2:
        {
            pattern_table_addr &= 0x2000;
            color_table_addr &= 0x2000;
            region = (tile_y & 0x18) << 5;
            break;
        }
        case 3:
        {
            pattern_table_addr &= 0x2000;
            break;
        }
    }

    for (int tile_x = 0; tile_x < 32; tile_x++)
    {
        int tile_number = (tile_y << 5) + tile_x;
        int name_tile_addr = name_table_addr + tile_number;
        int name_tile = m_pVdpVRAM[name_tile_addr];
        u8 pattern_line = 0;
        u8 color_line = 0;

        if (m_iTMS9918Mode == 3)
        {
            int offset_color = pattern_table_addr + (name_tile << 3) + ((tile_y & 0x03) << 1) + (line & 0x04 ? 1 : 0);
            color_line = m_pVdpVRAM[offset_color];

            int left_color = color_line >> 4;
            int right_color = color_line & 0x0F;
            left_color = (left_color > 0) ? left_color : backdrop_color;
            right_color = (right_color > 0) ? right_color : backdrop_color;

            int screen_offset = line_offset + (tile_x << 3);

            for (int tile_pixel = 0; tile_pixel < 4; tile_pixel++)
            {
                int pixel = screen_offset + tile_pixel;
                m_pFrameBuffer[pixel] = left_color;
                m_pInfoBuffer[pixel] = 0x00;
            }

            for (int tile_pixel = 4; tile_pixel < 8; tile_pixel++)
            {
                int pixel = screen_offset + tile_pixel;
                m_pFrameBuffer[pixel] = right_color;
                m_pInfoBuffer[pixel] = 0x00;
            }

            continue;
        }
        else if (m_iTMS9918Mode == 0)
        {
            pattern_line = m_pVdpVRAM[pattern_table_addr + (name_tile << 3) + tile_y_offset];
            color_line = m_pVdpVRAM[color_table_addr + (name_tile >> 3)];
        }
        else if (m_iTMS9918Mode == 2)
        {
            name_tile += region;
            pattern_line = m_pVdpVRAM[pattern_table_addr + ((name_tile & region_mask) << 3) + tile_y_offset];
            color_line = m_pVdpVRAM[color_table_addr + ((name_tile & color_mask) << 3) + tile_y_offset];
        }

        int fg_color = color_line >> 4;
        int bg_color = color_line & 0x0F;
        fg_color = (fg_color > 0) ? fg_color : backdrop_color;
        bg_color = (bg_color > 0) ? bg_color : backdrop_color;

        int screen_offset = line_offset + (tile_x << 3);

        for (int tile_pixel = 0; tile_pixel < 8; tile_pixel++)
        {
            int pixel = screen_offset + tile_pixel;
            m_pFrameBuffer[pixel] = IsSetBit(pattern_line, 7 - tile_pixel) ? fg_color : bg_color;
            m_pInfoBuffer[pixel] = 0x00;
        }
    }
}

void Video::RenderSpritesTMS9918(int line)
{
    int sprite_count = 0;
    int line_width = line * m_iScreenWidth;
    int sprite_size = IsSetBit(m_VdpRegister[1], 1) ? 16 : 8;
    bool sprite_zoom = IsSetBit(m_VdpRegister[1], 0);
    if (sprite_zoom)
        sprite_size *= 2;
    u16 sprite_attribute_addr = (m_VdpRegister[5] & 0x7F) << 7;
    u16 sprite_pattern_addr = (m_VdpRegister[6] & 0x07) << 11;

    int max_sprite = 31;

    for (int sprite = 0; sprite <= max_sprite; sprite++)
    {
        if (m_pVdpVRAM[sprite_attribute_addr + (sprite << 2)] == 0xD0)
        {
            max_sprite = sprite - 1;
            break;
        }
    }

    for (int sprite = 0; sprite <= max_sprite; sprite++)
    {
        int sprite_attribute_offset = sprite_attribute_addr + (sprite << 2);
        int sprite_y = (m_pVdpVRAM[sprite_attribute_offset] + 1) & 0xFF;

        if (sprite_y >= 0xE0)
            sprite_y = -(0x100 - sprite_y);

        if ((sprite_y > line) || ((sprite_y + sprite_size) <= line))
            continue;

        sprite_count++;
        if (!IsSetBit(m_VdpStatus, 6) && (sprite_count > 4))
        {
#if !defined(GS_DISABLE_DISASSEMBLER)
            u8 status_before = m_VdpStatus;
#endif
            m_VdpStatus = SetBit(m_VdpStatus, 6);
            m_VdpStatus = (m_VdpStatus & 0xE0) | sprite;
#if !defined(GS_DISABLE_DISASSEMBLER)
            TraceVDPEvent(TRACE_VDP_SPRITE_OVERFLOW, (u8)sprite, 1, (u16)sprite, 0, status_before, m_VdpStatus);
#endif
        }

        int sprite_color = m_pVdpVRAM[sprite_attribute_offset + 3] & 0x0F;

        if (sprite_color == 0)
            continue;

        int sprite_shift = (m_pVdpVRAM[sprite_attribute_offset + 3] & 0x80) ? 32 : 0;
        int sprite_x = m_pVdpVRAM[sprite_attribute_offset + 1] - sprite_shift;

        if (sprite_x >= GS_RESOLUTION_MAX_WIDTH)
            continue;

        int sprite_tile = m_pVdpVRAM[sprite_attribute_offset + 2];
        sprite_tile &= IsSetBit(m_VdpRegister[1], 1) ? 0xFC : 0xFF;

        int sprite_line_addr = sprite_pattern_addr + (sprite_tile << 3) + ((line - sprite_y ) >> (sprite_zoom ? 1 : 0));

        for (int tile_x = 0; tile_x < sprite_size; tile_x++)
        {
            int sprite_pixel_x = sprite_x + tile_x;
            if (sprite_pixel_x >= m_iScreenWidth)
                break;
            if (sprite_pixel_x < 0)
                continue;

            int pixel = line_width + sprite_pixel_x;

            bool sprite_pixel = false;

            int tile_x_adjusted = tile_x >> (sprite_zoom ? 1 : 0);

            if (tile_x_adjusted < 8)
                sprite_pixel = IsSetBit(m_pVdpVRAM[sprite_line_addr & 0x3FFF], 7 - tile_x_adjusted);
            else
                sprite_pixel = IsSetBit(m_pVdpVRAM[(sprite_line_addr + 16) & 0x3FFF], 15 - tile_x_adjusted);

            if (sprite_pixel && ((sprite_count < 5) || m_bNoSpriteLimit))
            {
                if (!IsSetBit(m_pInfoBuffer[pixel], 0) && (sprite_color > 0))
                {
                    m_pFrameBuffer[pixel] = sprite_color;
                    m_pInfoBuffer[pixel] = SetBit(m_pInfoBuffer[pixel], 0);
                }

                if (IsSetBit(m_pInfoBuffer[pixel], 1))
                {
#if !defined(GS_DISABLE_DISASSEMBLER)
                    bool collision_set = IsSetBit(m_VdpStatus, 5);
                    u8 status_before = m_VdpStatus;
#endif
                    m_VdpStatus = SetBit(m_VdpStatus, 5);
#if !defined(GS_DISABLE_DISASSEMBLER)
                    if (!collision_set)
                        TraceVDPEvent(TRACE_VDP_SPRITE_COLLISION, (u8)sprite_pixel_x, 1, (u16)sprite_pixel_x, 0, status_before, m_VdpStatus);
#endif
                }
                else
                {
                    m_pInfoBuffer[pixel] = SetBit(m_pInfoBuffer[pixel], 1);
                }
            }
        }
    }
}

void Video::Render32bit(u16* srcFrameBuffer, u8* dstFrameBuffer, GS_Color_Format pixelFormat, int size, bool overscan, int overscanColor)
{
    int x = 0;
    int y = 0;
    int overscan_h_l = 0;
    int overscan_v = 0;
    int overscan_content_v = 0;
    int overscan_content_h = 0;
    int overscan_total_width = GS_RESOLUTION_MAX_WIDTH - m_iHideLeftBarOffset;
    int overscan_total_height = 0;
    bool overscan_enabled = false;
    int overscan_color = (overscanColor >= 0) ? overscanColor : GetOverscanColor();
    int buffer_size = size * 4;    
    bool use_gg_palette = m_bGameGear && !m_bGameGearSMSMode;
    bool bgr = (pixelFormat == GS_PIXEL_BGRA8888);
    int color_mask = use_gg_palette ? 0x0FFF : 0x003F;
    const u32* output_palette = use_gg_palette ? m_GGOutputPalette32[bgr ? 1 : 0] : m_SMSOutputPalette32[bgr ? 1 : 0];
    const u8* sg1000_palette = m_pCartridge->IsSG1000II() ? kSG1000_palette_888_sg1000ii : (m_pCartridge->IsSG1000() ? kSG1000_palette_888_normal : kSG1000_palette_888_sms);

    if (m_bGameGear)
        overscan = false;

    if (overscan && (m_Overscan != OverscanDisabled))
    {
        overscan_enabled = true;
        overscan_content_v = m_bExtendedMode224 ? GS_RESOLUTION_SMS_HEIGHT_EXTENDED : GS_RESOLUTION_SMS_HEIGHT;
        overscan_v = m_bPAL ? GS_RESOLUTION_SMS_OVERSCAN_V_PAL : GS_RESOLUTION_SMS_OVERSCAN_V;
        overscan_v -= m_bExtendedMode224 ? 16 : 0;
        overscan_total_height = overscan_content_v + (overscan_v * 2);
    }

    if (overscan && (m_Overscan == OverscanFull320))
    {
        overscan_content_h = GS_RESOLUTION_MAX_WIDTH;
        overscan_h_l = GS_RESOLUTION_SMS_OVERSCAN_H_320_L;
        overscan_total_width = overscan_content_h + overscan_h_l + GS_RESOLUTION_SMS_OVERSCAN_H_320_R;
    }

    if (overscan && (m_Overscan == OverscanFull284))
    {
        overscan_content_h = GS_RESOLUTION_MAX_WIDTH;
        overscan_h_l = GS_RESOLUTION_SMS_OVERSCAN_H_284_L;
        overscan_total_width = overscan_content_h + overscan_h_l + GS_RESOLUTION_SMS_OVERSCAN_H_284_R;
    }

    for (int i = 0, j = 0; j < buffer_size; j += 4)
    {
        u16 src_color = 0;
        if (overscan_enabled)
        {
            bool is_h_overscan = (overscan_h_l > 0) && (x < overscan_h_l || x >= (overscan_h_l + overscan_content_h));
            bool is_v_overscan = (overscan_v > 0) && (y < overscan_v || y >= (overscan_v + overscan_content_v));

            if (is_h_overscan || is_v_overscan)
                src_color = m_bTMS9918 ? overscan_color * 3 : overscan_color;
            else
                src_color = m_bTMS9918 ? srcFrameBuffer[i++] * 3 : srcFrameBuffer[i++];

            if (++x == overscan_total_width)
            {
                x = 0;
                if (++y == overscan_total_height)
                {
                    y = 0;
                }
            }
        }
        else
            src_color = m_bTMS9918 ? srcFrameBuffer[i++] * 3 : srcFrameBuffer[i++];

        if (m_bTMS9918)
        {
            dstFrameBuffer[j + 0] = bgr ? sg1000_palette[src_color + 2] : sg1000_palette[src_color];
            dstFrameBuffer[j + 1] = sg1000_palette[src_color + 1];
            dstFrameBuffer[j + 2] = bgr ? sg1000_palette[src_color] : sg1000_palette[src_color + 2];
            dstFrameBuffer[j + 3] = 0xFF;
        }
        else
        {
            u32 output_color = output_palette[src_color & color_mask];
            memcpy(&dstFrameBuffer[j], &output_color, sizeof(output_color));
        }
    }
}

void Video::Render16bit(u16* srcFrameBuffer, u8* dstFrameBuffer, GS_Color_Format pixelFormat, int size, bool overscan, int overscanColor)
{
    int x = 0;
    int y = 0;
    int overscan_h_l = 0;
    int overscan_v = 0;
    int overscan_content_v = 0;
    int overscan_content_h = 0;
    int overscan_total_width = GS_RESOLUTION_MAX_WIDTH - m_iHideLeftBarOffset;
    int overscan_total_height = 0;
    bool overscan_enabled = false;
    int overscan_color = (overscanColor >= 0) ? overscanColor : GetOverscanColor();
    int buffer_size = size * 2;    
    bool use_gg_palette = m_bGameGear && !m_bGameGearSMSMode;
    bool bgr = ((pixelFormat == GS_PIXEL_BGR555) || (pixelFormat == GS_PIXEL_BGR565));
    bool green_6bit = (pixelFormat == GS_PIXEL_RGB565) || (pixelFormat == GS_PIXEL_BGR565);
    int format = (bgr ? 2 : 0) + (green_6bit ? 0 : 1);
    int color_mask = use_gg_palette ? 0x0FFF : 0x003F;
    const u16* output_palette = use_gg_palette ? m_GGOutputPalette16[format] : m_SMSOutputPalette16[format];
    const u16* pal;

    if (m_pCartridge->IsSG1000II())
    {
        if (bgr)
            pal = green_6bit ? m_SG1000_palette_565_bgr_sg1000ii : m_SG1000_palette_555_bgr_sg1000ii;
        else
            pal = green_6bit ? m_SG1000_palette_565_rgb_sg1000ii : m_SG1000_palette_555_rgb_sg1000ii;
    }
    else if (m_pCartridge->IsSG1000())
    {
        if (bgr)
            pal = green_6bit ? m_SG1000_palette_565_bgr_normal : m_SG1000_palette_555_bgr_normal;
        else
            pal = green_6bit ? m_SG1000_palette_565_rgb_normal : m_SG1000_palette_555_rgb_normal;
    }
    else
    {
        if (bgr)
            pal = green_6bit ? m_SG1000_palette_565_bgr_sms : m_SG1000_palette_555_bgr_sms;
        else
            pal = green_6bit ? m_SG1000_palette_565_rgb_sms : m_SG1000_palette_555_rgb_sms;
    }

    if (m_bGameGear)
        overscan = false;

    if (overscan && (m_Overscan != OverscanDisabled))
    {
        overscan_enabled = true;
        overscan_content_v = m_bExtendedMode224 ? GS_RESOLUTION_SMS_HEIGHT_EXTENDED : GS_RESOLUTION_SMS_HEIGHT;
        overscan_v = m_bPAL ? GS_RESOLUTION_SMS_OVERSCAN_V_PAL : GS_RESOLUTION_SMS_OVERSCAN_V;
        overscan_v -= m_bExtendedMode224 ? 16 : 0;
        overscan_total_height = overscan_content_v + (overscan_v * 2);
    }

    if (overscan && (m_Overscan == OverscanFull320))
    {
        overscan_content_h = GS_RESOLUTION_MAX_WIDTH;
        overscan_h_l = GS_RESOLUTION_SMS_OVERSCAN_H_320_L;
        overscan_total_width = overscan_content_h + overscan_h_l + GS_RESOLUTION_SMS_OVERSCAN_H_320_R;
    }

    if (overscan && (m_Overscan == OverscanFull284))
    {
        overscan_content_h = GS_RESOLUTION_MAX_WIDTH;
        overscan_h_l = GS_RESOLUTION_SMS_OVERSCAN_H_284_L;
        overscan_total_width = overscan_content_h + overscan_h_l + GS_RESOLUTION_SMS_OVERSCAN_H_284_R;
    }

    for (int i = 0, j = 0; j < buffer_size; j += 2)
    {
        u16 src_color = 0;
        if (overscan_enabled)
        {
            bool is_h_overscan = (overscan_h_l > 0) && (x < overscan_h_l || x >= (overscan_h_l + overscan_content_h));
            bool is_v_overscan = (overscan_v > 0) && (y < overscan_v || y >= (overscan_v + overscan_content_v));

            if (is_h_overscan || is_v_overscan)
                src_color = overscan_color;
            else
                src_color = srcFrameBuffer[i++];

            if (++x == overscan_total_width)
            {
                x = 0;
                if (++y == overscan_total_height)
                {
                    y = 0;
                }
            }
        }
        else
            src_color = srcFrameBuffer[i++];

        if (m_bTMS9918)
        {
            *(u16*)(&dstFrameBuffer[j]) = pal[src_color];
        }
        else
        {
            u16 output_color = output_palette[src_color & color_mask];
            memcpy(&dstFrameBuffer[j], &output_color, sizeof(output_color));
        }
    }
}

int Video::GetOverscanColor()
{
    return m_bTMS9918 ? m_VdpRegister[7] & 0x0F : CachedColorFromPalette((m_VdpRegister[7] & 0x0F) + 16);
}

void Video::SetOverscan(Overscan overscan)
{
    m_Overscan = overscan;
}

Video::Overscan Video::GetOverscan()
{
    return m_Overscan;
}

void Video::SetHideLeftBar(HideLeftBar hideLeftBar)
{
    m_HideLeftBar = hideLeftBar;
}

int Video::GetHideLeftBarOffset()
{
    return m_iHideLeftBarOffset;
}

int Video::GetOutputOriginX()
{
    if (m_Overscan == OverscanFull320)
        return -GS_RESOLUTION_SMS_OVERSCAN_H_320_L;
    if (m_Overscan == OverscanFull284)
        return -GS_RESOLUTION_SMS_OVERSCAN_H_284_L;

    return m_iHideLeftBarOffset;
}

void Video::GetActiveRegion(int* x, int* y, int* width, int* height)
{
    int origin_x = GetOutputOriginX();
    int overscan_left = MAX(-origin_x, 0);
    int hide_left = MAX(origin_x, 0);
    int masked_left = ((hide_left == 0) && !m_bTMS9918 && IsSetBit(m_VdpRegister[0], 5)) ? 8 : 0;
    int overscan_top = 0;

    if (m_Overscan != OverscanDisabled)
    {
        overscan_top = m_bPAL ? GS_RESOLUTION_SMS_OVERSCAN_V_PAL : GS_RESOLUTION_SMS_OVERSCAN_V;
        overscan_top -= m_bExtendedMode224 ? 16 : 0;
    }

    *x = overscan_left + masked_left;
    *y = overscan_top;
    *width = GS_RESOLUTION_SMS_WIDTH - hide_left - masked_left;
    *height = m_bExtendedMode224 ? GS_RESOLUTION_SMS_HEIGHT_EXTENDED : GS_RESOLUTION_SMS_HEIGHT;
}

void Video::GetBorderColor(u8* rgb)
{
    int index = m_VdpRegister[7] & 0x0F;
    const u8* color;

    if (m_bTMS9918)
    {
        const u8* palette = m_pCartridge->IsSG1000II() ? kSG1000_palette_888_sg1000ii : (m_pCartridge->IsSG1000() ? kSG1000_palette_888_normal : kSG1000_palette_888_sms);
        color = &palette[index * 3];
    }
    else
        color = (const u8*)&m_SMSOutputPalette32[0][CachedColorFromPalette(index + 16) & 0x3F];

    rgb[0] = color[0];
    rgb[1] = color[1];
    rgb[2] = color[2];
}

void Video::SetPhaserCoordinates(int x, int y)
{
    m_Phaser.x = x;
    m_Phaser.y = y;
    m_Phaser.enabled = true;
    m_iNextEventCycle = 0;
}

bool Video::IsPhaserDetected()
{
    return m_Phaser.detected;
}

void Video::DrawPhaserCrosshair(u16* buffer, int x, int y)
{
    if (!m_bLightPhaserCrosshair || m_bGameGear)
        return;

    const int size = 3;
    const int scr_width = m_iScreenWidth - m_iHideLeftBarOffset;
    const int scr_height = m_bExtendedMode224 ? 224 : 192;

    if (x < 0 || x >= scr_width || y < 0 || y >= scr_height)
        return;

    u16 color = 0xFFFF;

    switch (m_LightPhaserCrosshairColor)
    {
    case LightPhaserCrosshairWhite:
        color = 0b111111;
        break;
    case LightPhaserCrosshairBlack:
        color = 0b000000;
        break;
    case LightPhaserCrosshairRed:
        color = 0b000011;
        break;
    case LightPhaserCrosshairGreen:
        color = 0b001100;
        break;
    case LightPhaserCrosshairBlue:
        color = 0b110000;
        break;
    case LightPhaserCrosshairYellow:
        color = 0b001111;
        break;
    case LightPhaserCrosshairMagenta:
        color = 0b110011;
        break;
    case LightPhaserCrosshairCyan:
        color = 0b111100;
        break;
    }

    switch (m_LightPhaserCrosshairShape)
    {
    case LightPhaserCrosshairCross:
        for (int i = -size; i <= size; ++i)
        {
            if (i == 0) continue;
            int pixel_x = x + i;
            if (pixel_x >= 0 && pixel_x < scr_width)
            {
                int pixel = (y * scr_width) + pixel_x;
                if (pixel >= 0 && pixel < scr_width * scr_height)
                {
                    buffer[pixel] = color;
                }
            }
        }
        for (int i = -size; i <= size; ++i)
        {
            if (i == 0) continue;
            int pixel = ((y + i) * scr_width) + x;
            if (pixel >= 0 && pixel < scr_width * scr_height)
            {
                buffer[pixel] = color;
            }
        }
        break;

    case LightPhaserCrosshairSquare:
        for (int i = -size; i <= size; ++i)
        {
            for (int j = -size; j <= size; ++j)
            {
                if ((abs(i) == size || abs(j) == size) && !(i == 0 || j == 0))
                {
                    int pixel_x = x + i;
                    int pixel_y = y + j;
                    if (pixel_x >= 0 && pixel_x < scr_width && pixel_y >= 0 && pixel_y < scr_height)
                    {
                        int pixel = (pixel_y * scr_width) + pixel_x;
                        if (pixel >= 0 && pixel < scr_width * scr_height)
                        {
                            buffer[pixel] = color;
                        }
                    }
                }
            }
        }
        if (x >= 0 && x < scr_width && y >= 0 && y < scr_height)
        {
            int pixel = (y * scr_width) + x;
            if (pixel >= 0 && pixel < scr_width * scr_height)
            {
                buffer[pixel] = color;
            }
        }
        break;
    }
}

void Video::MixAnaglyph(const u16* left, const u16* right, u16* dst, int size)
{
    if (m_bTMS9918)
    {
        memcpy(dst, left, size * sizeof(u16));
        return;
    }

    bool gg = m_bGameGear && !m_bGameGearSMSMode;
    int bits = gg ? 4 : 2;
    int channel_mask = (1 << bits) - 1;
    u16 cyan_mask = (gg ? 0x0FFF : 0x003F) & ~channel_mask;

    for (int i = 0; i < size; i++)
    {
        int r = left[i] & channel_mask;
        int g = (left[i] >> bits) & channel_mask;
        int b = (left[i] >> (bits * 2)) & channel_mask;
        int luma = ((r * 77) + (g * 150) + (b * 29) + 128) >> 8;

        dst[i] = (right[i] & cyan_mask) | (u16)luma;
    }
}

void Video::SetLightPhaserCrosshair(bool enable, LightPhaserCrosshairShape shape, LightPhaserCrosshairColor color)
{
    m_bLightPhaserCrosshair = enable;
    m_LightPhaserCrosshairShape = shape;
    m_LightPhaserCrosshairColor = color;
}

void Video::InitPalettes(const u8* src, u16* dest_565_rgb, u16* dest_555_rgb, u16* dest_565_bgr, u16* dest_555_bgr)
{
    for (int i=0,j=0; i<16; i++,j+=3)
    {
        u8 red = src[j];
        u8 green = src[j+1];
        u8 blue = src[j+2];

        u8 red_5 = red * 31 / 255;
        u8 green_5 = green * 31 / 255;
        u8 green_6 = green * 63 / 255;
        u8 blue_5 = blue * 31 / 255;

        dest_565_rgb[i] = red_5 << 11 | green_6 << 5 | blue_5;
        dest_555_rgb[i] = red_5 << 10 | green_5 << 5 | blue_5;
        dest_565_bgr[i] = blue_5 << 11 | green_6 << 5 | red_5;
        dest_555_bgr[i] = blue_5 << 10 | green_5 << 5 | red_5;
    }
}

void Video::InitOutputPalettes()
{
    for (int color = 0; color < 64; color++)
    {
        u8 red = color & 0x03;
        u8 green = (color >> 2) & 0x03;
        u8 blue = (color >> 4) & 0x03;
        u8* rgba = (u8*)&m_SMSOutputPalette32[0][color];
        u8* bgra = (u8*)&m_SMSOutputPalette32[1][color];

        rgba[0] = k2bitTo8bit[red];
        rgba[1] = k2bitTo8bit[green];
        rgba[2] = k2bitTo8bit[blue];
        rgba[3] = 0xFF;
        bgra[0] = k2bitTo8bit[blue];
        bgra[1] = k2bitTo8bit[green];
        bgra[2] = k2bitTo8bit[red];
        bgra[3] = 0xFF;

        m_SMSOutputPalette16[0][color] = (k2bitTo5bit[red] << 11) | (k2bitTo6bit[green] << 5) | k2bitTo5bit[blue];
        m_SMSOutputPalette16[1][color] = (k2bitTo5bit[red] << 10) | (k2bitTo5bit[green] << 5) | k2bitTo5bit[blue];
        m_SMSOutputPalette16[2][color] = (k2bitTo5bit[blue] << 11) | (k2bitTo6bit[green] << 5) | k2bitTo5bit[red];
        m_SMSOutputPalette16[3][color] = (k2bitTo5bit[blue] << 10) | (k2bitTo5bit[green] << 5) | k2bitTo5bit[red];
    }

    for (int color = 0; color < 4096; color++)
    {
        u8 red = color & 0x0F;
        u8 green = (color >> 4) & 0x0F;
        u8 blue = (color >> 8) & 0x0F;
        u8* rgba = (u8*)&m_GGOutputPalette32[0][color];
        u8* bgra = (u8*)&m_GGOutputPalette32[1][color];

        rgba[0] = k4bitTo8bit[red];
        rgba[1] = k4bitTo8bit[green];
        rgba[2] = k4bitTo8bit[blue];
        rgba[3] = 0xFF;
        bgra[0] = k4bitTo8bit[blue];
        bgra[1] = k4bitTo8bit[green];
        bgra[2] = k4bitTo8bit[red];
        bgra[3] = 0xFF;

        m_GGOutputPalette16[0][color] = (k4bitTo5bit[red] << 11) | (k4bitTo6bit[green] << 5) | k4bitTo5bit[blue];
        m_GGOutputPalette16[1][color] = (k4bitTo5bit[red] << 10) | (k4bitTo5bit[green] << 5) | k4bitTo5bit[blue];
        m_GGOutputPalette16[2][color] = (k4bitTo5bit[blue] << 11) | (k4bitTo6bit[green] << 5) | k4bitTo5bit[red];
        m_GGOutputPalette16[3][color] = (k4bitTo5bit[blue] << 10) | (k4bitTo5bit[green] << 5) | k4bitTo5bit[red];
    }
}

void Video::InitBitplaneLUT()
{
    for (int value = 0; value < 256; value++)
    {
        u32 pixels = 0;
        for (int bit = 0; bit < 8; bit++)
            pixels |= (u32)((value >> bit) & 0x01) << (bit << 2);
        m_BitplaneLUT[value] = pixels;
    }
}

int Video::CalculateVideoMode()
{
    if (IsSetBit(m_VdpRegister[0], 2))
        return 4;
    else if (IsSetBit(m_VdpRegister[1], 4))
        return 1;
    else if (IsSetBit(m_VdpRegister[1], 3))
        return 3;
    else if (IsSetBit(m_VdpRegister[0], 1))
        return 2;
    else
        return 0;
}

void Video::CheckPhaser()
{
    int max_height = m_bExtendedMode224 ? 224 : 192;

    if (m_Phaser.x < 0 || m_Phaser.x >= 256 || m_Phaser.y < 0 || m_Phaser.y >= max_height)
        return;

    if (m_iCycleCounter < 31 || m_iCycleCounter >= (170 + 31))
        return;

    int phaser_x_cyc = (((m_Phaser.x + m_iHideLeftBarOffset) * 170) / 256);
    int cycles_adj = m_iCycleCounter - 31;

    bool xmatch = (phaser_x_cyc >= cycles_adj - 4) && (phaser_x_cyc <= cycles_adj + 4);
    bool ymatch = (m_Phaser.y >= m_iRenderLine - 3) && (m_Phaser.y <= m_iRenderLine + 3);

    if (xmatch && ymatch)
    {
        m_iHCounter = kVdpHCounter[(m_iCycleCounter + 22) % GS_CYCLES_PER_LINE];
        m_Phaser.detected = true;
    }
}

void Video::SaveState(std::ostream& stream)
{
    using namespace std;

    stream.write(reinterpret_cast<const char*> (m_pInfoBuffer), GS_RESOLUTION_MAX_WIDTH * GS_LINES_PER_FRAME_PAL);
    stream.write(reinterpret_cast<const char*> (m_pVdpVRAM), 0x4000);
    stream.write(reinterpret_cast<const char*> (m_pVdpCRAM), 0x40);
    stream.write(reinterpret_cast<const char*> (&m_bFirstByteInSequence), sizeof(m_bFirstByteInSequence));
    stream.write(reinterpret_cast<const char*> (m_VdpRegister), sizeof(m_VdpRegister));
    stream.write(reinterpret_cast<const char*> (&m_VdpCode), sizeof(m_VdpCode));
    stream.write(reinterpret_cast<const char*> (&m_VdpBuffer), sizeof(m_VdpBuffer));
    stream.write(reinterpret_cast<const char*> (&m_VdpAddress), sizeof(m_VdpAddress));
    stream.write(reinterpret_cast<const char*> (&m_iVCounter), sizeof(m_iVCounter));
    stream.write(reinterpret_cast<const char*> (&m_iHCounter), sizeof(m_iHCounter));
    stream.write(reinterpret_cast<const char*> (&m_iCycleCounter), sizeof(m_iCycleCounter));
    stream.write(reinterpret_cast<const char*> (&m_VdpStatus), sizeof(m_VdpStatus));
    stream.write(reinterpret_cast<const char*> (&m_iVdpRegister10Counter), sizeof(m_iVdpRegister10Counter));
    stream.write(reinterpret_cast<const char*> (&m_ScrollX), sizeof(m_ScrollX));
    stream.write(reinterpret_cast<const char*> (&m_ScrollY), sizeof(m_ScrollY));
    stream.write(reinterpret_cast<const char*> (&m_iLinesPerFrame), sizeof(m_iLinesPerFrame));
    bool bogus = false;
    stream.write(reinterpret_cast<const char*> (&bogus), sizeof(bogus));
    stream.write(reinterpret_cast<const char*> (&m_bExtendedMode224), sizeof(m_bExtendedMode224));
    stream.write(reinterpret_cast<const char*> (&m_LineEvents), sizeof(m_LineEvents));
    stream.write(reinterpret_cast<const char*> (&m_iRenderLine), sizeof(m_iRenderLine));

    stream.write(reinterpret_cast<const char*> (&m_bGameGear), sizeof(m_bGameGear));
    stream.write(reinterpret_cast<const char*> (&m_bPAL), sizeof(m_bPAL));
    stream.write(reinterpret_cast<const char*> (&m_iScreenWidth), sizeof(m_iScreenWidth));
    stream.write(reinterpret_cast<const char*> (&m_bTMS9918), sizeof(m_bTMS9918));
    stream.write(reinterpret_cast<const char*> (&m_iTMS9918Mode), sizeof(m_iTMS9918Mode));
    stream.write(reinterpret_cast<const char*> (&m_Timing), sizeof(m_Timing));
    stream.write(reinterpret_cast<const char*> (&m_NextLineSprites), sizeof(m_NextLineSprites));
    stream.write(reinterpret_cast<const char*> (&m_bDisplayEnabled), sizeof(m_bDisplayEnabled));
    stream.write(reinterpret_cast<const char*> (&m_bSpriteOvrRequest), sizeof(m_bSpriteOvrRequest));
    stream.write(reinterpret_cast<const char*> (&m_Phaser), sizeof(m_Phaser));
    stream.write(reinterpret_cast<const char*> (&m_bLineInterruptPending), sizeof(m_bLineInterruptPending));
    stream.write(reinterpret_cast<const char*> (&m_bSpriteCollisionRequest), sizeof(m_bSpriteCollisionRequest));
    stream.write(reinterpret_cast<const char*> (&m_iSpriteCollisionX), sizeof(m_iSpriteCollisionX));
}

void Video::LoadState(std::istream& stream, int version)
{
    using namespace std;

    stream.read(reinterpret_cast<char*> (m_pInfoBuffer), GS_RESOLUTION_MAX_WIDTH * GS_LINES_PER_FRAME_PAL);
    stream.read(reinterpret_cast<char*> (m_pVdpVRAM), 0x4000);
    stream.read(reinterpret_cast<char*> (m_pVdpCRAM), 0x40);
    stream.read(reinterpret_cast<char*> (&m_bFirstByteInSequence), sizeof(m_bFirstByteInSequence));
    stream.read(reinterpret_cast<char*> (m_VdpRegister), sizeof(m_VdpRegister));
    stream.read(reinterpret_cast<char*> (&m_VdpCode), sizeof(m_VdpCode));
    stream.read(reinterpret_cast<char*> (&m_VdpBuffer), sizeof(m_VdpBuffer));
    stream.read(reinterpret_cast<char*> (&m_VdpAddress), sizeof(m_VdpAddress));
    stream.read(reinterpret_cast<char*> (&m_iVCounter), sizeof(m_iVCounter));
    stream.read(reinterpret_cast<char*> (&m_iHCounter), sizeof(m_iHCounter));
    stream.read(reinterpret_cast<char*> (&m_iCycleCounter), sizeof(m_iCycleCounter));
    m_iNextEventCycle = 0;
    stream.read(reinterpret_cast<char*> (&m_VdpStatus), sizeof(m_VdpStatus));
    stream.read(reinterpret_cast<char*> (&m_iVdpRegister10Counter), sizeof(m_iVdpRegister10Counter));
    stream.read(reinterpret_cast<char*> (&m_ScrollX), sizeof(m_ScrollX));
    stream.read(reinterpret_cast<char*> (&m_ScrollY), sizeof(m_ScrollY));
    stream.read(reinterpret_cast<char*> (&m_iLinesPerFrame), sizeof(m_iLinesPerFrame));
    bool bogus;
    stream.read(reinterpret_cast<char*> (&bogus), sizeof(bogus));
    stream.read(reinterpret_cast<char*> (&m_bExtendedMode224), sizeof(m_bExtendedMode224));
    stream.read(reinterpret_cast<char*> (&m_LineEvents), sizeof(m_LineEvents));
    stream.read(reinterpret_cast<char*> (&m_iRenderLine), sizeof(m_iRenderLine));

    stream.read(reinterpret_cast<char*> (&m_bGameGear), sizeof(m_bGameGear));
    stream.read(reinterpret_cast<char*> (&m_bPAL), sizeof(m_bPAL));
    stream.read(reinterpret_cast<char*> (&m_iScreenWidth), sizeof(m_iScreenWidth));
    stream.read(reinterpret_cast<char*> (&m_bTMS9918), sizeof(m_bTMS9918));
    stream.read(reinterpret_cast<char*> (&m_iTMS9918Mode), sizeof(m_iTMS9918Mode));
    stream.read(reinterpret_cast<char*> (&m_Timing), sizeof(m_Timing));
    if (version >= 102)
    {
        stream.read(reinterpret_cast<char*> (&m_NextLineSprites), sizeof(m_NextLineSprites));
    }
    else
    {
        stream.read(reinterpret_cast<char*> (&m_NextLineSprites), sizeof(m_NextLineSprites[0]) * 8);
        for (int i = 8; i < 64; i++)
            m_NextLineSprites[i] = -1;
    }
    stream.read(reinterpret_cast<char*> (&m_bDisplayEnabled), sizeof(m_bDisplayEnabled));
    stream.read(reinterpret_cast<char*> (&m_bSpriteOvrRequest), sizeof(m_bSpriteOvrRequest));
    stream.read(reinterpret_cast<char*> (&m_Phaser), sizeof(m_Phaser));

    m_bLineInterruptPending = false;
    if (version >= 100)
        stream.read(reinterpret_cast<char*> (&m_bLineInterruptPending), sizeof(m_bLineInterruptPending));

    if (version >= 101)
    {
        stream.read(reinterpret_cast<char*> (&m_bSpriteCollisionRequest), sizeof(m_bSpriteCollisionRequest));
        stream.read(reinterpret_cast<char*> (&m_iSpriteCollisionX), sizeof(m_iSpriteCollisionX));
    }
    else
    {
        m_bSpriteCollisionRequest = false;
        m_iSpriteCollisionX = 0;
    }
    m_VdpAddress &= 0x3FFF;

    if ((m_iLinesPerFrame < 1) || (m_iLinesPerFrame > GS_LINES_PER_FRAME_PAL))
        m_iLinesPerFrame = m_bPAL ? GS_LINES_PER_FRAME_PAL : GS_LINES_PER_FRAME_NTSC;

    if ((m_iRenderLine < 0) || (m_iRenderLine >= m_iLinesPerFrame))
        m_iRenderLine = 0;

    if ((m_iScreenWidth < 0) || (m_iScreenWidth > GS_RESOLUTION_MAX_WIDTH))
        m_iScreenWidth = (m_bGameGear && !m_bGameGearSMSMode) ? GS_RESOLUTION_GG_WIDTH : GS_RESOLUTION_SMS_WIDTH;

    if (m_iCycleCounter < 0)
        m_iCycleCounter = 0;

    for (int i = 0; i < 64; i++)
    {
        if ((m_NextLineSprites[i] < -1) || (m_NextLineSprites[i] > 63))
            m_NextLineSprites[i] = -1;
    }

#if !defined(GS_DISABLE_DISASSEMBLER)
    m_VdpBufferAddress = (m_VdpAddress - 1) & 0x3FFF;
#endif

    RebuildGGPalette();
}
