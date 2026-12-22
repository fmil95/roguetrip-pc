/*
 * spu.h: the voice-level sound interface.
 *
 * libsnd (and later XA/CD audio) talks to sound hardware only through
 * these calls. spu.c implements them by emulating the PS1 SPU (sound RAM,
 * ADPCM voices, ADSR, reverb); a native mixer that decodes the VAB samples
 * up front could implement the same calls without touching libsnd.
 *
 * Units are the PS1's: addresses are byte offsets in the 512 KB sound RAM,
 * pitch is 0x1000 = 44100 Hz, volumes are 0..0x3FFF, ADSR words are the
 * SPU register format.
 */
#ifndef PSX_SPU_H
#define PSX_SPU_H

#include <stdint.h>

#define SPU_VOICES   24
#define SPU_RAM_SIZE 0x80000

void spu_init(void);
/* Copies ADPCM data into sound RAM. */
void spu_upload(uint32_t addr, const void *data, uint32_t size);
/* Allocates sound RAM for samples (first fit); returns the address or 0. */
uint32_t spu_alloc(uint32_t size);
void spu_free(uint32_t addr);

void spu_voice_set_start(int voice, uint32_t addr);
void spu_voice_set_pitch(int voice, uint16_t pitch);
void spu_voice_set_volume(int voice, int16_t left, int16_t right);
void spu_voice_set_adsr(int voice, uint16_t adsr1, uint16_t adsr2);
void spu_voice_set_reverb(int voice, int on);
void spu_voice_key_on(int voice);
void spu_voice_key_off(int voice);
/* Nonzero while the voice is sounding (envelope not finished). */
int spu_voice_active(int voice);
/* Nonzero once the voice is keyed off or silent. */
int spu_voice_releasing(int voice);

void spu_set_master_volume(int16_t left, int16_t right);
/* Reverb: libspu's mode (0 = off, 1 = room .. 9 = pipe), which also clears
 * the work area; on/off (the SPU's reverb master enable); the output depth,
 * 0..0x7FFF. */
void spu_set_reverb_mode(int mode);
void spu_set_reverb_enable(int on);
void spu_set_reverb_depth(int16_t left, int16_t right);

/* CD audio input (decoded XA, later CD-DA): stereo frames at `rate` Hz. */
void spu_cd_input(const int16_t *frames, int count, int rate);
void spu_cd_flush(void);
void spu_set_cd_volume(int16_t left, int16_t right); /* 0..0x7FFF */
void spu_set_cd_mute(int mute);

/* Output: renders stereo 16-bit frames at 44100 Hz. */
void spu_render(int16_t *out, int frames);

#endif /* PSX_SPU_H */
