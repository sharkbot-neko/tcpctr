#pragma once

#include <3ds.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "config.h"
#include "process_mem.h"
#include "protocol.h"

/// Parsed Action Replay code (extra data words live in ar_program_t::dataPool).
typedef struct {
    u8  type;       ///< Normalized AR type (0x00 .. 0xFF)
    u32 left;       ///< Decoded left operand
    u32 right;      ///< Right operand
    u32 dataOffset; ///< Offset into ar_program_t::dataPool
    u16 dataWords;  ///< Number of extra data words
} ar_code_t;

typedef struct {
    ar_code_t codes[TCPCTR_MAX_CODES];
    u32       count;
    u32       dataPool[TCPCTR_MAX_WORDS];
    u32       dataUsed;
} ar_program_t;

typedef union {
    u32   value;
    float vfp;
} ar_reg_t;

/// Persistent / semi-persistent AR interpreter state.
typedef struct {
    u32     offset[2];
    ar_reg_t data[2];
    bool    dataIsVfp[2];
    u32     storage[2];   ///< Kept across executions when the same state is reused
    u32     activeOffset;
    u32     activeData;
    u32     activeStorage;
    bool    toggleFloat;  ///< F0000001 flag for F1/F2/F3
} ar_state_t;

void arStateInit(ar_state_t *st);

/**
 * @brief Parses raw 32-bit AR code words into an executable program.
 * @return PROTO_OK on success, PROTO_ERR_PARSE / PROTO_ERR_LIMIT on failure.
 *         On failure, a human readable message is written to err/errSize.
 */
int arParse(const u32 *words, u32 wordCount, ar_program_t *prog,
            char *err, size_t errSize);

/**
 * @brief Executes a parsed AR program against an attached process.
 * @return PROTO_OK on success, or a PROTO_ERR_* code with a message in err.
 */
int arExecute(Handle debug, const ar_program_t *prog, ar_state_t *st,
              char *err, size_t errSize);
