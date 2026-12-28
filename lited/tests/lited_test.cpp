// When a crashed LiteStart is started again. Exit code = number of failures. Built and run by apps/litesnip/build.cmd.
#include "../crashes.h"
#include <stdio.h>

static int g_failures;
#define CHECK(cond) do { if (!(cond)) { g_failures++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)

int main()
{
    const ULONGLONG minute = 60000;

    CrashHistory fast = {};   // crashes right after each start: three tries with longer waits, then it stops
    CHECK(CrashDelay(&fast, 1000) == 1000);
    CHECK(CrashDelay(&fast, 3000) == 5000);
    CHECK(CrashDelay(&fast, 9000) == 30000);
    CHECK(CrashDelay(&fast, 40000) == -1);
    CHECK(CrashDelay(&fast, 41000) == -1);   // the Win key started it once more
    CHECK(CrashDelay(&fast, 1000 + 30 * minute) == 30000);   // the first crash is half an hour old

    CrashHistory slow = {};   // a crash every 66 seconds ends too
    int starts = 0;
    for (ULONGLONG t = minute; t < 20 * minute; t += 66000) starts += CrashDelay(&slow, t) >= 0;
    CHECK(starts == 3);

    CrashHistory rare = {};   // one crash an hour always gets the short wait
    for (int i = 1; i < 10; i++) CHECK(CrashDelay(&rare, i * 60 * minute) == 1000);

    printf(g_failures ? "%d failure(s)\n" : "lited_test: ok\n", g_failures);
    return g_failures;
}
