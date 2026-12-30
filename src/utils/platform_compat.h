#pragma once

#ifdef _WIN32
#include <windows.h>
#else
#include <cstdint>

#ifndef ADENIX_LINUX_WIN32_COMPAT_TYPES
#define ADENIX_LINUX_WIN32_COMPAT_TYPES
using HWND = void*;
using UINT = unsigned int;
using WORD = uint16_t;
using DWORD = uint32_t;
struct RECT {
    long left = 0;
    long top = 0;
    long right = 0;
    long bottom = 0;
};
#endif
#endif
