#include <3ds.h>
#include <arpa/inet.h>
#include <malloc.h>
#include <netinet/in.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>

#include "commands.h"
#include "config.h"
#include "protocol.h"

#define SOC_CONTEXT_SIZE (0x100000u)
#define RESP_BUFFER_SIZE 8192u
#define SOC_INIT_RETRIES 180

static Result g_srvRes    = (Result)0xFFFFFFFFu;
static Result g_fsRes     = (Result)0xFFFFFFFFu;
static Result g_sdmcRes   = (Result)0xFFFFFFFFu;

static bool logWrite(const char *fmt, ...)
{
    FILE *f = fopen(TCPCTR_LOG_PATH, "a");
    if (f == NULL)
        return false;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(f, fmt, ap);
    va_end(ap);
    fclose(f);
    return true;
}

/* Override libctru's weak __appInit/__appExit: the default versions call
   aptInit()/hidInit(), which a sysmodule cannot (and should not) use. */
static bool g_srvInitialized = false;
static bool g_fsInitialized = false;
static bool g_sdmcMounted = false;

void __appInit(void)
{
    g_srvRes = srvInit();
    if (R_FAILED(g_srvRes))
        return;

    g_srvInitialized = true;

    g_fsRes = fsInit();
    if (R_FAILED(g_fsRes))
        return;

    g_fsInitialized = true;

    g_sdmcRes = archiveMountSdmc();
    if (R_SUCCEEDED(g_sdmcRes))
        g_sdmcMounted = true;
}

void __appExit(void)
{
    if (g_sdmcMounted)
        archiveUnmountAll();

    if (g_fsInitialized)
        fsExit();

    if (g_srvInitialized)
        srvExit();
}

int main(void)
{
    logWrite("MAIN ENTERED\n");

    logWrite("srv: 0x%08X\n", (unsigned)g_srvRes);
    logWrite("fs: 0x%08X\n", (unsigned)g_fsRes);
    logWrite("sdmc: 0x%08X\n", (unsigned)g_sdmcRes);

    logWrite("LOG TEST\n");

    if (R_FAILED(g_srvRes) ||
        R_FAILED(g_fsRes) ||
        R_FAILED(g_sdmcRes))
        return 1;

    if (!logWrite("=== tcpctr %s starting ===\n", TCPCTR_VERSION))
        return 1;

    logWrite("init: srv=0x%08X fs=0x%08X sdmc=0x%08X\n",
             (unsigned)g_srvRes, (unsigned)g_fsRes, (unsigned)g_sdmcRes);

    /* socInit() needs a 1MB page-aligned buffer that becomes inaccessible to
       the process until socExit(); Wi-Fi may still be down at boot. */
    u32 *socContext = (u32 *)memalign(0x1000, SOC_CONTEXT_SIZE);
    if (socContext == NULL)
    {
        logWrite("failed to allocate SOC context\n");
        return 1;
    }

    Result socRes = (Result)0xFFFFFFFFu;
    for (int i = 0; i < SOC_INIT_RETRIES; i++)
    {
        socRes = socInit(socContext, SOC_CONTEXT_SIZE);
        if (R_SUCCEEDED(socRes))
        {
            if (i > 0)
                logWrite("socInit succeeded after %d retries\n", i);
            break;
        }
        if (i == 0 || (i + 1) % 10 == 0)
            logWrite("socInit retry %d/%d: 0x%08X\n", i + 1, SOC_INIT_RETRIES, (unsigned)socRes);
        svcSleepThread(1000000000LL);
    }
    if (R_FAILED(socRes))
    {
        logWrite("socInit failed: 0x%08X\n", (unsigned)socRes);
        free(socContext);
        return 1;
    }

    static ar_program_t arProg;
    static server_ctx_t ctx;
    serverCtxInit(&ctx, &arProg);

    int listenfd = socket(AF_INET, SOCK_STREAM, 0);
    if (listenfd < 0)
    {
        logWrite("socket failed\n");
        socExit();
        free(socContext);
        return 1;
    }

    int yes = 1;
    setsockopt(listenfd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family      = AF_INET;
    addr.sin_port        = htons(TCPCTR_PORT);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);

    for (int i = 0; i < 60; i++)
    {
        if (bind(listenfd, (struct sockaddr *)&addr, sizeof(addr)) == 0)
            break;
        if (i == 59)
        {
            logWrite("bind(port %d) failed\n", TCPCTR_PORT);
            closesocket(listenfd);
            socExit();
            free(socContext);
            return 1;
        }
        svcSleepThread(1000000000LL);
    }

    if (listen(listenfd, 2) < 0)
    {
        logWrite("listen failed\n");
        closesocket(listenfd);
        socExit();
        free(socContext);
        return 1;
    }

    logWrite("listening on TCP port %d\n", TCPCTR_PORT);

    static char lineBuf[TCPCTR_MAX_LINE];
    static char respBuf[RESP_BUFFER_SIZE];

    for (;;)
    {
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(listenfd, &rfds);
        struct timeval tv = { 1, 0 };

        int sel = select(listenfd + 1, &rfds, NULL, NULL, &tv);
        if (sel <= 0)
            continue;

        int client = accept(listenfd, NULL, NULL);
        if (client < 0)
            continue;

        for (;;)
        {
            resp_t resp;
            respInit(&resp, client, respBuf, sizeof(respBuf));

            int st = protoReadLine(client, lineBuf, sizeof(lineBuf),
                                   TCPCTR_IDLE_TIMEOUT_MS);
            if (st != 1)
                break;

            cmdDispatch(&ctx, lineBuf, &resp);
            if (respFlush(&resp) < 0)
                break;
        }

        closesocket(client);
        /* Detach on disconnect so no debug handle or paused target is left behind. */
        serverCtxDetach(&ctx);
    }

    closesocket(listenfd);
    socExit();
    free(socContext);
    return 0;
}
