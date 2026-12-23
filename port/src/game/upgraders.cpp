/*
 * upgraders.cpp: the places that repair a car and those that upgrade weapons,
 * on the radar (minimap_upgraders= in roguetrip.ini). A level has them as
 * zones in the tree that func_801787D8 looks a car's position up in; here the
 * whole tree is gone through once, for the middle of each.
 */
#include "main.h"
#include "engine_b.h"
#include "engine_render.h"
#include "rt_pc.h"

extern "C" s32 D_801C3690; /* engine_b.cpp: the tree */
extern "C" __declspec(dllimport) void psx_log(const char *fmt, ...);

#define ZONE_REPAIR  1102 /* car.cpp: mend */
#define ZONE_UPGRADE 1131
#define MAX_PLACES   8
#define SAME_PLACE   300

typedef struct Place
{
    s32 type;
    Vec3 pos;
} Place;

/* from a node's own coordinates to the level's */
typedef struct Frame
{
    double m[3][3], t[3];
} Frame;

/* a picture, each row of it a tile for each run of one color */
#define MARK_TILES 32
typedef struct Mark
{
    TILE tile[MARK_TILES];
} Mark;

typedef struct Picture
{
    s32 w, h;
    const char *row[8];
} Picture;

static const Picture cross = {5, 5, {
    "WWWWW",
    "WWRWW",
    "WRRRW",
    "WWRWW",
    "WWWWW",
}};
static const Picture rocket = {7, 8, {
    "...K...",
    "..KRK..",
    ".KWWWK.",
    ".KWBWK.",
    ".KWWWK.",
    "KRWWWRK",
    "KRKOKRK",
    ".K.Y.K.",
}};

static Place places[MAX_PLACES];
static s32 num_places;
static s32 looked; /* at this level's tree */
static Mark marks[MAX_PLACES][2][2];

static void toLevel(const Frame *f, const double *p, double *out)
{
    for (s32 i = 0; i < 3; i++)
    {
        out[i] = f->m[i][0] * p[0] + f->m[i][1] * p[1] + f->m[i][2] * p[2] + f->t[i];
    }
}

/* The point on three planes (a, b, c, d: ax + by + cz + d = 0). */
static bool meet(const double *p, const double *q, const double *r, double *out)
{
    double qr[3], rp[3], pq[3], det;

    for (s32 i = 0; i < 3; i++)
    {
        s32 j = (i + 1) % 3, k = (i + 2) % 3;

        qr[i] = q[j] * r[k] - q[k] * r[j];
        rp[i] = r[j] * p[k] - r[k] * p[j];
        pq[i] = p[j] * q[k] - p[k] * q[j];
    }
    det = p[0] * qr[0] + p[1] * qr[1] + p[2] * qr[2];
    if (det > -1e-3 && det < 1e-3)
    {
        return false;
    }
    for (s32 i = 0; i < 3; i++)
    {
        out[i] = -(p[3] * qr[i] + q[3] * rp[i] + r[3] * pq[i]) / det;
    }
    return true;
}

/* The middle of the corners of a zone, which is the space inside up to six planes. */
static bool middle(const PlaneBox *box, double *out)
{
    double plane[6][4];
    s32 n = box->count < 6 ? box->count : 6, corners = 0;

    for (s32 i = 0; i < n; i++)
    {
        const MATRIX *m = &box->mat[i / 3];

        for (s32 k = 0; k < 3; k++)
        {
            plane[i][k] = m->m[i % 3][k] / 4096.0;
        }
        plane[i][3] = m->t[i % 3];
    }
    out[0] = out[1] = out[2] = 0;
    for (s32 a = 0; a < n; a++)
    {
        for (s32 b = a + 1; b < n; b++)
        {
            for (s32 c = b + 1; c < n; c++)
            {
                double p[3];
                bool in = meet(plane[a], plane[b], plane[c], p);

                for (s32 i = 0; in && i < n; i++)
                {
                    in = plane[i][0] * p[0] + plane[i][1] * p[1] + plane[i][2] * p[2] + plane[i][3] > -50;
                }
                if (in)
                {
                    out[0] += p[0];
                    out[1] += p[1];
                    out[2] += p[2];
                    corners++;
                }
            }
        }
    }
    if (corners == 0)
    {
        return false;
    }
    out[0] /= corners;
    out[1] /= corners;
    out[2] /= corners;
    return true;
}

static void addPlace(s32 type, const double *at)
{
    for (s32 i = 0; i < num_places; i++)
    {
        s32 dx = places[i].pos.vx - (s32)at[0], dy = places[i].pos.vy - (s32)at[1];

        if (places[i].type == type && ABS(dx) < SAME_PLACE && ABS(dy) < SAME_PLACE)
        {
            return;
        }
    }
    if (num_places < MAX_PLACES)
    {
        places[num_places].type = type;
        places[num_places].pos.vx = (s32)at[0];
        places[num_places].pos.vy = (s32)at[1];
        places[num_places].pos.vz = (s32)at[2];
        num_places++;
    }
}

/* The kinds of nodes are func_80177D5C's; type is what the nodes above say, or 0. */
static void look(void *node, const Frame *f, s32 type, s32 shift, s32 depth)
{
    AnimHdr *hdr = (AnimHdr *)node;
    void **hit = 0;
    s32 count;
    Frame g = *f;

    if (node == 0 || depth > 60)
    {
        return;
    }
    count = hdr->f.count;
    switch (hdr->f.kind)
    {
    case 13:
        type = hdr->f.type ? hdr->f.type : type;
        if (type == ZONE_REPAIR || type == ZONE_UPGRADE)
        {
            double in[3], at[3];

            if (middle((PlaneBox *)node, in))
            {
                toLevel(f, in, at);
                addPlace(type, at);
            }
        }
        return;
    case 1:
        hit = ((HdpSphere *)node)->hit;
        break;
    case 2:
        for (s32 i = 0; i < count; i++)
        {
            look(((HdpBands *)node)->band[i].hit, f, type, shift, depth + 1);
        }
        return;
    case 3:
        hit = ((HdpFrames *)node)->hit;
        break;
    case 4:
    {
        HdpMove *n = (HdpMove *)node;
        double by[3] = {(double)n->pos.vx, (double)n->pos.vy, (double)n->pos.vz};

        toLevel(f, by, g.t);
        hit = n->hit;
        break;
    }
    case 5:
    {
        HdpTurn *n = (HdpTurn *)node;
        double by[3] = {(double)n->mat.t[0], (double)n->mat.t[1], (double)n->mat.t[2]};

        toLevel(f, by, g.t);
        for (s32 i = 0; i < 3; i++)
        {
            for (s32 j = 0; j < 3; j++)
            { /* back from the node's coordinates: the matrix's transpose */
                g.m[i][j] = (f->m[i][0] * n->mat.m[j][0] + f->m[i][1] * n->mat.m[j][1] + f->m[i][2] * n->mat.m[j][2]) / 4096;
            }
        }
        hit = n->hit;
        break;
    }
    case 9:
        hit = ((HdpSteps *)node)->hit;
        break;
    case 11:
        type = type ? type : hdr->f.type;
        look(((HdpSplit *)node)->unk4, f, type, shift, depth + 1);
        look(((HdpSplit *)node)->unk8, f, type, shift, depth + 1);
        return;
    case 12:
    {
        HdpScale *n = (HdpScale *)node;
        s32 by = shift - n->shift;
        double times = by >= 0 ? (double)(1 << by) : 1.0 / (1 << -by);

        for (s32 i = 0; i < 3; i++)
        {
            for (s32 j = 0; j < 3; j++)
            {
                g.m[i][j] *= times;
            }
        }
        for (s32 i = 0; i < count; i++)
        {
            look(n->hit[i], &g, type, n->shift, depth + 1);
        }
        return;
    }
    default:
        return;
    }
    type = type ? type : hdr->f.type;
    for (s32 i = 0; i < count; i++)
    {
        look(hit[i], &g, type, shift, depth + 1);
    }
}

extern "C" void rtUpgradersNewLevel(void)
{
    looked = 0;
}

/* with its middle at x, y */
static void drawPicture(const Picture *p, Mark *m, u_long *ot, s32 x, s32 y)
{
    s32 n = 0;

    x -= p->w / 2;
    y -= p->h / 2;
    for (s32 j = 0; j < p->h; j++)
    {
        const char *row = p->row[j];

        for (s32 i = 0, end; i < p->w; i = end)
        {
            TILE *t = &m->tile[n];

            for (end = i + 1; end < p->w && row[end] == row[i]; end++)
            {
            }
            if (row[i] == '.' || n == MARK_TILES)
            {
                continue;
            }
            setTile(t);
            setXY0(t, x + i, y + j);
            setWH(t, end - i, 1);
            switch (row[i])
            {
            case 'W': setRGB0(t, 255, 255, 255); break;
            case 'R': setRGB0(t, 230, 0, 0); break;
            case 'B': setRGB0(t, 0, 110, 230); break;
            case 'O': setRGB0(t, 255, 140, 0); break;
            case 'Y': setRGB0(t, 255, 230, 0); break;
            default: setRGB0(t, 0, 0, 0); break;
            }
            AddPrim(ot, t);
            n++;
        }
    }
}

/* The sizes and the turning are func_80108D60's. */
extern "C" void rtUpgradersDraw(void *hud, u_long *ot, int view, int buf, int y0)
{
    static s32 wanted = -1;
    Hud *h = (Hud *)hud;
    Car *car = (Car *)h->unk390[view];

    if (wanted < 0)
    {
        wanted = rt_minimap_upgraders();
    }
    if (!wanted || car == 0)
    {
        return;
    }
    if (!looked)
    {
        Frame f = {{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}, {0, 0, 0}};

        looked = 1;
        num_places = 0;
        look((void *)D_801C3690, &f, 0, func_8016CE84(), 0);
        for (s32 i = 0; i < num_places; i++)
        {
            psx_log("radar: %s at %d %d %d\n", places[i].type == ZONE_REPAIR ? "repairs" : "upgrades", places[i].pos.vx,
                    places[i].pos.vy, places[i].pos.vz);
        }
    }
    for (s32 i = 0; i < num_places; i++)
    {
        Mark *m = &marks[i][buf][view];
        s32 dx = places[i].pos.vx - car->pos.vx, dy = places[i].pos.vy - car->pos.vy;
        s32 c = rcos(car->rot.vz), s = rsin(car->rot.vz);
        s32 x = (dx * c - dy * s) / h->unk145C, y = -(dx * s + dy * c) / h->unk145C;

        x = x > 33 ? 33 : x < -33 ? -33 : x;
        y = y > 20 ? 20 : y < -20 ? -20 : y;
        x += 49;
        y += y0 + 44;
        if (places[i].type != ZONE_REPAIR)
        { /* it is a bit bigger: not over the frame */
            x = x > 49 + 32 ? 49 + 32 : x;
            y = y < y0 + 44 - 19 ? y0 + 44 - 19 : y;
        }
        drawPicture(places[i].type == ZONE_REPAIR ? &cross : &rocket, m, ot, x, y);
    }
}
