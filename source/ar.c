#include "ar.h"

#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

/* Internal return value: D0 00000001 / D2 00000001 requested early exit. */
#define AR_ABORT 100

/* Upper bound on bytes scanned for one FE search (keeps the sysmodule responsive). */
#define AR_MAX_SEARCH_RANGE (1u << 20)
#define AR_MAX_PATTERN_BYTES 256u
#define AR_MAX_LOOP_DEPTH 4

typedef enum {
    CMP_GT,
    CMP_LT,
    CMP_EQ,
    CMP_NE,
} cmp_op_t;

typedef enum {
    COND_IMM_AGAINST_VAL = 0,
    COND_DATA_AGAINST_VAL = 1,
    COND_IMM_AGAINST_DATA = 2,
    COND_IMM_AGAINST_STORAGE = 3,
    COND_DATA_AGAINST_STORAGE = 4,
} cond_mode_t;

void arStateInit(ar_state_t *st)
{
    memset(st, 0, sizeof(*st));
}

static bool arValidType(u8 type, u32 left)
{
    if (type <= 0xB0)
        return (type & 0x0F) == 0;

    switch (type)
    {
        case 0xC0: case 0xC1: case 0xC2:
        case 0xD0: case 0xD1: case 0xD2: case 0xD3: case 0xD4:
        case 0xD5: case 0xD6: case 0xD7: case 0xD8: case 0xD9:
        case 0xDA: case 0xDB: case 0xDC: case 0xDD: case 0xDE:
        case 0xDF: case 0xE0:
        case 0xF1: case 0xF2: case 0xF3: case 0xF4: case 0xF5:
        case 0xF6: case 0xF7: case 0xF8: case 0xF9: case 0xFA:
        case 0xFB: case 0xFC: case 0xFE: case 0xFF:
            return true;
        case 0xF0:
            return left == 0x000001u || left == 0x00F00000u;
        default:
            return false;
    }
}

int arParse(const u32 *words, u32 wordCount, ar_program_t *prog,
            char *err, size_t errSize)
{
    if (words == NULL || prog == NULL)
        return PROTO_ERR_ARGS;

    memset(prog, 0, sizeof(*prog));

    if (wordCount == 0 || (wordCount & 1))
    {
        snprintf(err, errSize, "AR code words must be non-empty 32-bit word pairs");
        return PROTO_ERR_PARSE;
    }

    u32 i = 0;
    while (i < wordCount)
    {
        if (wordCount - i < 2)
        {
            snprintf(err, errSize, "truncated AR code at word %lu", i);
            return PROTO_ERR_PARSE;
        }

        u32 leftRaw = words[i];
        u32 right   = words[i + 1];
        u8  typeRaw = (u8)(leftRaw >> 24);
        u8  hi      = typeRaw & 0xF0;
        u8  type;
        u32 left;

        if (hi == 0xC0 || hi == 0xD0 || hi == 0xF0)
        {
            type = typeRaw;
            left = leftRaw & 0x00FFFFFFu;
        }
        else
        {
            type = hi;
            left = leftRaw & 0x0FFFFFFFu;
        }

        if (!arValidType(type, left))
        {
            snprintf(err, errSize, "unknown AR code type %02X at word %lu", typeRaw, i);
            return PROTO_ERR_PARSE;
        }

        if (type == 0xFD)
        {
            snprintf(err, errSize,
                     "FD hook codes are not supported by this sysmodule (word %lu)", i);
            return PROTO_ERR_UNSUPPORTED;
        }

        /* Count extra data words for codes carrying a payload. */
        u32 dataBytes = 0;
        if (type == 0xE0)
            dataBytes = right;
        else if (type == 0xFE)
            dataBytes = left;
        else if (type == 0xF0 && left == 0x00F00000u)
            dataBytes = right;

        u32 dataWords = 0;
        if (dataBytes > 0)
        {
            if (dataBytes > AR_MAX_PATTERN_BYTES * 4 &&
                (type == 0xFE || type == 0xF0))
            {
                snprintf(err, errSize, "AR payload too large (%lu bytes)", dataBytes);
                return PROTO_ERR_LIMIT;
            }

            u32 minWords = (dataBytes + 3u) / 4u;
            /* CTRPF stores payloads in pairs of words; consume an extra padding
               word when it is present to stay aligned with the next code. */
            dataWords = ((minWords + 1u) / 2u) * 2u;
            u32 available = wordCount - (i + 2);
            if (dataWords > available)
                dataWords = minWords;
            if (dataWords > available)
            {
                snprintf(err, errSize,
                         "AR code %02X expects %lu data words, only %lu remain",
                         typeRaw, minWords, available);
                return PROTO_ERR_PARSE;
            }
            if (prog->dataUsed + dataWords > TCPCTR_MAX_WORDS)
            {
                snprintf(err, errSize, "AR data pool limit (%u words) exceeded",
                         TCPCTR_MAX_WORDS);
                return PROTO_ERR_LIMIT;
            }
        }

        if (prog->count >= TCPCTR_MAX_CODES)
        {
            snprintf(err, errSize, "AR code limit (%u) exceeded", TCPCTR_MAX_CODES);
            return PROTO_ERR_LIMIT;
        }

        ar_code_t *c = &prog->codes[prog->count++];
        c->type       = type;
        c->left       = left;
        c->right      = right;
        c->dataOffset = prog->dataUsed;
        c->dataWords  = (u16)dataWords;

        for (u32 k = 0; k < dataWords; k++)
            prog->dataPool[prog->dataUsed + k] = words[i + 2 + k];
        prog->dataUsed += dataWords;

        i += 2 + dataWords;
    }

    return PROTO_OK;
}

/* -------------------------------------------------------------------------- */
/* Helpers                                                                     */
/* -------------------------------------------------------------------------- */

#define MEM_CHECK(call, addr, desc) do {                                        \
    Result _r = (call);                                                         \
    if (R_FAILED(_r)) {                                                         \
        snprintf(err, errSize, "%s at 0x%08lX failed (0x%08X)",                \
                 (desc), (u32)(addr), (unsigned)_r);                            \
        return PROTO_ERR_MEM;                                                   \
    }                                                                           \
} while (0)

#define UNSUPPORTED(desc) do {                                                  \
    snprintf(err, errSize, "%s is not supported by this sysmodule", (desc));    \
    return PROTO_ERR_UNSUPPORTED;                                               \
} while (0)

static bool fpValid(float f)
{
    return !isnan(f) && !isinf(f);
}

static bool fpEqual(float a, float b)
{
    if (!fpValid(a) || !fpValid(b))
        return false;
    float diff    = fabsf(a - b);
    float largest = fabsf(a) > fabsf(b) ? fabsf(a) : fabsf(b);
    return diff <= FLT_EPSILON * largest;
}

static bool cmpInt(cmp_op_t op, u32 a, u32 b)
{
    switch (op)
    {
        case CMP_GT: return a > b;
        case CMP_LT: return a < b;
        case CMP_EQ: return a == b;
        case CMP_NE: return a != b;
    }
    return false;
}

static bool cmpFloat(cmp_op_t op, float a, float b)
{
    switch (op)
    {
        case CMP_GT: return isgreater(a, b);
        case CMP_LT: return isless(a, b);
        case CMP_EQ: return fpEqual(a, b);
        case CMP_NE: return !fpEqual(a, b);
    }
    return false;
}

static bool evalCond32(cmp_op_t op, cond_mode_t mode, u32 imm, u32 memVal,
                       const ar_reg_t *data, bool dataVfp, u32 storageVal)
{
    float f;
    switch (mode)
    {
        case COND_IMM_AGAINST_DATA:
            if (dataVfp)
            {
                memcpy(&f, &imm, sizeof(f));
                return cmpFloat(op, f, data->vfp);
            }
            return cmpInt(op, imm, data->value);

        case COND_IMM_AGAINST_STORAGE:
            return cmpInt(op, imm, storageVal);

        case COND_DATA_AGAINST_VAL:
            if (dataVfp)
            {
                memcpy(&f, &memVal, sizeof(f));
                return cmpFloat(op, data->vfp, f);
            }
            return cmpInt(op, data->value, memVal);

        case COND_DATA_AGAINST_STORAGE:
            if (dataVfp)
            {
                memcpy(&f, &storageVal, sizeof(f));
                return cmpFloat(op, data->vfp, f);
            }
            return cmpInt(op, data->value, storageVal);

        default: /* COND_IMM_AGAINST_VAL */
            return cmpInt(op, imm, memVal);
    }
}

static bool evalCond16(cmp_op_t op, cond_mode_t mode, u32 imm16, u32 mem16,
                       u16 mask, u32 dataVal, u32 storageVal)
{
    switch (mode)
    {
        case COND_IMM_AGAINST_DATA:
            return cmpInt(op, imm16, (dataVal & 0xFFFFu) & mask);
        case COND_IMM_AGAINST_STORAGE:
            return cmpInt(op, imm16, (storageVal & 0xFFFFu) & mask);
        case COND_DATA_AGAINST_VAL:
            return cmpInt(op, dataVal & 0xFFFFu, mem16);
        case COND_DATA_AGAINST_STORAGE:
            return cmpInt(op, dataVal & 0xFFFFu, storageVal & 0xFFFFu);
        default:
            return cmpInt(op, imm16, mem16);
    }
}

static int arSearch(Handle debug, u32 start, u32 range, const ar_program_t *prog,
                    const ar_code_t *c, u32 *foundAddr,
                    char *err, size_t errSize)
{
    *foundAddr = 0;

    u32 patBytes = c->left;
    if (patBytes == 0 || patBytes > AR_MAX_PATTERN_BYTES ||
        patBytes > c->dataWords * 4u)
    {
        snprintf(err, errSize, "FE pattern size %lu is invalid", patBytes);
        return PROTO_ERR_PARSE;
    }

    static u8 pattern[AR_MAX_PATTERN_BYTES];
    for (u32 b = 0; b < patBytes; b++)
        pattern[b] = ((const u8 *)&prog->dataPool[c->dataOffset + b / 4])[b & 3];

    MemInfo memInfo;
    PageInfo pageInfo;
    Result r = svcQueryDebugProcessMemory(&memInfo, &pageInfo, debug, start);
    if (R_FAILED(r))
    {
        snprintf(err, errSize, "svcQueryDebugProcessMemory at 0x%08lX failed (0x%08X)",
                 start, (unsigned)r);
        return PROTO_ERR_SVC;
    }

    if (start >= memInfo.base_addr && start < memInfo.base_addr + memInfo.size)
    {
        u32 avail = memInfo.base_addr + memInfo.size - start;
        if (avail < range)
            range = avail;
    }
    if (range > AR_MAX_SEARCH_RANGE)
        range = AR_MAX_SEARCH_RANGE;
    if (range < patBytes)
        return PROTO_OK; /* not found */

    u8 chunk[1024];
    u32 pos = 0;
    while (pos + patBytes <= range)
    {
        u32 want = range - pos;
        if (want > sizeof(chunk))
            want = sizeof(chunk);

        MEM_CHECK(pmRead(debug, start + pos, chunk, want), start + pos, "search read");

        u32 limit = want - patBytes;
        for (u32 j = 0; j <= limit; j++)
        {
            if (memcmp(chunk + j, pattern, patBytes) == 0)
            {
                *foundAddr = start + pos + j;
                return PROTO_OK;
            }
        }
        pos += want - (patBytes - 1u);
    }

    return PROTO_OK;
}

/* -------------------------------------------------------------------------- */
/* Interpreter                                                                 */
/* -------------------------------------------------------------------------- */

static int arExecList(Handle debug, const ar_program_t *prog,
                      const u16 *indices, u32 idxCount,
                      ar_state_t *st, int depth,
                      char *err, size_t errSize)
{
    if (depth > AR_MAX_LOOP_DEPTH)
    {
        snprintf(err, errSize, "AR loop nesting exceeds %d", AR_MAX_LOOP_DEPTH);
        return PROTO_ERR_LIMIT;
    }

    cond_mode_t condMode       = COND_IMM_AGAINST_VAL;
    int         conditionCount = 0;
    bool        waitForExitCode = false;
    bool        waitForEndLoop  = false;
    int         loopCount       = 0;
    u32         loopIteration   = 0;
    u16         loopIdx[TCPCTR_MAX_CODES];
    u32         loopIdxCount    = 0;

    u32 total = indices ? idxCount : prog->count;

    for (u32 n = 0; n < total; n++)
    {
        u32 i = indices ? indices[n] : n;
        if (i >= prog->count)
            break;

        const ar_code_t *c = &prog->codes[i];
        ar_reg_t *curData  = &st->data[st->activeData];
        bool      curVfp   = st->dataIsVfp[st->activeData];
        u32       off      = st->offset[st->activeOffset];

        /* D2 00000000: full block terminator / loop launcher. */
        if (c->type == 0xD2 && c->right == 0)
        {
            conditionCount   = 0;
            waitForExitCode  = false;

            if (waitForEndLoop)
            {
                waitForEndLoop = false;
                loopCount      = 0;
                for (u32 it = 0; it < loopIteration; it++)
                {
                    int r = arExecList(debug, prog, loopIdx, loopIdxCount,
                                       st, depth + 1, err, errSize);
                    if (r != PROTO_OK)
                        return r;
                }
                loopIdxCount = 0;
            }

            st->offset[st->activeOffset] = 0;
            curData->value = 0;
            st->dataIsVfp[st->activeData] = false;
            continue;
        }

        /* Skipping a failed conditional block. */
        if (waitForExitCode)
        {
            if (c->type == 0xD0 && c->right == 0)
            {
                --conditionCount;
                if (conditionCount == 0)
                    waitForExitCode = false;
            }
            if (c->type >= 0x30 && c->type <= 0xA0)
                ++conditionCount;
            continue;
        }

        /* Collecting a loop body until D1000000 00000000. */
        if (waitForEndLoop)
        {
            if (c->type == 0xD1)
            {
                --loopCount;
                if (loopCount == 0)
                {
                    waitForEndLoop = false;
                    for (u32 it = 0; it < loopIteration; it++)
                    {
                        int r = arExecList(debug, prog, loopIdx, loopIdxCount,
                                           st, depth + 1, err, errSize);
                        if (r != PROTO_OK)
                            return r;
                    }
                    loopIdxCount = 0;
                    continue;
                }
            }

            if (c->type >= 0xC0 && c->type <= 0xC2)
                ++loopCount;

            if (loopIdxCount >= TCPCTR_MAX_CODES)
            {
                snprintf(err, errSize, "AR loop body too large");
                return PROTO_ERR_LIMIT;
            }
            loopIdx[loopIdxCount++] = (u16)i;
            continue;
        }

        switch (c->type)
        {
            case 0x00: /* 32-bit write */
                MEM_CHECK(pmWriteU32(debug, c->left + off, c->right),
                          c->left + off, "write32");
                break;

            case 0x10: /* 16-bit write */
                MEM_CHECK(pmWriteU16(debug, c->left + off, (u16)c->right),
                          c->left + off, "write16");
                break;

            case 0x20: /* 8-bit write */
                MEM_CHECK(pmWriteU8(debug, c->left + off, (u8)c->right),
                          c->left + off, "write8");
                break;

            case 0x30: case 0x40: case 0x50: case 0x60:
            {
                cmp_op_t op = (c->type == 0x30) ? CMP_GT :
                              (c->type == 0x40) ? CMP_LT :
                              (c->type == 0x50) ? CMP_EQ : CMP_NE;
                u32 memVal = 0;
                bool needMem = (condMode == COND_IMM_AGAINST_VAL ||
                                condMode == COND_DATA_AGAINST_VAL);
                if (needMem)
                    MEM_CHECK(pmReadU32(debug, c->left + off, &memVal),
                              c->left + off, "cond32 read");

                if (!evalCond32(op, condMode, c->right, memVal, curData, curVfp,
                                st->storage[st->activeStorage]))
                {
                    conditionCount++;
                    waitForExitCode = true;
                }
                break;
            }

            case 0x70: case 0x80: case 0x90: case 0xA0:
            {
                cmp_op_t op = (c->type == 0x70) ? CMP_GT :
                              (c->type == 0x80) ? CMP_LT :
                              (c->type == 0x90) ? CMP_EQ : CMP_NE;
                u16 mask  = (u16)(~(c->right >> 16) & 0xFFFFu);
                u32 mem16 = 0;
                bool needMem = (condMode == COND_IMM_AGAINST_VAL ||
                                condMode == COND_DATA_AGAINST_VAL);
                if (needMem)
                {
                    u16 raw;
                    MEM_CHECK(pmReadU16(debug, c->left + off, &raw),
                              c->left + off, "cond16 read");
                    mem16 = raw & mask;
                }

                if (!evalCond16(op, condMode, c->right & 0xFFFFu, mem16, mask,
                                curData->value, st->storage[st->activeStorage]))
                {
                    conditionCount++;
                    waitForExitCode = true;
                }
                break;
            }

            case 0xB0: /* offset = [addr + offset] */
            {
                u32 v;
                MEM_CHECK(pmReadU32(debug, c->left + off, &v),
                          c->left + off, "B0 read");
                st->offset[st->activeOffset] = v;
                break;
            }

            case 0xC0: case 0xC1: case 0xC2: /* loop start */
                loopIteration = (c->type == 0xC0) ? c->right :
                                (c->type == 0xC1) ? st->data[0].value :
                                                    st->data[1].value;
                loopCount = 1;
                waitForEndLoop = true;
                loopIdxCount = 0;
                break;

            case 0xD0: /* terminator / exit loop */
                if (c->right == 1)
                    return AR_ABORT;
                break;

            case 0xD2: /* right != 0: end code execution */
                return AR_ABORT;

            case 0xD3: /* set offset register */
                st->offset[c->left & 1u] = c->right;
                break;

            case 0xD4: /* add to data register */
            {
                u32 mode = c->left & 3u;
                u32 destIdx = (mode == 0) ? st->activeData : ((mode - 1u) & 1u);
                ar_reg_t *dest = &st->data[destIdx];
                bool destVfp = st->dataIsVfp[destIdx];

                u32 addInt = c->right;
                float addFlt = 0.0f;
                if (destVfp)
                    memcpy(&addFlt, &addInt, sizeof(addFlt));

                if (mode != 0)
                {
                    u32 srcIdx = 1u - destIdx;
                    if (st->dataIsVfp[srcIdx])
                    {
                        if (destVfp)
                            addFlt += st->data[srcIdx].vfp;
                        else
                            addInt += (u32)st->data[srcIdx].vfp;
                    }
                    else
                    {
                        if (destVfp)
                            addFlt += (float)st->data[srcIdx].value;
                        else
                            addInt += st->data[srcIdx].value;
                    }
                }

                if (destVfp)
                    dest->vfp += addFlt;
                else
                    dest->value += addInt;
                break;
            }

            case 0xD5: /* set data register */
            {
                u32 idx = (c->left == 0) ? st->activeData : ((c->left - 1u) & 1u);
                st->data[idx].value = c->right;
                break;
            }

            case 0xD6: /* write 32-bit data + increment offset */
            {
                u32 idx = (c->left == 0) ? st->activeData : ((c->left - 1u) & 1u);
                MEM_CHECK(pmWriteU32(debug, c->right + off, st->data[idx].value),
                          c->right + off, "D6 write32");
                st->offset[st->activeOffset] = off + 4;
                break;
            }

            case 0xD7: /* write 16-bit data + increment offset */
            {
                u32 idx = (c->left == 0) ? st->activeData : ((c->left - 1u) & 1u);
                MEM_CHECK(pmWriteU16(debug, c->right + off, (u16)st->data[idx].value),
                          c->right + off, "D7 write16");
                st->offset[st->activeOffset] = off + 2;
                break;
            }

            case 0xD8: /* write 8-bit data + increment offset */
            {
                u32 idx = (c->left == 0) ? st->activeData : ((c->left - 1u) & 1u);
                MEM_CHECK(pmWriteU8(debug, c->right + off, (u8)st->data[idx].value),
                          c->right + off, "D8 write8");
                st->offset[st->activeOffset] = off + 1;
                break;
            }

            case 0xD9: /* read 32-bit into data */
            {
                u32 idx = (c->left == 0) ? st->activeData : ((c->left - 1u) & 1u);
                MEM_CHECK(pmReadU32(debug, c->right + off, &st->data[idx].value),
                          c->right + off, "D9 read32");
                break;
            }

            case 0xDA: /* read 16-bit into data */
            {
                u32 idx = (c->left == 0) ? st->activeData : ((c->left - 1u) & 1u);
                u16 v;
                MEM_CHECK(pmReadU16(debug, c->right + off, &v),
                          c->right + off, "DA read16");
                st->data[idx].value = v;
                break;
            }

            case 0xDB: /* read 8-bit into data */
            {
                u32 idx = (c->left == 0) ? st->activeData : ((c->left - 1u) & 1u);
                u8 v;
                MEM_CHECK(pmReadU8(debug, c->right + off, &v),
                          c->right + off, "DB read8");
                st->data[idx].value = v;
                break;
            }

            case 0xDC: /* add to active offset register */
                st->offset[st->activeOffset] += c->right;
                break;

            case 0xDD:
                UNSUPPORTED("DD keypad condition codes (no HID access in sysmodule)");
                break;

            case 0xDE:
                UNSUPPORTED("DE touch condition codes (no HID access in sysmodule)");
                break;

            case 0xDF: /* register operations / conditional mode / float mode */
            {
                u16 operation = (u16)(c->right >> 16);
                u16 param     = (u16)(c->right & 0xFFFFu);
                u32 p         = param & 1u;

                if (c->left == 0x00FFFFFEu)
                {
                    st->dataIsVfp[st->activeData] = (param & 1u) != 0;
                    if (param & 0x10u)
                    {
                        if (st->dataIsVfp[st->activeData])
                        {
                            float f = (float)curData->value;
                            memcpy(&curData->vfp, &f, sizeof(f));
                        }
                        else
                        {
                            curData->value = (u32)curData->vfp;
                        }
                    }
                    break;
                }
                if (c->left == 0x00FFFFFFu)
                {
                    u32 mode = param & 7u;
                    condMode = (mode <= COND_DATA_AGAINST_STORAGE)
                                   ? (cond_mode_t)mode : COND_IMM_AGAINST_VAL;
                    break;
                }

                switch (operation)
                {
                    case 0: /* active register selection */
                        if (c->left == 0)      st->activeOffset  = p;
                        else if (c->left == 1) st->activeData    = p;
                        else if (c->left == 2) st->activeStorage = p;
                        break;
                    case 1: /* copy between registers of the same class */
                        if (c->left == 0)      st->offset[!p] = st->offset[p];
                        else if (c->left == 1) st->data[!p] = st->data[p];
                        else if (c->left == 2) st->data[p].value = st->storage[p];
                        break;
                    case 2: /* copy between offset/data/storage */
                        if (c->left == 0)      st->data[p].value = st->offset[p];
                        else if (c->left == 1) st->offset[p] = st->data[p].value;
                        else if (c->left == 2) st->storage[p] = st->data[p].value;
                        break;
                    default:
                        break;
                }
                break;
            }

            case 0xE0: /* patch bytes */
            {
                u32 bytes = c->right;
                u32 avail = c->dataWords * 4u;
                if (bytes > avail)
                {
                    snprintf(err, errSize, "E code requests %lu bytes, %lu available",
                             bytes, avail);
                    return PROTO_ERR_PARSE;
                }
                u32 dest = c->left + off;
                for (u32 b = 0; b < bytes; b += 4)
                {
                    u32 word = prog->dataPool[c->dataOffset + b / 4];
                    u32 chunk = bytes - b < 4 ? bytes - b : 4;
                    MEM_CHECK(pmWrite(debug, dest + b, &word, chunk),
                              dest + b, "E patch write");
                }
                break;
            }

            case 0xF0:
                if (c->left == 0x000001u)
                {
                    st->toggleFloat = (c->right & 1u) != 0;
                    break;
                }
                UNSUPPORTED("F0F00000 custom ARM assembly codes");
                break;

            case 0xF1: case 0xF2: case 0xF3: /* memory arithmetic */
            {
                u32 addr = c->left + off;
                u32 value;
                MEM_CHECK(pmReadU32(debug, addr, &value), addr, "F read32");

                if (st->toggleFloat)
                {
                    float fval, fimm;
                    memcpy(&fval, &value, sizeof(fval));
                    memcpy(&fimm, &c->right, sizeof(fimm));
                    if (c->type == 0xF1)      fval += fimm;
                    else if (c->type == 0xF2) fval *= fimm;
                    else if (fimm != 0.0f)    fval /= fimm;
                    memcpy(&value, &fval, sizeof(value));
                }
                else
                {
                    if (c->type == 0xF1)           value += c->right;
                    else if (c->type == 0xF2)      value *= c->right;
                    else if (c->right != 0)        value /= c->right;
                }

                MEM_CHECK(pmWriteU32(debug, addr, value), addr, "F write32");
                break;
            }

            case 0xF4: case 0xF5: case 0xF6: case 0xF7:
            case 0xF8: case 0xF9: case 0xFA: case 0xFB:
            {
                if ((c->type == 0xF4 || c->type == 0xF5) && curVfp)
                {
                    float fimm;
                    memcpy(&fimm, &c->right, sizeof(fimm));
                    if (c->type == 0xF4)      curData->vfp *= fimm;
                    else if (fimm != 0.0f)    curData->vfp /= fimm;
                }
                else
                {
                    u32 v = curData->value;
                    switch (c->type)
                    {
                        case 0xF4: v *= c->right; break;
                        case 0xF5: if (c->right) v /= c->right; break;
                        case 0xF6: v &= c->right; break;
                        case 0xF7: v |= c->right; break;
                        case 0xF8: v ^= c->right; break;
                        case 0xF9: v = ~v; break;
                        case 0xFA: v <<= (c->right & 31); break;
                        case 0xFB: v >>= (c->right & 31); break;
                        default: break;
                    }
                    curData->value = v;
                }
                break;
            }

            case 0xFC: /* copy memory from offset#2 to offset#1 */
            {
                u32 bytes = c->right;
                if (st->offset[0] && st->offset[1])
                {
                    u8 buf[256];
                    while (bytes > 0)
                    {
                        u32 chunk = bytes > sizeof(buf) ? sizeof(buf) : bytes;
                        MEM_CHECK(pmRead(debug, st->offset[1], buf, chunk),
                                  st->offset[1], "FC read");
                        MEM_CHECK(pmWrite(debug, st->offset[0], buf, chunk),
                                  st->offset[0], "FC write");
                        st->offset[0] += chunk;
                        st->offset[1] += chunk;
                        bytes -= chunk;
                    }
                }
                break;
            }

            case 0xFE: /* pattern search */
            {
                u32 found = 0;
                int r = arSearch(debug, off, c->right, prog, c, &found,
                                 err, errSize);
                if (r != PROTO_OK)
                    return r;
                if (found == 0)
                {
                    conditionCount++;
                    waitForExitCode = true;
                }
                else
                {
                    st->offset[st->activeOffset] = found;
                }
                break;
            }

            case 0xFF: /* random number in [left, right] */
            {
                u32 lo = c->left;
                u32 hi = c->right;
                if (lo <= hi)
                {
                    u32 r = lo + (u32)(rand() % ((u64)hi - lo + 1));
                    if (curVfp)
                        curData->vfp = (float)r;
                    else
                        curData->value = r;
                }
                break;
            }

            default:
                break;
        }
    }

    return PROTO_OK;
}

int arExecute(Handle debug, const ar_program_t *prog, ar_state_t *st,
              char *err, size_t errSize)
{
    if (debug == 0 || debug == PM_INVALID_HANDLE)
    {
        snprintf(err, errSize, "no process attached");
        return PROTO_ERR_NO_TARGET;
    }
    if (prog == NULL || st == NULL)
        return PROTO_ERR_ARGS;

    /* Reset non-persistent registers; storage[] intentionally persists. */
    st->offset[0] = 0;
    st->offset[1] = 0;
    st->data[0].value = 0;
    st->data[1].value = 0;
    st->dataIsVfp[0] = false;
    st->dataIsVfp[1] = false;
    st->activeOffset  = 0;
    st->activeData    = 0;
    st->activeStorage = 0;
    st->toggleFloat   = false;

    srand((unsigned)svcGetSystemTick());

    int r = arExecList(debug, prog, NULL, 0, st, 0, err, errSize);
    return (r == AR_ABORT) ? PROTO_OK : r;
}
