/*
 * Zerfallen — Schwung audio_fx plugin wrapper (API v2)
 *
 * Thin adapter: int16 block <-> float, param string plumbing, state
 * serialization. All DSP lives in zerfallen_core.c, which is shared
 * with the desktop prototype (proto/harness.c).
 *
 * Chain-host note: audio FX shared libraries must be named
 * <module-id>.so → zerfallen.so (see docs/MODULES.md in schwung).
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#include "audio_fx_api_v2.h"
#include "zerfallen_core.h"

#define BLOCK_MAX 256

typedef struct {
    zf_state_t zf;
    float fbuf[BLOCK_MAX * 2];
    const host_api_v1_t *host;
} zerfallen_t;

static const host_api_v1_t *g_host = NULL;

/* ------------------------------------------------------------------ */

static void *create_instance(const char *module_dir, const char *config_json) {
    (void)module_dir; (void)config_json;
    zerfallen_t *p = (zerfallen_t *)calloc(1, sizeof(zerfallen_t));
    if (!p) return NULL;
    if (zf_init(&p->zf) != 0) { free(p); return NULL; }
    p->host = g_host;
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
    else if (!strcmp(key, "state")) {
        /* CSV round-trip with get_param("state"): len,fb,age,drive,mix,record */
        float len, fb, age, drive, mix; int rec;
        if (sscanf(val, "%f,%f,%f,%f,%f,%d", &len, &fb, &age, &drive, &mix, &rec) == 6) {
            zf_set_loop_len_sec(z, len);
            zf_set_feedback(z, fb);
            zf_set_age(z, age);
            zf_set_drive(z, drive);
            zf_set_mix(z, mix);
            zf_set_record(z, rec);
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
    else if (!strcmp(key, "loop_db")) {
        float db = 20.0f * log10f(z->loop_rms + 1e-9f);
        n = snprintf(buf, buf_len, "%.1f", db);
    }
    else if (!strcmp(key, "generation")) n = snprintf(buf, buf_len, "%u", z->generation);
    else if (!strcmp(key, "state"))
        n = snprintf(buf, buf_len, "%.3f,%.3f,%.3f,%.3f,%.3f,%d",
                     z->loop_len_sec, z->feedback, z->age, z->drive, z->mix, z->record);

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
