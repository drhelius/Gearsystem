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

#ifndef COMMON_H
#define COMMON_H

#include <stdlib.h>
#include <string>
#include <string.h>
#include <time.h>
#if defined(_WIN32)
#include <direct.h>
#include <windows.h>
#else
#include <sys/stat.h>
#include <sys/types.h>
#include <errno.h>
#endif
#include "definitions.h"
#include "log.h"
#define MINIZ_NO_ZLIB_COMPATIBLE_NAMES
#include <miniz.h>
#undef MINIZ_NO_ZLIB_COMPATIBLE_NAMES

inline u16 read_u16_le(const u8* p)
{
    return (u16)p[0] | ((u16)p[1] << 8);
}

inline u32 read_u32_le(const u8* p)
{
    return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}

inline void write_u16_le(u8* p, u16 value)
{
    p[0] = (u8)(value >> 0);
    p[1] = (u8)(value >> 8);
}

inline void write_u32_le(u8* p, u32 value)
{
    p[0] = (u8)(value >> 0);
    p[1] = (u8)(value >> 8);
    p[2] = (u8)(value >> 16);
    p[3] = (u8)(value >> 24);
}

inline u32 utf8_decode_next(const char* text, size_t length, size_t& index)
{
    const u8* data = (const u8*)text;
    u32 codepoint = data[index++];

    if (codepoint < 0x80)
        return codepoint;

    if (((codepoint & 0xE0) == 0xC0) && (index < length) && ((data[index] & 0xC0) == 0x80))
    {
        codepoint = ((codepoint & 0x1F) << 6) | (data[index++] & 0x3F);
        return codepoint >= 0x80 ? codepoint : 0xFFFD;
    }

    if (((codepoint & 0xF0) == 0xE0) && ((index + 1) < length) &&
        ((data[index] & 0xC0) == 0x80) && ((data[index + 1] & 0xC0) == 0x80))
    {
        codepoint = ((codepoint & 0x0F) << 12) | ((data[index] & 0x3F) << 6) | (data[index + 1] & 0x3F);
        index += 2;
        if ((codepoint >= 0x800) && ((codepoint < 0xD800) || (codepoint > 0xDFFF)))
            return codepoint;
        return 0xFFFD;
    }

    if (((codepoint & 0xF8) == 0xF0) && ((index + 2) < length) &&
        ((data[index] & 0xC0) == 0x80) && ((data[index + 1] & 0xC0) == 0x80) &&
        ((data[index + 2] & 0xC0) == 0x80))
    {
        codepoint = ((codepoint & 0x07) << 18) | ((data[index] & 0x3F) << 12) |
                    ((data[index + 1] & 0x3F) << 6) | (data[index + 2] & 0x3F);
        index += 3;
        return ((codepoint >= 0x10000) && (codepoint <= 0x10FFFF)) ? codepoint : 0xFFFD;
    }

    return 0xFFFD;
}

inline void utf8_append(std::string& text, u32 codepoint)
{
    if (codepoint < 0x80)
        text += (char)codepoint;
    else if (codepoint < 0x800)
    {
        text += (char)(0xC0 | (codepoint >> 6));
        text += (char)(0x80 | (codepoint & 0x3F));
    }
    else if (codepoint < 0x10000)
    {
        text += (char)(0xE0 | (codepoint >> 12));
        text += (char)(0x80 | ((codepoint >> 6) & 0x3F));
        text += (char)(0x80 | (codepoint & 0x3F));
    }
    else
    {
        text += (char)(0xF0 | (codepoint >> 18));
        text += (char)(0x80 | ((codepoint >> 12) & 0x3F));
        text += (char)(0x80 | ((codepoint >> 6) & 0x3F));
        text += (char)(0x80 | (codepoint & 0x3F));
    }
}

inline bool is_valid_utf8(const char* text)
{
    size_t length = strlen(text);
    size_t index = 0;

    while (index < length)
    {
        size_t start = index;

        if ((utf8_decode_next(text, length, index) == 0xFFFD) &&
            ((index - start != 3) || (memcmp(text + start, "\xEF\xBF\xBD", 3) != 0)))
            return false;
    }

    return true;
}

inline std::string cp437_to_utf8(const char* text)
{
    static const u16 k_cp437_high[128] =
    {
        0x00C7, 0x00FC, 0x00E9, 0x00E2, 0x00E4, 0x00E0, 0x00E5, 0x00E7,
        0x00EA, 0x00EB, 0x00E8, 0x00EF, 0x00EE, 0x00EC, 0x00C4, 0x00C5,
        0x00C9, 0x00E6, 0x00C6, 0x00F4, 0x00F6, 0x00F2, 0x00FB, 0x00F9,
        0x00FF, 0x00D6, 0x00DC, 0x00A2, 0x00A3, 0x00A5, 0x20A7, 0x0192,
        0x00E1, 0x00ED, 0x00F3, 0x00FA, 0x00F1, 0x00D1, 0x00AA, 0x00BA,
        0x00BF, 0x2310, 0x00AC, 0x00BD, 0x00BC, 0x00A1, 0x00AB, 0x00BB,
        0x2591, 0x2592, 0x2593, 0x2502, 0x2524, 0x2561, 0x2562, 0x2556,
        0x2555, 0x2563, 0x2551, 0x2557, 0x255D, 0x255C, 0x255B, 0x2510,
        0x2514, 0x2534, 0x252C, 0x251C, 0x2500, 0x253C, 0x255E, 0x255F,
        0x255A, 0x2554, 0x2569, 0x2566, 0x2560, 0x2550, 0x256C, 0x2567,
        0x2568, 0x2564, 0x2565, 0x2559, 0x2558, 0x2552, 0x2553, 0x256B,
        0x256A, 0x2518, 0x250C, 0x2588, 0x2584, 0x258C, 0x2590, 0x2580,
        0x03B1, 0x00DF, 0x0393, 0x03C0, 0x03A3, 0x03C3, 0x00B5, 0x03C4,
        0x03A6, 0x0398, 0x03A9, 0x03B4, 0x221E, 0x03C6, 0x03B5, 0x2229,
        0x2261, 0x00B1, 0x2265, 0x2264, 0x2320, 0x2321, 0x00F7, 0x2248,
        0x00B0, 0x2219, 0x00B7, 0x221A, 0x207F, 0x00B2, 0x25A0, 0x00A0
    };

    std::string result;

    for (const u8* c = (const u8*)text; *c != 0; c++)
        utf8_append(result, *c < 0x80 ? *c : k_cp437_high[*c - 0x80]);

    return result;
}

inline std::string legacy_to_utf8(const char* text)
{
    return is_valid_utf8(text) ? std::string(text) : cp437_to_utf8(text);
}

inline u16 read_u16_be(const u8* p)
{
    return (u16)p[1] | ((u16)p[0] << 8);
}

inline u32 read_u24_be(const u8* p)
{
    return (u32)p[2] | ((u32)p[1] << 8) | ((u32)p[0] << 16);
}

inline u32 read_u32_be(const u8* p)
{
    return (u32)p[3] | ((u32)p[2] << 8) | ((u32)p[1] << 16) | ((u32)p[0] << 24);
}

inline u8 hi(u16 a)
{
    return (u8)(a >> 8);
}

inline u8 lo(u16 a)
{
    return (u8)(a & 0xFF);
}

inline int as_hex(const char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 0xA;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 0xA;
    return 0;
}

inline u32 pow_2_ceil(u32 n)
{
    --n;
    n |= n >> 1;
    n |= n >> 2;
    n |= n >> 4;
    n |= n >> 8;
    n |= n >> 16;
    ++n;
    return n;
}

inline bool is_pow2(u32 x)
{
    return x && ((x & (x - 1)) == 0);
}

inline void get_date_time_string(time_t timestamp, char* buffer, size_t size)
{
    struct tm time_info;
#if defined(_WIN32)
    if (localtime_s(&time_info, &timestamp) == 0)
#else
    if (localtime_r(&timestamp, &time_info) != NULL)
#endif
        strftime(buffer, size, "%Y-%m-%d %H:%M:%S", &time_info);
    else if (size > 0)
        buffer[0] = '\0';
}

inline void get_current_date_time_string(char* buffer, size_t size)
{
    time_t timestamp = time(NULL);
    get_date_time_string(timestamp, buffer, size);
}

inline bool is_hex_digit(char c)
{
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

template<typename T>
inline bool parse_hex_string(const char* str, size_t len, T* result, size_t max_digits = sizeof(T) * 2)
{
    if (len == 0)
        return false;

    while (len > 1 && str[0] == '0')
    {
        str++;
        len--;
    }

    if (len > max_digits)
        return false;

    *result = 0;
    for (size_t i = 0; i < len; i++)
    {
        if (!is_hex_digit(str[i]))
            return false;

        *result = (*result << 4);

        if (str[i] >= '0' && str[i] <= '9')
            *result |= (str[i] - '0');
        else if (str[i] >= 'a' && str[i] <= 'f')
            *result |= (str[i] - 'a' + 10);
        else // (str[i] >= 'A' && str[i] <= 'F')
            *result |= (str[i] - 'A' + 10);
    }
    return true;
}

inline bool parse_hex_string(const char* str, size_t len, u8* result)
{
    return parse_hex_string<u8>(str, len, result, 2);
}

inline bool parse_hex_string(const char* str, size_t len, u16* result)
{
    return parse_hex_string<u16>(str, len, result, 4);
}

inline bool parse_hex_string(const char* str, size_t len, u32* result)
{
    return parse_hex_string<u32>(str, len, result, 8);
}

template<typename T>
inline bool parse_hex_with_prefix(const std::string& hex_str, T* result)
{
    const char* str = hex_str.c_str();
    size_t len = hex_str.length();

    if (len >= 2 && str[0] == '0' && (str[1] == 'x' || str[1] == 'X'))
    {
        str += 2;
        len -= 2;
    }
    else if (len >= 1 && str[0] == '$')
    {
        str += 1;
        len -= 1;
    }

    return parse_hex_string(str, len, result);
}

inline char* strncpy_fit(char* dest, const char* src, size_t dest_size)
{
    if (dest_size == 0)
        return dest;

    size_t copy_size = strlen(src);
    if (copy_size >= dest_size)
        copy_size = dest_size - 1;

    memcpy(dest, src, copy_size);
    dest[copy_size] = '\0';

    return dest;
}

inline char* strncat_fit(char* dest, const char* src, size_t dest_size)
{
    if (dest_size == 0)
        return dest;

    size_t len = strlen(dest);
    if (len + 1 >= dest_size)
        return dest;

    return strncat(dest, src, dest_size - len - 1);
}

inline void append_path_component(std::string& path, const char* component)
{
    if (path.length() > 0)
    {
        char last = path[path.length() - 1];
        if (last != '/' && last != '\\')
        {
#if defined(_WIN32)
            path += "\\";
#else
            path += "/";
#endif
        }
    }

    path += component;
}

#if defined(_WIN32)
inline std::wstring utf8_to_wstring(const char* utf8_str)
{
    if (!utf8_str || utf8_str[0] == '\0')
        return std::wstring();

    int size_needed = MultiByteToWideChar(CP_UTF8, 0, utf8_str, -1, NULL, 0);
    if (size_needed <= 0)
        return std::wstring();

    std::wstring wstr(size_needed, 0);
    MultiByteToWideChar(CP_UTF8, 0, utf8_str, -1, &wstr[0], size_needed);
    return wstr;
}

#define open_ifstream_utf8(stream, path, mode) \
    do { \
        std::wstring wpath = utf8_to_wstring(path); \
        stream.open(wpath.c_str(), mode); \
    } while(0)

#define open_ofstream_utf8(stream, path, mode) \
    do { \
        std::wstring wpath = utf8_to_wstring(path); \
        stream.open(wpath.c_str(), mode); \
    } while(0)

inline FILE* fopen_utf8(const char* path, const char* mode)
{
    std::wstring wpath = utf8_to_wstring(path);
    std::wstring wmode = utf8_to_wstring(mode);
    return _wfopen(wpath.c_str(), wmode.c_str());
}

inline bool rename_file_utf8(const char* from, const char* to)
{
    std::wstring wfrom = utf8_to_wstring(from);
    std::wstring wto = utf8_to_wstring(to);
    return MoveFileExW(wfrom.c_str(), wto.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
}

inline bool remove_file_utf8(const char* path)
{
    std::wstring wpath = utf8_to_wstring(path);
    return DeleteFileW(wpath.c_str()) != 0;
}
#else
#define open_ifstream_utf8(stream, path, mode) \
    stream.open(path, mode)

#define open_ofstream_utf8(stream, path, mode) \
    stream.open(path, mode)

inline FILE* fopen_utf8(const char* path, const char* mode)
{
    return fopen(path, mode);
}

inline bool rename_file_utf8(const char* from, const char* to)
{
    return rename(from, to) == 0;
}

inline bool remove_file_utf8(const char* path)
{
    return remove(path) == 0;
}
#endif

inline bool create_directory_if_not_exists(const char* path)
{
#if defined(_WIN32)
    int res = _wmkdir(utf8_to_wstring(path).c_str());
#else
    int res = mkdir(path, 0755);
#endif
    if (res == 0 || errno == EEXIST)
        return true;
    else
        return false;
}

inline bool is_safe_zip_entry_name(const char* name)
{
    if (name[0] == '\0' || name[0] == '/' || name[0] == '\\' || name[1] == ':')
        return false;

    const char* component = name;

    while (true)
    {
        size_t length = strcspn(component, "/\\");

        if (length == 2 && component[0] == '.' && component[1] == '.')
            return false;

        if (component[length] == '\0')
            return true;

        component += length + 1;
    }
}

inline bool extract_zip_to_folder(const char* zip_path, const char* out_folder)
{
    using namespace std;
    Debug("Extracting ZIP archive %s...", zip_path);
    Debug("Output folder: %s", out_folder);

    mz_zip_archive zip_archive;
    memset(&zip_archive, 0, sizeof(zip_archive));

    mz_bool status = mz_zip_reader_init_file(&zip_archive, zip_path, 0);

    if (!status)
    {
        Error("mz_zip_reader_init_file() failed!");
        return false;
    }

    string out_dir(out_folder);

    if (!create_directory_if_not_exists(out_dir.c_str()))
    {
        Error("Failed to create directory %s", out_dir.c_str());
        mz_zip_reader_end(&zip_archive);
        return false;
    }

    mz_uint num_files = mz_zip_reader_get_num_files(&zip_archive);

    for (mz_uint i = 0; i < num_files; i++)
    {
        mz_zip_archive_file_stat file_stat;
        if (!mz_zip_reader_file_stat(&zip_archive, i, &file_stat))
        {
            Error("mz_zip_reader_file_stat failed for file %d", i);
            mz_zip_reader_end(&zip_archive);
            return false;
        }

        string name = legacy_to_utf8(file_stat.m_filename);

        if (!is_safe_zip_entry_name(name.c_str()))
        {
            Error("Unsafe path in ZIP archive: %s", name.c_str());
            mz_zip_reader_end(&zip_archive);
            return false;
        }

        size_t separator = name.find('/');

        while (separator != string::npos)
        {
            string directory = out_dir + "/" + name.substr(0, separator);

            if (!create_directory_if_not_exists(directory.c_str()))
            {
                Error("Failed to create directory %s", directory.c_str());
                mz_zip_reader_end(&zip_archive);
                return false;
            }

            separator = name.find('/', separator + 1);
        }

        if (file_stat.m_is_directory)
            continue;

        string out_path = out_dir + "/" + name;

        if (!mz_zip_reader_extract_to_file(&zip_archive, i, out_path.c_str(), 0))
        {
            Error("Failed to extract %s", out_path.c_str());
            mz_zip_reader_end(&zip_archive);
            return false;
        }

        Debug("Extracted: %s", out_path.c_str());
    }

    mz_zip_reader_end(&zip_archive);
    Debug("Extraction complete.");

    return true;
}

#endif /* COMMON_H */
