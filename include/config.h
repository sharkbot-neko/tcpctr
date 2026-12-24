#pragma once

#define TCPCTR_VERSION      "0.1.0"

#ifndef TCPCTR_PORT
#define TCPCTR_PORT         50000
#endif

#define TCPCTR_MAX_LINE     1024
#define TCPCTR_MAX_CODES    512
#define TCPCTR_MAX_WORDS    4096
#define TCPCTR_IDLE_TIMEOUT_MS  30000

#ifndef TCPCTR_LOG_PATH
#define TCPCTR_LOG_PATH     "sdmc:/tcpctr.log"
#endif
