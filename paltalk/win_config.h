// win_config.h - settings that must come before <windows.h> in every Windows-only file. (Windows only.)
#pragma once
#ifndef NOMINMAX
#define NOMINMAX                    // keep std::min / std::max working
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef UNICODE
#define UNICODE                     // so the SDK's own macros (IDC_ARROW, ListView_*) pick the wide versions
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00         // Windows 10 API set (the program also runs on Windows 7/8 - newer calls are looked up at run time)
#endif
#ifndef WINVER
#define WINVER 0x0A00
#endif
