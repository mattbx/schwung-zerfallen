/*
 * Zerfallen core — see zerfallen_core.h for the concept.
 *
 * Signal flow per frame (per channel):
 *
 *      input ──────────────────────────────┐ (record gate)
 *                                          ▼
 *   ┌─► read loop[pos] ──► AGE (LP→HP) ──► DRIVE (softclip) ──► DC block
 *   │                                                              │
 *   │                                  × feedback                  │
 *   └── write loop[pos] ◄──────────────────────────────────────────┘
 *
 *      out = dry·(1−mix) + loopread·mix, through the safety limiter.
 *
 * The aging filters sit INSIDE the feedback path, so their effect
 * compounds per generation: with age=0.15, pass 1 barely dulls the
 * highs; pass 40 has eaten them entirely. That compounding IS the
 * instrument.
 *
 * Realtime safety: zf_process allocates nothing, takes no locks, and
 * calls no I/O. All allocation happens in zf_init.
 */

#include "zerfallen_core.h"

#include <stdlib.h>
#include <string.h>
#include <math.h>

/* ------------------------------------------------------------------ */
/* helpers                                                              */

static inline float clampf(float v, float lo, float hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

/* one-pole coefficient for a given cutoff (Hz) */
static inline float onepole_coef(float hz) {
    float x = expf(-2.0f * (float)M_PI * hz / (float)ZF_SAMPLE_RATE);
    return clampf(x, 0.0f, 0.9999f);
}

/* cubic soft clip: odd, monotonic, C1 at the rails.
 * Maps input ±1.5 → output ±1; transparent for small signals. */
static inline float softclip15(float x) {
    if (x >=  1.5f) return  1.0f;
    if (x <= -1.5f) return -1.0f;
    float t = x / 1.5f;                 /* t in [-1,1] */
    return t * (1.5f - 0.5f * t * t);   /* 1.5t - 0.5t^3, maps ±1 -> ±1 */
}

/* ------------------------------------------------------------------ */
/* aging coefficient recompute                                          */

static void recompute_age(zf_state_t *s) {
    /* age maps to a pair of corner frequencies for the per-generation
     * LP and HP in the feedback path.
     *
     *   age = 0.0  → LP 20 kHz, HP 5 Hz    (transparent; decay is pure fb)
     *   age = 1.0  → LP ~1.2 kHz, HP ~300 Hz (aggressive band-narrowing)
     *
     * Exponential mapping so the musical action is spread across the knob.
     * Remember: this is applied EVERY generation, so even small ages
     * compound dramatically over minutes.
     */
    float a = clampf(s->age, 0.0f, 1.0f);
    float lp_hz = 20000.0f * powf(1200.0f / 20000.0f, a);  /* 20k → 1.2k */
    float hp_hz = 5.0f * powf(300.0f / 5.0f, a);           /* 5   → 300  */
    s->lp_coef = onepole_coef(lp_hz);
    s->hp_coef = onepole_coef(hp_hz);
}

/* ------------------------------------------------------------------ */
/* lifecycle                                                            */

int zf_init(zf_state_t *s) {
    memset(s, 0, sizeof(*s));
    s->buf = (float *)calloc((size_t)ZF_MAX_LOOP_SAMPLES * 2, sizeof(float));
    if (!s->buf) return -1;

    s->loop_len_sec = 8.0f;
    s->loop_len     = (int)(8.0f * ZF_SAMPLE_RATE);
    s->pending_len  = s->loop_len;
    s->feedback     = 0.95f;
    s->age          = 0.15f;
    s->drive        = 0.1f;
    s->mix          = 0.5f;
    s->record       = 1;
    s->monitor_input= 1;

    s->fb_sm = s->feedback;
    s->mix_sm = s->mix;
    s->drive_sm = s->drive;

    recompute_age(s);
    return 0;
}

void zf_free(zf_state_t *s) {
    free(s->buf);
    s->buf = NULL;
}

void zf_clear(zf_state_t *s) {
    if (!s->buf) return;
    memset(s->buf, 0, (size_t)ZF_MAX_LOOP_SAMPLES * 2 * sizeof(float));
    memset(s->age_lp, 0, sizeof(s->age_lp));
    memset(s->age_hp, 0, sizeof(s->age_hp));
    memset(s->dc_x1, 0, sizeof(s->dc_x1));
    memset(s->dc_y1, 0, sizeof(s->dc_y1));
    s->pos = 0;
    s->xfade_remain = 0;
    s->generation = 0;
    s->loop_rms = 0.0f;
}

/* ------------------------------------------------------------------ */
/* setters                                                              */

void zf_set_loop_len_sec(zf_state_t *s, float sec) {
    sec = clampf(sec, 0.1f, (float)ZF_MAX_LOOP_SEC);
    s->loop_len_sec = sec;
    int len = (int)(sec * ZF_SAMPLE_RATE);
    if (len < 64) len = 64;
    if (len > ZF_MAX_LOOP_SAMPLES) len = ZF_MAX_LOOP_SAMPLES;
    /* applied in zf_process via crossfaded head jump */
    s->pending_len = len;
}

void zf_set_feedback(zf_state_t *s, float fb) {
    s->feedback = clampf(fb, 0.0f, 1.05f);
}

void zf_set_age(zf_state_t *s, float age) {
    s->age = clampf(age, 0.0f, 1.0f);
    recompute_age(s);
}

void zf_set_drive(zf_state_t *s, float drive) {
    s->drive = clampf(drive, 0.0f, 1.0f);
}

void zf_set_mix(zf_state_t *s, float mix) {
    s->mix = clampf(mix, 0.0f, 1.0f);
}

void zf_set_record(zf_state_t *s, int on) {
    s->record = on ? 1 : 0;
}

/* ------------------------------------------------------------------ */
/* process                                                              */

void zf_process(zf_state_t *s, const float *in, float *out, int frames) {
    if (!s->buf) { if (out != in) memcpy(out, in, (size_t)frames * 2 * sizeof(float)); return; }

    /* smoothing coefficients (~10 ms) */
    const float sm = 0.0023f;

    /* apply pending length change: crossfaded jump when the request differs */
    if (s->pending_len != s->loop_len && s->xfade_remain == 0) {
        s->old_pos = s->pos;
        s->old_len = s->loop_len;
        s->loop_len = s->pending_len;
        if (s->pos >= s->loop_len) s->pos = 0;
        s->xfade_remain = ZF_XFADE_SAMPLES;
    }

    float rms_acc = 0.0f;

    for (int i = 0; i < frames; i++) {
        s->fb_sm    += sm * (s->feedback - s->fb_sm);
        s->mix_sm   += sm * (s->mix      - s->mix_sm);
        s->drive_sm += sm * (s->drive    - s->drive_sm);

        float dry_l = in[2 * i];
        float dry_r = in[2 * i + 1];

        /* --- read loop (with crossfade from old head after a jump) --- */
        float rd_l = s->buf[2 * s->pos];
        float rd_r = s->buf[2 * s->pos + 1];

        if (s->xfade_remain > 0) {
            float w_new = 1.0f - (float)s->xfade_remain / (float)ZF_XFADE_SAMPLES;
            /* equal-power */
            float g_new = sinf(w_new * (float)M_PI_2);
            float g_old = cosf(w_new * (float)M_PI_2);
            float ol = s->buf[2 * s->old_pos];
            float or_ = s->buf[2 * s->old_pos + 1];
            rd_l = rd_l * g_new + ol * g_old;
            rd_r = rd_r * g_new + or_ * g_old;
            s->old_pos++;
            if (s->old_pos >= s->old_len) s->old_pos = 0;
            s->xfade_remain--;
        }

        /* --- feedback / degradation path (per channel) --- */
        float fb_in[2] = { rd_l * s->fb_sm, rd_r * s->fb_sm };
        float fb_out[2];
        for (int ch = 0; ch < 2; ch++) {
            float x = fb_in[ch];

            /* AGE: one-pole LP */
            s->age_lp[ch] = x + s->lp_coef * (s->age_lp[ch] - x);
            x = s->age_lp[ch];

            /* AGE: one-pole HP (x minus LP of x) */
            s->age_hp[ch] = x + s->hp_coef * (s->age_hp[ch] - x);
            x = x - s->age_hp[ch];

            /* DRIVE: pre-gain into soft clip with exact small-signal
             * unity makeup (softclip15 has slope 1 at 0). Inside a
             * feedback loop any net gain >1 turns the loop into an
             * oscillator, so drive shapes peaks but never adds level;
             * feedback + age are the only things that set decay. */
            float g = 1.0f + s->drive_sm * 3.0f;
            x = softclip15(x * g) / g;

            /* DC blocker: y = x - x1 + R*y1 */
            float y = x - s->dc_x1[ch] + 0.995f * s->dc_y1[ch];
            s->dc_x1[ch] = x;
            s->dc_y1[ch] = y;

            fb_out[ch] = y;
        }

        /* --- write: degraded feedback + (gated) input --- */
        float wr_l = fb_out[0] + (s->record ? dry_l : 0.0f);
        float wr_r = fb_out[1] + (s->record ? dry_r : 0.0f);
        /* hard bound the buffer contents — the loop can never store >|2| */
        s->buf[2 * s->pos]     = clampf(wr_l, -2.0f, 2.0f);
        s->buf[2 * s->pos + 1] = clampf(wr_r, -2.0f, 2.0f);

        /* --- output mix + safety limiter --- */
        float wet_l = rd_l, wet_r = rd_r;
        float mon = s->monitor_input ? 1.0f : 0.0f;
        float o_l = dry_l * (1.0f - s->mix_sm) * mon + wet_l * s->mix_sm;
        float o_r = dry_r * (1.0f - s->mix_sm) * mon + wet_r * s->mix_sm;

        for (int ch = 0; ch < 2; ch++) {
            float v = ch ? o_r : o_l;
            float a = fabsf(v);
            /* fast-attack, slow-release peak envelope */
            if (a > s->lim_env[ch]) s->lim_env[ch] += 0.5f  * (a - s->lim_env[ch]);
            else                    s->lim_env[ch] += 0.001f * (a - s->lim_env[ch]);
            float gain = (s->lim_env[ch] > 0.95f) ? 0.95f / s->lim_env[ch] : 1.0f;
            v *= gain;
            /* absolute final bound */
            v = clampf(v, -0.999f, 0.999f);
            if (ch) o_r = v; else o_l = v;
        }

        out[2 * i]     = o_l;
        out[2 * i + 1] = o_r;

        rms_acc += wet_l * wet_l + wet_r * wet_r;

        /* advance */
        s->pos++;
        if (s->pos >= s->loop_len) {
            s->pos = 0;
            s->generation++;
        }
    }

    /* smoothed loop RMS for UI metering */
    float block_rms = sqrtf(rms_acc / (float)(frames * 2));
    s->loop_rms += 0.05f * (block_rms - s->loop_rms);
}
