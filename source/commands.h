#pragma once

#include <3ds.h>
#include "ar.h"
#include "protocol.h"

typedef struct server_ctx_s server_ctx_t;

typedef int (*cmd_handler_t)(server_ctx_t *ctx, const char *args, resp_t *resp);

typedef struct {
    const char    *name;    ///< Upper-case command name
    const char    *args;    ///< Argument syntax, for HELP
    const char    *desc;    ///< Short description, for HELP
    cmd_handler_t  handler;
} command_t;

struct server_ctx_s {
    Handle        debug;        ///< Debug handle of attached process, 0 if none
    u32           pid;
    u64           titleId;
    char          processName[9];
    ar_state_t    ar;           ///< AR registers; storage[] persists between AR calls
    ar_program_t *arProg;       ///< Scratch program buffer owned by main()
};

void     serverCtxInit(server_ctx_t *ctx, ar_program_t *arProg);
void     serverCtxDetach(server_ctx_t *ctx);
int      cmdDispatch(server_ctx_t *ctx, const char *line, resp_t *resp);
size_t   cmdCount(void);
const command_t *cmdAt(size_t index);
