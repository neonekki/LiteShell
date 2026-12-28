// The one version of LiteShell: setup, the Hub, Lited, LiteStart, LiteSnip and LiteBar all show it.
// A release is tagged v<LITESHELL_VERSION_STR>. LiteHook.dll has its own number (LITEHOOK_VERSION in litelog.h).
#pragma once
#define LITESHELL_VERSION_MAJOR 1
#define LITESHELL_VERSION_MINOR 0
#define LITESHELL_VERSION_PATCH 0
#define LITESHELL_VERSION_BUILD 1   // where only numbers fit: one more for each release of the same x.y.z, betas included
#define LITESHELL_VERSION_STR "1.0.0-beta.1"
#define LITESHELL_VERSION_RC LITESHELL_VERSION_MAJOR,LITESHELL_VERSION_MINOR,LITESHELL_VERSION_PATCH,LITESHELL_VERSION_BUILD
