#include "commands.h"
#include "process_mem.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "config.h"

/* -------------------------------------------------------------------------- */
/* Small parsing helpers                                                       */
/* -------------------------------------------------------------------------- */

static const char *skipSpaces(const char *p)
{
    while (*p == ' ' || *p == '\t')
        p++;
    return p;
}

static int hexDigit(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/// Parses an unsigned hex number (optional 0x prefix, 1..maxDigits digits).
static bool parseHex(const char **pp, u32 *out, int maxDigits)
{
    const char *p = *pp;
    if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X'))
        p += 2;

    u32 v = 0;
    int n = 0;
    int d;
    while (n < maxDigits && (d = hexDigit(*p)) >= 0)
    {
        v = (v << 4) | (u32)d;
        p++;
        n++;
    }
    if (n == 0)
        return false;
    *out = v;
    *pp  = p;
    return true;
}

static bool exactHexWord(const char *s, size_t len, u32 *out)
{
    if (len != 8)
        return false;
    u32 v = 0;
    for (size_t i = 0; i < 8; i++)
    {
        int d = hexDigit(s[i]);
        if (d < 0)
            return false;
        v = (v << 4) | (u32)d;
    }
    *out = v;
    return true;
}

/* -------------------------------------------------------------------------- */
/* Handlers                                                                    */
/* -------------------------------------------------------------------------- */

static int cmdHelp(server_ctx_t *ctx, const char *args, resp_t *resp)
{
    (void)ctx;
    args = skipSpaces(args);
    if (*args != '\0')
    {
        for (size_t i = 0; i < cmdCount(); i++)
        {
            const command_t *c = cmdAt(i);
            if (strcasecmp(c->name, args) == 0)
            {
                respPrintf(resp, "%s %s - %s\n", c->name, c->args, c->desc);
                return PROTO_OK;
            }
        }
        respSetError(resp, PROTO_ERR_ARGS, "unknown command: %s", args);
        return PROTO_ERR_ARGS;
    }

    respPrintf(resp, "tcpctr %s - commands:\n", TCPCTR_VERSION);
    for (size_t i = 0; i < cmdCount(); i++)
    {
        const command_t *c = cmdAt(i);
        respPrintf(resp, "  %-10s %-22s %s\n", c->name, c->args, c->desc);
    }
    respPrintf(resp, "All numeric values are hexadecimal.\n");
    return PROTO_OK;
}

static int cmdPing(server_ctx_t *ctx, const char *args, resp_t *resp)
{
    (void)ctx; (void)args;
    respPrintf(resp, "PONG\n");
    return PROTO_OK;
}

static int cmdVersion(server_ctx_t *ctx, const char *args, resp_t *resp)
{
    (void)ctx; (void)args;
    respPrintf(resp, "tcpctr %s\n", TCPCTR_VERSION);
    return PROTO_OK;
}

static int cmdProcs(server_ctx_t *ctx, const char *args, resp_t *resp)
{
    (void)ctx; (void)args;
    pm_process_t procs[PM_MAX_PROCESSES];
    s32 n = pmListProcesses(procs, PM_MAX_PROCESSES);
    if (n < 0)
    {
        respSetError(resp, PROTO_ERR_SVC, "svcGetProcessList failed (0x%08X)", (unsigned)(-n));
        return PROTO_ERR_SVC;
    }

    respPrintf(resp, "PID      NAME     TITLEID\n");
    for (s32 i = 0; i < n; i++)
        respPrintf(resp, "%08lX %-8s %016llX\n",
                   procs[i].pid, procs[i].name, (unsigned long long)procs[i].titleId);
    return PROTO_OK;
}

static int cmdAttach(server_ctx_t *ctx, const char *args, resp_t *resp)
{
    args = skipSpaces(args);
    if (*args == '\0')
    {
        respSetError(resp, PROTO_ERR_ARGS, "usage: ATTACH <pid|process name>");
        return PROTO_ERR_ARGS;
    }

    pm_process_t procs[PM_MAX_PROCESSES];
    s32 n = pmListProcesses(procs, PM_MAX_PROCESSES);
    if (n < 0)
    {
        respSetError(resp, PROTO_ERR_SVC, "svcGetProcessList failed (0x%08X)", (unsigned)(-n));
        return PROTO_ERR_SVC;
    }

    u32 pid = 0;
    const char *p = args;
    bool numeric = parseHex(&p, &pid, 8) && (*skipSpaces(p) == '\0');
    bool found = false;

    for (s32 i = 0; i < n; i++)
    {
        if (numeric)
        {
            if (procs[i].pid == pid)
            {
                found = true;
                break;
            }
        }
        else if (strncasecmp(procs[i].name, args, 8) == 0)
        {
            pid = procs[i].pid;
            found = true;
            break;
        }
    }

    if (!found)
    {
        respSetError(resp, PROTO_ERR_ARGS, "process not found: %s", args);
        return PROTO_ERR_ARGS;
    }

    serverCtxDetach(ctx);
    Result res = pmAttach(pid, &ctx->debug);
    if (R_FAILED(res))
    {
        respSetError(resp, PROTO_ERR_SVC,
                     "svcDebugActiveProcess(0x%08lX) failed (0x%08X); "
                     "check Luma3DS 'Enable debugger' / kernel debug settings",
                     pid, (unsigned)res);
        return PROTO_ERR_SVC;
    }

    ctx->pid = pid;
    ctx->titleId = 0;
    ctx->processName[0] = '\0';
    for (s32 i = 0; i < n; i++)
    {
        if (procs[i].pid == pid)
        {
            ctx->titleId = procs[i].titleId;
            memcpy(ctx->processName, procs[i].name, 9);
            break;
        }
    }

    respPrintf(resp, "ATTACHED %08lX %s %016llX\n",
               ctx->pid, ctx->processName, (unsigned long long)ctx->titleId);
    return PROTO_OK;
}

static int cmdDetach(server_ctx_t *ctx, const char *args, resp_t *resp)
{
    (void)args;
    if (ctx->debug == 0)
    {
        respSetError(resp, PROTO_ERR_NO_TARGET, "no process attached");
        return PROTO_ERR_NO_TARGET;
    }
    u32 pid = ctx->pid;
    serverCtxDetach(ctx);
    respPrintf(resp, "DETACHED %08lX\n", pid);
    return PROTO_OK;
}

static int cmdStatus(server_ctx_t *ctx, const char *args, resp_t *resp)
{
    (void)args;
    if (ctx->debug == 0)
        respPrintf(resp, "NO TARGET\n");
    else
        respPrintf(resp, "ATTACHED %08lX %s %016llX\n",
                   ctx->pid, ctx->processName, (unsigned long long)ctx->titleId);
    return PROTO_OK;
}

static int cmdRead(server_ctx_t *ctx, const char *args, resp_t *resp, int width)
{
    if (ctx->debug == 0)
    {
        respSetError(resp, PROTO_ERR_NO_TARGET, "no process attached (ATTACH first)");
        return PROTO_ERR_NO_TARGET;
    }

    args = skipSpaces(args);
    u32 addr, count = 1;
    const char *p = args;
    if (!parseHex(&p, &addr, 8))
    {
        respSetError(resp, PROTO_ERR_ARGS, "usage: RD%d <addr> [count]", width * 8);
        return PROTO_ERR_ARGS;
    }
    p = skipSpaces(p);
    if (*p != '\0' && !parseHex(&p, &count, 4))
    {
        respSetError(resp, PROTO_ERR_ARGS, "invalid count");
        return PROTO_ERR_ARGS;
    }
    if (count == 0 || count > 128)
    {
        respSetError(resp, PROTO_ERR_LIMIT, "count must be 1..128");
        return PROTO_ERR_LIMIT;
    }

    for (u32 i = 0; i < count; i++)
    {
        u32 a = addr + i * (u32)width;
        if (width == 4)
        {
            u32 v;
            Result r = pmReadU32(ctx->debug, a, &v);
            if (R_FAILED(r))
            {
                respSetError(resp, PROTO_ERR_MEM, "read32 at %08lX failed (0x%08X)", a, (unsigned)r);
                return PROTO_ERR_MEM;
            }
            respPrintf(resp, "%08lX: %08X\n", a, v);
        }
        else if (width == 2)
        {
            u16 v;
            Result r = pmReadU16(ctx->debug, a, &v);
            if (R_FAILED(r))
            {
                respSetError(resp, PROTO_ERR_MEM, "read16 at %08lX failed (0x%08X)", a, (unsigned)r);
                return PROTO_ERR_MEM;
            }
            respPrintf(resp, "%08lX: %04X\n", a, v);
        }
        else
        {
            u8 v;
            Result r = pmReadU8(ctx->debug, a, &v);
            if (R_FAILED(r))
            {
                respSetError(resp, PROTO_ERR_MEM, "read8 at %08lX failed (0x%08X)", a, (unsigned)r);
                return PROTO_ERR_MEM;
            }
            respPrintf(resp, "%08lX: %02X\n", a, v);
        }
    }
    return PROTO_OK;
}

static int cmdWrite(server_ctx_t *ctx, const char *args, resp_t *resp, int width)
{
    if (ctx->debug == 0)
    {
        respSetError(resp, PROTO_ERR_NO_TARGET, "no process attached (ATTACH first)");
        return PROTO_ERR_NO_TARGET;
    }

    args = skipSpaces(args);
    u32 addr, value;
    const char *p = args;
    if (!parseHex(&p, &addr, 8))
    {
        respSetError(resp, PROTO_ERR_ARGS, "usage: WR%d <addr> <value>", width * 8);
        return PROTO_ERR_ARGS;
    }
    p = skipSpaces(p);
    if (!parseHex(&p, &value, 8) || *skipSpaces(p) != '\0')
    {
        respSetError(resp, PROTO_ERR_ARGS, "invalid value");
        return PROTO_ERR_ARGS;
    }

    Result r;
    if (width == 4)      r = pmWriteU32(ctx->debug, addr, value);
    else if (width == 2) r = pmWriteU16(ctx->debug, addr, (u16)value);
    else                 r = pmWriteU8(ctx->debug, addr, (u8)value);

    if (R_FAILED(r))
    {
        respSetError(resp, PROTO_ERR_MEM, "write%d at %08lX failed (0x%08X)",
                     width * 8, addr, (unsigned)r);
        return PROTO_ERR_MEM;
    }
    respPrintf(resp, "WROTE %08lX\n", addr);
    return PROTO_OK;
}

static int cmdRd32(server_ctx_t *ctx, const char *args, resp_t *resp) { return cmdRead(ctx, args, resp, 4); }
static int cmdRd16(server_ctx_t *ctx, const char *args, resp_t *resp) { return cmdRead(ctx, args, resp, 2); }
static int cmdRd8(server_ctx_t *ctx, const char *args, resp_t *resp)  { return cmdRead(ctx, args, resp, 1); }
static int cmdWr32(server_ctx_t *ctx, const char *args, resp_t *resp) { return cmdWrite(ctx, args, resp, 4); }
static int cmdWr16(server_ctx_t *ctx, const char *args, resp_t *resp) { return cmdWrite(ctx, args, resp, 2); }
static int cmdWr8(server_ctx_t *ctx, const char *args, resp_t *resp)  { return cmdWrite(ctx, args, resp, 1); }

static int runArWords(server_ctx_t *ctx, const u32 *words, u32 count, resp_t *resp)
{
    if (ctx->debug == 0)
    {
        respSetError(resp, PROTO_ERR_NO_TARGET, "no process attached (ATTACH first)");
        return PROTO_ERR_NO_TARGET;
    }

    char msg[256];
    int r = arParse(words, count, ctx->arProg, msg, sizeof(msg));
    if (r != PROTO_OK)
    {
        respSetError(resp, r, "%s", msg);
        return r;
    }

    r = arExecute(ctx->debug, ctx->arProg, &ctx->ar, msg, sizeof(msg));
    if (r != PROTO_OK)
    {
        respSetError(resp, r, "%s", msg);
        return r;
    }

    respPrintf(resp, "EXECUTED %lu AR codes\n", ctx->arProg->count);
    return PROTO_OK;
}

static int cmdAr(server_ctx_t *ctx, const char *args, resp_t *resp)
{
    u32 words[TCPCTR_MAX_WORDS];
    u32 count = 0;
    const char *p = skipSpaces(args);

    while (*p != '\0')
    {
        const char *start = p;
        while (*p != '\0' && !isspace((unsigned char)*p))
            p++;
        if (count >= TCPCTR_MAX_WORDS)
        {
            respSetError(resp, PROTO_ERR_LIMIT, "too many AR words (max %u)", TCPCTR_MAX_WORDS);
            return PROTO_ERR_LIMIT;
        }
        u32 w;
        if (!exactHexWord(start, (size_t)(p - start), &w))
        {
            respSetError(resp, PROTO_ERR_PARSE,
                         "invalid AR word '%.16s' (expected 8 hex digits)", start);
            return PROTO_ERR_PARSE;
        }
        words[count++] = w;
        p = skipSpaces(p);
    }

    if (count < 2 || (count & 1))
    {
        respSetError(resp, PROTO_ERR_PARSE, "AR requires pairs of 8-hex-digit words");
        return PROTO_ERR_PARSE;
    }
    return runArWords(ctx, words, count, resp);
}

static int cmdArLines(server_ctx_t *ctx, const char *args, resp_t *resp)
{
    (void)args;
    if (ctx->debug == 0)
    {
        respSetError(resp, PROTO_ERR_NO_TARGET, "no process attached (ATTACH first)");
        return PROTO_ERR_NO_TARGET;
    }

    static u32 words[TCPCTR_MAX_WORDS];
    u32 count = 0;
    char line[128];
    int status;

    for (;;)
    {
        status = protoReadLine(resp->sock, line, sizeof(line), TCPCTR_IDLE_TIMEOUT_MS);
        if (status != 1)
        {
            respSetError(resp, PROTO_ERR_IO, "ARLINES input interrupted (status %d)", status);
            return PROTO_ERR_IO;
        }
        const char *p = skipSpaces(line);
        if (strcmp(p, ".") == 0)
            break;
        if (*p == '\0' || *p == '#')
            continue;

        u32 left, right;
        if (!parseHex(&p, &left, 8))
        {
            respSetError(resp, PROTO_ERR_PARSE, "invalid AR line: %s", line);
            return PROTO_ERR_PARSE;
        }
        p = skipSpaces(p);
        if (!parseHex(&p, &right, 8) || *skipSpaces(p) != '\0')
        {
            respSetError(resp, PROTO_ERR_PARSE, "invalid AR line: %s", line);
            return PROTO_ERR_PARSE;
        }
        if (count + 2 > TCPCTR_MAX_WORDS)
        {
            respSetError(resp, PROTO_ERR_LIMIT, "too many AR words (max %u)", TCPCTR_MAX_WORDS);
            return PROTO_ERR_LIMIT;
        }
        words[count++] = left;
        words[count++] = right;
    }

    if (count < 2)
    {
        respSetError(resp, PROTO_ERR_PARSE, "ARLINES contained no AR code words");
        return PROTO_ERR_PARSE;
    }
    return runArWords(ctx, words, count, resp);
}

static int cmdArState(server_ctx_t *ctx, const char *args, resp_t *resp)
{
    args = skipSpaces(args);
    if (strcasecmp(args, "RESET") == 0)
    {
        arStateInit(&ctx->ar);
        respPrintf(resp, "AR STATE RESET\n");
        return PROTO_OK;
    }
    if (*args != '\0')
    {
        respSetError(resp, PROTO_ERR_ARGS, "usage: ARSTATE [RESET]");
        return PROTO_ERR_ARGS;
    }

    respPrintf(resp, "OFFSET:  %08lX %08lX (active %u)\n",
               ctx->ar.offset[0], ctx->ar.offset[1], ctx->ar.activeOffset);
    respPrintf(resp, "DATA:    %08lX %08lX (active %u, vfp %u/%u)\n",
               ctx->ar.data[0].value, ctx->ar.data[1].value,
               ctx->ar.activeData, ctx->ar.dataIsVfp[0], ctx->ar.dataIsVfp[1]);
    respPrintf(resp, "STORAGE: %08lX %08lX (active %u)\n",
               ctx->ar.storage[0], ctx->ar.storage[1], ctx->ar.activeStorage);
    respPrintf(resp, "FLOAT:   F1/F2/F3=%u\n", ctx->ar.toggleFloat);
    return PROTO_OK;
}

/* -------------------------------------------------------------------------- */
/* Command table - add new commands here                                       */
/* -------------------------------------------------------------------------- */

static const command_t g_commands[] = {
    { "HELP",     "[name]",             "Show all commands or one command",        cmdHelp },
    { "PING",     "",                   "Check that the server is alive",          cmdPing },
    { "VERSION",  "",                   "Show version",                            cmdVersion },
    { "PROCS",    "",                   "List running processes",                  cmdProcs },
    { "ATTACH",   "<pid|name>",         "Attach debugger to a process",            cmdAttach },
    { "DETACH",   "",                   "Detach from the current process",         cmdDetach },
    { "STATUS",   "",                   "Show attached process",                   cmdStatus },
    { "RD32",     "<addr> [count]",     "Read 32-bit words",                       cmdRd32 },
    { "RD16",     "<addr> [count]",     "Read 16-bit words",                       cmdRd16 },
    { "RD8",      "<addr> [count]",     "Read 8-bit bytes",                        cmdRd8 },
    { "WR32",     "<addr> <value>",     "Write a 32-bit word",                     cmdWr32 },
    { "WR16",     "<addr> <value>",     "Write a 16-bit word",                     cmdWr16 },
    { "WR8",      "<addr> <value>",     "Write an 8-bit byte",                     cmdWr8 },
    { "AR",       "<words...>",         "Execute Action Replay code words",        cmdAr },
    { "ARLINES",  "",                   "Execute AR lines until a '.' line",       cmdArLines },
    { "ARSTATE",  "[RESET]",            "Show or reset AR registers",              cmdArState },
};

size_t cmdCount(void)
{
    return sizeof(g_commands) / sizeof(g_commands[0]);
}

const command_t *cmdAt(size_t index)
{
    return index < cmdCount() ? &g_commands[index] : NULL;
}

void serverCtxInit(server_ctx_t *ctx, ar_program_t *arProg)
{
    memset(ctx, 0, sizeof(*ctx));
    ctx->arProg = arProg;
    arStateInit(&ctx->ar);
}

void serverCtxDetach(server_ctx_t *ctx)
{
    pmDetach(ctx->debug);
    ctx->debug = 0;
    ctx->pid = 0;
    ctx->titleId = 0;
    ctx->processName[0] = '\0';
}

int cmdDispatch(server_ctx_t *ctx, const char *line, resp_t *resp)
{
    line = skipSpaces(line);
    const char *p = line;
    while (*p != '\0' && !isspace((unsigned char)*p))
        p++;
    size_t nameLen = (size_t)(p - line);
    if (nameLen == 0)
        return PROTO_OK; /* ignore empty lines */

    char name[32];
    if (nameLen >= sizeof(name))
        nameLen = sizeof(name) - 1;
    memcpy(name, line, nameLen);
    name[nameLen] = '\0';

    for (size_t i = 0; i < cmdCount(); i++)
    {
        if (strcasecmp(name, g_commands[i].name) == 0)
            return g_commands[i].handler(ctx, p, resp);
    }

    respSetError(resp, PROTO_ERR_ARGS, "unknown command: %s (try HELP)", name);
    return PROTO_ERR_ARGS;
}
