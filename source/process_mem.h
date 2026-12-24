#pragma once

#include <3ds.h>
#include <stddef.h>

/// Maximum number of processes returned by pmListProcesses().
#define PM_MAX_PROCESSES 64
#define PM_INVALID_HANDLE 0xFFFFFFFFu

typedef struct {
    u32  pid;
    u64  titleId;
    char name[9];       ///< 8-byte process name, NUL-terminated
} pm_process_t;

/**
 * @brief Enumerates running ARM11 processes using svcGetProcessList().
 * @param out Output array of at least maxCount entries.
 * @param maxCount Capacity of out (clamped to PM_MAX_PROCESSES).
 * @return Number of processes on success, negative Result on failure.
 */
s32 pmListProcesses(pm_process_t *out, s32 maxCount);

/**
 * @brief Attaches to a process via svcDebugActiveProcess() and drains the
 *        initial ATTACH_PROCESS / ATTACH_THREAD / ATTACH_BREAK events so the
 *        target is resumed before any memory access.
 * @param[in]  pid      Target process ID.
 * @param[out] debugOut Debug handle (caller must svcCloseHandle() it).
 */
Result pmAttach(u32 pid, Handle *debugOut);

/**
 * @brief Closes a debug handle obtained from pmAttach().
 */
void pmDetach(Handle debug);

Result pmRead(Handle debug, u32 addr, void *buf, u32 size);
Result pmWrite(Handle debug, u32 addr, const void *buf, u32 size);
Result pmReadU8(Handle debug, u32 addr, u8 *out);
Result pmReadU16(Handle debug, u32 addr, u16 *out);
Result pmReadU32(Handle debug, u32 addr, u32 *out);
Result pmWriteU8(Handle debug, u32 addr, u8 value);
Result pmWriteU16(Handle debug, u32 addr, u16 value);
Result pmWriteU32(Handle debug, u32 addr, u32 value);
