/*
 * Zerfallen — destructive/generational loop degradation engine
 *
 * Pure DSP core: no plugin API, no I/O. Shared between the desktop
 * prototype harness (proto/harness.c) and the Schwung audio_fx wrapper
 * (zerfallen.c).
 *
 * Concept: a feedback looper whose feedback path IS a degradation chain.
 * Every generation through the loop is re-filtered, re-saturated, and
 * re-damaged. Decay is irreversible — the Basinski / Disintegration
 * Loops model, not a tape-machine emulation.
 *
 * v0.1 scope: looper core + aging (generational LP/HP creep) + drive
 * saturation + DC block + always-on safety limiter.
 * v0.1.1: load pre-recorded WAV as source; wet-only mix when loaded.
 * v0.2: warp / dropout / dust; variable-speed read; source scanning.
 *
 * Audio: 44100 Hz, stereo, block-based float processing. The wrapper
 * converts int16 <-> float at block boundaries.
 */

#ifndef ZERFALLEN_CORE_H
#define ZERFALLEN_CORE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ZF_SAMPLE_RATE   44100
#define ZF_MAX_LOOP_SEC  60
#define ZF_MAX_LOOP_SAMPLES (ZF_SAMPLE_RATE * ZF_MAX_LOOP_SEC)
#define ZF_XFADE_SAMPLES 512   /* equal-power crossfade on head jumps (~11.6 ms) */

typedef struct {
    /* ---- user parameters (write via zf_set_*, all clamped) ---- */
    float loop_len_sec;   /* 0.1 .. 60.0 */
    float feedback;       /* 0.0 .. 1.05  (>1 = regeneration; limiter contains it) */
    float age;            /* 0.0 .. 1.0   corner creep amount per generation */
    float drive;          /* 0.0 .. 1.0   loop-path saturation */
    float mix;            /* 0.0 .. 1.0   dry/wet */
    int   record;         /* 0/1 gate: input feeds the loop */
    int   monitor_input;  /* 0/1: pass dry input to output (default 1) */

    /* ---- v0.1.1: source-file state ----
     * When set, the loop was populated from a loaded WAV rather than
     * live capture. Wet-only output mode kicks in (dry monitor forced
     * off) so the mix knob works against the loop, not against silence.
     * Cleared automatically when record turns on or clear fires.
     */
    int   has_source_file;

    /* ---- internal state ---- */
    float *buf;           /* interleaved stereo ring, ZF_MAX_LOOP_SAMPLES frames */
    int    loop_len;      /* current loop length in frames */
    int    pending_len;   /* requested length; applied at loop boundary w/ xfade */
    int    pos;           /* play/write head, frames */

    /* crossfade state for head jumps (length change / clear) */
    int    xfade_remain;
    int    old_pos;
    int    old_len;

    /* aging filters: per-channel one-pole LP + one-pole HP in the fb path */
    float  age_lp[2];
    float  age_hp[2];     /* HP realized as x - LP(x); this is the LP state */
    float  lp_coef;       /* recomputed when age changes */
    float  hp_coef;

    /* DC blocker state (per channel) */
    float  dc_x1[2], dc_y1[2];

    /* safety limiter envelope (per channel) */
    float  lim_env[2];

    /* smoothed params (avoid zipper) */
    float  fb_sm, mix_sm, drive_sm;

    /* metering / introspection */
    float  loop_rms;      /* smoothed RMS of loop signal (for UI decay meter) */
    uint32_t generation;  /* rough generation counter (loop wraps) */
} zf_state_t;

/* lifecycle */
int  zf_init(zf_state_t *s);      /* allocates buffer; returns 0 on success */
void zf_free(zf_state_t *s);
void zf_clear(zf_state_t *s);     /* erase loop contents (crossfaded to silence) */

/* parameter setters (clamp + recompute coefficients) */
void zf_set_loop_len_sec(zf_state_t *s, float sec);
void zf_set_feedback(zf_state_t *s, float fb);
void zf_set_age(zf_state_t *s, float age);
void zf_set_drive(zf_state_t *s, float drive);
void zf_set_mix(zf_state_t *s, float mix);
void zf_set_record(zf_state_t *s, int on);

/* v0.1.1: load pre-decoded samples into the loop buffer.
 * samples: interleaved float, `channels` channels, `frames` frames per channel.
 * The core stays dep-free — the wrapper handles WAV decoding and hands us
 * ready-to-write float data. Mono is duplicated to stereo; excess channels
 * discarded (L,R only). Content longer than ZF_MAX_LOOP_SAMPLES is truncated.
 * On return: loop_len = frames (clamped), record forced off, has_source_file=1,
 * aging/DC/limiter state cleared, playhead at 0.
 */
void zf_load_samples(zf_state_t *s, const float *samples, int frames, int channels);

/* process: in/out interleaved stereo float, frames per call arbitrary
 * (Schwung uses 128). in may equal out. */
void zf_process(zf_state_t *s, const float *in, float *out, int frames);

#ifdef __cplusplus
}
#endif

#endif /* ZERFALLEN_CORE_H */
