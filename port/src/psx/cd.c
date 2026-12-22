/*
 * cd.c: native libcd over the user's disc image.
 *
 * Reads a MODE2/2352 image with its audio tracks (a .cue and its .bin files)
 * by sector number. Commands complete after a short delay and their callbacks
 * are delivered as interrupts (psx_internal.h), like the PS1's drive did:
 * the game's loaders are callback-driven state machines that depend on
 * that ordering. Data reads finish almost at once; ReadS/ReadN streams
 * deliver sectors at the drive's real rate (75 or 150 per second) because
 * XA audio and movies are timed by it.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "libcd.h"
#include "psx_internal.h"
#include "spu.h"

#define RAW_SIZE 2352

/* ---- disc image ------------------------------------------------------- */

/* The disc as the drive sees it: runs of sectors, each from a file at some
 * place. A .cue gives the tracks (one .bin for all or one for each); its
 * PREGAPs are on the disc but in no file, and play as silence. Sector
 * numbers here count from the end of the lead-in (00:02:00 is sector 0). */
#define MAX_TRACKS 99

typedef struct
{
    FILE *file;
    int start;      /* first sector on the disc, from INDEX 01 */
    int run;        /* first sector on the disc that is in the file */
    int file_start; /* and its place there */
    int end;        /* the sector after the last */
    int audio;
} DiscTrack;

static DiscTrack tracks[MAX_TRACKS];
static int track_count;
static int image_sectors;
static CRITICAL_SECTION disc_lock; /* the game and hardware threads both read */

static FILE *open_track_file(const char *path)
{
    FILE *f = fopen(path, "rb");

    if (f == NULL)
    {
        psx_fatal("Cannot open the disc image %s", path);
    }
    return f;
}

static int file_sectors(FILE *f)
{
    _fseeki64(f, 0, SEEK_END);
    return (int)(_ftelli64(f) / RAW_SIZE);
}

static int msf(const char *s)
{
    int m = 0, sec = 0, f = 0;

    sscanf(s, "%d:%d:%d", &m, &sec, &f);
    return (m * 60 + sec) * 75 + f;
}

static void open_cue(const char *cue_path, FILE *cue)
{
    char line[512], path[MAX_PATH];
    FILE *file = NULL;
    int base = 0;    /* disc sector of the current file's sector 0 */
    int sectors = 0; /* of the current file */
    int index0 = -1;
    DiscTrack *t = NULL;

    while (fgets(line, sizeof(line), cue) != NULL)
    {
        char *p = line + strspn(line, " \t");

        if (_strnicmp(p, "FILE", 4) == 0)
        {
            char *a = strchr(p, '"'), *b = a ? strchr(a + 1, '"') : NULL;
            char *slash;

            if (b == NULL)
            {
                continue;
            }
            *b = 0;
            if (t != NULL)
            {
                t->end = base + sectors;
            }
            strncpy(path, cue_path, sizeof(path) - 1);
            path[sizeof(path) - 1] = 0;
            slash = strrchr(path, '\\');
            if (slash == NULL)
            {
                slash = strrchr(path, '/');
            }
            if (strchr(a + 1, ':') != NULL)
            {
                slash = NULL;
                path[0] = 0;
            }
            snprintf(slash ? slash + 1 : path, slash ? sizeof(path) - (slash + 1 - path) : sizeof(path), "%s", a + 1);
            base += sectors;
            file = open_track_file(path);
            sectors = file_sectors(file);
        }
        else if (_strnicmp(p, "TRACK", 5) == 0 && file != NULL && track_count < MAX_TRACKS)
        {
            t = &tracks[track_count++];
            memset(t, 0, sizeof(*t));
            t->file = file;
            t->audio = strstr(p, "AUDIO") != NULL;
            t->end = base + sectors;
            index0 = -1;
        }
        else if (_strnicmp(p, "PREGAP", 6) == 0)
        {
            base += msf(p + 6);
        }
        else if (_strnicmp(p, "INDEX", 5) == 0 && t != NULL)
        {
            int n = atoi(p + 5), at = msf(p + 5 + strspn(p + 5, " ") + 2);

            if (n == 0)
            {
                index0 = at;
            }
            else if (n == 1)
            {
                t->start = base + at;
                t->file_start = index0 >= 0 ? index0 : at;
                t->run = base + t->file_start;
                t->end = base + sectors;
                if (t > tracks && t[-1].file == t->file)
                {
                    /* the track before ends where this one's run starts in the file */
                    t[-1].end = t[-1].run + (t->file_start - t[-1].file_start);
                }
            }
        }
    }
}

static void open_image(void)
{
    char path[MAX_PATH];
    const char *disc = psx_disc_path();
    size_t n = strlen(disc);
    FILE *cue = NULL;

    if (track_count > 0)
    {
        return;
    }
    InitializeCriticalSection(&disc_lock);
    strncpy(path, disc, sizeof(path) - 1);
    path[sizeof(path) - 1] = 0;
    if (n > 4)
    {
        /* given the .bin, the .cue beside it tells where the music is */
        strcpy(path + n - 4, ".cue");
        cue = fopen(path, "r");
    }
    if (cue != NULL)
    {
        open_cue(path, cue);
        fclose(cue);
    }
    if (track_count == 0)
    {
        tracks[0].file = open_track_file(disc);
        tracks[0].end = file_sectors(tracks[0].file);
        track_count = 1;
        psx_log("disc: no .cue beside %s: there will be no music\n", disc);
    }
    image_sectors = tracks[track_count - 1].end;
    psx_log("disc: %s, %d tracks, %d sectors\n", disc, track_count, image_sectors);
}

static int track_at(int lba)
{
    int i = track_count - 1;

    while (i > 0 && lba < tracks[i].run)
    {
        i--;
    }
    return i;
}

static int read_raw(int lba, uint8_t *raw)
{
    DiscTrack *t;
    int ok;

    if (lba < 0 || lba >= image_sectors)
    {
        memset(raw, 0, RAW_SIZE);
        return 0;
    }
    t = &tracks[track_at(lba)];
    if (lba >= t->end)
    {
        memset(raw, 0, RAW_SIZE); /* a pregap */
        return 1;
    }
    EnterCriticalSection(&disc_lock);
    _fseeki64(t->file, (long long)(lba - t->run + t->file_start) * RAW_SIZE, SEEK_SET);
    ok = fread(raw, 1, RAW_SIZE, t->file) == RAW_SIZE;
    LeaveCriticalSection(&disc_lock);
    return ok;
}

/* ---- positions -------------------------------------------------------- */

CdlLOC *CdIntToPos(int i, CdlLOC *p)
{
    int n = i + 150;

    p->sector = (u_char)itob(n % 75);
    p->second = (u_char)itob(n / 75 % 60);
    p->minute = (u_char)itob(n / 75 / 60);
    return p;
}

int CdPosToInt(CdlLOC *p)
{
    return (btoi(p->minute) * 60 + btoi(p->second)) * 75 + btoi(p->sector) - 150;
}

/* ---- drive state ------------------------------------------------------ */

static CdlCB sync_cb, ready_cb, read_cb;
static int target_lba;       /* Setloc */
static int drive_mode;       /* Setmode */
static CdlFILTER filter;
static int last_com;
static volatile int cmd_busy; /* a command waits for its completion interrupt */
static double cmd_done_time;
static u_char cmd_result[8];

static volatile int streaming; /* 0, CdlReadN or CdlReadS */
static int st_active;          /* CdRead2: video sectors go to St* */
static int stream_lba;
static double next_sector_time;
static uint8_t sector[RAW_SIZE];
static int sector_off;        /* CdGetSector read position */
static volatile int sector_ready;

static volatile int da_playing; /* CdlPlay: audio tracks go to the sound chip */
static int da_lba, da_reported;
static double da_next;
static CdlLOC last_pos;

static volatile int read_busy; /* CdRead */
static int read_left;
static double read_done_time;

void psx_cd_reset(void)
{
    sync_cb = ready_cb = read_cb = NULL;
    cmd_busy = 0;
    streaming = 0;
    da_playing = 0;
    read_busy = 0;
    sector_ready = 0;
    st_active = 0;
}

static u_char drive_status(void)
{
    return (u_char)(CdlStatStandby | (streaming ? CdlStatRead : 0) | (da_playing ? CdlStatPlay : 0));
}

static double sector_time(void)
{
    return (drive_mode & CdlModeSpeed) ? 1.0 / 150.0 : 1.0 / 75.0;
}

/* ---- XA audio ------------------------------------------------------------ */
/* In real-time mode the drive decodes XA-ADPCM sectors itself and sends the
 * sound to the SPU's CD input; those sectors never reach the CPU. With the
 * filter on, audio sectors of other files/channels are dropped. */

static int32_t xa_prev[2][2];

static void xa_reset(void)
{
    memset(xa_prev, 0, sizeof(xa_prev));
}

static void xa_decode(const uint8_t *raw)
{
    static const int k0[4] = {0, 60, 115, 98}, k1[4] = {0, 0, -52, -55};
    static int16_t out[18 * 8 * 28 * 2];
    uint8_t coding = raw[19];
    int stereo = coding & 1;
    int rate = (coding & 4) ? 18900 : 37800;
    int bits8 = (coding & 0x30) == 0x10;
    int units = bits8 ? 4 : 8;
    int frames = 0;
    int g, u, i;

    for (g = 0; g < 18; g++)
    {
        const uint8_t *grp = raw + 24 + g * 128;
        for (u = 0; u < units; u++)
        {
            int ch = stereo ? (u & 1) : 0;
            int head = grp[4 + u];
            int shift = head & 0x0F, filter = (head >> 4) & 3;
            int base = stereo ? (g * units / 2 + u / 2) * 28 : (g * units + u) * 28;

            if (shift > 12)
            {
                shift = 9;
            }
            for (i = 0; i < 28; i++)
            {
                int32_t s;
                if (bits8)
                {
                    s = (int16_t)(grp[16 + i * 4 + u] << 8) >> shift;
                }
                else
                {
                    int nib = (grp[16 + i * 4 + u / 2] >> ((u & 1) * 4)) & 0x0F;
                    s = (int16_t)(nib << 12) >> shift;
                }
                s += (xa_prev[ch][0] * k0[filter] + xa_prev[ch][1] * k1[filter] + 32) >> 6;
                if (s > 32767) s = 32767;
                if (s < -32768) s = -32768;
                xa_prev[ch][1] = xa_prev[ch][0];
                xa_prev[ch][0] = s;
                if (stereo)
                {
                    out[(base + i) * 2 + ch] = (int16_t)s;
                }
                else
                {
                    out[(base + i) * 2] = out[(base + i) * 2 + 1] = (int16_t)s;
                }
            }
        }
    }
    frames = 18 * units * 28 / (stereo ? 2 : 1);
    spu_cd_input(out, frames, rate);
}

/* Returns 1 if the sector went to the XA decoder (or was filtered out). */
static int xa_sector(const uint8_t *raw)
{
    uint8_t file = raw[16], chan = raw[17], submode = raw[18];

    if (!(drive_mode & CdlModeRT) || !(submode & 0x04))
    {
        return 0;
    }
    if ((drive_mode & CdlModeSF) && (file != filter.file || chan != filter.chan))
    {
        return 1;
    }
    xa_decode(raw);
    return 1;
}

static void st_sector(const uint8_t *raw);
static int is_str_sector(const uint8_t *raw);

/* ---- audio tracks -------------------------------------------------------- */

static int da_logged = -1;

static void da_start(int lba)
{
    if (track_at(lba) != da_logged)
    {
        da_logged = track_at(lba);
        psx_log("cd: audio track %d at vblank %u\n", da_logged + 1, (unsigned)psx_vblank_count);
    }
    streaming = 0;
    da_lba = lba;
    da_reported = 0;
    da_next = psx_time();
    spu_cd_flush();
    da_playing = 1;
}

/* Sends the sound chip the sectors that are due, some 100 ms ahead. With
 * report mode on, tells the game every tenth sector where it is, as the
 * drive did. */
static void da_run(double now)
{
    static int16_t frames[RAW_SIZE / 2];
    int n;

    if (now - da_next > 0.5)
    {
        da_next = now; /* after a stall */
    }
    for (n = 0; n < 16 && da_playing && da_next < now + 0.1; n++)
    {
        int t, rel;

        if (da_lba >= image_sectors)
        {
            da_playing = 0;
            if (ready_cb != NULL)
            {
                cmd_result[0] = drive_status();
                ready_cb(CdlDataEnd, cmd_result);
            }
            return;
        }
        t = track_at(da_lba);
        if (tracks[t].audio)
        {
            read_raw(da_lba, (uint8_t *)frames);
            spu_cd_input(frames, RAW_SIZE / 4, 44100);
        }
        CdIntToPos(da_lba, &last_pos);
        da_lba++;
        da_next += 1.0 / 75.0;
        rel = da_lba / 10;
        if ((drive_mode & CdlModeRept) && ready_cb != NULL && rel != da_reported)
        {
            u_char r[8];

            da_reported = rel;
            r[0] = drive_status();
            r[1] = (u_char)itob(t + 1);
            r[2] = 1;
            r[3] = last_pos.minute;
            r[4] = last_pos.second;
            r[5] = last_pos.sector;
            r[6] = r[7] = 0;
            ready_cb(CdlDataReady, r); /* may start again elsewhere */
        }
    }
}

/* ---- interrupts --------------------------------------------------------- */

int psx_cd_irq_pending(void)
{
    double now;

    if (!cmd_busy && !read_busy && !streaming && !da_playing)
    {
        return 0;
    }
    now = psx_time();
    return (cmd_busy && now >= cmd_done_time) || (read_busy && now >= read_done_time) ||
           (streaming && now >= next_sector_time) || (da_playing && now + 0.06 >= da_next);
}

void psx_cd_irq(void)
{
    double now = psx_time();

    if (cmd_busy && now >= cmd_done_time)
    {
        cmd_busy = 0;
        if (sync_cb != NULL)
        {
            cmd_result[0] = drive_status();
            sync_cb(CdlComplete, cmd_result);
        }
    }
    if (read_busy && now >= read_done_time)
    {
        read_busy = 0;
        read_left = 0;
        if (read_cb != NULL)
        {
            cmd_result[0] = drive_status();
            read_cb(CdlComplete, cmd_result);
        }
    }
    if (da_playing)
    {
        da_run(now);
    }
    /* at most a few sectors per delivery, so callbacks keep their pace */
    while (streaming && now >= next_sector_time)
    {
        if (stream_lba >= image_sectors)
        {
            streaming = 0;
            if (ready_cb != NULL)
            {
                cmd_result[0] = drive_status();
                ready_cb(CdlDataEnd, cmd_result);
            }
            break;
        }
        read_raw(stream_lba++, sector);
        next_sector_time += sector_time();
        if (now - next_sector_time > 0.25)
        {
            next_sector_time = now; /* do not try to catch up after a stall */
        }
        memcpy(&last_pos, &sector[12], 4);
        if (xa_sector(sector))
        {
            continue;
        }
        if (st_active && is_str_sector(sector))
        {
            st_sector(sector);
            continue;
        }
        sector_off = 0;
        sector_ready = 1;
        if (ready_cb != NULL)
        {
            cmd_result[0] = drive_status();
            ready_cb(CdlDataReady, cmd_result);
        }
        break;
    }
}

/* ---- commands ------------------------------------------------------------- */

static void complete_later(void)
{
    cmd_busy = 1;
    cmd_done_time = psx_time() + 0.001;
    psx_irq_raise();
}

static int control(u_char com, u_char *param, u_char *result)
{
    last_com = com;
    switch (com)
    {
        case CdlSetloc:
            if (param != NULL)
            {
                target_lba = CdPosToInt((CdlLOC *)param);
            }
            break;
        case CdlSetmode:
            if (param != NULL)
            {
                drive_mode = param[0];
            }
            break;
        case CdlSetfilter:
            if (param != NULL)
            {
                filter = *(CdlFILTER *)param;
            }
            break;
        case CdlReadN:
        case CdlReadS:
            if (param != NULL)
            {
                target_lba = CdPosToInt((CdlLOC *)param);
            }
            stream_lba = target_lba;
            if (!streaming)
            {
                xa_reset();
            }
            da_playing = 0;
            streaming = com;
            sector_ready = 0;
            next_sector_time = psx_time() + 0.005;
            break;
        case CdlPlay:
            if (param != NULL)
            {
                target_lba = CdPosToInt((CdlLOC *)param);
            }
            da_start(target_lba);
            break;
        case CdlGetparam:
            if (result != NULL)
            {
                result[1] = (u_char)drive_mode;
            }
            break;
        case CdlSeekL:
        case CdlSeekP:
            if (param != NULL)
            {
                target_lba = CdPosToInt((CdlLOC *)param);
            }
            streaming = 0;
            da_playing = 0;
            break;
        case CdlPause:
        case CdlStop:
        case CdlStandby:
            streaming = 0;
            if (da_playing)
            {
                da_playing = 0;
                spu_cd_flush();
            }
            break;
        case CdlGetlocL:
            if (result != NULL)
            {
                memcpy(result, &sector[12], 8);
            }
            break;
        case CdlGetlocP:
            if (result != NULL)
            {
                result[0] = 1;
                result[1] = 1;
                memcpy(&result[2], &last_pos, 3);
                memcpy(&result[5], &last_pos, 3);
            }
            break;
        case CdlGetTN:
            if (result != NULL)
            {
                result[0] = drive_status();
                result[1] = 1;
                result[2] = 1;
            }
            break;
        case CdlGetTD:
            if (result != NULL)
            {
                result[0] = drive_status();
                result[1] = 0;
                result[2] = 0;
            }
            break;
        default:
            break;
    }
    if (result != NULL && com != CdlGetlocL && com != CdlGetlocP && com != CdlGetTN && com != CdlGetTD)
    {
        result[0] = drive_status();
    }
    complete_later();
    return 1;
}

int CdControl(u_char com, u_char *param, u_char *result)
{
    psx_safe_point();
    return control(com, param, result);
}

int CdControlF(u_char com, u_char *param)
{
    return control(com, param, NULL);
}

static int cmd_idle(void *unused)
{
    return !cmd_busy;
}

int CdControlB(u_char com, u_char *param, u_char *result)
{
    int r = control(com, param, result);

    psx_park_until(cmd_idle, NULL);
    return r;
}

int CdSync(int mode, u_char *result)
{
    if (mode == 0)
    {
        psx_park_until(cmd_idle, NULL);
    }
    else
    {
        psx_safe_point();
    }
    if (result != NULL)
    {
        result[0] = drive_status();
    }
    return cmd_busy ? CdlNoIntr : CdlComplete;
}

int CdReady(int mode, u_char *result)
{
    psx_safe_point();
    if (result != NULL)
    {
        result[0] = drive_status();
    }
    if (sector_ready)
    {
        sector_ready = 0;
        return CdlDataReady;
    }
    return CdlNoIntr;
}

CdlCB CdSyncCallback(CdlCB func)
{
    CdlCB old = sync_cb;
    sync_cb = func;
    return old;
}

CdlCB CdReadyCallback(CdlCB func)
{
    CdlCB old = ready_cb;
    ready_cb = func;
    return old;
}

CdlCB CdReadCallback(CdlCB func)
{
    CdlCB old = read_cb;
    read_cb = func;
    return old;
}

int CdGetSector(void *madr, int size)
{
    /* 2340 bytes from the header with CdlModeSize1, else the 2048 data bytes */
    int base = (drive_mode & CdlModeSize1) ? 12 : 24;
    int bytes = size * 4;

    if (sector_off + bytes > RAW_SIZE - base)
    {
        bytes = RAW_SIZE - base - sector_off;
    }
    if (bytes > 0)
    {
        memcpy(madr, &sector[base + sector_off], bytes);
        sector_off += bytes;
    }
    return 1;
}

/* ---- data reads -------------------------------------------------------------- */

int CdRead(int sectors, u_long *buf, int mode)
{
    uint8_t raw[RAW_SIZE];
    uint8_t *dst = (uint8_t *)buf;
    int size = (mode & CdlModeSize1) ? 2340 : (mode & CdlModeSize0) ? 2328 : 2048;
    int base = (mode & CdlModeSize1) ? 12 : 24;
    int i;

    drive_mode = mode;
    streaming = 0;
    da_playing = 0;
    for (i = 0; i < sectors; i++)
    {
        read_raw(target_lba + i, raw);
        memcpy(dst, raw + base, size);
        dst += size;
    }
    memcpy(sector, raw, RAW_SIZE);
    target_lba += sectors;
    read_left = sectors;
    read_busy = 1;
    read_done_time = psx_time() + 0.001;
    psx_irq_raise();
    return 1;
}

static int read_idle(void *unused)
{
    return !read_busy;
}

int CdReadSync(int mode, u_char *result)
{
    if (mode == 0)
    {
        psx_park_until(read_idle, NULL);
    }
    else
    {
        psx_safe_point();
    }
    if (result != NULL)
    {
        /* the drive was still turning in its read state: the game takes
         * anything else for an error */
        result[0] = CdlStatStandby | CdlStatRead;
    }
    return read_busy ? read_left : 0;
}

CdlCB CdDataCallback(void (*func)())
{
    return NULL; /* transfers are not split from their sectors here */
}

/* The tracks' positions from loc[1], the disc's end in loc[0]. */
int CdGetToc(CdlLOC *loc)
{
    int i;

    open_image();
    CdIntToPos(image_sectors, &loc[0]);
    for (i = 0; i < track_count; i++)
    {
        CdIntToPos(tracks[i].start, &loc[i + 1]);
        loc[i + 1].track = (u_char)itob(i + 1);
    }
    if (track_count + 1 < CdlMAXTOC)
    {
        loc[track_count + 1] = loc[0];
    }
    return track_count;
}

int CdReadBreak(void)
{
    read_busy = 0;
    return 0;
}

/* ---- ISO 9660 ---------------------------------------------------------------- */

static int read_data(int lba, uint8_t *data)
{
    uint8_t raw[RAW_SIZE];

    if (!read_raw(lba, raw))
    {
        return 0;
    }
    memcpy(data, raw + 24, 2048);
    return 1;
}

static uint32_t le32(const uint8_t *p)
{
    return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* Finds `name` in the directory at `lba` (`size` bytes). */
static int find_entry(int lba, uint32_t size, const char *name, int *out_lba, uint32_t *out_size, int *is_dir)
{
    uint8_t data[2048];
    uint32_t done;

    for (done = 0; done < size; done += 2048, lba++)
    {
        int off = 0;
        if (!read_data(lba, data))
        {
            return 0;
        }
        while (off < 2048 && data[off] != 0)
        {
            uint8_t *rec = &data[off];
            int len = rec[32];
            char ident[64];
            size_t n = strlen(name);

            memcpy(ident, rec + 33, len);
            ident[len] = 0;
            if ((_strnicmp(ident, name, n) == 0 && (ident[n] == 0 || ident[n] == ';')) ||
                _stricmp(ident, name) == 0)
            {
                *out_lba = (int)le32(rec + 2);
                *out_size = le32(rec + 10);
                *is_dir = (rec[25] & 2) != 0;
                return 1;
            }
            off += rec[0];
        }
    }
    return 0;
}

CdlFILE *CdSearchFile(CdlFILE *fp, char *name)
{
    uint8_t pvd[2048];
    char path[128], *part, *next;
    int lba, is_dir = 1;
    uint32_t size;

    open_image();
    psx_safe_point();
    if (!read_data(16, pvd))
    {
        return NULL;
    }
    lba = (int)le32(pvd + 156 + 2);
    size = le32(pvd + 156 + 10);
    strncpy(path, name, sizeof(path) - 1);
    path[sizeof(path) - 1] = 0;
    part = path;
    while (*part == '\\' || *part == '/')
    {
        part++;
    }
    while (part != NULL && *part != 0)
    {
        next = strpbrk(part, "\\/");
        if (next != NULL)
        {
            *next++ = 0;
        }
        if (!is_dir || !find_entry(lba, size, part, &lba, &size, &is_dir))
        {
            psx_log("CdSearchFile: %s not found\n", name);
            return NULL;
        }
        if (next == NULL)
        {
            char *semi;
            CdIntToPos(lba, &fp->pos);
            fp->size = size;
            strncpy(fp->name, part, sizeof(fp->name) - 1);
            fp->name[sizeof(fp->name) - 1] = 0;
            semi = strchr(fp->name, ';');
            (void)semi;
            return fp;
        }
        part = next;
    }
    return NULL;
}

/* Copies `size` bytes at `offset` of the disc file `name` into `dst`, the
 * way the PS1 had them loaded in RAM. Returns 0 if the file is missing or
 * too short. Does not touch the drive state the game sees. */
PSXAPI int psx_read_disc_file(const char *name, uint32_t offset, void *dst, uint32_t size)
{
    CdlFILE file;
    uint8_t data[2048];
    uint8_t *out = dst;
    int lba;

    if (CdSearchFile(&file, (char *)name) == NULL || offset + size > file.size)
    {
        return 0;
    }
    lba = CdPosToInt(&file.pos) + (int)(offset / 2048);
    offset %= 2048;
    while (size > 0)
    {
        uint32_t n = 2048 - offset;
        if (n > size)
        {
            n = size;
        }
        if (!read_data(lba++, data))
        {
            return 0;
        }
        memcpy(out, data + offset, n);
        out += n;
        size -= n;
        offset = 0;
    }
    return 1;
}

/* ---- system ---------------------------------------------------------------------- */

int CdInit(void)
{
    open_image();
    psx_cd_reset();
    drive_mode = 0;
    return 1;
}

int CdReset(int mode)
{
    streaming = 0;
    return 1;
}

void CdFlush(void)
{
}

int CdSetDebug(int level)
{
    return 0;
}

int CdStatus(void)
{
    return drive_status();
}

int CdMode(void)
{
    return drive_mode;
}

int CdLastCom(void)
{
    return last_com;
}

CdlLOC *CdLastPos(void)
{
    return &last_pos;
}

int CdMix(CdlATV *vol)
{
    return 1;
}

/* ---- movie streaming (St*) --------------------------------------------------
 * CdRead2 starts a stream: video sectors (STR, id 0x0160) are assembled
 * into whole frames here instead of reaching the game's ring buffer, XA
 * sectors go to the sound as usual. StGetNext hands out the oldest whole
 * frame, StFreeRing gives its slot back. When every slot is full, new
 * frames are dropped, as an overflowing ring did. */

#define ST_SLOTS     4
#define ST_SECTORS   32
#define ST_PAYLOAD   2016

typedef struct
{
    int state; /* 0 free, 1 filling, 2 ready, 3 handed out */
    uint32_t seq;
    StHEADER header;
    int got;
    uint8_t data[ST_SECTORS * ST_PAYLOAD + 64];
} StSlot;

static StSlot st_slots[ST_SLOTS];
static uint32_t st_seq;
static int st_filling = -1;
static u_long st_end_frame;
static void (*stream_cb)(void);

static void st_clear(void)
{
    int i;

    for (i = 0; i < ST_SLOTS; i++)
    {
        st_slots[i].state = 0;
    }
    st_filling = -1;
}

/* Hardware thread: a video sector arrived. */
static void st_sector(const uint8_t *raw)
{
    const StHEADER *h = (const StHEADER *)(raw + 24);
    StSlot *slot;
    int i;

    if (h->secCount == 0)
    {
        if (st_filling >= 0)
        {
            st_slots[st_filling].state = 0; /* incomplete frame */
        }
        st_filling = -1;
        for (i = 0; i < ST_SLOTS; i++)
        {
            if (st_slots[i].state == 0)
            {
                st_filling = i;
                break;
            }
        }
        if (st_filling < 0)
        {
            return; /* ring full: the frame is lost */
        }
        slot = &st_slots[st_filling];
        slot->state = 1;
        slot->header = *h;
        slot->got = 0;
        memset(slot->data, 0, sizeof(slot->data));
    }
    if (st_filling < 0)
    {
        return;
    }
    slot = &st_slots[st_filling];
    if (h->frameCount != slot->header.frameCount || h->secCount >= ST_SECTORS)
    {
        return;
    }
    memcpy(slot->data + h->secCount * ST_PAYLOAD, raw + 24 + 32, ST_PAYLOAD);
    slot->got++;
    if (slot->got >= h->nSectors)
    {
        slot->state = 2;
        slot->seq = st_seq++;
        st_filling = -1;
        if (stream_cb != NULL)
        {
            stream_cb();
        }
    }
}

static int is_str_sector(const uint8_t *raw)
{
    return raw[24] == 0x60 && raw[25] == 0x01 && raw[27] == 0x80;
}

int psx_st_frame_info(const void *bs, int *blocks, uint32_t *bytes)
{
    int i;

    for (i = 0; i < ST_SLOTS; i++)
    {
        StSlot *s = &st_slots[i];
        if ((const uint8_t *)bs == s->data)
        {
            *blocks = ((s->header.width + 15) / 16) * ((s->header.height + 15) / 16);
            *bytes = sizeof(s->data);
            return 1;
        }
    }
    return 0;
}

void StSetRing(u_long *ring_addr, u_long ring_size)
{
    st_clear();
}

void StClearRing(void)
{
    st_clear();
}

void StUnSetRing(void)
{
    st_active = 0;
    st_clear();
}

void StSetStream(u_long mode, u_long start_frame, u_long end_frame, void (*func1)(), void (*func2)())
{
    stream_cb = (void (*)(void))func1;
    st_end_frame = end_frame;
    st_clear();
}

int CdRead2(long mode)
{
    psx_log("cd: stream from %d at vblank %u\n", target_lba, (unsigned)psx_vblank_count);
    drive_mode = mode & 0xFF;
    st_active = (mode & CdlModeStream) != 0;
    stream_lba = target_lba;
    da_playing = 0;
    if (!streaming)
    {
        xa_reset();
    }
    streaming = CdlReadS;
    sector_ready = 0;
    next_sector_time = psx_time() + 0.005;
    psx_irq_raise();
    return 1;
}

/* Returns 0 and the oldest whole frame, or 1 if there is none yet. */
u_long StGetNext(u_long **addr, u_long **header)
{
    int i, best = -1;

    psx_safe_point();
    for (i = 0; i < ST_SLOTS; i++)
    {
        if (st_slots[i].state == 2 && (best < 0 || (int32_t)(st_slots[i].seq - st_slots[best].seq) < 0))
        {
            best = i;
        }
    }
    if (best < 0)
    {
        return 1;
    }
    st_slots[best].state = 3;
    *addr = (u_long *)st_slots[best].data;
    *header = (u_long *)&st_slots[best].header;
    return 0;
}

u_long StFreeRing(u_long *base)
{
    int i;

    for (i = 0; i < ST_SLOTS; i++)
    {
        if ((u_long *)st_slots[i].data == base)
        {
            st_slots[i].state = 0;
            return 0;
        }
    }
    return 1;
}

void StSetMask(u_long mask, u_long start, u_long end)
{
}

void StCdInterrupt(void)
{
}
