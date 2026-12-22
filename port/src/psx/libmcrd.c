/*
 * libmcrd.c: the asynchronous memory card library, on the BIOS file calls
 * of card.c. Work is done at once and its result handed out by MemCardSync,
 * after about the time a card took, since the game's screens are paced by
 * it (a card is looked at every few frames).
 */
#include <stdio.h>
#include <string.h>

#include <sys/file.h>
#include "libapi.h"
#include "libmcrd.h"
#include "psx_internal.h"

int card_present(int port);
int card_formatted(int port);

static int pending;         /* the McFunc... started, or 0 */
static long pending_result;
static double done_time;
static int known[2];        /* the card has been accepted since it was put in */

static int port_of(long chan)
{
    return (int)(chan >> 4) & 1;
}

static void device_path(char *path, size_t size, long chan, const char *file)
{
    snprintf(path, size, "bu%d0:%s", port_of(chan), file);
}

static long start(int func, long result, double secs)
{
    if (pending)
    {
        return 0;
    }
    pending = func;
    pending_result = result;
    done_time = psx_time() + secs;
    return 1;
}

/* McErrNone, or what is wrong with the card */
static long card_state(int port)
{
    if (!card_present(port))
    {
        known[port] = 0;
        return McErrCardNotExist;
    }
    if (!known[port])
    {
        return McErrNewCard;
    }
    return card_formatted(port) ? McErrNone : McErrNotFormat;
}

void MemCardInit(long val)
{
    InitCARD(val);
    pending = 0;
    known[0] = known[1] = 0;
}

void MemCardEnd(void)
{
    pending = 0;
}

void MemCardStart(void)
{
    StartCARD();
    pending = 0;
}

void MemCardStop(void)
{
    pending = 0;
}

long MemCardExist(long chan)
{
    long r = card_state(port_of(chan));

    return start(McFuncExist, r == McErrNotFormat ? McErrNone : r, 0.02);
}

long MemCardAccept(long chan)
{
    int port = port_of(chan);
    long r = McErrCardNotExist;

    if (card_present(port))
    {
        r = !card_formatted(port) ? McErrNotFormat : known[port] ? McErrNone : McErrNewCard;
        known[port] = 1;
    }
    return start(McFuncAccept, r, 0.05);
}

static long transfer(int func, long chan, char *file, unsigned long *adrs, long ofs, long bytes)
{
    char path[64];
    long fd, r = card_state(port_of(chan));

    if (pending)
    {
        return 0;
    }
    if (r == McErrNone)
    {
        int writing = func == McFuncWriteFile;

        device_path(path, sizeof(path), chan, file);
        fd = open(path, writing ? FWRITE : FREAD);
        if (fd < 0)
        {
            r = McErrFileNotExist;
        }
        else
        {
            long n;

            lseek(fd, ofs, 0);
            n = writing ? write(fd, adrs, bytes) : read(fd, adrs, bytes);
            close(fd);
            if (n != bytes)
            {
                r = McErrCardInvalid;
            }
        }
    }
    return start(func, r, bytes / 128 * 0.004); /* some 30 frames of 128 bytes in 1/8 s */
}

long MemCardReadFile(long chan, char *file, unsigned long *adrs, long ofs, long bytes)
{
    return transfer(McFuncReadFile, chan, file, adrs, ofs, bytes);
}

long MemCardWriteFile(long chan, char *file, unsigned long *adrs, long ofs, long bytes)
{
    return transfer(McFuncWriteFile, chan, file, adrs, ofs, bytes);
}

long MemCardCreateFile(long chan, char *file, long blocks)
{
    char path[64];
    struct DIRENTRY dir;
    long fd, r = card_state(port_of(chan));

    if (r != McErrNone)
    {
        return r;
    }
    device_path(path, sizeof(path), chan, file);
    if (firstfile(path, &dir) != NULL)
    {
        return McErrAlreadyExist;
    }
    fd = open(path, FCREAT | (blocks << 16));
    if (fd < 0)
    {
        return McErrBlockFull;
    }
    close(fd);
    return McErrNone;
}

long MemCardDeleteFile(long chan, char *file)
{
    char path[64];
    long r = card_state(port_of(chan));

    if (r != McErrNone)
    {
        return r;
    }
    device_path(path, sizeof(path), chan, file);
    return erase(path) ? McErrNone : McErrFileNotExist;
}

long MemCardFormat(long chan)
{
    char path[8];

    if (!card_present(port_of(chan)))
    {
        return McErrCardNotExist;
    }
    device_path(path, sizeof(path), chan, "");
    return format(path) ? McErrNone : McErrCardInvalid;
}

void MemCardClose(void)
{
}

static int finished(void *unused)
{
    return psx_time() >= done_time;
}

/* -1 when nothing was started, 0 while it runs, 1 when it has finished */
long MemCardSync(long mode, long *cmds, long *result)
{
    if (!pending)
    {
        return -1;
    }
    if (mode == 0)
    {
        psx_park_until(finished, NULL);
    }
    else
    {
        psx_safe_point();
        if (!finished(NULL))
        {
            return 0;
        }
    }
    if (cmds != NULL)
    {
        *cmds = pending;
    }
    if (result != NULL)
    {
        *result = pending_result;
    }
    pending = 0;
    return 1;
}

long MemCardGetDirentry(long chan, char *name, struct DIRENTRY *dir, long *files, long ofs, long max)
{
    char path[64];
    struct DIRENTRY e;
    struct DIRENTRY *p;
    long n = 0, r = card_state(port_of(chan));

    *files = 0;
    if (r != McErrNone)
    {
        return r;
    }
    device_path(path, sizeof(path), chan, name);
    for (p = firstfile(path, &e); p != NULL && n < ofs + max; p = nextfile(&e))
    {
        if (n >= ofs)
        {
            dir[n - ofs] = e;
        }
        n++;
    }
    *files = n > ofs ? n - ofs : 0;
    return McErrNone;
}
