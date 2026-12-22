/*
 * nullread.c: the game's accesses through null pointers.
 *
 * The PS1 had memory at address 0 (the kernel's), so reading a field of an
 * object that was not there did nothing worse than give a meaningless
 * value, and the game does it in places. On PC that is an access violation.
 * Those found are guarded in the game's code; this catches the others: each
 * place is logged once, and the instruction is run again on a block of its own
 * instead: zeros, but for the first words, which are the PS1's (an object
 * with no position was very far from everything). Anything else still ends in the crash report (platform.c).
 */
#define WIN32_LEAN_AND_MEAN
#include <stdint.h>
#include <string.h>
#include <windows.h>

#include "psx_internal.h"

#define NULL_SIZE 0x10000
#define MAX_SITES 256

static uint8_t zeros[NULL_SIZE + 0x100];
static const uint32_t first_words[4] = {3, 0x275A0C80, 0x03400008, 0};
static uintptr_t image_lo, image_hi;
static DWORD stepping;     /* the thread running such an instruction again */
static int step_reg;       /* the register that was changed for it... */
static DWORD step_value;   /* ...what it was */
static int step_restore;   /* ...and whether the instruction leaves it alone */
static DWORD sites[MAX_SITES];
static int site_count;

static DWORD *reg(CONTEXT *c, int n)
{
    switch (n)
    {
        case 0: return &c->Eax;
        case 1: return &c->Ecx;
        case 2: return &c->Edx;
        case 3: return &c->Ebx;
        case 4: return &c->Esp;
        case 5: return &c->Ebp;
        case 6: return &c->Esi;
        default: return &c->Edi;
    }
}

/* The register the instruction at `i` takes its address from, or -1. *dest:
 * the register it may change, or -1. */
static int base_register(const uint8_t *i, CONTEXT *c, int *dest)
{
    int op, modrm, mod, rm, base, two = 0;

    while (*i == 0x66 || *i == 0xF2 || *i == 0xF3 || *i == 0xF0)
    {
        i++;
    }
    op = *i++;
    if (op == 0x0F)
    {
        two = 1;
        op = *i++;
        if (op == 0x38 || op == 0x3A)
        {
            i++;
        }
    }
    modrm = *i++;
    mod = modrm >> 6;
    rm = modrm & 7;
    /* a load into the register itself: mov, movzx, movsx, cmov, add... */
    *dest = (!two && (op == 0x8B || op == 0x8A || op == 0x03 || op == 0x2B || op == 0x23 || op == 0x0B ||
                      op == 0x33 || op == 0x69 || op == 0x6B)) ||
                    (two && (op == 0xB6 || op == 0xB7 || op == 0xBE || op == 0xBF || op == 0xAF || (op & 0xF0) == 0x40))
                ? (modrm >> 3) & 7
                : -1;
    if (mod == 3 || (mod == 0 && rm == 5))
    {
        return -1;
    }
    if (rm != 4)
    {
        return rm;
    }
    base = *i & 7;
    if (base == 5 && mod == 0)
    {
        return -1;
    }
    /* [index + base]: the null pointer is the small one of the two */
    if (((*i >> 3) & 7) != 4 && (*i >> 6) == 0 && *reg(c, base) >= NULL_SIZE)
    {
        base = (*i >> 3) & 7;
    }
    return base;
}

static LONG CALLBACK handler(EXCEPTION_POINTERS *e)
{
    EXCEPTION_RECORD *r = e->ExceptionRecord;
    CONTEXT *c = e->ContextRecord;
    int base, dest, k;

    if (r->ExceptionCode == EXCEPTION_SINGLE_STEP && stepping == GetCurrentThreadId())
    {
        stepping = 0;
        if (step_restore)
        {
            *reg(c, step_reg) = step_value;
        }
        c->EFlags &= ~0x100u;
        return EXCEPTION_CONTINUE_EXECUTION;
    }
    if (r->ExceptionCode != EXCEPTION_ACCESS_VIOLATION || r->NumberParameters < 2 ||
        r->ExceptionInformation[0] > 1 || r->ExceptionInformation[1] >= NULL_SIZE || c->Eip < image_lo ||
        c->Eip >= image_hi || stepping != 0)
    {
        return EXCEPTION_CONTINUE_SEARCH;
    }
    base = base_register((const uint8_t *)c->Eip, c, &dest);
    if (base < 0 || base == 4 || *reg(c, base) >= NULL_SIZE)
    {
        return EXCEPTION_CONTINUE_SEARCH;
    }
    for (k = 0; k < site_count && sites[k] != c->Eip; k++)
    {
    }
    if (k == site_count && site_count < MAX_SITES)
    {
        sites[site_count++] = c->Eip;
        psx_log("null pointer: %s 0x%04x at game+0x%x\n", r->ExceptionInformation[0] ? "write to" : "read of",
                (unsigned)r->ExceptionInformation[1], (unsigned)(c->Eip - image_lo));
    }
    if (r->ExceptionInformation[0])
    {
        memset(zeros, 0, sizeof(zeros)); /* what the last write left */
        memcpy(zeros, first_words, sizeof(first_words));
    }
    step_reg = base;
    step_value = *reg(c, base);
    step_restore = dest != base;
    *reg(c, base) += (DWORD)zeros;
    c->EFlags |= 0x100; /* back here after the one instruction */
    stepping = GetCurrentThreadId();
    return EXCEPTION_CONTINUE_EXECUTION;
}

void psx_null_reads_init(uintptr_t lo, uintptr_t hi)
{
    memcpy(zeros, first_words, sizeof(first_words));
    image_lo = lo;
    image_hi = hi;
    AddVectoredExceptionHandler(1, handler);
}
