// A Windows notification under the suite's name (LiteShell.Suite). LiteSnip uses it for what happened to a capture and
// for errors; any LiteShell program can. A new one replaces the last. Windows shows it on its own: the program may
// exit at once, and nothing of ours runs for a click, because the buttons open files directly.
// The first call loads Windows' notification code, so call it when the time does not matter.
#pragma once
#include <windows.h>

struct Notification {
    const wchar_t* title;
    const wchar_t* text;      // null for none
    const wchar_t* image;     // a PNG file that stays in place, or null
    const wchar_t* file;      // adds "Open" and "Show in folder"; a click on the notification opens it. Or null
};

// False when it will not be seen: it failed, or notifications are turned off.
bool NotifyShow(const Notification& n);
