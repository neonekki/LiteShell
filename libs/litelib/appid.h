// One AppUserModelID for every LiteShell process. Task Manager puts processes that share an app
// ID in one group, so Lited, LiteStart, a LiteSnip capture and the Hub show as one "LiteShell" row.
// Without it, a child process that opens a window (LiteStart's menu, a capture) gets its own row.
// The installer gives the Hub's Start shortcut the same ID, so a pinned Hub matches its window.
#pragma once
#include <windows.h>
#include <shobjidl.h>

#define LITESHELL_APP_ID L"LiteShell.Suite"

// Call first thing in wWinMain, before any window exists.
inline void LiteSetAppId() { SetCurrentProcessExplicitAppUserModelID(LITESHELL_APP_ID); }
