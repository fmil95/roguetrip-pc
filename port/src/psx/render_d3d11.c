/*
 * render_d3d11.c: the hardware renderer, Direct3D 11.
 *
 * VRAM lives on the GPU as a 1024x512 render target (taller for Hor+) drawn at `scale` times
 * its size, in RGBA8: 5-bit colours stored as n/31, the mask bit in alpha.
 * The 16-bit value of a native VRAM pixel is the top-left sample of its
 * scale x scale block, so CLUTs and 4/8-bit texture pages read back exactly.
 *
 * Primitives are batched and drawn with a pixel shader that follows
 * render_soft.c's pixel pipeline: texels come from a copy of VRAM, colours
 * are modulated, dithered (on the native pixel grid) and cut to 5 bits
 * (with dither=0, kept at full precision instead, see set_consts). The
 * semi-transparency modes become blend states. Dual-source blending gives
 * each texel its own opacity in one pass; mode 2 (subtract) cannot express
 * an opaque texel, so its primitives draw their opaque texels first. The
 * VRAM copy is refreshed only when a primitive samples an area drawn since
 * the last copy.
 *
 * Geometry is shifted by half a sample, so a sample's centre stands where
 * the PS1 tests its pixel's corner: coverage and texture coordinates follow
 * the software renderer's rules at 1x and scale with it above that.
 *
 * Antialiasing (antialias=) makes VRAM a multisampled target, resolved into
 * the copy, which then also serves presents and readbacks. Texture filtering
 * (filter=) blends the four texels around a sample in the shader, after the
 * CLUT lookup, staying inside the primitive's own texels. Both take samples
 * where they really are, without the half-sample shift.
 *
 * With exact positions each vertex has its depth too. The game draws a polygon
 * after those whose farthest corner is farther, so a hill can come over what is in
 * front of it. Before a batch is drawn, the depth of its nearest solid surface goes to
 * a target of its own at each sample; then what is clearly behind that is left out. What is
 * about as near is drawn as the game orders it: roads, signs and shadows lie
 * on other polygons.
 *
 * Uploads go through a native R16_UINT texture, readbacks (StoreImage, frame
 * dumps) through a native R16_UINT target. Every entry point takes `lock`:
 * the game thread draws while the window thread presents.
 */
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_3.h>
#include <d3dcompiler.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <emmintrin.h>

#include "psx_internal.h"

/* ---- shaders --------------------------------------------------------------------- */

static const char shader_src[] =
    "cbuffer C : register(b0)\n"
    "{\n"
    "    int4 g_misc;  /* scale, rgb24, full colour (dither=0), OPT_ bits */\n"
    "    int4 g_rect;  /* pass parameter */\n"
    "    float4 g_vp;  /* present: viewport x, y, w, h */\n"
    "    float4 g_col; /* fill colour */\n"
    "    int4 g_dep;   /* place of the depths in VRAM, x and y; are there any? */\n"
    "};\n"
    "Texture2D<float4> g_vram : register(t0);\n"
    "Texture2D<uint> g_upload : register(t1);\n"
    "#if SAMPLES > 1\n"
    "Texture2DMS<float, SAMPLES> g_depth : register(t2);\n"
    "#else\n"
    "Texture2D<float> g_depth : register(t2);\n"
    "#endif\n"
    "\n"
    "/* A stored n/31 is off by up to 0.06 of a step after 8 bits; the average\n"
    " * blend leaves halves, which the PS1 rounds down. */\n"
    "float3 steps(float3 c)\n"
    "{\n"
    "    return floor(saturate(c) * 31.0 + 0.25);\n"
    "}\n"
    "uint enc(float4 c)\n"
    "{\n"
    "    uint3 v = uint3(steps(c.rgb));\n"
    "    return v.r | (v.g << 5) | (v.b << 10) | (c.a > 0.5 ? 0x8000u : 0u);\n"
    "}\n"
    "float4 dec(uint t)\n"
    "{\n"
    "    return float4(float(t & 31u) / 31.0, float((t >> 5) & 31u) / 31.0,\n"
    "                  float((t >> 10) & 31u) / 31.0, (t & 0x8000u) != 0u ? 1.0 : 0.0);\n"
    "}\n"
    "uint load16(int2 p)\n"
    "{\n"
    "    p &= int2(1023, VRAM_YMASK);\n"
    "    return enc(g_vram.Load(int3(p * g_misc.x, 0)));\n"
    "}\n"
    "\n"
    "struct VI\n"
    "{\n"
    "    float3 pos : POSITION; /* z: depth, 1 when there is none */\n"
    "    float3 col : COLOR;\n"
    "    float2 uv : TEXCOORD0;\n"
    "    uint tex : TEXCOORD1;\n"
    "    uint clut : TEXCOORD2;\n"
    "    uint twin : TEXCOORD3;\n"
    "    int4 lim : TEXCOORD4; /* first and last texel: u, v, u, v */\n"
    "    float unit : TEXCOORD5; /* of the depth; 0: nothing hides it, negative: whatever is nearer does */\n"
    "    float plane : TEXCOORD6; /* GpuVertex.plane */\n"
    "};\n"
    "struct VO\n"
    "{\n"
    "    float4 pos : SV_Position;\n"
    "    centroid float3 col : COLOR;\n"
    "    centroid float2 uv : TEXCOORD0;\n"
    "    nointerpolation uint tex : TEXCOORD1;\n"
    "    nointerpolation uint clut : TEXCOORD2;\n"
    "    nointerpolation uint twin : TEXCOORD3;\n"
    "    nointerpolation int4 lim : TEXCOORD4;\n"
    "    float depth : TEXCOORD5; /* negative as the unit */\n"
    "    nointerpolation float plane : TEXCOORD6;\n"
    "};\n"
    "\n"
    "VO vs_prim(VI i)\n"
    "{\n"
    "    VO o;\n"
    "    /* half a sample right and down: sample centres land on the PS1's\n"
    "     * pixel corners (not with filtering or antialiasing) */\n"
    "    float2 p = i.pos.xy + ((g_misc.w & 3) != 0 ? 0.0 : 0.5 / float(g_misc.x));\n"
    "    /* with a depth, colours and texture coordinates follow the perspective */\n"
    "    o.pos = float4((p.x / 512.0 - 1.0) * i.pos.z, (1.0 - p.y / (VRAM_H / 2.0)) * i.pos.z, 0.0, i.pos.z);\n"
    "    o.col = i.col;\n"
    "    o.uv = i.uv;\n"
    "    o.tex = i.tex;\n"
    "    o.clut = i.clut;\n"
    "    o.twin = i.twin;\n"
    "    o.lim = i.lim;\n"
    "    o.depth = i.unit != 0.0 ? i.pos.z / i.unit : 0.0;\n"
    "    o.plane = i.plane;\n"
    "    return o;\n"
    "}\n"
    "/* The solid ones with a depth, for the target of those: it keeps 1 / depth. */\n"
    "VO vs_depth(VI i)\n"
    "{\n"
    "    VO o = vs_prim(i);\n"
    "    o.pos.z = abs(i.unit);\n"
    "    if (i.unit == 0.0 || ((i.tex >> 22) & 4u) != 0u)\n"
    "    {\n"
    "        o.pos = float4(0.0, 0.0, -1.0, 1.0);\n"
    "    }\n"
    "    return o;\n"
    "}\n"
    "\n"
    "float4 vs_full(uint id : SV_VertexID) : SV_Position\n"
    "{\n"
    "    float2 p = float2((id << 1) & 2, id & 2);\n"
    "    return float4(p * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);\n"
    "}\n"
    "\n"
    "static const float dither[16] = { -4, 0, -3, 1, 2, -2, 3, -1, -3, 1, -4, 0, 3, -1, 2, -2 };\n"
    "\n"
    "struct PO\n"
    "{\n"
    "    float4 c0 : SV_Target0; /* colour, premultiplied by its blend factor */\n"
    "    float4 c1 : SV_Target1; /* the destination's blend factor */\n"
    "};\n"
    "\n"
        "/* The texel at u, v of the primitive's page, through its window and CLUT. */\n"
    "uint texel(VO i, int u, int v)\n"
    "{\n"
    "    int mx = int(i.twin & 255u), my = int((i.twin >> 8) & 255u);\n"
    "    int ox = int((i.twin >> 16) & 255u), oy = int(i.twin >> 24);\n"
    "    int row = v, column = u;\n"
    "    int2 tp = int2(i.tex & 1023u, (i.tex >> 10) & 1023u);\n"
    "    int2 cl = int2(i.clut & 1023u, (i.clut >> 10) & 1023u);\n"
    "    uint mode = (i.tex >> 20) & 3u;\n"
    "    u = ((u & 255) & ~mx) | (ox & mx);\n"
    "    v = ((v & 255) & ~my) | (oy & my);\n"
    "    if ((i.tex >> 31) != 0u)\n"
    "    {\n"
    "        /* goes round (set_limits) */\n"
    "        int first = i.lim.y & 255, rows = ((i.lim.y >> 8) & 255) + 1;\n"
    "        v = first + int(uint(row - first + 4 * rows) % uint(rows));\n"
    "        if (i.lim.z < i.lim.x)\n"
    "        {\n"
    "            /* and so do its columns (join_tiles) */\n"
    "            int cols = i.lim.x - i.lim.z;\n"
    "            u = i.lim.x + int(uint(column - i.lim.x + 1024 * cols) % uint(cols));\n"
    "        }\n"
    "    }\n"
    "    if (mode == 0u)\n"
    "    {\n"
    "        uint w = load16(tp + int2(u >> 2, v));\n"
    "        return load16(cl + int2((w >> ((u & 3) * 4)) & 15u, 0));\n"
    "    }\n"
    "    if (mode == 1u)\n"
    "    {\n"
    "        uint w = load16(tp + int2(u >> 1, v));\n"
    "        return load16(cl + int2((w >> ((u & 1) * 8)) & 255u, 0));\n"
    "    }\n"
    "    return load16(tp + int2(u, v));\n"
    "}\n"
    "float3 rgb5(uint t)\n"
    "{\n"
    "    return float3(float(t & 31u), float((t >> 5) & 31u), float((t >> 10) & 31u));\n"
    "}\n"
    "\n"
    "/* Whether something is clearly nearer, all over the pixel. */\n"
    "bool hidden(VO i)\n"
    "{\n"
    "    int2 p = int2(i.pos.xy) - g_dep.xy;\n"
    "#if SAMPLES > 1\n"
    "    float d = 1.0;\n"
    "    [unroll] for (int k = 0; k < SAMPLES; k++)\n"
    "    {\n"
    "        d = min(d, g_depth.Load(p, k));\n"
    "    }\n"
    "#else\n"
    "    float d = g_depth.Load(int3(p, 0));\n"
    "    d = min(d, min(g_depth.Load(int3(p.x - 1, p.y, 0)), g_depth.Load(int3(p.x + 1, p.y, 0))));\n"
    "    d = min(d, min(g_depth.Load(int3(p.x, p.y - 1, 0)), g_depth.Load(int3(p.x, p.y + 1, 0))));\n"
    "#endif\n"
    "    if (i.depth < 0.0)\n"
    "    {\n"
    "        return -i.depth * d * 0.998 > 1.0 + d;\n"
    "    }\n"
    "    /* of what holds still: what is nearer has to lie in its plane, or almost, as a sign on a wall does.\n"
    "     * How far off that is does not depend on where the camera is, so nothing changes as it moves */\n"
    "    if (i.plane * (i.depth * d - 1.0) > (PLANE_UNITS + 0.002 * i.depth) * i.depth * d)\n"
    "    {\n"
    "        return true;\n"
    "    }\n"
    "    return i.depth * d * NEAR_ENOUGH > 1.0 + NEAR_UNITS * d;\n"
    "}\n"
    "\n"
    "PO prim(VO i)\n"
    "{\n"
    "    uint fl = i.tex >> 22;\n"
    "    int2 np = int2(i.pos.xy) / g_misc.x;\n"
    "    bool full = g_misc.z != 0;\n"
    "    float3 col = full ? i.col : floor(i.col + 0.001);\n"
    "    bool semi = (fl & 4u) != 0u;\n"
    "    uint mask = (fl & 64u) != 0u ? 0x8000u : 0u;\n"
    "    float3 f;\n"
    "    if ((fl & 1u) != 0u)\n"
    "    {\n"
    "        bool round = (fl & 512u) != 0u;\n"
    "        i.uv.y -= round ? float(i.lim.w) / 256.0 : 0.0;\n"
    "        int2 n = int2(floor(i.uv + 0.001));\n"
    "        uint t = texel(i, n.x, n.y);\n"
    "        if ((g_misc.w & 1) != 0)\n"
    "        {\n"
    "            /* the colours of the four texels around, without the clear ones;\n"
    "             * a sample mostly clear is clear. The nearest one seen gives the\n"
    "             * semi-transparency bit. */\n"
    "            int2 lo = min(int2(i.lim.xy), n), hi = max(int2(i.lim.zw), n);\n"
    "            if (round)\n"
    "            {\n"
    "                lo.y = -1024;\n"
    "                hi.y = 1024;\n"
    "                if (i.lim.z < i.lim.x)\n"
    "                {\n"
    "                    lo.x = -1024;\n"
    "                    hi.x = 1024;\n"
    "                }\n"
    "            }\n"
    "            float2 c = i.uv - 0.5;\n"
    "            int2 b = int2(floor(c));\n"
    "            float2 fr = c - float2(b);\n"
    "            float3 sum = float3(0.0, 0.0, 0.0);\n"
    "            float seen = 0.0, best = 0.0;\n"
    "            t = 0u;\n"
    "            [unroll] for (int k = 0; k < 4; k++)\n"
    "            {\n"
    "                int2 o = int2(k & 1, k >> 1);\n"
    "                int2 s = clamp(b + o, lo, hi);\n"
    "                float2 w2 = float2(o.x != 0 ? fr.x : 1.0 - fr.x, o.y != 0 ? fr.y : 1.0 - fr.y);\n"
    "                float w = w2.x * w2.y;\n"
    "                uint e = texel(i, s.x, s.y);\n"
    "                if (e != 0u)\n"
    "                {\n"
    "                    sum += rgb5(e) * w;\n"
    "                    seen += w;\n"
    "                    if (w > best)\n"
    "                    {\n"
    "                        best = w;\n"
    "                        t = e;\n"
    "                    }\n"
    "                }\n"
    "            }\n"
    "            if (seen < 0.5)\n"
    "            {\n"
    "                discard;\n"
    "            }\n"
    "            f = sum / max(seen, 0.001) * 8.0;\n"
    "        }\n"
    "        else\n"
    "        {\n"
    "            f = rgb5(t) * 8.0;\n"
    "        }\n"
    "        if (t == 0u)\n"
    "        {\n"
    "            discard;\n"
    "        }\n"
    "        semi = semi && (t & 0x8000u) != 0u;\n"
    "        if ((fl & 2u) == 0u)\n"
    "        {\n"
    "            f = f * col / 128.0;\n"
    "            if (!full)\n"
    "            {\n"
    "                f = floor(f);\n"
    "            }\n"
    "        }\n"
    "        mask |= t & 0x8000u;\n"
    "    }\n"
    "    else\n"
    "    {\n"
    "        f = col;\n"
    "    }\n"
    "    uint which = (fl >> 7) & 3u;\n"
    "    if ((which == 1u && semi) || (which == 2u && !semi))\n"
    "    {\n"
    "        discard;\n"
    "    }\n"
    "    if ((fl & 32u) != 0u && !full)\n"
    "    {\n"
    "        f += dither[(np.y & 3) * 4 + (np.x & 3)];\n"
    "    }\n"
    "    /* full colour keeps the fraction of a 5-bit step: 248 is the top */\n"
    "    f = clamp(f, 0.0, 255.0) / 8.0;\n"
    "    if (!full)\n"
    "    {\n"
    "        f = floor(f);\n"
    "    }\n"
    "    uint abr = (fl >> 3) & 3u;\n"
    "    PO o;\n"
    "    o.c0 = float4(saturate(f / 31.0), mask != 0u ? 1.0 : 0.0);\n"
    "    o.c1 = float4(0.0, 0.0, 0.0, 0.0);\n"
    "    if (semi)\n"
    "    {\n"
    "        if (abr == 0u)\n"
    "        {\n"
    "            o.c0.rgb *= 0.5;\n"
    "            o.c1 = float4(0.5, 0.5, 0.5, 0.0);\n"
    "        }\n"
    "        else if (abr == 1u)\n"
    "        {\n"
    "            o.c1 = float4(1.0, 1.0, 1.0, 0.0);\n"
    "        }\n"
    "        else if (abr == 3u)\n"
    "        {\n"
    "            o.c0.rgb = (full ? f / 4.0 : floor(f / 4.0)) / 31.0;\n"
    "            o.c1 = float4(1.0, 1.0, 1.0, 0.0);\n"
    "        }\n"
    "        /* 2: the subtracting blend state */\n"
    "    }\n"
    "    return o;\n"
    "}\n"
    "PO ps_prim(VO i)\n"
    "{\n"
    "    if (g_dep.z != 0 && i.depth != 0.0 && hidden(i))\n"
    "    {\n"
    "        discard;\n"
    "    }\n"
    "    return prim(i);\n"
    "}\n"
    "void ps_depth(VO i)\n"
    "{\n"
    "    prim(i); /* for the texels that are not drawn */\n"
    "}\n"
    "\n"
    "float4 ps_upload(float4 p : SV_Position) : SV_Target\n"
    "{\n"
    "    return dec(g_upload.Load(int3(int2(p.xy) / g_misc.x, 0)));\n"
    "}\n"
    "\n"
    "float4 ps_move(float4 p : SV_Position) : SV_Target\n"
    "{\n"
    "    int2 size = int2(1024, VRAM_H) * g_misc.x;\n"
    "    int2 s = int2(p.xy) - g_rect.xy * g_misc.x;\n"
    "    s = (s % size + size) % size;\n"
    "    return g_vram.Load(int3(s, 0));\n"
    "}\n"
    "\n"
    "float4 ps_fill(float4 p : SV_Position) : SV_Target\n"
    "{\n"
    "    return g_col;\n"
    "}\n"
    "\n"
    "uint ps_encode(float4 p : SV_Position) : SV_Target\n"
    "{\n"
    "    return enc(g_vram.Load(int3(int2(p.xy) * g_misc.x, 0)));\n"
    "}\n"
    "\n"
    "/* Pixel s of the picture: of the display area, or of its scaled copy. */\n"
    "float3 shown(int2 s)\n"
    "{\n"
    "    if (g_misc.y != 0)\n"
    "    {\n"
    "        /* 24-bit: three bytes a pixel, packed into the halfwords */\n"
    "        int2 n = clamp(s, int2(0, 0), g_rect.zw - 1);\n"
    "        int o = g_rect.x * 2 + n.x * 3;\n"
    "        float3 r;\n"
    "        [unroll] for (int k = 0; k < 3; k++)\n"
    "        {\n"
    "            int b = (o + k) & 2047;\n"
    "            uint w = load16(int2(b >> 1, g_rect.y + n.y));\n"
    "            r[k] = float((w >> ((b & 1) * 8)) & 255u) / 255.0;\n"
    "        }\n"
    "        return r;\n"
    "    }\n"
    "    s = clamp(s, int2(0, 0), g_rect.zw * g_misc.x - 1) + g_rect.xy * g_misc.x;\n"
    "    float3 c = g_vram.Load(int3(s % (int2(1024, VRAM_H) * g_misc.x), 0)).rgb;\n"
    "    /* antialiased edges keep their in-between colours */\n"
    "    return g_misc.z != 0 || (g_misc.w & 2) != 0 ? saturate(c) : steps(c) / 31.0;\n"
    "}\n"
    "\n"
    "float4 ps_present(float4 p : SV_Position) : SV_Target\n"
    "{\n"
    "    float2 t = saturate((p.xy - g_vp.xy) / g_vp.zw);\n"
    "    t *= float2(g_rect.zw) * (g_misc.y != 0 ? 1.0 : float(g_misc.x));\n"
    "    if ((g_misc.w & 4) == 0)\n"
    "    {\n"
    "        return float4(shown(int2(t)), 1.0);\n"
    "    }\n"
    "    t -= 0.5;\n"
    "    int2 b = int2(floor(t));\n"
    "    float2 f = t - float2(b);\n"
    "    return float4(lerp(lerp(shown(b), shown(b + int2(1, 0)), f.x),\n"
    "                       lerp(shown(b + int2(0, 1)), shown(b + int2(1, 1)), f.x), f.y), 1.0);\n"
    "}\n";

/* ---- state ------------------------------------------------------------------------- */

typedef struct
{
    float x, y, z;
    float r, g, b;
    float u, v;
    uint32_t tex;  /* tpage x | tpage y << 10 | mode << 20 | flags << 22 */
    uint32_t clut; /* x | y << 10 */
    uint32_t twin; /* mask x | mask y << 8 | offset x << 16 | offset y << 24 */
    int16_t lim[4]; /* first and last texel used: u, v, u, v (with FL_ROUND see set_limits) */
    float unit;     /* GpuVertex.es */
    float plane;    /* GpuVertex.plane */
    float ox, oy;   /* x, y before grow() */
} Vtx;

/* flags in Vtx.tex, the shader's `fl` */
#define FL_TEXTURED 1
#define FL_RAW 2
#define FL_SEMI 4
#define FL_DITHER 32
#define FL_SET_MASK 64
#define FL_ROUND 512 /* GpuState.scroll_h */
/* << 3: blending mode; << 7: pass (0 every pixel, 1 opaque texels, 2 semi) */

/* Consts.misc[3], the shader's g_misc.w */
#define OPT_FILTER 1   /* filter=bilinear */
#define OPT_MSAA 2     /* antialias=2, 4 or 8 */
#define OPT_BILINEAR 4 /* scaling=bilinear */

enum
{
    BLEND_DUAL, /* src * 1 + dst * c1: opaque, modes 0, 1, 3 */
    BLEND_SUB,  /* dst - src: mode 2 */
    BLEND_COUNT
};

typedef struct
{
    int start, count, blend;
    D3D11_RECT scissor;
} Range;

typedef struct
{
    int misc[4];
    int rect[4];
    float vp[4];
    float col[4];
    int dep[4];
} Consts;

#define MAX_VERTS (3 * 131072)
#define MAX_RANGES 4096

static CRITICAL_SECTION lock;
static int scale, vram_w, vram_h;
static int samples = 1; /* a VRAM pixel's, when antialiasing */
static ID3D11Device *dev;
static ID3D11DeviceContext *ctx;
static ID3D11Texture2D *vram_tex, *read_tex, *upload_tex, *enc_tex, *staging_tex;
static ID3D11RenderTargetView *vram_rtv, *enc_rtv, *back_rtv;
static ID3D11ShaderResourceView *vram_srv, *read_srv, *upload_srv;
static ID3D11Buffer *vb, *cb;
static ID3D11InputLayout *layout;
static ID3D11VertexShader *vs_prim, *vs_full;
static ID3D11PixelShader *ps_prim, *ps_upload, *ps_move, *ps_fill, *ps_encode, *ps_present;
static ID3D11BlendState *blend_states[BLEND_COUNT];
static ID3D11RasterizerState *raster;
static ID3D11Texture2D *depth_tex; /* the nearest depths of a part of VRAM: where a picture is drawn */
static ID3D11DepthStencilView *depth_dsv;
static ID3D11ShaderResourceView *depth_srv;
static ID3D11VertexShader *vs_depth;
static ID3D11PixelShader *ps_depth;
static ID3D11DepthStencilState *depth_state;
static int depth_w, depth_h; /* its size; -1: it cannot be made */
static D3D11_RECT depth_at;
static int depth_old = 1;    /* another picture's */
static int depths;           /* vertices with a depth in the batch */
static IDXGISwapChain1 *swap;
static HANDLE swap_room; /* set for each picture that there is room for in the queue to the screen; or NULL */
static HWND swap_hwnd;
static int swap_w, swap_h;

static Vtx verts[MAX_VERTS];
static unsigned batch = 1; /* counts the times verts was sent off */
static int nverts;
static Range ranges[MAX_RANGES];
static int nranges;
static uint32_t dirty[VRAM_MAX_H / 32]; /* 32x32 blocks drawn since the copy: bit x/32 of row y/32 */
static uint16_t readback_buf[1024 * VRAM_MAX_H];

/* ---- setup ------------------------------------------------------------------------- */

static ID3DBlob *compile(const char *entry, const char *target)
{
    ID3DBlob *code = NULL, *err = NULL;
    char lines[16], mask[16], count[16];
    /* how far behind counts as clearly: a 30th more, and 8 units; and how far off its plane, for what holds still */
    const D3D_SHADER_MACRO defs[] = {{"VRAM_H", lines}, {"VRAM_YMASK", mask}, {"SAMPLES", count},
                                     {"NEAR_ENOUGH", "(30.0 / 31.0)"}, {"NEAR_UNITS", "8.0"}, {"PLANE_UNITS", "1.0"}, {NULL, NULL}};
    HRESULT hr;

    snprintf(lines, sizeof(lines), "%d", psx_vram_h);
    snprintf(mask, sizeof(mask), "%d", psx_vram_ymask);
    snprintf(count, sizeof(count), "%d", samples > 1 ? samples : 1);
    hr = D3DCompile(shader_src, sizeof(shader_src) - 1, "render_d3d11", defs, NULL, entry, target,
                    D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &err);
    if (FAILED(hr))
    {
        psx_log("d3d11: %s: %s\n", entry, err != NULL ? (const char *)ID3D10Blob_GetBufferPointer(err) : "does not compile");
        code = NULL;
    }
    if (err != NULL)
    {
        ID3D10Blob_Release(err);
    }
    return code;
}

static int make_ps(const char *entry, ID3D11PixelShader **out)
{
    ID3DBlob *code = compile(entry, "ps_4_0");
    HRESULT hr;

    if (code == NULL)
    {
        return 0;
    }
    hr = ID3D11Device_CreatePixelShader(dev, ID3D10Blob_GetBufferPointer(code), ID3D10Blob_GetBufferSize(code), NULL, out);
    ID3D10Blob_Release(code);
    return SUCCEEDED(hr);
}

static int make_texture(int w, int h, int count, DXGI_FORMAT fmt, UINT bind, D3D11_USAGE usage, UINT cpu,
                        ID3D11Texture2D **out)
{
    D3D11_TEXTURE2D_DESC d;

    memset(&d, 0, sizeof(d));
    d.Width = w;
    d.Height = h;
    d.MipLevels = 1;
    d.ArraySize = 1;
    d.Format = fmt;
    d.SampleDesc.Count = count;
    d.Usage = usage;
    d.BindFlags = bind;
    d.CPUAccessFlags = cpu;
    return SUCCEEDED(ID3D11Device_CreateTexture2D(dev, &d, NULL, out));
}

static int make_blend(D3D11_BLEND src, D3D11_BLEND dst, D3D11_BLEND_OP op, ID3D11BlendState **out)
{
    D3D11_BLEND_DESC d;

    memset(&d, 0, sizeof(d));
    d.RenderTarget[0].BlendEnable = TRUE;
    d.RenderTarget[0].SrcBlend = src;
    d.RenderTarget[0].DestBlend = dst;
    d.RenderTarget[0].BlendOp = op;
    d.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    d.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ZERO;
    d.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    d.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    return SUCCEEDED(ID3D11Device_CreateBlendState(dev, &d, out));
}

/* read_tex = vram_tex, its samples averaged */
static void copy_vram(void)
{
    if (samples > 1)
    {
        ID3D11DeviceContext_ResolveSubresource(ctx, (ID3D11Resource *)read_tex, 0, (ID3D11Resource *)vram_tex, 0,
                                               DXGI_FORMAT_R8G8B8A8_UNORM);
    }
    else
    {
        ID3D11DeviceContext_CopyResource(ctx, (ID3D11Resource *)read_tex, (ID3D11Resource *)vram_tex);
    }
}

static int create_objects(void)
{
    static const D3D11_INPUT_ELEMENT_DESC elems[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"COLOR", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 1, DXGI_FORMAT_R32_UINT, 0, 32, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 2, DXGI_FORMAT_R32_UINT, 0, 36, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 3, DXGI_FORMAT_R32_UINT, 0, 40, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 4, DXGI_FORMAT_R16G16B16A16_SINT, 0, 44, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 5, DXGI_FORMAT_R32_FLOAT, 0, 52, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 6, DXGI_FORMAT_R32_FLOAT, 0, 56, D3D11_INPUT_PER_VERTEX_DATA, 0},
    };
    static const float zero[4] = {0, 0, 0, 0};
    D3D11_BUFFER_DESC bd;
    D3D11_RASTERIZER_DESC rd;
    ID3DBlob *code;
    HRESULT hr;

    /* as many samples as asked for, or as the card has (and has memory for) */
    for (samples = psx_opt_antialias; samples > 1; samples /= 2)
    {
        UINT quality = 0;

        if (SUCCEEDED(ID3D11Device_CheckMultisampleQualityLevels(dev, DXGI_FORMAT_R8G8B8A8_UNORM, samples, &quality)) &&
            quality > 0 &&
            make_texture(vram_w, vram_h, samples, DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_BIND_RENDER_TARGET, D3D11_USAGE_DEFAULT,
                         0, &vram_tex))
        {
            break;
        }
        psx_log("d3d11: no %dx antialiasing at %dx%d\n", samples, vram_w, vram_h);
    }
    if ((samples <= 1 &&
         !make_texture(vram_w, vram_h, 1, DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE,
                       D3D11_USAGE_DEFAULT, 0, &vram_tex)) ||
        !make_texture(vram_w, vram_h, 1, DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_BIND_SHADER_RESOURCE, D3D11_USAGE_DEFAULT, 0,
                      &read_tex) ||
        !make_texture(1024, psx_vram_h, 1, DXGI_FORMAT_R16_UINT, D3D11_BIND_SHADER_RESOURCE, D3D11_USAGE_DEFAULT, 0, &upload_tex) ||
        !make_texture(1024, psx_vram_h, 1, DXGI_FORMAT_R16_UINT, D3D11_BIND_RENDER_TARGET, D3D11_USAGE_DEFAULT, 0, &enc_tex) ||
        !make_texture(1024, psx_vram_h, 1, DXGI_FORMAT_R16_UINT, 0, D3D11_USAGE_STAGING, D3D11_CPU_ACCESS_READ, &staging_tex))
    {
        psx_log("d3d11: cannot create the VRAM textures (%dx%d)\n", vram_w, vram_h);
        return 0;
    }
    if (FAILED(ID3D11Device_CreateRenderTargetView(dev, (ID3D11Resource *)vram_tex, NULL, &vram_rtv)) ||
        FAILED(ID3D11Device_CreateRenderTargetView(dev, (ID3D11Resource *)enc_tex, NULL, &enc_rtv)) ||
        (samples <= 1 &&
         FAILED(ID3D11Device_CreateShaderResourceView(dev, (ID3D11Resource *)vram_tex, NULL, &vram_srv))) ||
        FAILED(ID3D11Device_CreateShaderResourceView(dev, (ID3D11Resource *)read_tex, NULL, &read_srv)) ||
        FAILED(ID3D11Device_CreateShaderResourceView(dev, (ID3D11Resource *)upload_tex, NULL, &upload_srv)))
    {
        psx_log("d3d11: cannot create the VRAM views\n");
        return 0;
    }

    memset(&bd, 0, sizeof(bd));
    bd.ByteWidth = sizeof(verts);
    bd.Usage = D3D11_USAGE_DYNAMIC;
    bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(ID3D11Device_CreateBuffer(dev, &bd, NULL, &vb)))
    {
        return 0;
    }
    bd.ByteWidth = sizeof(Consts);
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    if (FAILED(ID3D11Device_CreateBuffer(dev, &bd, NULL, &cb)))
    {
        return 0;
    }

    code = compile("vs_prim", "vs_4_0");
    if (code == NULL)
    {
        return 0;
    }
    hr = ID3D11Device_CreateVertexShader(dev, ID3D10Blob_GetBufferPointer(code), ID3D10Blob_GetBufferSize(code), NULL, &vs_prim);
    if (SUCCEEDED(hr))
    {
        hr = ID3D11Device_CreateInputLayout(dev, elems, sizeof(elems) / sizeof(elems[0]), ID3D10Blob_GetBufferPointer(code),
                                            ID3D10Blob_GetBufferSize(code), &layout);
    }
    ID3D10Blob_Release(code);
    if (FAILED(hr))
    {
        return 0;
    }
    code = compile("vs_full", "vs_4_0");
    if (code == NULL)
    {
        return 0;
    }
    hr = ID3D11Device_CreateVertexShader(dev, ID3D10Blob_GetBufferPointer(code), ID3D10Blob_GetBufferSize(code), NULL, &vs_full);
    ID3D10Blob_Release(code);
    if (FAILED(hr) || !make_ps("ps_prim", &ps_prim) || !make_ps("ps_upload", &ps_upload) || !make_ps("ps_move", &ps_move) ||
        !make_ps("ps_fill", &ps_fill) || !make_ps("ps_encode", &ps_encode) || !make_ps("ps_present", &ps_present))
    {
        return 0;
    }

    if (!make_blend(D3D11_BLEND_ONE, D3D11_BLEND_SRC1_COLOR, D3D11_BLEND_OP_ADD, &blend_states[BLEND_DUAL]) ||
        !make_blend(D3D11_BLEND_ONE, D3D11_BLEND_ONE, D3D11_BLEND_OP_REV_SUBTRACT, &blend_states[BLEND_SUB]))
    {
        return 0;
    }
    memset(&rd, 0, sizeof(rd));
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_NONE;
    rd.DepthClipEnable = TRUE;
    rd.ScissorEnable = TRUE;
    rd.MultisampleEnable = samples > 1;
    if (FAILED(ID3D11Device_CreateRasterizerState(dev, &rd, &raster)))
    {
        return 0;
    }

    /* without these there are just no depths */
    code = compile("vs_depth", "vs_4_0");
    if (code != NULL)
    {
        D3D11_DEPTH_STENCIL_DESC dd;

        memset(&dd, 0, sizeof(dd));
        dd.DepthEnable = TRUE;
        dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
        dd.DepthFunc = D3D11_COMPARISON_GREATER;
        ID3D11Device_CreateVertexShader(dev, ID3D10Blob_GetBufferPointer(code), ID3D10Blob_GetBufferSize(code), NULL, &vs_depth);
        ID3D11Device_CreateDepthStencilState(dev, &dd, &depth_state);
        ID3D10Blob_Release(code);
    }
    if (!make_ps("ps_depth", &ps_depth) || vs_depth == NULL || depth_state == NULL)
    {
        depth_w = -1;
    }

    ID3D11DeviceContext_ClearRenderTargetView(ctx, vram_rtv, zero);
    copy_vram();
    return 1;
}

int d3d_init(int s)
{
    static const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0};
    D3D_FEATURE_LEVEL level;
    UINT flags = getenv("ROGUETRIP_D3D_DEBUG") != NULL ? D3D11_CREATE_DEVICE_DEBUG : 0;
    HRESULT hr;

    InitializeCriticalSection(&lock);
    scale = s < 1 ? 1 : s > 8 ? 8 : s;
    vram_w = 1024 * scale;
    vram_h = psx_vram_h * scale;
    hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, flags, levels, 3, D3D11_SDK_VERSION, &dev, &level, &ctx);
    if (FAILED(hr) && flags != 0)
    {
        hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, levels, 3, D3D11_SDK_VERSION, &dev, &level, &ctx);
    }
    if (FAILED(hr))
    {
        psx_log("d3d11: no Direct3D 11 device (0x%08lx)\n", (unsigned long)hr);
        return 0;
    }
    if (!create_objects())
    {
        psx_log("d3d11: setup failed\n");
        return 0;
    }
    psx_log("renderer: Direct3D 11, feature level %x.%x, VRAM at %dx (%dx%d), %dx antialiasing, %s textures, %s scaling\n",
            (level >> 12) & 0xF, (level >> 8) & 0xF, scale, vram_w, vram_h, samples > 1 ? samples : 0,
            psx_opt_filter ? "bilinear" : "nearest", psx_opt_bilinear ? "bilinear" : "nearest");
    return 1;
}

/* ---- passes ------------------------------------------------------------------------ */

static void set_consts(const Consts *c)
{
    D3D11_MAPPED_SUBRESOURCE m;

    if (SUCCEEDED(ID3D11DeviceContext_Map(ctx, (ID3D11Resource *)cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m)))
    {
        memcpy(m.pData, c, sizeof(*c));
        ((Consts *)m.pData)->misc[0] = scale;
        /* dither=0: drawn colours keep their full precision in VRAM instead
         * of the PS1's 5 bits a channel, which bands without the dither.
         * Texels and uploads are still exact n/31 and read back as 5 bits. */
        ((Consts *)m.pData)->misc[2] = !psx_opt_dither;
        ((Consts *)m.pData)->misc[3] = (psx_opt_filter ? OPT_FILTER : 0) | (samples > 1 ? OPT_MSAA : 0) |
                                       (psx_opt_bilinear ? OPT_BILINEAR : 0);
        ID3D11DeviceContext_Unmap(ctx, (ID3D11Resource *)cb, 0);
    }
}

static void bind_target(ID3D11RenderTargetView *rtv, ID3D11ShaderResourceView *srv0, ID3D11ShaderResourceView *srv1, int w, int h)
{
    ID3D11ShaderResourceView *none[2] = {NULL, NULL};
    ID3D11ShaderResourceView *srvs[2];
    D3D11_VIEWPORT vp;

    srvs[0] = srv0;
    srvs[1] = srv1;
    vp.TopLeftX = 0;
    vp.TopLeftY = 0;
    vp.Width = (float)w;
    vp.Height = (float)h;
    vp.MinDepth = 0;
    vp.MaxDepth = 1;
    /* nothing may be bound for reading and writing at once */
    ID3D11DeviceContext_PSSetShaderResources(ctx, 0, 2, none);
    ID3D11DeviceContext_OMSetRenderTargets(ctx, 1, &rtv, NULL);
    ID3D11DeviceContext_PSSetShaderResources(ctx, 0, 2, srvs);
    ID3D11DeviceContext_RSSetViewports(ctx, 1, &vp);
    ID3D11DeviceContext_RSSetState(ctx, raster);
    ID3D11DeviceContext_VSSetConstantBuffers(ctx, 0, 1, &cb);
    ID3D11DeviceContext_PSSetConstantBuffers(ctx, 0, 1, &cb);
}

/* Draws a full-target triangle through `ps`, cut to `sc`. */
static void run_pass(ID3D11PixelShader *ps, const D3D11_RECT *sc)
{
    ID3D11DeviceContext_IASetInputLayout(ctx, NULL);
    ID3D11DeviceContext_IASetPrimitiveTopology(ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ID3D11DeviceContext_VSSetShader(ctx, vs_full, NULL, 0);
    ID3D11DeviceContext_PSSetShader(ctx, ps, NULL, 0);
    ID3D11DeviceContext_OMSetBlendState(ctx, NULL, NULL, 0xFFFFFFFF);
    ID3D11DeviceContext_RSSetScissorRects(ctx, 1, sc);
    ID3D11DeviceContext_Draw(ctx, 3, 0);
}

static D3D11_RECT vram_rect(int x, int y, int w, int h)
{
    D3D11_RECT r;

    r.left = x * scale;
    r.top = y * scale;
    r.right = (x + w) * scale;
    r.bottom = (y + h) * scale;
    return r;
}

static void draw_ranges(int blend)
{
    int i;

    for (i = 0; i < nranges; i++)
    {
        D3D11_RECT sc = ranges[i].scissor;

        if (blend)
        {
            ID3D11DeviceContext_OMSetBlendState(ctx, blend_states[ranges[i].blend], NULL, 0xFFFFFFFF);
        }
        else
        {
            sc.left -= depth_at.left;
            sc.right -= depth_at.left;
            sc.top -= depth_at.top;
            sc.bottom -= depth_at.top;
        }
        ID3D11DeviceContext_RSSetScissorRects(ctx, 1, &sc);
        ID3D11DeviceContext_Draw(ctx, ranges[i].count, ranges[i].start);
    }
}

static int make_depth(int w, int h)
{
    D3D11_DEPTH_STENCIL_VIEW_DESC dd;
    D3D11_SHADER_RESOURCE_VIEW_DESC sd;

    if (depth_tex != NULL)
    {
        ID3D11ShaderResourceView_Release(depth_srv);
        ID3D11DepthStencilView_Release(depth_dsv);
        ID3D11Texture2D_Release(depth_tex);
        depth_srv = NULL;
        depth_dsv = NULL;
        depth_tex = NULL;
    }
    memset(&dd, 0, sizeof(dd));
    dd.Format = DXGI_FORMAT_D32_FLOAT;
    dd.ViewDimension = samples > 1 ? D3D11_DSV_DIMENSION_TEXTURE2DMS : D3D11_DSV_DIMENSION_TEXTURE2D;
    memset(&sd, 0, sizeof(sd));
    sd.Format = DXGI_FORMAT_R32_FLOAT;
    sd.ViewDimension = samples > 1 ? D3D11_SRV_DIMENSION_TEXTURE2DMS : D3D11_SRV_DIMENSION_TEXTURE2D;
    sd.Texture2D.MipLevels = samples > 1 ? 0 : 1;
    depth_w = w;
    depth_h = h;
    if (!make_texture(w, h, samples > 1 ? samples : 1, DXGI_FORMAT_R32_TYPELESS,
                      D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE, D3D11_USAGE_DEFAULT, 0, &depth_tex) ||
        FAILED(ID3D11Device_CreateDepthStencilView(dev, (ID3D11Resource *)depth_tex, &dd, &depth_dsv)) ||
        FAILED(ID3D11Device_CreateShaderResourceView(dev, (ID3D11Resource *)depth_tex, &sd, &depth_srv)))
    {
        psx_log("d3d11: no depths for the picture (%dx%d)\n", w, h);
        depth_w = -1;
        return 0;
    }
    return 1;
}

/* The nearest depths of the batch, which is in vb, into the target for them. Returns whether there are any. */
static int draw_depths(void)
{
    ID3D11ShaderResourceView *none = NULL;
    D3D11_RECT at;
    D3D11_VIEWPORT vp;
    int i;

    if (depths == 0 || depth_w < 0)
    {
        return 0;
    }
    at = ranges[0].scissor;
    for (i = 1; i < nranges; i++)
    {
        const D3D11_RECT *r = &ranges[i].scissor;

        at.left = r->left < at.left ? r->left : at.left;
        at.top = r->top < at.top ? r->top : at.top;
        at.right = r->right > at.right ? r->right : at.right;
        at.bottom = r->bottom > at.bottom ? r->bottom : at.bottom;
    }
    ID3D11DeviceContext_PSSetShaderResources(ctx, 2, 1, &none);
    if (depth_old || at.left < depth_at.left || at.top < depth_at.top || at.right > depth_at.right || at.bottom > depth_at.bottom)
    {
        int w = at.right - at.left, h = at.bottom - at.top;

        if ((w > depth_w || h > depth_h) && !make_depth(w > depth_w ? w : depth_w, h > depth_h ? h : depth_h))
        {
            return 0;
        }
        depth_at = at;
        depth_old = 0;
        ID3D11DeviceContext_ClearDepthStencilView(ctx, depth_dsv, D3D11_CLEAR_DEPTH, 0, 0);
    }
    /* VRAM's own pixels and samples, moved: the same ones are covered */
    vp.TopLeftX = (float)-depth_at.left;
    vp.TopLeftY = (float)-depth_at.top;
    vp.Width = (float)vram_w;
    vp.Height = (float)vram_h;
    vp.MinDepth = 0;
    vp.MaxDepth = 1;
    ID3D11DeviceContext_OMSetRenderTargets(ctx, 0, NULL, depth_dsv);
    ID3D11DeviceContext_OMSetDepthStencilState(ctx, depth_state, 0);
    ID3D11DeviceContext_RSSetViewports(ctx, 1, &vp);
    ID3D11DeviceContext_VSSetShader(ctx, vs_depth, NULL, 0);
    ID3D11DeviceContext_PSSetShader(ctx, ps_depth, NULL, 0);
    draw_ranges(0);
    return 1;
}

static void join_tiles(void);
static void settle_layers(void);

/* Draws the batched primitives. */
static void flush(void)
{
    D3D11_MAPPED_SUBRESOURCE m;
    UINT stride = sizeof(Vtx), offset = 0;
    Consts c;
    int hides;

    batch++;
    if (nverts == 0)
    {
        depths = nranges = 0;
        return;
    }
    settle_layers();
    join_tiles();
    if (FAILED(ID3D11DeviceContext_Map(ctx, (ID3D11Resource *)vb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m)))
    {
        depths = nverts = nranges = 0;
        return;
    }
    memcpy(m.pData, verts, nverts * sizeof(Vtx));
    ID3D11DeviceContext_Unmap(ctx, (ID3D11Resource *)vb, 0);

    memset(&c, 0, sizeof(c));
    set_consts(&c);
    bind_target(vram_rtv, read_srv, NULL, vram_w, vram_h);
    ID3D11DeviceContext_IASetInputLayout(ctx, layout);
    ID3D11DeviceContext_IASetVertexBuffers(ctx, 0, 1, &vb, &stride, &offset);
    ID3D11DeviceContext_IASetPrimitiveTopology(ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    hides = draw_depths();
    if (hides)
    {
        c.dep[0] = depth_at.left;
        c.dep[1] = depth_at.top;
        c.dep[2] = 1;
        set_consts(&c);
        bind_target(vram_rtv, read_srv, NULL, vram_w, vram_h);
        ID3D11DeviceContext_OMSetDepthStencilState(ctx, NULL, 0);
        ID3D11DeviceContext_PSSetShaderResources(ctx, 2, 1, &depth_srv);
    }
    ID3D11DeviceContext_VSSetShader(ctx, vs_prim, NULL, 0);
    ID3D11DeviceContext_PSSetShader(ctx, ps_prim, NULL, 0);
    draw_ranges(1);
    depths = nverts = nranges = 0;
}

/* ---- the VRAM copy ----------------------------------------------------------------- */

static void mark_dirty(int x, int y, int w, int h)
{
    int bx, by;

    x &= 1023;
    y &= psx_vram_ymask;
    for (by = y >> 5; by <= (y + h - 1) >> 5; by++)
    {
        for (bx = x >> 5; bx <= (x + w - 1) >> 5; bx++)
        {
            dirty[by & (psx_vram_ymask >> 5)] |= 1u << (bx & 31);
        }
    }
}

static int is_dirty(int x, int y, int w, int h)
{
    int bx, by;

    x &= 1023;
    y &= psx_vram_ymask;
    for (by = y >> 5; by <= (y + h - 1) >> 5; by++)
    {
        for (bx = x >> 5; bx <= (x + w - 1) >> 5; bx++)
        {
            if (dirty[by & (psx_vram_ymask >> 5)] & (1u << (bx & 31)))
            {
                return 1;
            }
        }
    }
    return 0;
}

/* Brings the copy primitives sample from up to date. */
static void sync_read(void)
{
    flush();
    copy_vram();
    memset(dirty, 0, sizeof(dirty));
}

/* All of VRAM for a pass to read: itself, or its copy when it is multisampled. */
static ID3D11ShaderResourceView *whole_vram(void)
{
    if (samples <= 1)
    {
        flush();
        return vram_srv;
    }
    if (is_dirty(0, 0, 1024, psx_vram_h))
    {
        sync_read();
    }
    return read_srv;
}

/* Before a textured primitive using texels u0..u1, v0..v1 of its page. */
static void need_texels(const GpuState *st, int u0, int u1, int v0, int v1)
{
    int shift = st->tex_mode == 0 ? 2 : st->tex_mode == 1 ? 1 : 0;
    int stale;

    if (u0 < 0 || u1 > 255 || st->tw_mask_x)
    {
        u0 = 0;
        u1 = 255;
    }
    if (v0 < 0 || v1 > 255 || st->tw_mask_y)
    {
        v0 = 0;
        v1 = 255;
    }
    stale = is_dirty(st->tpage_x + (u0 >> shift), st->tpage_y + v0, (u1 >> shift) - (u0 >> shift) + 1, v1 - v0 + 1);
    if (!stale && st->tex_mode < 2)
    {
        stale = is_dirty(st->clut_x, st->clut_y, st->tex_mode == 0 ? 16 : 256, 1);
    }
    if (stale)
    {
        sync_read();
    }
}

/* The game thread has the lock for a whole list of primitives: taking it for
 * each triangle took longer than some of them. */
static int drawing;
static unsigned list_no = 1; /* counts the lists */

void d3d_list(int on)
{
    if (on)
    {
        EnterCriticalSection(&lock);
        drawing = 1;
        flush();
        depth_old = 1;
        list_no++;
    }
    else
    {
        drawing = 0;
        LeaveCriticalSection(&lock);
    }
}

static void take_lock(void)
{
    if (!drawing)
    {
        EnterCriticalSection(&lock);
    }
}

static void give_lock(void)
{
    if (!drawing)
    {
        LeaveCriticalSection(&lock);
    }
}

/* ---- primitives -------------------------------------------------------------------- */

/* Room for `n` vertices drawn with `blend` inside st's draw area. */
static Vtx *alloc(const GpuState *st, int blend, int n)
{
    D3D11_RECT sc = vram_rect(st->clip_x0, st->clip_y0, st->clip_x1 - st->clip_x0 + 1, st->clip_y1 - st->clip_y0 + 1);
    Range *r;

    if (nverts + n > MAX_VERTS || nranges == MAX_RANGES)
    {
        flush();
    }
    r = nranges > 0 ? &ranges[nranges - 1] : NULL;
    if (r == NULL || r->blend != blend || memcmp(&r->scissor, &sc, sizeof(sc)) != 0)
    {
        r = &ranges[nranges++];
        r->start = nverts;
        r->count = 0;
        r->blend = blend;
        r->scissor = sc;
    }
    r->count += n;
    nverts += n;
    return &verts[nverts - n];
}

/* The passes a primitive needs; returns their count. */
static int passes(const GpuState *st, int pass[2], int blend[2])
{
    if (st->semi && (st->abr & 3) == 2)
    {
        if (st->textured)
        {
            pass[0] = 1;
            blend[0] = BLEND_DUAL;
            pass[1] = 2;
            blend[1] = BLEND_SUB;
            return 2;
        }
        pass[0] = 0;
        blend[0] = BLEND_SUB;
        return 1;
    }
    pass[0] = 0;
    blend[0] = BLEND_DUAL;
    return 1;
}

static void words(const GpuState *st, int pass, uint32_t w[3])
{
    uint32_t fl = (st->textured ? FL_TEXTURED : 0) | (st->raw ? FL_RAW : 0) | (st->semi ? FL_SEMI : 0) |
                  ((uint32_t)(st->abr & 3) << 3) | (st->dither ? FL_DITHER : 0) | (st->set_mask ? FL_SET_MASK : 0) |
                  ((uint32_t)pass << 7) | (st->textured && st->scroll_h ? FL_ROUND : 0);

    w[0] = (uint32_t)(st->tpage_x & 1023) | ((uint32_t)(st->tpage_y & 1023) << 10) | ((uint32_t)(st->tex_mode & 3) << 20) |
           (fl << 22);
    w[1] = (uint32_t)(st->clut_x & 1023) | ((uint32_t)(st->clut_y & 1023) << 10);
    w[2] = (uint32_t)(st->tw_mask_x & 255) | ((uint32_t)(st->tw_mask_y & 255) << 8) | ((uint32_t)(st->tw_off_x & 255) << 16) |
           ((uint32_t)(st->tw_off_y & 255) << 24);
}

static void put(Vtx *o, const uint32_t w[3], float x, float y, const GpuVertex *col, float u, float v)
{
    o->x = x;
    o->y = y;
    o->z = 1;
    o->r = col->r;
    o->g = col->g;
    o->b = col->b;
    o->u = u;
    o->v = v;
    o->tex = w[0];
    o->clut = w[1];
    o->twin = w[2];
    o->unit = 0;
    o->plane = 0;
    o->ox = x;
    o->oy = y;
}

/* The texels a primitive may use, for filtering: from..to in both directions. A
 * polygon's or rectangle's right and bottom edges are not drawn, so the last
 * texel is the one before `to`. A texture that goes round has its rows in place of the
 * limits in v: the first one and how many, and how far back it is, in 1/256. */
static void set_limits(const GpuState *st, Vtx *o, int n, int u0, int v0, int u1, int v1)
{
    int i;

    for (i = 0; i < n; i++)
    {
        o[i].lim[0] = (int16_t)u0;
        o[i].lim[1] = (int16_t)v0;
        o[i].lim[2] = (int16_t)(u1 > u0 ? u1 - 1 : u0);
        o[i].lim[3] = (int16_t)(v1 > v0 ? v1 - 1 : v0);
        if (st->textured && st->scroll_h)
        {
            o[i].lim[1] = (int16_t)(st->scroll_v | (st->scroll_h - 1) << 8);
            o[i].lim[3] = (int16_t)(st->scroll_back * 256);
        }
    }
}

/* Clips a bounding box to the draw area; returns 0 when nothing is left. */
static int clip_box(const GpuState *st, int *x0, int *y0, int *x1, int *y1)
{
    if (*x0 < st->clip_x0) *x0 = st->clip_x0;
    if (*y0 < st->clip_y0) *y0 = st->clip_y0;
    if (*x1 > st->clip_x1) *x1 = st->clip_x1;
    if (*y1 > st->clip_y1) *y1 = st->clip_y1;
    return *x0 <= *x1 && *y0 <= *y1;
}

#define MIN3(a, b, c) ((a) < (b) ? ((a) < (c) ? (a) : (c)) : ((b) < (c) ? (b) : (c)))
#define MAX3(a, b, c) ((a) > (b) ? ((a) > (c) ? (a) : (c)) : ((b) > (c) ? (b) : (c)))

/* Models do not always meet to the last bit: a corner of one may lie on another's
 * edge, rounded to a whole unit. Moves the edges of an exact triangle out by about
 * a unit, so that nothing shows between them. */
#define GROW_UNIT 220.0f /* a unit's size on the screen at a depth of 1 */
#define GROW_MAX 1.0f   /* of the PS1's pixels */
#define TURN(v) _mm_shuffle_ps(v, v, _MM_SHUFFLE(3, 0, 2, 1)) /* each corner's next one */
#define BACK(v) _mm_shuffle_ps(v, v, _MM_SHUFFLE(3, 1, 0, 2)) /* and the one before */

/* the three corners at once */
static void grow(Vtx *o)
{
    __m128 x = _mm_setr_ps(o[0].x, o[1].x, o[2].x, 0), y = _mm_setr_ps(o[0].y, o[1].y, o[2].y, 0);
    __m128 z = _mm_setr_ps(o[0].z, o[1].z, o[2].z, 1);
    /* the edge from each corner to the next: which way is out */
    __m128 dx = _mm_sub_ps(TURN(x), x), dy = _mm_sub_ps(TURN(y), y);
    __m128 len2 = _mm_add_ps(_mm_mul_ps(dx, dx), _mm_mul_ps(dy, dy));
    __m128 cross = _mm_sub_ps(_mm_mul_ps(dx, TURN(dy)), _mm_mul_ps(dy, TURN(dx)));
    __m128 out, nx, ny, px, py, by, d;
    float area = _mm_cvtss_f32(cross), move[4];

    if ((area < 0.01f && area > -0.01f) || (_mm_movemask_ps(_mm_cmplt_ps(len2, _mm_set1_ps(1e-12f))) & 7))
    {
        return;
    }
    out = _mm_div_ps(_mm_set1_ps(area > 0 ? 1.0f : -1.0f), _mm_sqrt_ps(len2));
    nx = _mm_mul_ps(dy, out);
    ny = _mm_mul_ps(dx, _mm_sub_ps(_mm_setzero_ps(), out));
    px = BACK(nx);
    py = BACK(ny);
    by = _mm_min_ps(_mm_max_ps(_mm_div_ps(_mm_set1_ps(GROW_UNIT), z), _mm_set1_ps(0.5f / scale)), _mm_set1_ps(GROW_MAX));
    d = _mm_add_ps(_mm_set1_ps(1), _mm_add_ps(_mm_mul_ps(px, nx), _mm_mul_ps(py, ny)));
    d = _mm_div_ps(by, _mm_max_ps(d, _mm_set1_ps(0.25f))); /* a sharp corner does not go far */
    _mm_storeu_ps(move, _mm_add_ps(x, _mm_mul_ps(_mm_add_ps(px, nx), d)));
    o[0].x = move[0];
    o[1].x = move[1];
    o[2].x = move[2];
    _mm_storeu_ps(move, _mm_add_ps(y, _mm_mul_ps(_mm_add_ps(py, ny), d)));
    o[0].y = move[0];
    o[1].y = move[1];
    o[2].y = move[2];
}

/* Some models have a see-through layer right on top of a solid one (the foam of So Cal's
 * wave). A solid triangle there, or one next to it, must keep its size: grown over its
 * neighbor it would wipe out a strip of the layer that is there already, a dark line, or get
 * a strip of the layer that comes later as well, a bright one. So before a batch is drawn,
 * those get their own size back (ox, oy).
 *
 * There are few layers and many solid triangles, so these are only told by some bits of
 * where their corners are, until those are the same as a layer's. */
#define LAYER_BITS 16
#define LAYER_SLOTS 16384 /* a power of 2 */
static struct
{
    int at; /* in verts */
    uint16_t bits[3];
} solids[MAX_VERTS / 3];
static int layers[MAX_VERTS / 3]; /* see-through triangles, in verts */
static int nsolids, nlayers;
static uint32_t may_be[(1 << LAYER_BITS) / 32]; /* a see-through one's corner has these bits */
static uint32_t beside[(1 << LAYER_BITS) / 32]; /* a layer's corner has, in this list */
static uint64_t beside_keys[LAYER_SLOTS];       /* those corners */
static int nbeside;
static unsigned beside_list;

#define BIT(set, n) ((set)[(n) >> 5] >> ((n) & 31) & 1)
#define SET_BIT(set, n) ((set)[(n) >> 5] |= 1u << ((n) & 31))

static __forceinline uint16_t corner_bits(const Vtx *o)
{
    return (uint16_t)((((uint32_t)_mm_cvtsi128_si32(_mm_castps_si128(_mm_load_ss(&o->ox))) * 0x9E3779B1u) ^
                       (uint32_t)_mm_cvtsi128_si32(_mm_castps_si128(_mm_load_ss(&o->oy)))) * 0x85EBCA77u >> (32 - LAYER_BITS));
}

static uint64_t corner_key(const Vtx *o)
{
    uint32_t w[3];
    uint64_t k;

    memcpy(&w[0], &o->ox, 4);
    memcpy(&w[1], &o->oy, 4);
    memcpy(&w[2], &o->z, 4);
    k = (w[0] | (uint64_t)w[1] << 32) * 0x9E3779B97F4A7C15u;
    k = ((k ^ k >> 29) + w[2]) * 0xBF58476D1CE4E5B9u;
    k ^= k >> 32;
    return k != 0 ? k : 1;
}

/* the same for the corners in any order */
static uint64_t triangle_key(const Vtx *o)
{
    return corner_key(&o[0]) + corner_key(&o[1]) + corner_key(&o[2]);
}

/* is it a layer's corner? With `add`, it is from now on */
static int beside_layer(uint64_t key, int add)
{
    int n = (int)(key & (LAYER_SLOTS - 1));

    for (; beside_keys[n] != 0; n = (n + 1) & (LAYER_SLOTS - 1))
    {
        if (beside_keys[n] == key)
        {
            return 1;
        }
    }
    if (add && nbeside < LAYER_SLOTS / 2)
    {
        beside_keys[n] = key;
        nbeside++;
    }
    return 0;
}

/* a triangle for the batch, whose vertices are at `o` */
static __forceinline void add_solid(Vtx *o)
{
    solids[nsolids].at = (int)(o - verts);
    solids[nsolids].bits[0] = corner_bits(&o[0]);
    solids[nsolids].bits[1] = corner_bits(&o[1]);
    solids[nsolids].bits[2] = corner_bits(&o[2]);
    nsolids++;
    grow(o);
}

static void add_layer(Vtx *o)
{
    layers[nlayers++] = (int)(o - verts);
}

/* The batch is about to be drawn. */
static void settle_layers(void)
{
    static struct
    {
        uint64_t key;
        int at;
    } seen[MAX_VERTS / 3 * 2 > 65536 ? 262144 : 65536]; /* the see-through ones, by triangle_key */
    const int slots = (int)(sizeof(seen) / sizeof(seen[0]));
    int i, k, n, size;

    if (beside_list != list_no)
    {
        beside_list = list_no;
        if (nbeside != 0)
        {
            memset(beside, 0, sizeof(beside));
            memset(beside_keys, 0, sizeof(beside_keys));
            nbeside = 0;
        }
    }
    if (nlayers != 0 && nsolids != 0)
    {
        for (size = 256; size < nlayers * 2 && size < slots; size *= 2)
        {
        }
        memset(seen, 0, size * sizeof(seen[0]));
        memset(may_be, 0, sizeof(may_be));
        for (i = 0; i < nlayers && i < slots / 2; i++)
        {
            const Vtx *o = &verts[layers[i]];
            uint64_t key = triangle_key(o);

            for (k = 0; k < 3; k++)
            {
                n = corner_bits(&o[k]);
                SET_BIT(may_be, n);
            }
            for (n = (int)(key & (size - 1)); seen[n].key != 0 && seen[n].key != key; n = (n + 1) & (size - 1))
            {
            }
            seen[n].key = key;
            seen[n].at = layers[i]; /* the last one there */
        }
        for (i = 0; i < nsolids; i++)
        {
            if (BIT(may_be, solids[i].bits[0]) && BIT(may_be, solids[i].bits[1]) && BIT(may_be, solids[i].bits[2]))
            {
                const Vtx *o = &verts[solids[i].at];
                uint64_t key = triangle_key(o);

                for (n = (int)(key & (size - 1)); seen[n].key != 0 && seen[n].key != key; n = (n + 1) & (size - 1))
                {
                }
                if (seen[n].key == key && seen[n].at > solids[i].at)
                {
                    for (k = 0; k < 3; k++)
                    {
                        SET_BIT(beside, solids[i].bits[k]);
                        beside_layer(corner_key(&o[k]), 1);
                    }
                }
            }
        }
    }
    if (nbeside != 0)
    {
        for (i = 0; i < nsolids; i++)
        {
            Vtx *o = &verts[solids[i].at];

            if ((BIT(beside, solids[i].bits[0]) && beside_layer(corner_key(&o[0]), 0)) ||
                (BIT(beside, solids[i].bits[1]) && beside_layer(corner_key(&o[1]), 0)) ||
                (BIT(beside, solids[i].bits[2]) && beside_layer(corner_key(&o[2]), 0)))
            {
                for (k = 0; k < 3; k++)
                {
                    o[k].x = o[k].ox;
                    o[k].y = o[k].oy;
                }
            }
        }
    }
    nsolids = nlayers = 0;
}

/* ---- the sky ---- */

/* The sky is one picture cut into tiles, and so are the hills around a level. A tile ends at one
 * texel and the next one begins at the one after it (63 and 64), and with filtering each kept to
 * its own: the tiles could be told apart. Here tiles of a picture that share a corner get the same
 * place in the picture there, and their texels may come from anywhere in it.
 *
 * Tiles outside the screen are not drawn, so which ones share a corner changes as the camera
 * turns, and the sky would tremble. The place that the most tiles agreed on is kept for each.
 *
 * The water of So Cal is the same, but its picture goes round in both directions (set_scroll). */
#define TILES 8192      /* triangles */
#define TILE_SLOTS 8192 /* a power of 2 */
#define TILE_GAP 2      /* texels */
#define TILE_FORGET 1000 /* ms without a sky: another level may have another picture there */
static int tiles[TILES], ntiles; /* where they are in verts */
static struct
{
    short u, w, h; /* of a picture that goes round: its first column, and its size (0: it does not) */
} tile_round[TILES];

typedef struct
{
    uint32_t key[5]; /* Vtx.tex, clut, twin, and the texels of the corners */
    int used, around;
    int count[3];
    float to[3][2];
    float u0, v0, u1, v1;
} KeptTile;
static KeptTile kept[TILE_SLOTS];
static int nkept;

static KeptTile *kept_tile(const Vtx *o)
{
    uint32_t key[5], h = 0;
    int i;

    key[0] = o->tex;
    key[1] = o->clut;
    key[2] = o->twin;
    key[3] = (uint32_t)o[0].u | (uint32_t)o[0].v << 8 | (uint32_t)o[1].u << 16 | (uint32_t)o[1].v << 24;
    key[4] = (uint32_t)o[2].u | (uint32_t)o[2].v << 8;
    for (i = 0; i < 5; i++)
    {
        h = (h ^ key[i]) * 0x9E3779B1u;
        h ^= h >> 15;
    }
    for (h &= TILE_SLOTS - 1; kept[h].used; h = (h + 1) & (TILE_SLOTS - 1))
    {
        if (memcmp(kept[h].key, key, sizeof(key)) == 0)
        {
            return &kept[h];
        }
    }
    memcpy(kept[h].key, key, sizeof(key));
    nkept++;
    return &kept[h]; /* a new one: used is 0 */
}

static int tile_of(int *up, int t)
{
    while (up[t] != t)
    {
        t = up[t] = up[up[t]];
    }
    return t;
}

static void join_tiles(void)
{
    static int first[TILE_SLOTS], next[TILES * 3], up[TILES];
    static float to[TILES * 3][2];
    static int counts[TILES * 3];
    static DWORD last;
    static struct
    {
        float u0, v0, u1, v1;
        int count, around;
    } sheet[TILES];
    static char around[TILES]; /* the picture goes on from its right side to its left */
    int i, j, k, n = ntiles;
    DWORD now;

    ntiles = 0;
    if (n < 2)
    {
        return;
    }
    now = GetTickCount();
    if (now - last > TILE_FORGET || nkept > TILE_SLOTS / 2)
    {
        memset(kept, 0, sizeof(kept));
        nkept = 0;
    }
    last = now;
    memset(first, -1, sizeof(first));
    memset(around, 0, sizeof(around));
    for (i = 0; i < n; i++)
    {
        up[i] = i;
    }
    for (i = 0; i < n * 3; i++)
    {
        const Vtx *a = &verts[tiles[i / 3] + i % 3];
        float w[3];
        uint32_t h[3], slot;

        w[0] = a->ox;
        w[1] = a->oy;
        w[2] = a->z;
        memcpy(h, w, sizeof(h));
        slot = ((h[0] * 0x9E3779B1u ^ h[1]) * 0x85EBCA77u ^ h[2]) * 0xC2B2AE3Du >> 19;
        next[i] = first[slot];
        first[slot] = i;
    }
    for (i = 0; i < n * 3; i++)
    {
        const Vtx *a = &verts[tiles[i / 3] + i % 3];
        float w[3], du = 0, dv = 0;
        uint32_t h[3], slot;
        int count = 0;

        w[0] = a->ox;
        w[1] = a->oy;
        w[2] = a->z;
        memcpy(h, w, sizeof(h));
        slot = ((h[0] * 0x9E3779B1u ^ h[1]) * 0x85EBCA77u ^ h[2]) * 0xC2B2AE3Du >> 19;
        for (j = first[slot]; j >= 0; j = next[j])
        {
            const Vtx *b = &verts[tiles[j / 3] + j % 3];
            float u = b->u - a->u, v = b->v - a->v;
            float w = tile_round[i / 3].w ? tile_round[i / 3].w : 256, h = tile_round[i / 3].h;
            int wraps = u > w / 2 || u < -w / 2;

            u -= u > w / 2 ? w : u < -w / 2 ? -w : 0;
            v -= v > h / 2 ? h : v < -h / 2 ? -h : 0;
            if (b->ox != a->ox || b->oy != a->oy || b->z != a->z || b->tex != a->tex || b->clut != a->clut ||
                b->twin != a->twin || u > TILE_GAP || u < -TILE_GAP || v > TILE_GAP || v < -TILE_GAP)
            {
                continue;
            }
            du += u;
            dv += v;
            count++;
            around[i / 3] |= wraps;
            up[tile_of(up, i / 3)] = tile_of(up, j / 3);
        }
        to[i][0] = a->u + du / count; /* it is there itself */
        to[i][1] = a->v + dv / count;
        counts[i] = count;
    }
    memset(sheet, 0, sizeof(sheet[0]) * n);
    for (i = 0; i < n; i++)
    {
        const Vtx *o = &verts[tiles[i]];
        int t = tile_of(up, i);

        for (k = 0; k < 3; k++)
        {
            if (sheet[t].count == 0 && k == 0)
            {
                sheet[t].u0 = sheet[t].u1 = o[k].u;
                sheet[t].v0 = sheet[t].v1 = o[k].v;
            }
            if (o[k].u < sheet[t].u0) sheet[t].u0 = o[k].u;
            if (o[k].u > sheet[t].u1) sheet[t].u1 = o[k].u;
            if (o[k].v < sheet[t].v0) sheet[t].v0 = o[k].v;
            if (o[k].v > sheet[t].v1) sheet[t].v1 = o[k].v;
        }
        sheet[t].count++;
        sheet[t].around |= around[i];
    }
    for (i = 0; i < n; i++)
    {
        Vtx *o = &verts[tiles[i]];
        int t = tile_of(up, i);
        KeptTile *kt = kept_tile(o);

        if (!kt->used)
        {
            kt->used = 1;
            kt->u0 = sheet[t].u0;
            kt->v0 = sheet[t].v0;
            kt->u1 = sheet[t].u1;
            kt->v1 = sheet[t].v1;
        }
        kt->around |= sheet[t].around;
        kt->u0 = min(kt->u0, sheet[t].u0);
        kt->v0 = min(kt->v0, sheet[t].v0);
        kt->u1 = max(kt->u1, sheet[t].u1);
        kt->v1 = max(kt->v1, sheet[t].v1);
        for (k = 0; k < 3; k++)
        {
            if (counts[i * 3 + k] > kt->count[k])
            {
                kt->count[k] = counts[i * 3 + k];
                kt->to[k][0] = to[i * 3 + k][0];
                kt->to[k][1] = to[i * 3 + k][1];
            }
        }
        if (kt->count[0] < 2 && kt->count[1] < 2 && kt->count[2] < 2)
        {
            continue; /* no tile next to it */
        }
        for (k = 0; k < 3; k++)
        {
            o[k].u = kt->to[k][0];
            o[k].v = kt->to[k][1];
            if (tile_round[i].w)
            {
                o[k].lim[0] = (int16_t)(kt->around ? tile_round[i].u : kt->u0);
                o[k].lim[2] = (int16_t)(kt->around ? tile_round[i].u - tile_round[i].w : kt->u1);
                continue; /* its rows go round anyway */
            }
            o[k].lim[0] = (int16_t)(kt->around ? -2 : kt->u0);
            o[k].lim[1] = (int16_t)kt->v0;
            o[k].lim[2] = (int16_t)(kt->around ? 257 : kt->u1);
            o[k].lim[3] = (int16_t)kt->v1;
        }
    }
}

void d3d_triangle(const GpuState *st, const GpuVertex *a, const GpuVertex *b, const GpuVertex *c)
{
    int64_t area = (int64_t)(b->x - a->x) * (c->y - a->y) - (int64_t)(b->y - a->y) * (c->x - a->x);
    int x0 = MIN3(a->x, b->x, c->x), x1 = MAX3(a->x, b->x, c->x) - 1;
    int y0 = MIN3(a->y, b->y, c->y), y1 = MAX3(a->y, b->y, c->y) - 1;
    int pass[2], blend[2], n, i;
    int front = 1; /* no corner is behind the camera, or right at it */

    if (st->exact)
    {
        front = a->ez >= 1 && b->ez >= 1 && c->ez >= 1;
    }
    if (st->exact && !front)
    {
        if (a->ez <= 0 && b->ez <= 0 && c->ez <= 0)
        {
            return;
        }
        x0 = y0 = 0;
        x1 = 1023;
        y1 = psx_vram_h - 1;
        area = 1;
    }
    else if (st->exact)
    {
        double fx0 = MIN3(a->ex, b->ex, c->ex), fx1 = MAX3(a->ex, b->ex, c->ex);
        double fy0 = MIN3(a->ey, b->ey, c->ey), fy1 = MAX3(a->ey, b->ey, c->ey);

        /* the pixels it may touch, cut to VRAM */
        x0 = fx0 < 0 ? 0 : fx0 > 1024 ? 1024 : (int)fx0;
        y0 = fy0 < 0 ? 0 : fy0 > psx_vram_h ? psx_vram_h : (int)fy0;
        x1 = fx1 < 0 ? -1 : fx1 > 1023 ? 1023 : (int)fx1;
        y1 = fy1 < 0 ? -1 : fy1 > psx_vram_h - 1 ? psx_vram_h - 1 : (int)fy1;
        area = 1;
    }
    if (area == 0 || !clip_box(st, &x0, &y0, &x1, &y1))
    {
        return;
    }
    take_lock();
    if (st->textured)
    {
        int v0 = MIN3(a->v, b->v, c->v), v1 = MAX3(a->v, b->v, c->v);

        if (st->scroll_h)
        {
            v0 = st->scroll_v;
            v1 = v0 + st->scroll_h - 1;
        }
        need_texels(st, MIN3(a->u, b->u, c->u), MAX3(a->u, b->u, c->u), v0, v1);
    }
    mark_dirty(x0, y0, x1 - x0 + 1, y1 - y0 + 1);
    n = passes(st, pass, blend);
    for (i = 0; i < n; i++)
    {
        uint32_t w[3];
        Vtx *o = alloc(st, blend[i], 3);

        words(st, pass[i], w);
        put(&o[0], w, (float)a->x, (float)a->y, a, a->u, a->v);
        put(&o[1], w, (float)b->x, (float)b->y, st->gouraud ? b : a, b->u, b->v);
        put(&o[2], w, (float)c->x, (float)c->y, st->gouraud ? c : a, c->u, c->v);
        if (st->exact)
        {
            const GpuVertex *in[3];
            int k;

            in[0] = a;
            in[1] = b;
            in[2] = c;
            for (k = 0; k < 3; k++)
            {
                o[k].x = in[k]->ex;
                o[k].y = in[k]->ey;
                o[k].z = in[k]->ez;
                o[k].unit = in[k]->es;
                o[k].plane = in[k]->plane;
                o[k].ox = o[k].x;
                o[k].oy = o[k].y;
            }
            depths += in[0]->es != 0;
            if (st->semi)
            {
                add_layer(o);
            }
            else if (front)
            {
                add_solid(o);
            }
        }
        set_limits(st, o, 3, MIN3(a->u, b->u, c->u), MIN3(a->v, b->v, c->v), MAX3(a->u, b->u, c->u), MAX3(a->v, b->v, c->v));
        if (psx_opt_filter && st->exact && st->textured && ntiles < TILES &&
            (st->scroll_h ? st->scroll_u >= 0 : a->es == 0))
        {
            tile_round[ntiles].u = (short)st->scroll_u;
            tile_round[ntiles].w = (short)(st->scroll_h ? st->scroll_w : 0);
            tile_round[ntiles].h = (short)st->scroll_h;
            tiles[ntiles++] = (int)(o - verts);
        }
    }
    give_lock();
}

static void quad(const GpuState *st, int blend, int pass, float x0, float y0, float x1, float y1, const GpuVertex *col,
                 float u0, float v0, float u1, float v1)
{
    uint32_t w[3];
    Vtx *o = alloc(st, blend, 6);

    words(st, pass, w);
    put(&o[0], w, x0, y0, col, u0, v0);
    put(&o[1], w, x1, y0, col, u1, v0);
    put(&o[2], w, x0, y1, col, u0, v1);
    put(&o[3], w, x1, y0, col, u1, v0);
    put(&o[4], w, x1, y1, col, u1, v1);
    put(&o[5], w, x0, y1, col, u0, v1);
    set_limits(st, o, 6, (int)u0, (int)v0, (int)u1, (int)v1);
}

void d3d_rect(const GpuState *st, int x, int y, int w, int h, const GpuVertex *c)
{
    int x0 = x, y0 = y, x1 = x + w - 1, y1 = y + h - 1;
    int pass[2], blend[2], n, i;
    float fx = (float)x, fy = (float)y;

    if (st->exact)
    { /* at a whole pixel of ours, for all of the picture's to be as wide */
        fx = floorf(c->ex * scale + 0.5f) / scale;
        fy = floorf(c->ey * scale + 0.5f) / scale;
        x0 = (int)floorf(fx);
        y0 = (int)floorf(fy);
        x1 = x0 + w;
        y1 = y0 + h;
    }
    if (w <= 0 || h <= 0 || !clip_box(st, &x0, &y0, &x1, &y1))
    {
        return;
    }
    EnterCriticalSection(&lock);
    if (st->textured)
    {
        need_texels(st, c->u, c->u + w - 1, c->v, c->v + h - 1);
    }
    mark_dirty(x0, y0, x1 - x0 + 1, y1 - y0 + 1);
    n = passes(st, pass, blend);
    for (i = 0; i < n; i++)
    {
        quad(st, blend[i], pass[i], fx, fy, fx + w, fy + h, c, c->u, c->v,
             (float)(c->u + w), (float)(c->v + h));
    }
    LeaveCriticalSection(&lock);
}

/* One quad per pixel, as render_soft.c steps it. */
void d3d_line(const GpuState *st, const GpuVertex *a, const GpuVertex *b)
{
    int dx = abs(b->x - a->x), dy = abs(b->y - a->y);
    int len = dx > dy ? dx : dy;
    int x0 = a->x < b->x ? a->x : b->x, x1 = a->x < b->x ? b->x : a->x;
    int y0 = a->y < b->y ? a->y : b->y, y1 = a->y < b->y ? b->y : a->y;
    int pass[2], blend[2], n, i, k;

    if (dx >= 1024 || dy >= 512 || !clip_box(st, &x0, &y0, &x1, &y1))
    {
        return;
    }
    EnterCriticalSection(&lock);
    mark_dirty(x0, y0, x1 - x0 + 1, y1 - y0 + 1);
    n = passes(st, pass, blend);
    for (i = 0; i <= len; i++)
    {
        GpuVertex p = *a;
        p.x = len ? a->x + (b->x - a->x) * i / len : a->x;
        p.y = len ? a->y + (b->y - a->y) * i / len : a->y;
        if (st->gouraud && len)
        {
            p.r = (uint8_t)(a->r + (b->r - a->r) * i / len);
            p.g = (uint8_t)(a->g + (b->g - a->g) * i / len);
            p.b = (uint8_t)(a->b + (b->b - a->b) * i / len);
        }
        if (p.x < st->clip_x0 || p.x > st->clip_x1 || p.y < st->clip_y0 || p.y > st->clip_y1)
        {
            continue;
        }
        for (k = 0; k < n; k++)
        {
            quad(st, blend[k], pass[k], (float)p.x, (float)p.y, (float)(p.x + 1), (float)(p.y + 1), &p, 0, 0, 0, 0);
        }
    }
    LeaveCriticalSection(&lock);
}

/* ---- transfers ---------------------------------------------------------------------- */

/* Calls fn for the up to four pieces of a rectangle that wraps at VRAM's
 * edges; ox, oy: the piece's offset inside the rectangle. */
typedef void (*PieceFn)(int x, int y, int w, int h, int ox, int oy, void *arg);

static void pieces(int x, int y, int w, int h, PieceFn fn, void *arg)
{
    int w0, h0;

    x &= 1023;
    y &= psx_vram_ymask;
    if (w > 1024) w = 1024;
    if (h > psx_vram_h) h = psx_vram_h;
    if (w <= 0 || h <= 0)
    {
        return;
    }
    w0 = w < 1024 - x ? w : 1024 - x;
    h0 = h < psx_vram_h - y ? h : psx_vram_h - y;
    fn(x, y, w0, h0, 0, 0, arg);
    if (w > w0)
    {
        fn(0, y, w - w0, h0, w0, 0, arg);
    }
    if (h > h0)
    {
        fn(x, 0, w0, h - h0, 0, h0, arg);
    }
    if (w > w0 && h > h0)
    {
        fn(0, 0, w - w0, h - h0, w0, h0, arg);
    }
}

static void fill_piece(int x, int y, int w, int h, int ox, int oy, void *arg)
{
    D3D11_RECT sc = vram_rect(x, y, w, h);

    (void)ox;
    (void)oy;
    (void)arg;
    run_pass(ps_fill, &sc);
    mark_dirty(x, y, w, h);
}

void d3d_fill(int x, int y, int w, int h, uint16_t color)
{
    Consts c;

    EnterCriticalSection(&lock);
    flush();
    memset(&c, 0, sizeof(c));
    c.col[0] = (float)(color & 31) / 31.0f;
    c.col[1] = (float)((color >> 5) & 31) / 31.0f;
    c.col[2] = (float)((color >> 10) & 31) / 31.0f;
    c.col[3] = (color & 0x8000) ? 1.0f : 0.0f;
    set_consts(&c);
    bind_target(vram_rtv, NULL, NULL, vram_w, vram_h);
    pieces(x, y, w, h, fill_piece, NULL);
    LeaveCriticalSection(&lock);
}

typedef struct
{
    const uint16_t *src;
    int pitch;
} LoadArg;

static void load_piece(int x, int y, int w, int h, int ox, int oy, void *arg)
{
    const LoadArg *la = (const LoadArg *)arg;
    D3D11_BOX box;
    D3D11_RECT sc = vram_rect(x, y, w, h);

    box.left = x;
    box.top = y;
    box.front = 0;
    box.right = x + w;
    box.bottom = y + h;
    box.back = 1;
    ID3D11DeviceContext_UpdateSubresource(ctx, (ID3D11Resource *)upload_tex, 0, &box, la->src + oy * la->pitch + ox,
                                          la->pitch * 2, 0);
    run_pass(ps_upload, &sc);
    mark_dirty(x, y, w, h);
}

void d3d_load(int x, int y, int w, int h, const uint16_t *src)
{
    Consts c;
    LoadArg la;

    EnterCriticalSection(&lock);
    flush();
    memset(&c, 0, sizeof(c));
    set_consts(&c);
    bind_target(vram_rtv, NULL, upload_srv, vram_w, vram_h);
    la.src = src;
    la.pitch = w;
    pieces(x, y, w, h, load_piece, &la);
    LeaveCriticalSection(&lock);
}

static void move_piece(int x, int y, int w, int h, int ox, int oy, void *arg)
{
    D3D11_RECT sc = vram_rect(x, y, w, h);

    (void)ox;
    (void)oy;
    (void)arg;
    run_pass(ps_move, &sc);
    mark_dirty(x, y, w, h);
}

void d3d_move(int sx, int sy, int dx, int dy, int w, int h)
{
    Consts c;

    EnterCriticalSection(&lock);
    flush();
    if (is_dirty(sx, sy, w > 1024 ? 1024 : w, h > psx_vram_h ? psx_vram_h : h))
    {
        sync_read();
    }
    memset(&c, 0, sizeof(c));
    c.rect[0] = dx - sx;
    c.rect[1] = dy - sy;
    set_consts(&c);
    bind_target(vram_rtv, read_srv, NULL, vram_w, vram_h);
    pieces(dx, dy, w, h, move_piece, NULL);
    LeaveCriticalSection(&lock);
}

/* VRAM, native, into readback_buf. */
static void readback(void)
{
    D3D11_MAPPED_SUBRESOURCE m;
    D3D11_RECT sc = {0, 0, 1024, psx_vram_h};
    ID3D11ShaderResourceView *srv;
    Consts c;
    int y;

    srv = whole_vram();
    memset(&c, 0, sizeof(c));
    set_consts(&c);
    bind_target(enc_rtv, srv, NULL, 1024, psx_vram_h);
    run_pass(ps_encode, &sc);
    ID3D11DeviceContext_CopyResource(ctx, (ID3D11Resource *)staging_tex, (ID3D11Resource *)enc_tex);
    if (SUCCEEDED(ID3D11DeviceContext_Map(ctx, (ID3D11Resource *)staging_tex, 0, D3D11_MAP_READ, 0, &m)))
    {
        for (y = 0; y < psx_vram_h; y++)
        {
            memcpy(&readback_buf[y * 1024], (const uint8_t *)m.pData + y * m.RowPitch, 2048);
        }
        ID3D11DeviceContext_Unmap(ctx, (ID3D11Resource *)staging_tex, 0);
    }
}

void d3d_store(int x, int y, int w, int h, uint16_t *dst)
{
    int i, j;

    EnterCriticalSection(&lock);
    readback();
    for (j = 0; j < h; j++)
    {
        for (i = 0; i < w; i++)
        {
            *dst++ = readback_buf[((y + j) & psx_vram_ymask) * 1024 + ((x + i) & 1023)];
        }
    }
    LeaveCriticalSection(&lock);
}

void d3d_scanout(uint32_t *dst, int dst_pitch, int x, int y, int w, int h, int rgb24)
{
    EnterCriticalSection(&lock);
    readback();
    render_convert(readback_buf, dst, dst_pitch, x, y, w, h, rgb24);
    LeaveCriticalSection(&lock);
}

/* ---- the window --------------------------------------------------------------------- */

static void release_back(void)
{
    if (back_rtv != NULL)
    {
        ID3D11DeviceContext_OMSetRenderTargets(ctx, 0, NULL, NULL);
        ID3D11RenderTargetView_Release(back_rtv);
        back_rtv = NULL;
    }
}

static int make_back(void)
{
    ID3D11Texture2D *back = NULL;
    HRESULT hr = IDXGISwapChain1_GetBuffer(swap, 0, &IID_ID3D11Texture2D, (void **)&back);

    if (SUCCEEDED(hr))
    {
        hr = ID3D11Device_CreateRenderTargetView(dev, (ID3D11Resource *)back, NULL, &back_rtv);
        ID3D11Texture2D_Release(back);
    }
    return SUCCEEDED(hr);
}

/* Whether the swap chain says when the screen can take one more picture (Windows 8.1). Present waits
 * for that by itself, but with the lock held, and the game cannot draw meanwhile. */
#define SWAP_FLAGS (swap_room != NULL ? DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT : 0)

static void ask_for_room(void)
{
    IDXGISwapChain2 *swap2 = NULL;

    if (SUCCEEDED(IDXGISwapChain1_QueryInterface(swap, &IID_IDXGISwapChain2, (void **)&swap2)))
    {
        if (SUCCEEDED(IDXGISwapChain2_SetMaximumFrameLatency(swap2, 2)))
        {
            swap_room = IDXGISwapChain2_GetFrameLatencyWaitableObject(swap2);
        }
        IDXGISwapChain2_Release(swap2);
    }
}

static void release_swap(void)
{
    if (swap_room != NULL)
    {
        CloseHandle(swap_room);
        swap_room = NULL;
    }
    IDXGISwapChain1_Release(swap);
    swap = NULL;
}

static int make_swap(HWND hwnd, int w, int h)
{
    static const DXGI_SWAP_EFFECT effects[] = {DXGI_SWAP_EFFECT_FLIP_DISCARD, DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL,
                                               DXGI_SWAP_EFFECT_DISCARD};
    IDXGIDevice *dxdev = NULL;
    IDXGIAdapter *adapter = NULL;
    IDXGIFactory2 *factory = NULL;
    DXGI_SWAP_CHAIN_DESC1 d;
    HRESULT hr = E_FAIL;
    int i, flip, room = 0;

    if (FAILED(ID3D11Device_QueryInterface(dev, &IID_IDXGIDevice, (void **)&dxdev)))
    {
        return 0;
    }
    if (SUCCEEDED(IDXGIDevice_GetAdapter(dxdev, &adapter)))
    {
        IDXGIAdapter_GetParent(adapter, &IID_IDXGIFactory2, (void **)&factory);
        IDXGIAdapter_Release(adapter);
    }
    IDXGIDevice_Release(dxdev);
    if (factory == NULL)
    {
        psx_log("d3d11: no DXGI 1.2 factory\n");
        return 0;
    }
    /* each effect with room asked for, then without; the last has no such thing */
    for (i = 0; i < 5 && FAILED(hr); i++)
    {
        flip = i < 4;
        room = flip && !(i & 1);
        memset(&d, 0, sizeof(d));
        d.Width = w;
        d.Height = h;
        d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        d.SampleDesc.Count = 1;
        d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        d.BufferCount = !flip ? 1 : psx_fps60 || room ? 3 : 2;
        d.SwapEffect = effects[i / 2];
        d.Flags = room ? DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT : 0;
        d.Scaling = DXGI_SCALING_STRETCH;
        hr = IDXGIFactory2_CreateSwapChainForHwnd(factory, (IUnknown *)dev, hwnd, &d, NULL, NULL, &swap);
    }
    if (SUCCEEDED(hr))
    {
        IDXGIDevice1 *dxdev1 = NULL;

        IDXGIFactory2_MakeWindowAssociation(factory, hwnd, DXGI_MWA_NO_ALT_ENTER | DXGI_MWA_NO_WINDOW_CHANGES);
        /* at most one frame queued for the screen, not three: less delay. With 60 a
         * second one more, or each would often wait for the one before */
        if (room)
        {
            ask_for_room();
        }
        else if (SUCCEEDED(ID3D11Device_QueryInterface(dev, &IID_IDXGIDevice1, (void **)&dxdev1)))
        {
            IDXGIDevice1_SetMaximumFrameLatency(dxdev1, psx_fps60 ? 2 : 1);
            IDXGIDevice1_Release(dxdev1);
        }
    }
    else
    {
        psx_log("d3d11: no swap chain (0x%08lx)\n", (unsigned long)hr);
        swap = NULL;
    }
    IDXGIFactory2_Release(factory);
    if (swap == NULL || !make_back())
    {
        return 0;
    }
    swap_hwnd = hwnd;
    swap_w = w;
    swap_h = h;
    return 1;
}

/* ROGUETRIP_HWSHOT=N: the window's picture at vblank N, as hwshot.bmp. N+K:
 * and the K shown after it, as hwshot1.bmp... N+K/E: two in a row every E
 * vblanks. They are written at the end, as that takes longer than a frame. */
#define SHOTS 64
static ID3D11Texture2D *shots[SHOTS];

static void write_shot(int n)
{
    ID3D11Texture2D *copy = shots[n];
    D3D11_TEXTURE2D_DESC d;
    D3D11_MAPPED_SUBRESOURCE m;
    char path[MAX_PATH], number[12] = "";
    BITMAPFILEHEADER fh;
    BITMAPINFOHEADER ih;
    FILE *f;
    UINT y;

    if (n > 0)
    {
        snprintf(number, sizeof(number), "%d", n);
    }
    snprintf(path, sizeof(path), "%shwshot%s.bmp", psx_base_dir(), number);
    f = fopen(path, "wb");
    if (f != NULL && SUCCEEDED(ID3D11DeviceContext_Map(ctx, (ID3D11Resource *)copy, 0, D3D11_MAP_READ, 0, &m)))
    {
        ID3D11Texture2D_GetDesc(copy, &d);
        memset(&fh, 0, sizeof(fh));
        memset(&ih, 0, sizeof(ih));
        fh.bfType = 0x4D42;
        fh.bfOffBits = sizeof(fh) + sizeof(ih);
        fh.bfSize = fh.bfOffBits + d.Width * d.Height * 4;
        ih.biSize = sizeof(ih);
        ih.biWidth = d.Width;
        ih.biHeight = -(LONG)d.Height;
        ih.biPlanes = 1;
        ih.biBitCount = 32;
        fwrite(&fh, sizeof(fh), 1, f);
        fwrite(&ih, sizeof(ih), 1, f);
        for (y = 0; y < d.Height; y++)
        {
            fwrite((const uint8_t *)m.pData + y * m.RowPitch, 4, d.Width, f);
        }
        ID3D11DeviceContext_Unmap(ctx, (ID3D11Resource *)copy, 0);
    }
    if (f != NULL)
    {
        fclose(f);
    }
    ID3D11Texture2D_Release(copy);
}

static void save_back(void)
{
    static int first = -1, more, every, taken;
    ID3D11Texture2D *back = NULL;
    D3D11_TEXTURE2D_DESC d;
    int i;

    if (first < 0)
    {
        first = 0;
        if (getenv("ROGUETRIP_HWSHOT") != NULL)
        {
            sscanf(getenv("ROGUETRIP_HWSHOT"), "%d+%d/%d", &first, &more, &every);
            more = more >= SHOTS ? SHOTS - 1 : more;
        }
    }
    if (first == 0 || psx_vblank_count < (uint32_t)first ||
        (every != 0 && taken % 2 == 0 && psx_vblank_count < (uint32_t)(first + taken / 2 * every)) ||
        FAILED(IDXGISwapChain1_GetBuffer(swap, 0, &IID_ID3D11Texture2D, (void **)&back)))
    {
        return;
    }
    ID3D11Texture2D_GetDesc(back, &d);
    d.Usage = D3D11_USAGE_STAGING;
    d.BindFlags = 0;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    d.MiscFlags = 0;
    if (SUCCEEDED(ID3D11Device_CreateTexture2D(dev, &d, NULL, &shots[taken])))
    {
        ID3D11DeviceContext_CopyResource(ctx, (ID3D11Resource *)shots[taken], (ID3D11Resource *)back);
        psx_log("shot %d at %.1f ms\n", taken, psx_time() * 1000);
        taken++;
    }
    ID3D11Texture2D_Release(back);
    if (more-- == 0)
    {
        for (i = 0; i < taken; i++)
        {
            write_shot(i);
        }
        first = 0;
    }
}

/* F12: the part of the window's picture with the game in it, to shot.c. */
static void take_shot(int x, int y, int w, int h)
{
    ID3D11Texture2D *back = NULL, *copy = NULL;
    D3D11_TEXTURE2D_DESC d;
    D3D11_MAPPED_SUBRESOURCE m;
    HRESULT hr = IDXGISwapChain1_GetBuffer(swap, 0, &IID_ID3D11Texture2D, (void **)&back);

    if (SUCCEEDED(hr))
    {
        ID3D11Texture2D_GetDesc(back, &d);
        d.Usage = D3D11_USAGE_STAGING;
        d.BindFlags = 0;
        d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        d.MiscFlags = 0;
        hr = ID3D11Device_CreateTexture2D(dev, &d, NULL, &copy);
    }
    if (SUCCEEDED(hr))
    {
        ID3D11DeviceContext_CopyResource(ctx, (ID3D11Resource *)copy, (ID3D11Resource *)back);
        hr = ID3D11DeviceContext_Map(ctx, (ID3D11Resource *)copy, 0, D3D11_MAP_READ, 0, &m);
    }
    if (SUCCEEDED(hr))
    {
        psx_shot_take((const uint8_t *)m.pData + y * m.RowPitch + x * 4, m.RowPitch, w, h);
        ID3D11DeviceContext_Unmap(ctx, (ID3D11Resource *)copy, 0);
    }
    else
    {
        psx_log("d3d11: no screenshot (0x%08lx)\n", (unsigned long)hr);
        psx_shot_take(NULL, 0, 0, 0); /* no more tries */
    }
    if (copy != NULL)
    {
        ID3D11Texture2D_Release(copy);
    }
    if (back != NULL)
    {
        ID3D11Texture2D_Release(back);
    }
}

void d3d_present(void *window, int on, int x, int y, int w, int h, int rgb24)
{
    static const float black[4] = {0, 0, 0, 1};
    HWND hwnd = (HWND)window;
    RECT rc;
    int cw, ch, vx = 0, vy = 0, vw, vh;

    if (!GetClientRect(hwnd, &rc) || rc.right <= 0 || rc.bottom <= 0)
    {
        return; /* minimised */
    }
    vw = cw = rc.right;
    vh = ch = rc.bottom;
    if (swap != NULL && swap_hwnd == hwnd && swap_room != NULL && psx_opt_vsync)
    {
        static int late;

        /* The queue is full after the game or the screen was held up, and at 60 a second on both sides it would
         * stay so. This picture is left out instead. Not many in a row, if Windows should not say when. */
        if (WaitForSingleObject(swap_room, 0) != WAIT_OBJECT_0 && ++late < 8)
        {
            return;
        }
        late = 0;
    }
    EnterCriticalSection(&lock);
    flush();
    if (swap != NULL && swap_hwnd != hwnd)
    {
        release_back();
        release_swap();
    }
    if (swap == NULL)
    {
        if (!make_swap(hwnd, cw, ch))
        {
            LeaveCriticalSection(&lock);
            return;
        }
    }
    else if (cw != swap_w || ch != swap_h)
    {
        release_back();
        if (FAILED(IDXGISwapChain1_ResizeBuffers(swap, 0, cw, ch, DXGI_FORMAT_UNKNOWN, SWAP_FLAGS)) || !make_back())
        {
            LeaveCriticalSection(&lock);
            return;
        }
        swap_w = cw;
        swap_h = ch;
    }
    ID3D11DeviceContext_ClearRenderTargetView(ctx, back_rtv, black);
    if (on && w > 0 && h > 0)
    {
        ID3D11ShaderResourceView *srv = whole_vram();
        D3D11_RECT sc;
        Consts c;

        psx_fit(cw, ch, w, h, &vx, &vy, &vw, &vh);
        memset(&c, 0, sizeof(c));
        c.misc[1] = rgb24;
        c.rect[0] = x;
        c.rect[1] = y;
        c.rect[2] = w;
        c.rect[3] = h;
        c.vp[0] = (float)vx;
        c.vp[1] = (float)vy;
        c.vp[2] = (float)vw;
        c.vp[3] = (float)vh;
        set_consts(&c);
        bind_target(back_rtv, srv, NULL, cw, ch);
        sc.left = vx;
        sc.top = vy;
        sc.right = vx + vw;
        sc.bottom = vy + vh;
        run_pass(ps_present, &sc);
    }
    save_back();
    if (psx_shot_asked())
    {
        take_shot(vx, vy, vw, vh);
    }
    IDXGISwapChain1_Present(swap, psx_opt_vsync ? 1 : 0, 0);
    LeaveCriticalSection(&lock);
}
