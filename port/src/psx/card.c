/*
 * card.c: memory cards.
 *
 * Two layers:
 *  - frames (the only emulated part): a card is 1024 frames of 128 bytes,
 *    stored as a raw 128 KB .mcd image (the format emulators use) in
 *    <exe folder>\memcards\card1.mcd and card2.mcd. card_frame_read/write
 *    is the seam: a native backend (one file per save) would replace it.
 *  - the BIOS services the game calls, written natively on the frames:
 *    _card_info/_card_load/_card_clear/_card_read/_card_write with their
 *    SwCARD/HwCARD events, and the bu00:/bu10: file functions.
 */
#include <direct.h>
#include <stdio.h>
#include <string.h>

#include <sys/file.h>
#include "libapi.h"
#include "psx_internal.h"

#define FRAME_SIZE  128
#define FRAMES      1024
#define BLOCK_SIZE  8192
#define BLOCKS      16

/* ---- frame layer ----------------------------------------------------- */

typedef struct
{
    int present;
    uint8_t data[FRAMES * FRAME_SIZE];
    char path[260];
} Card;

static Card cards[2];
static int cards_loaded;

static void format_image(uint8_t *d)
{
    int i;

    memset(d, 0, FRAMES * FRAME_SIZE);
    d[0] = 'M';
    d[1] = 'C';
    d[127] = 'M' ^ 'C';
    for (i = 1; i < 16; i++)
    {
        uint8_t *f = d + i * FRAME_SIZE;
        int k;
        f[0] = 0xA0;
        f[8] = 0xFF;
        f[9] = 0xFF;
        for (k = 0; k < 127; k++)
        {
            f[127] ^= f[k];
        }
    }
    for (i = 16; i < 36; i++)
    {
        uint8_t *f = d + i * FRAME_SIZE;
        int k;
        memset(f, 0xFF, 4);
        f[8] = 0xFF;
        f[9] = 0xFF;
        for (k = 0; k < 127; k++)
        {
            f[127] ^= f[k];
        }
    }
    d[63 * FRAME_SIZE + 0] = 'M';
    d[63 * FRAME_SIZE + 1] = 'C';
    d[63 * FRAME_SIZE + 127] = 'M' ^ 'C';
}

static void save_card(int port)
{
    FILE *f = fopen(cards[port].path, "wb");

    if (f != NULL)
    {
        fwrite(cards[port].data, 1, sizeof(cards[port].data), f);
        fclose(f);
    }
}

/* Port 1 always has a card (created formatted if missing); port 2 only if
 * card2.mcd exists. */
static void load_cards(void)
{
    char dir[260];
    int port;

    if (cards_loaded)
    {
        return;
    }
    cards_loaded = 1;
    snprintf(dir, sizeof(dir), "%smemcards", psx_base_dir());
    _mkdir(dir);
    for (port = 0; port < 2; port++)
    {
        Card *c = &cards[port];
        FILE *f;

        snprintf(c->path, sizeof(c->path), "%s\\card%d.mcd", dir, port + 1);
        f = fopen(c->path, "rb");
        if (f != NULL)
        {
            c->present = fread(c->data, 1, sizeof(c->data), f) == sizeof(c->data);
            fclose(f);
        }
        else if (port == 0)
        {
            format_image(c->data);
            save_card(0);
            c->present = 1;
        }
        psx_log("memory card %d: %s\n", port + 1, c->present ? c->path : "none");
    }
}

int card_present(int port)
{
    load_cards();
    return port >= 0 && port < 2 && cards[port].present;
}

int card_formatted(int port)
{
    return card_present(port) && cards[port].data[0] == 'M' && cards[port].data[1] == 'C';
}

int card_frame_read(int port, int frame, uint8_t *buf)
{
    if (!card_present(port) || frame < 0 || frame >= FRAMES)
    {
        return 0;
    }
    memcpy(buf, cards[port].data + frame * FRAME_SIZE, FRAME_SIZE);
    return 1;
}

int card_frame_write(int port, int frame, const uint8_t *buf)
{
    if (!card_present(port) || frame < 0 || frame >= FRAMES)
    {
        return 0;
    }
    memcpy(cards[port].data + frame * FRAME_SIZE, buf, FRAME_SIZE);
    save_card(port);
    return 1;
}

/* ---- BIOS low-level card calls ------------------------------------------------ */

/* chan: 0x00 port 1, 0x10 port 2 (multitap slots are not supported) */
static int chan_port(long chan)
{
    return (chan >> 4) & 1;
}

static void sw_result(int port)
{
    psx_events_deliver(SwCARD, card_present(port) ? EvSpIOE : EvSpTIMOUT);
}

static void hw_result(int port, int ok)
{
    psx_events_deliver(HwCARD, !card_present(port) ? EvSpTIMOUT : ok ? EvSpIOE : EvSpERROR);
}

void InitCARD(long val)
{
    load_cards();
}

long StartCARD(void)
{
    return 1;
}

long StopCARD(void)
{
    return 1;
}

void _bu_init(void)
{
}

void _96_init(void)
{
}

void _96_remove(void)
{
}

void _new_card(void)
{
}

long _card_info(long chan)
{
    sw_result(chan_port(chan));
    return 1;
}

long _card_load(long chan)
{
    sw_result(chan_port(chan));
    return 1;
}

long _card_clear(long chan)
{
    hw_result(chan_port(chan), 1);
    return 1;
}

long _card_read(long chan, long block, unsigned char *buf)
{
    int port = chan_port(chan);

    hw_result(port, card_frame_read(port, block, buf));
    return 1;
}

long _card_write(long chan, long block, unsigned char *buf)
{
    int port = chan_port(chan);

    hw_result(port, card_frame_write(port, block, buf));
    return 1;
}

/* ---- the bu00: file system ----------------------------------------------------- */

/* Directory frames 1..15 describe blocks 1..15. */
typedef struct
{
    uint32_t state; /* 0x51 first, 0x52 middle, 0x53 last, 0xA0 free, 0xA1.. deleted */
    uint32_t size;
    uint16_t next;
    char name[21];
} DirEntry;

static void dir_read(int port, int block, DirEntry *e)
{
    uint8_t f[FRAME_SIZE];

    card_frame_read(port, block, f);
    e->state = f[0] | (f[1] << 8) | (f[2] << 16) | ((uint32_t)f[3] << 24);
    e->size = f[4] | (f[5] << 8) | (f[6] << 16) | ((uint32_t)f[7] << 24);
    e->next = (uint16_t)(f[8] | (f[9] << 8));
    memcpy(e->name, f + 10, 20);
    e->name[20] = 0;
}

static void dir_write(int port, int block, const DirEntry *e)
{
    uint8_t f[FRAME_SIZE];
    int k;

    memset(f, 0, sizeof(f));
    f[0] = (uint8_t)e->state;
    f[4] = (uint8_t)e->size;
    f[5] = (uint8_t)(e->size >> 8);
    f[6] = (uint8_t)(e->size >> 16);
    f[7] = (uint8_t)(e->size >> 24);
    f[8] = (uint8_t)e->next;
    f[9] = (uint8_t)(e->next >> 8);
    memcpy(f + 10, e->name, 20);
    for (k = 0; k < 127; k++)
    {
        f[127] ^= f[k];
    }
    card_frame_write(port, block, f);
}

/* "bu00:NAME" -> port and name; returns 0 if not a card path. */
static int parse_path(const char *path, int *port, const char **name)
{
    if (_strnicmp(path, "bu", 2) != 0 || path[4] != ':')
    {
        return 0;
    }
    *port = path[2] == '1' ? 1 : 0;
    *name = path + 5;
    return 1;
}

static int match(const char *pat, const char *s)
{
    for (; *pat; pat++, s++)
    {
        if (*pat == '*')
        {
            return 1;
        }
        if (*pat != '?' && *pat != *s)
        {
            return 0;
        }
        if (*s == 0)
        {
            return 0;
        }
    }
    return *s == 0;
}

static int find_file(int port, const char *name)
{
    int b;

    for (b = 1; b < BLOCKS; b++)
    {
        DirEntry e;
        dir_read(port, b, &e);
        if (e.state == 0x51 && strcmp(e.name, name) == 0)
        {
            return b;
        }
    }
    return -1;
}

/* firstfile/nextfile */
static char search_pat[32];
static int search_port, search_next;

static struct DIRENTRY *search(struct DIRENTRY *d)
{
    for (; search_next < BLOCKS; search_next++)
    {
        DirEntry e;
        dir_read(search_port, search_next, &e);
        if (e.state == 0x51 && match(search_pat, e.name))
        {
            memset(d, 0, sizeof(*d));
            /* a name of 20 letters fills it, without an end, as in the BIOS: attr, 0, ends it */
            memcpy(d->name, e.name, strnlen(e.name, sizeof(d->name)));
            d->size = (long)e.size;
            d->head = search_next;
            search_next++;
            return d;
        }
    }
    return NULL;
}

struct DIRENTRY *firstfile(char *name, struct DIRENTRY *dir)
{
    const char *pat;

    if (!parse_path(name, &search_port, &pat) || !card_present(search_port))
    {
        return NULL;
    }
    strncpy(search_pat, pat, sizeof(search_pat) - 1);
    search_next = 1;
    return search(dir);
}

struct DIRENTRY *nextfile(struct DIRENTRY *dir)
{
    return search(dir);
}

/* open files */
typedef struct
{
    int used, port, first, pos, size;
} OpenFile;

static OpenFile files[4];

/* Frame number of byte `pos` of the file starting at block `first`. */
static int file_frame(int port, int first, int pos)
{
    int b = first, n = pos / BLOCK_SIZE;

    while (n-- > 0 && b > 0 && b < BLOCKS)
    {
        DirEntry e;
        dir_read(port, b, &e);
        b = e.next == 0xFFFF ? -1 : e.next + 1;
    }
    if (b <= 0 || b >= BLOCKS)
    {
        return -1;
    }
    return b * (BLOCK_SIZE / FRAME_SIZE) + (pos % BLOCK_SIZE) / FRAME_SIZE;
}

long open(char *path, unsigned long mode)
{
    int port, first, i;
    const char *name;

    if (!parse_path(path, &port, &name) || !card_present(port))
    {
        return -1;
    }
    first = find_file(port, name);
    if ((mode & FCREAT) && first < 0)
    {
        int blocks = (int)(mode >> 16), b, got = 0;
        int chain[BLOCKS];
        if (blocks <= 0)
        {
            blocks = 1;
        }
        for (b = 1; b < BLOCKS && got < blocks; b++)
        {
            DirEntry e;
            dir_read(port, b, &e);
            if ((e.state & 0xF0) == 0xA0)
            {
                chain[got++] = b;
            }
        }
        if (got < blocks)
        {
            return -1;
        }
        for (i = 0; i < blocks; i++)
        {
            DirEntry e;
            memset(&e, 0, sizeof(e));
            e.state = i == 0 ? 0x51 : i == blocks - 1 ? 0x53 : 0x52;
            e.size = i == 0 ? (uint32_t)blocks * BLOCK_SIZE : 0;
            e.next = i == blocks - 1 ? 0xFFFF : (uint16_t)(chain[i + 1] - 1);
            if (i == 0)
            {
                strncpy(e.name, name, 20);
            }
            dir_write(port, chain[i], &e);
        }
        /* The BIOS create call opens the new file: the game closes the
         * handle it gets back, and takes a failure as no file made. */
        first = chain[0];
        psx_events_deliver(SwCARD, EvSpIOE);
    }
    if (first < 0)
    {
        return -1;
    }
    for (i = 0; i < 4; i++)
    {
        if (!files[i].used)
        {
            DirEntry e;
            dir_read(port, first, &e);
            files[i].used = 1;
            files[i].port = port;
            files[i].first = first;
            files[i].pos = 0;
            files[i].size = (int)e.size;
            return i;
        }
    }
    return -1;
}

long close(long fd)
{
    if (fd >= 0 && fd < 4)
    {
        files[fd].used = 0;
    }
    return fd;
}

long lseek(long fd, long offset, long whence)
{
    OpenFile *f;

    if (fd < 0 || fd >= 4 || !files[fd].used)
    {
        return -1;
    }
    f = &files[fd];
    f->pos = whence == 0 ? offset : whence == 1 ? f->pos + offset : f->size + offset;
    return f->pos;
}

static long transfer(long fd, void *buf, long n, int writing)
{
    OpenFile *f;
    uint8_t *p = (uint8_t *)buf;
    long done = 0;

    if (fd < 0 || fd >= 4 || !files[fd].used)
    {
        return -1;
    }
    f = &files[fd];
    while (done < n && f->pos < f->size)
    {
        int frame = file_frame(f->port, f->first, f->pos);
        if (frame < 0)
        {
            break;
        }
        if (writing)
        {
            card_frame_write(f->port, frame, p + done);
        }
        else
        {
            card_frame_read(f->port, frame, p + done);
        }
        done += FRAME_SIZE;
        f->pos += FRAME_SIZE;
    }
    psx_events_deliver(SwCARD, EvSpIOE);
    return done;
}

long read(long fd, void *buf, long n)
{
    return transfer(fd, buf, n, 0);
}

long write(long fd, void *buf, long n)
{
    return transfer(fd, buf, n, 1);
}

long erase(char *path)
{
    int port, b;
    const char *name;

    if (!parse_path(path, &port, &name) || !card_present(port))
    {
        return 0;
    }
    b = find_file(port, name);
    while (b > 0 && b < BLOCKS)
    {
        DirEntry e;
        dir_read(port, b, &e);
        e.state = 0xA0 | (e.state & 0x0F);
        dir_write(port, b, &e);
        b = e.next == 0xFFFF ? -1 : e.next + 1;
    }
    return 1;
}

long format(char *fs)
{
    int port;
    const char *name;

    if (!parse_path(fs, &port, &name) || !card_present(port))
    {
        return 0;
    }
    format_image(cards[port].data);
    save_card(port);
    return 1;
}
