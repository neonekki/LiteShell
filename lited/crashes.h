// How long to wait before a crashed LiteStart is started again.
#pragma once
#include <windows.h>

struct CrashHistory {
    ULONGLONG at[3];   // GetTickCount64 of each crash that got a restart
    int count;
};

// Milliseconds to wait, or -1: this is the fourth crash in half an hour, so another start would only crash again.
inline int CrashDelay(CrashHistory* h, ULONGLONG now)
{
    static const int kWait[] = { 1000, 5000, 30000 };
    int kept = 0;
    for (int i = 0; i < h->count; i++)
        if (now - h->at[i] < 30 * 60000) h->at[kept++] = h->at[i];
    h->count = kept;
    if (kept == ARRAYSIZE(h->at)) return -1;
    h->at[h->count++] = now;
    return kWait[kept];
}
