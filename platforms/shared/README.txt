      ____                               _
    / ___| ___  __ _ _ __ ___ _   _ ___| |_ ___ _ __ ___
   | |  _ / _ \/ _` | '__/ __| | | / __| __/ _ \ '_ ` _ \
   | |_| |  __/ (_| | |  \__ \ |_| \__ \ ||  __/ | | | | |
    \____|\___|\__,_|_|  |___/\__, |___/\__\___|_| |_| |_|
                              |___/

-----------------------------------------------------
Instructions and tips at:
https://github.com/drhelius/Gearsystem
-----------------------------------------------------
Gearsystem is an accurate cross-platform Sega Mark III, Master System, Game Gear, SG-1000 and Othello Multivision emulator.
Created by Nacho Sánchez. Follow me on X: https://x.com/drhelius
-----------------------------------------------------
Features:
    - Accurate Z80, VDP, PSG and YM2413 (OPLL) FM sound emulation.
    - Support for the major cartridge formats, Korean multicarts and automatic NTSC/PAL region detection.
    - Light Phaser and Paddle Control support.
    - Battery-backed RAM saves, save states with preview and rewind, and run-ahead.
    - ZIP ROM loading, Game Genie and Pro Action Replay cheats, and VGM recording.
    - Full debugger with disassembly, breakpoints, symbols, memory editor, IO inspector and VRAM viewer.
    - MCP server for AI-assisted debugging and hardware inspection.
    - Standalone builds for Windows, Linux, BSD and macOS, plus libretro support.
    - Portable mode, programmable shader chains, command-line loading, drag and drop, and modern controller support.
-----------------------------------------------------
Licensing:
    - Gearsystem code — Copyright 2013-2026 Nacho Sánchez — GPL-3.0+

Third-party software and assets
-------------------------------

Emulation, audio and media
    - Sms_Snd_Emu — 2003–2006 Shay Green — LGPL-2.1+
    - Blip_Buffer — 2003–2006 Shay Green — LGPL-2.1+
    - Stereo_Buffer — 2003–2004 Shay Green — GPL-2.0+
    - YM2413 (OPLL) from Genesis Plus GX — 2002 Jarek Burczynski, with changes by Eke-Eke — Genesis Plus GX (noncommercial)
    - miniz — Rich Geldreich, Tenacious Software LLC, RAD Game Tools, Valve Software and Martin Raiber — MIT and Unlicense

The Genesis Plus GX license for the YM2413 code prohibits commercial use and requires complete source code for modified redistributions.
https://github.com/drhelius/Gearsystem/blob/master/src/audio/emu2413/LICENSE.txt

Desktop, libretro and iOS
    - libretro API header — 2010–2024 The RetroArch team — MIT
    - SDL3 — 1997–2026 Sam Lantinga and contributors — zlib
    - SDL Game Controller DB — 1997–2025 Sam Lantinga and contributors — zlib
    - Dear ImGui — 2014–2026 Omar Cornut — MIT
    - UTF-8 decoder in Dear ImGui — Christopher Wellons — Public domain
    - Kanji lists in Dear ImGui — Agency for Cultural Affairs and Ministry of Justice, Japan — CC BY 4.0
    - ImPlot — 2020–2024 Evan Pezent and 2025–2026 Breno Cunha Queiroz — MIT
    - glad OpenGL loader — David Herberth, glad contributors and The Khronos Group — (WTFPL or CC0-1.0) and Apache-2.0
    - ImGui OpenGL loader (gl3w) — gl3w contributors and The Khronos Group — Public domain and MIT
    - stb_image_write and ImGui stb headers — Sean Barrett and contributors — MIT or public domain
    - mINI — 2018 Danijel Durakovic — MIT
    - nlohmann/json — 2013–2025 Niels Lohmann, 2008–2009 Björn Hoehrmann and 2009 Florian Loitsch — MIT
    - Hedley in nlohmann/json — 2016–2021 Evan Nemerson — CC0-1.0
    - Abseil in nlohmann/json — 2018 The Abseil Authors — Apache-2.0
    - Recipes sample code in the iOS app — 2021 Apple Inc. — MIT

Fonts and shaders
    - Roboto Medium and Material Icons — 2011 and 2018 Google Inc. — Apache-2.0
    - IconFontCppHeaders — 2017 Juliette Foucaut and Doug Binks — zlib
    - ProggyClean and ProggyForever — Tristan Grimmer and Disco Hello — MIT
    - LCD Grid v2 — cgwg and libretro contributors — No license stated in the upstream file
    - zfast LCD — 2017 Greg Hogan (SoltanGris42) — GPL-2.0+
    - CRT Guest Advanced, Grade and NTSC — guest(r), Dogway (Jose Linares), Jed Smith and Themaister, with preset values by Sonkun — GPL-2.0+
    - CRT Guest noise function — Adapted from ChuckNorris — Public domain
    - CRT Consumer and zfast CRT — DariusG, libretro contributors and Greg Hogan (SoltanGris42) — GPL-2.0+
    - MMPX (via mGBA) and MMPX Enhanced — 2020 Morgan McGuire and Mara Gagiu, with adaptations by hunterk and CrashGG — MIT
    - SGENPT-MIX — 2011–2024 Hyllian — MIT
    - CRT Lottes and Sharp Bilinear — Timothy Lottes, rsn8887 and TheMaister — Public domain

A plus sign after a license version means “or later.” For source files and license notices, see
https://github.com/drhelius/Gearsystem/blob/master/THIRD_PARTY.md
