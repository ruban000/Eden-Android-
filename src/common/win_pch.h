// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#ifndef NOMINMAX
#define NOMINMAX
#endif

// load cstdlib with C++ linkage before win headers kill themselves
#if defined(__MINGW32__) && defined(__cplusplus)
#include <cstdlib>
#endif

#include <windows.h>
#include <winsock2.h>
#include <ws2tcpip.h>

#include <dwmapi.h>
#include <intrin.h>
#include <io.h>
#include <iphlpapi.h>
#include <objbase.h>
#include <share.h>
#include <shellapi.h>
#include <shlobj.h>
#include <wlanapi.h>

// We don't want you here, suckers!
#undef OUT
#undef interface
#undef CreateEvent

#undef LoadString
#undef CreateFile
#undef CopyFile
#undef MoveFile
#undef DeleteFile
#undef CreateDirectory
#undef GetSaveFileName

#undef CreateSemaphore
#undef Always
#undef False
#undef None
#undef True
#undef GetCurrentTime
#undef MemoryBarrier
