#include <3ds.h>
#include <stdarg.h>
#include <stdio.h>

#define TCPCTR_TID      0x000401300000DA02ULL
#define LAUNCHER_LOG    "sdmc:/tcpctr_launcher.log"

static void logLine(const char *fmt, ...)
{
    FILE *f = fopen(LAUNCHER_LOG, "a");
    if (f == NULL)
        return;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(f, fmt, ap);
    va_end(ap);
    fclose(f);
}

static void printAndLog(const char *fmt, ...)
{
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);

    printf("%s", buf);
    logLine("%s", buf);
}

int main(void)
{
    gfxInitDefault();
    consoleInit(GFX_TOP, NULL);

    printAndLog("=== tcpctr launcher ===\n");
    printAndLog("Target TitleID: %016llX\n", (unsigned long long)TCPCTR_TID);

    Result pmRes = pmAppInit();
    if (R_FAILED(pmRes))
    {
        printAndLog("pmAppInit failed: 0x%08X\n", (unsigned)pmRes);
        printAndLog("Press START to exit.\n");
        while (aptMainLoop())
        {
            hidScanInput();
            if (hidKeysDown() & KEY_START)
                break;
            gfxFlushBuffers();
            gfxSwapBuffers();
            gspWaitForVBlank();
        }
        gfxExit();
        return 1;
    }

    /* With "Enable loading external FIRMs and modules" ON, Luma's loader
       prefers /luma/sysmodules/<TitleID>.cxi regardless of mediaType.
       Otherwise PXIPM_RegisterProgram loads the installed CIA from NAND/SD. */
    const FS_MediaType mediaTypes[2] = { MEDIATYPE_NAND, MEDIATYPE_SD };
    const char *mediaNames[2] = { "NAND", "SD" };
    Result launchRes = (Result)0xFFFFFFFFu;
    bool launched = false;

    for (int i = 0; i < 2; i++)
    {
        FS_ProgramInfo info;
        info.mediaType = mediaTypes[i];
        info.programId = TCPCTR_TID;

        Result res = PMAPP_LaunchTitle(&info, 0);
        printAndLog("LaunchTitle(%s): 0x%08X\n", mediaNames[i], (unsigned)res);
        if (R_SUCCEEDED(res))
        {
            launchRes = res;
            launched = true;
            break;
        }
        launchRes = res;
    }

    if (launched)
        printAndLog("tcpctr is running. Connect from PC (port 50000).\n");
    else
        printAndLog("Failed to launch tcpctr (last result 0x%08X).\n", (unsigned)launchRes);

    printAndLog("Press START to exit.\n");

    while (aptMainLoop())
    {
        hidScanInput();
        if (hidKeysDown() & KEY_START)
            break;
        gfxFlushBuffers();
        gfxSwapBuffers();
        gspWaitForVBlank();
    }

    pmAppExit();
    gfxExit();
    return launched ? 0 : 1;
}
