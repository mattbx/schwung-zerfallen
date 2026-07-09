/*
 * Zerfallen — Schwung audio_fx plugin wrapper (API v2)
 *
 * Thin adapter: int16 block <-> float, param string plumbing, state
 * serialization. All DSP lives in zerfallen_core.c, which is shared
 * with the desktop prototype (proto/harness.c).
 *
 * Chain-host note: audio FX shared libraries must be named
 * <module-id>.so → zerfallen.so (see docs/MODULES.md in schwung).
 *
 * v0.1.1 adds source-file loading via the `filepath` chain_param type.
 * WAV decoding uses vendored dr_wav (single-header, MIT-0 / public domain).
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

/* dr_wav — public domain single-header WAV decoder.
 * Fetched into src/dsp/ by scripts/build.sh (and by proto/Makefile).
 * We leave STDIO enabled (default) so drwav_open_file_and_read_pcm_frames_f32
 * is available — the header guards on the mere presence of DR_WAV_NO_STDIO,
 * not its value, so we must not define it at all. */
#define DR_WAV_IMPLEMENTATION
#include "dr_wav.h"

#include "audio_fx_api_v2.h"
#include "zerfallen_core.h"

#define BLOCK_MAX 256

typedef struct {
    zf_state_t zf;
    float fbuf[BLOCK_MAX * 2];
    const host_api_v1_t *host;
    char  source_file[512];   /* last-loaded file path, for state persistence */
} zerfallen_t;

static const host_api_v1_t *g_host = NULL;

/* ------------------------------------------------------------------ */
/* WAV loader                                                           */

/* Load a WAV file into the loop buffer. Handles arbitrary sample rate
 * via naive linear resampling (fine for sound-design use; if the source
 * is 44.1k it's a direct copy). Returns 0 on success, non-zero on error. */
static int load_wav_into_zf(zerfallen_t *p, const char *path) {
    if (!p || !path || !*path) return -1;

    unsigned int channels = 0;
    unsigned int sample_rate = 0;
    drwav_uint64 total_frames = 0;
    float *pcm = drwav_open_file_and_read_pcm_frames_f32(
        path, &channels, &sample_rate, &total_frames, NULL);
    if (!pcm || total_frames == 0 || channels == 0) {
        if (pcm) drwav_free(pcm, NULL);
        if (g_host && g_host->log) g_host->log("zerfallen: wav load failed");
        return -2;
    }

    /* Resample if needed. Move's sample rate is fixed at 44100 — most
     * user samples will already match. Linear interp is fine for what
     * this module does (the audio is about to be repeatedly degraded
     * anyway; a fancy resampler would be wasted budget). */
    const int target_sr = ZF_SAMPLE_RATE;
    float *decoded = pcm;
    drwav_uint64 decoded_frames = total_frames;

    if ((int)sample_rate != target_sr) {
        double ratio = (double)target_sr / (double)sample_rate;
        drwav_uint64 out_frames = (drwav_uint64)((double)total_frames * ratio);
        if (out_frames > (drwav_uint64)ZF_MAX_LOOP_SAMPLES)
            out_frames = ZF_MAX_LOOP_SAMPLES;

        float *resampled = (float *)malloc((size_t)out_frames * channels * sizeof(float));
        if (!resampled) { drwav_free(pcm, NULL); return -3; }

        for (drwav_uint64 f = 0; f < out_frames; f++) {
            double src_pos = (double)f / ratio;
            drwav_uint64 i0 = (drwav_uint64)src_pos;
            drwav_uint64 i1 = i0 + 1;
            if (i1 >= total_frames) i1 = total_frames - 1;
            double frac = src_pos - (double)i0;
            for (unsigned int ch = 0; ch < channels; ch++) {
                float a = pcm[i0 * channels + ch];
                float b = pcm[i1 * channels + ch];
                resampled[f * channels + ch] = (float)(a + (b - a) * frac);
            }
        }
        drwav_free(pcm, NULL);
        decoded = resampled;
        decoded_frames = out_frames;
    }

    /* Clamp to max loop length before handing off. */
    if (decoded_frames > (drwav_uint64)ZF_MAX_LOOP_SAMPLES)
        decoded_frames = ZF_MAX_LOOP_SAMPLES;

    zf_load_samples(&p->zf, decoded, (int)decoded_frames, (int)channels);

    if (decoded == pcm) drwav_free(pcm, NULL);
    else                free(decoded);

    if (g_host && g_host->log) g_host->log("zerfallen: wav loaded");
    return 0;
}

/* ------------------------------------------------------------------ */

static void *create_instance(const char *module_dir, const char *config_json) {
    (void)module_dir; (void)config_json;
    zerfallen_t *p = (zerfallen_t *)calloc(1, sizeof(zerfallen_t));
    if (!p) return NULL;
    if (zf_init(&p->zf) != 0) { free(p); return NULL; }
    p->host = g_host;
    p->source_file[0] = '\0';
    if (g_host && g_host->log) g_host->log("zerfallen: instance created");
    return p;
}

static void destroy_instance(void *instance) {
    zerfallen_t *p = (zerfallen_t *)instance;
    if (!p) return;
    zf_free(&p->zf);
    free(p);
}

static void process_block(void *instance, int16_t *audio_inout, int frames) {
    zerfallen_t *p = (zerfallen_t *)instance;
    if (!p || frames <= 0 || frames > BLOCK_MAX) return;

    for (int i = 0; i < frames * 2; i++)
        p->fbuf[i] = (float)audio_inout[i] / 32768.0f;

    zf_process(&p->zf, p->fbuf, p->fbuf, frames);

    for (int i = 0; i < frames * 2; i++) {
        float v = p->fbuf[i];
        v = v > 0.999f ? 0.999f : (v < -0.999f ? -0.999f : v);
        audio_inout[i] = (int16_t)lrintf(v * 32767.0f);
    }
}

/* ------------------------------------------------------------------ */

static void set_param(void *instance, const char *key, const char *val) {
    zerfallen_t *p = (zerfallen_t *)instance;
    if (!p || !key || !val) return;
    zf_state_t *z = &p->zf;

    if      (!strcmp(key, "length"))   zf_set_loop_len_sec(z, (float)atof(val));
    else if (!strcmp(key, "feedback")) zf_set_feedback(z, (float)atof(val));
    else if (!strcmp(key, "age"))      zf_set_age(z, (float)atof(val));
    else if (!strcmp(key, "drive"))    zf_set_drive(z, (float)atof(val));
    else if (!strcmp(key, "mix"))      zf_set_mix(z, (float)atof(val));
    else if (!strcmp(key, "record"))   zf_set_record(z, atoi(val) != 0 || !strcmp(val, "On"));
    else if (!strcmp(key, "clear"))    { if (atoi(val) != 0) zf_clear(z); }
    else if (!strcmp(key, "source_file")) {
        /* Empty string clears the loaded file (returns to live-input mode
         * without wiping the buffer — user might want to keep what they had). */
        if (!*val) {
            p->source_file[0] = '\0';
            p->zf.has_source_file = 0;
        } else {
            strncpy(p->source_file, val, sizeof(p->source_file) - 1);
            p->source_file[sizeof(p->source_file) - 1] = '\0';
            load_wav_into_zf(p, val);
        }
    }
    else if (!strcmp(key, "state")) {
        /* CSV round-trip with get_param("state"):
         *   len,fb,age,drive,mix,record,has_src|source_file
         * Trailing source_file field is optional for backwards compat
         * with pre-0.1.1 saved state. Path may contain commas — we use
         * the pipe as a separator so scanf can grab the rest as one field. */
        float len, fb, age, drive, mix; int rec, has_src;
        char src[512] = {0};
        int n = sscanf(val, "%f,%f,%f,%f,%f,%d,%d|%511[^\n]",
                       &len, &fb, &age, &drive, &mix, &rec, &has_src, src);
        if (n >= 6) {
            zf_set_loop_len_sec(z, len);
            zf_set_feedback(z, fb);
            zf_set_age(z, age);
            zf_set_drive(z, drive);
            zf_set_mix(z, mix);
            zf_set_record(z, rec);
        }
        if (n >= 8 && has_src && src[0]) {
            /* Restore the loaded file. If it's missing on disk, we quietly
             * fall back to whatever's in the buffer (silence, since we
             * just did zf_set_* above without touching it). */
            strncpy(p->source_file, src, sizeof(p->source_file) - 1);
            p->source_file[sizeof(p->source_file) - 1] = '\0';
            load_wav_into_zf(p, src);
        }
    }
}

static int get_param(void *instance, const char *key, char *buf, int buf_len) {
    zerfallen_t *p = (zerfallen_t *)instance;
    if (!p || !key || !buf || buf_len <= 0) return -1;
    zf_state_t *z = &p->zf;
    int n = -1;

    if      (!strcmp(key, "length"))   n = snprintf(buf, buf_len, "%.2f", z->loop_len_sec);
    else if (!strcmp(key, "feedback")) n = snprintf(buf, buf_len, "%.3f", z->feedback);
    else if (!strcmp(key, "age"))      n = snprintf(buf, buf_len, "%.3f", z->age);
    else if (!strcmp(key, "drive"))    n = snprintf(buf, buf_len, "%.3f", z->drive);
    else if (!strcmp(key, "mix"))      n = snprintf(buf, buf_len, "%.3f", z->mix);
    else if (!strcmp(key, "record"))   n = snprintf(buf, buf_len, "%d", z->record);
    else if (!strcmp(key, "clear"))    n = snprintf(buf, buf_len, "0");
    else if (!strcmp(key, "source_file")) n = snprintf(buf, buf_len, "%s", p->source_file);
    else if (!strcmp(key, "loop_db")) {
        float db = 20.0f * log10f(z->loop_rms + 1e-9f);
        n = snprintf(buf, buf_len, "%.1f", db);
    }
    else if (!strcmp(key, "generation")) n = snprintf(buf, buf_len, "%u", z->generation);
    else if (!strcmp(key, "state"))
        n = snprintf(buf, buf_len, "%.3f,%.3f,%.3f,%.3f,%.3f,%d,%d|%s",
                     z->loop_len_sec, z->feedback, z->age, z->drive, z->mix,
                     z->record, z->has_source_file, p->source_file);

    return (n >= 0 && n < buf_len) ? n : -1;
}

/* on_midi: NULL for v0.1. v0.2+ derives tempo from 0xF8 MIDI clock for
 * synced loop lengths (see palette.c for the 24ppqn pattern). */

static audio_fx_api_v2_t api = {
    .api_version      = AUDIO_FX_API_VERSION_2,
    .create_instance  = create_instance,
    .destroy_instance = destroy_instance,
    .process_block    = process_block,
    .set_param        = set_param,
    .get_param        = get_param,
    .on_midi          = NULL,
};

audio_fx_api_v2_t *move_audio_fx_init_v2(const host_api_v1_t *host) {
    g_host = host;
    return &api;
}
