// The apps Lited runs besides LiteSnip: LiteStart as a child process, LiteBar as a short
// TaskbarLite.exe run that styles the taskbar and exits. Each app's on/off switch is
// [general] enabled in its own settings.ini, so Lited, the Hub and a person all edit one place.
#pragma once
#include <windows.h>
#include "protocol.h"

// True when <install>\\<folder>\\LiteShell.exe exists: setup may leave an app out.
bool AppsInstalled(const wchar_t* folder);
// setup's choice for an app (key litestart, litesnip or litebar) from <install>\\defaults.ini. False: none there.
bool AppsDefault(const wchar_t* key, bool* on);
// Gives LiteStart and LiteBar setup's choice when this user's settings.ini has no enabled value yet.
void AppsSeedDefaults();
bool AppsStartEnabled();
bool AppsTaskbarEnabled();
bool AppsSetTaskbarEnabled(bool on);

// Starts LiteStart.exe -child plus args, unless Lited's copy is already running.
// A LiteStart that runs already (after a Lited restart) is adopted. False if it could not start.
bool AppsStartLaunch(const wchar_t* args);
HANDLE AppsStartProcess();          // null when none is watched
// LiteStart ended: true when it crashed and should be started again.
bool AppsStartExited();
// Posts a LiteStartCommand (protocol.h). False when LiteStart is not running.
bool AppsStartCommand(LiteStartCommand cmd);
// Ends a LiteStart that no longer answers, so the next launch starts a new one.
void AppsStartEndHung();

// Runs TaskbarLite.exe with args (always with --lited) as a child. False if it could not start.
bool AppsTaskbarRun(const wchar_t* args);
// Sends TAP_APPLY directly to an already-loaded LiteBar.Tap window (0 process spawn), else runs TaskbarLite.exe --apply.
bool AppsTaskbarApply();
