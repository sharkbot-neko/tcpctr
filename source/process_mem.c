#include "process_mem.h"

#include <string.h>

/* Luma3DS extensions to svcGetProcessInfo(). */
#define PM_PROCINFO_NAME    0x10000u
#define PM_PROCINFO_TITLEID 0x10001u

s32 pmListProcesses(pm_process_t *out, s32 maxCount)
{
    u32 pids[PM_MAX_PROCESSES];
    s32 count = 0;

    if (out == NULL || maxCount <= 0)
        return -1;

    if (maxCount > PM_MAX_PROCESSES)
        maxCount = PM_MAX_PROCESSES;

    Result res = svcGetProcessList(&count, pids, maxCount);
    if (R_FAILED(res))
        return -(s32)res;

    if (count > maxCount)
        count = maxCount;

    s32 n = 0;
    for (s32 i = 0; i < count; i++)
    {
        Handle h;
        if (R_FAILED(svcOpenProcess(&h, pids[i])))
            continue;

        pm_process_t *p = &out[n];
        memset(p, 0, sizeof(*p));
        p->pid = pids[i];

        s64 info = 0;
        if (R_SUCCEEDED(svcGetProcessInfo(&info, h, PM_PROCINFO_NAME)))
        {
            memcpy(p->name, &info, 8);
            p->name[8] = '\0';
        }
        if (R_SUCCEEDED(svcGetProcessInfo(&info, h, PM_PROCINFO_TITLEID)))
            p->titleId = (u64)info;

        svcCloseHandle(h);
        n++;
    }

    return n;
}

Result pmAttach(u32 pid, Handle *debugOut)
{
    if (debugOut == NULL)
        return (Result)0xD8E007F7; /* invalid handle */

    Handle debug;
    Result res = svcDebugActiveProcess(&debug, pid);
    if (R_FAILED(res))
        return res;

    /* svcDebugActiveProcess() queues ATTACH_PROCESS, one ATTACH_THREAD per
       thread and finally an ATTACH_BREAK exception. All target threads remain
       frozen until the attach break is continued. */
    DebugEventInfo info;
    bool attachBreakSeen = false;

    for (int i = 0; i < 128 && !attachBreakSeen; i++)
    {
        res = svcGetProcessDebugEvent(&info, debug);
        if (R_FAILED(res))
        {
            svcCloseHandle(debug);
            return res;
        }

        if (info.type == DBGEVENT_EXCEPTION &&
            info.exception.type == EXCEVENT_ATTACH_BREAK)
            attachBreakSeen = true;

        if (info.type == DBGEVENT_EXIT_PROCESS)
        {
            svcCloseHandle(debug);
            return (Result)0xD8A02008; /* process terminated */
        }

        if ((info.flags & 1) || attachBreakSeen)
        {
            res = svcContinueDebugEvent(debug, 0);
            /* 0xD8202007 means "no need to continue" - harmless here. */
            if (R_FAILED(res) && res != (Result)0xD8202007)
            {
                svcCloseHandle(debug);
                return res;
            }
        }
    }

    if (!attachBreakSeen)
    {
        svcCloseHandle(debug);
        return (Result)0xD8C0107E; /* no debug event */
    }

    *debugOut = debug;
    return 0;
}

void pmDetach(Handle debug)
{
    if (debug != 0 && debug != PM_INVALID_HANDLE)
        svcCloseHandle(debug);
}

Result pmRead(Handle debug, u32 addr, void *buf, u32 size)
{
    if (size == 0)
        return 0;
    return svcReadProcessMemory(buf, debug, addr, size);
}

Result pmWrite(Handle debug, u32 addr, const void *buf, u32 size)
{
    if (size == 0)
        return 0;
    return svcWriteProcessMemory(debug, buf, addr, size);
}

Result pmReadU8(Handle debug, u32 addr, u8 *out)   { return pmRead(debug, addr, out, 1); }
Result pmReadU16(Handle debug, u32 addr, u16 *out) { return pmRead(debug, addr, out, 2); }
Result pmReadU32(Handle debug, u32 addr, u32 *out) { return pmRead(debug, addr, out, 4); }
Result pmWriteU8(Handle debug, u32 addr, u8 value)   { return pmWrite(debug, addr, &value, 1); }
Result pmWriteU16(Handle debug, u32 addr, u16 value) { return pmWrite(debug, addr, &value, 2); }
Result pmWriteU32(Handle debug, u32 addr, u32 value) { return pmWrite(debug, addr, &value, 4); }
