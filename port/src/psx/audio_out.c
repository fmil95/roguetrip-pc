/*
 * audio_out.c: the sound card. A thread keeps a few waveOut buffers queued
 * and fills each one from spu_render as the device returns it.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>
#include <stdio.h>
#include <stdlib.h>

#include "psx_internal.h"
#include "spu.h"

#define RATE    44100
#define FRAMES  512 /* per buffer: 11.6 ms */
#define BUFFERS 6

static HWAVEOUT device;
static HANDLE done_event;
static WAVEHDR headers[BUFFERS];
static int16_t samples[BUFFERS][FRAMES * 2];
static FILE *capture; /* ROGUETRIP_WAV=<path>: also writes the output there */
static uint32_t captured;

static void capture_header(void)
{
    uint32_t h[11] = {0x46464952, 36 + captured * 4, 0x45564157, 0x20746D66, 16, 0x00020001, RATE, RATE * 4,
                      0x00100004, 0x61746164, captured * 4};
    fseek(capture, 0, SEEK_SET);
    fwrite(h, 4, 11, capture);
    fseek(capture, 0, SEEK_END);
}

static void fill(int i)
{
    spu_render(samples[i], FRAMES);
    if (capture != NULL)
    {
        fwrite(samples[i], 4, FRAMES, capture);
        captured += FRAMES;
        if (captured % (RATE / 2) < FRAMES)
        {
            capture_header();
            fflush(capture);
        }
    }
}

static DWORD WINAPI audio_thread(LPVOID unused)
{
    int i;

    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    for (i = 0; i < BUFFERS; i++)
    {
        fill(i);
        waveOutWrite(device, &headers[i], sizeof(WAVEHDR));
    }
    for (;;)
    {
        WaitForSingleObject(done_event, INFINITE);
        for (i = 0; i < BUFFERS; i++)
        {
            if (headers[i].dwFlags & WHDR_DONE)
            {
                headers[i].dwFlags &= ~WHDR_DONE;
                fill(i);
                waveOutWrite(device, &headers[i], sizeof(WAVEHDR));
            }
        }
    }
}

void psx_audio_start(void)
{
    WAVEFORMATEX fmt;
    int i;

    memset(&fmt, 0, sizeof(fmt));
    fmt.wFormatTag = WAVE_FORMAT_PCM;
    fmt.nChannels = 2;
    fmt.nSamplesPerSec = RATE;
    fmt.wBitsPerSample = 16;
    fmt.nBlockAlign = 4;
    fmt.nAvgBytesPerSec = RATE * 4;
    if (getenv("ROGUETRIP_WAV") != NULL)
    {
        capture = fopen(getenv("ROGUETRIP_WAV"), "wb");
        if (capture != NULL)
        {
            capture_header();
        }
    }
    done_event = CreateEventA(NULL, FALSE, FALSE, NULL);
    if (waveOutOpen(&device, WAVE_MAPPER, &fmt, (DWORD_PTR)done_event, 0, CALLBACK_EVENT) != MMSYSERR_NOERROR)
    {
        psx_log("audio: no output device, running silent\n");
        return;
    }
    for (i = 0; i < BUFFERS; i++)
    {
        memset(&headers[i], 0, sizeof(WAVEHDR));
        headers[i].lpData = (LPSTR)samples[i];
        headers[i].dwBufferLength = sizeof(samples[i]);
        waveOutPrepareHeader(device, &headers[i], sizeof(WAVEHDR));
    }
    CreateThread(NULL, 0, audio_thread, NULL, 0, NULL);
    psx_log("audio: 44100 Hz stereo, %d ms buffering\n", BUFFERS * FRAMES * 1000 / RATE);
}
