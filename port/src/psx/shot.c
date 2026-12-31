/*
 * shot.c: F12 saves the game's picture, as large as the window shows it, to
 * screenshots\roguetrip_<date>_<time>.png next to the game.
 *
 * The window's thread asks (psx_shot_ask); the renderer that shows the next
 * picture hands it over. It is packed and written on a thread of its own, as
 * that takes longer than a frame.
 */
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <objbase.h>
#include <wincodec.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "psx_internal.h"

typedef struct
{
    uint32_t *pixels;
    int w, h;
    SYSTEMTIME when;
} Shot;

static volatile LONG asked, writing;

void psx_shot_ask(void)
{
    InterlockedExchange(&asked, 1);
}

int psx_shot_asked(void)
{
    return asked;
}

/* XRGB to the 24-bit BGR of the file, in place. */
static void pack(Shot *s)
{
    const uint32_t *from = s->pixels;
    uint8_t *to = (uint8_t *)s->pixels;
    int n = s->w * s->h;

    while (n-- > 0)
    {
        uint32_t c = *from++;

        *to++ = (uint8_t)c;
        *to++ = (uint8_t)(c >> 8);
        *to++ = (uint8_t)(c >> 16);
    }
}

static HRESULT write_png(const WCHAR *path, const Shot *s)
{
    IWICImagingFactory *factory = NULL;
    IWICStream *stream = NULL;
    IWICBitmapEncoder *encoder = NULL;
    IWICBitmapFrameEncode *frame = NULL;
    WICPixelFormatGUID format = GUID_WICPixelFormat24bppBGR;
    UINT pitch = s->w * 3;
    HRESULT hr = CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory,
                                  (void **)&factory);

    if (SUCCEEDED(hr))
        hr = IWICImagingFactory_CreateStream(factory, &stream);
    if (SUCCEEDED(hr))
        hr = IWICStream_InitializeFromFilename(stream, path, GENERIC_WRITE);
    if (SUCCEEDED(hr))
        hr = IWICImagingFactory_CreateEncoder(factory, &GUID_ContainerFormatPng, NULL, &encoder);
    if (SUCCEEDED(hr))
        hr = IWICBitmapEncoder_Initialize(encoder, (IStream *)stream, WICBitmapEncoderNoCache);
    if (SUCCEEDED(hr))
        hr = IWICBitmapEncoder_CreateNewFrame(encoder, &frame, NULL);
    if (SUCCEEDED(hr))
        hr = IWICBitmapFrameEncode_Initialize(frame, NULL);
    if (SUCCEEDED(hr))
        hr = IWICBitmapFrameEncode_SetSize(frame, s->w, s->h);
    if (SUCCEEDED(hr))
        hr = IWICBitmapFrameEncode_SetPixelFormat(frame, &format);
    if (SUCCEEDED(hr) && !IsEqualGUID(&format, &GUID_WICPixelFormat24bppBGR))
        hr = E_FAIL;
    if (SUCCEEDED(hr))
        hr = IWICBitmapFrameEncode_WritePixels(frame, s->h, pitch, pitch * s->h, (BYTE *)s->pixels);
    if (SUCCEEDED(hr))
        hr = IWICBitmapFrameEncode_Commit(frame);
    if (SUCCEEDED(hr))
        hr = IWICBitmapEncoder_Commit(encoder);
    if (frame != NULL)
        IWICBitmapFrameEncode_Release(frame);
    if (encoder != NULL)
        IWICBitmapEncoder_Release(encoder);
    if (stream != NULL)
        IWICStream_Release(stream);
    if (factory != NULL)
        IWICImagingFactory_Release(factory);
    return hr;
}

static DWORD WINAPI write_thread(LPVOID arg)
{
    Shot *s = (Shot *)arg;
    char path[MAX_PATH + 64];
    WCHAR wide[MAX_PATH + 64];
    HRESULT hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);

    if (SUCCEEDED(hr))
    {
        pack(s);
        snprintf(path, sizeof(path), "%sscreenshots", psx_base_dir());
        CreateDirectoryA(path, NULL);
        snprintf(path, sizeof(path), "%sscreenshots\\roguetrip_%04d%02d%02d_%02d%02d%02d_%03d.png", psx_base_dir(),
                 s->when.wYear, s->when.wMonth, s->when.wDay, s->when.wHour, s->when.wMinute, s->when.wSecond,
                 s->when.wMilliseconds);
        MultiByteToWideChar(CP_ACP, 0, path, -1, wide, MAX_PATH + 64);
        hr = write_png(wide, s);
        CoUninitialize();
        if (SUCCEEDED(hr))
        {
            psx_log("screenshot: %s\n", path);
        }
        else
        {
            DeleteFileW(wide); /* what there is of it */
        }
    }
    if (FAILED(hr))
    {
        psx_log("screenshot: cannot save it (0x%08lx)\n", (unsigned long)hr);
    }
    free(s->pixels);
    free(s);
    InterlockedDecrement(&writing);
    return 0;
}

void psx_shot_take(const void *pixels, int pitch, int w, int h)
{
    Shot *s;
    HANDLE thread = NULL;
    int y;

    InterlockedExchange(&asked, 0);
    if (w <= 0 || h <= 0)
    {
        return;
    }
    s = (Shot *)malloc(sizeof(*s));
    if (s != NULL)
    {
        s->pixels = (uint32_t *)malloc((size_t)w * h * 4);
        if (s->pixels != NULL)
        {
            for (y = 0; y < h; y++)
            {
                memcpy(s->pixels + y * w, (const uint8_t *)pixels + y * pitch, w * 4);
            }
            s->w = w;
            s->h = h;
            GetLocalTime(&s->when);
            InterlockedIncrement(&writing);
            thread = CreateThread(NULL, 0, write_thread, s, 0, NULL);
            if (thread != NULL)
            {
                CloseHandle(thread);
                return;
            }
            InterlockedDecrement(&writing);
            free(s->pixels);
        }
        free(s);
    }
    psx_log("screenshot: out of memory\n");
}

void psx_shot_finish(void)
{
    int i;

    for (i = 0; writing && i < 300; i++)
    {
        Sleep(10);
    }
}
