/*
 * Zerfallen prototype harness
 *
 * Runs the core engine on a WAV file in Schwung-realistic conditions:
 * 44.1 kHz, stereo, 128-frame blocks, with an int16 round-trip at the
 * block boundary (same quantization the real audio_fx path has).
 *
 * Usage:
 *   ./zf_proto in.wav out.wav [options]
 *   ./zf_proto --tone out.wav [options]        (generate internal test input)
 *
 * Options:
 *   --feed SEC      seconds of input fed into the loop (default: whole file)
 *   --tail SEC      seconds of silence appended after feed (default 120)
 *   --len SEC       loop length (default 8)
 *   --fb F          feedback 0..1.05 (default 0.98)
 *   --age F         aging 0..1 (default 0.15)
 *   --drive F       drive 0..1 (default 0.1)
 *   --mix F         wet mix 0..1 (default 1.0)
 *   --no-int16      skip the int16 round trip (pure float reference)
 *
 * Prints per-generation full-loop RMS in dB so you can watch the decay
 * curve without opening an editor. The listening test: does it die
 * beautifully, or just get muddy?
 */

#define DR_WAV_IMPLEMENTATION
#include "dr_wav.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#include "../src/dsp/zerfallen_core.h"

#define BLOCK 128

static float parse_f(const char *v) { return (float)atof(v); }

int main(int argc, char **argv) {
    const char *in_path = NULL, *out_path = NULL;
    int gen_tone = 0;
    float feed_sec = -1.0f, tail_sec = 120.0f;
    float len = 8.0f, fb = 0.98f, age = 0.15f, drive = 0.1f, mix = 1.0f;
    int int16_rt = 1;

    /* positional + flags */
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--tone")) gen_tone = 1;
        else if (!strcmp(argv[i], "--feed"))  feed_sec = parse_f(argv[++i]);
        else if (!strcmp(argv[i], "--tail"))  tail_sec = parse_f(argv[++i]);
        else if (!strcmp(argv[i], "--len"))   len   = parse_f(argv[++i]);
        else if (!strcmp(argv[i], "--fb"))    fb    = parse_f(argv[++i]);
        else if (!strcmp(argv[i], "--age"))   age   = parse_f(argv[++i]);
        else if (!strcmp(argv[i], "--drive")) drive = parse_f(argv[++i]);
        else if (!strcmp(argv[i], "--mix"))   mix   = parse_f(argv[++i]);
        else if (!strcmp(argv[i], "--no-int16")) int16_rt = 0;
        else if (!in_path && !gen_tone) in_path = argv[i];
        else if (!out_path) out_path = argv[i];
    }
    if (!out_path || (!in_path && !gen_tone)) {
        fprintf(stderr, "usage: zf_proto in.wav out.wav [opts] | zf_proto --tone out.wav [opts]\n");
        return 1;
    }

    /* ---- load or synthesize input (stereo float @ 44.1k) ---- */
    float *input = NULL;
    drwav_uint64 in_frames = 0;

    if (gen_tone) {
        /* 4 s of a soft harmonic chord burst w/ slow tremolo — decent
         * stand-in for "8 bars of something harmonic" */
        in_frames = ZF_SAMPLE_RATE * 4;
        input = calloc(in_frames * 2, sizeof(float));
        const float f0[4] = { 220.0f, 277.18f, 329.63f, 415.30f }; /* A, C#, E, G# */
        for (drwav_uint64 n = 0; n < in_frames; n++) {
            float t = (float)n / ZF_SAMPLE_RATE;
            float env = expf(-t * 0.6f) * (0.7f + 0.3f * sinf(2*M_PI*0.8f*t));
            float v = 0.f;
            for (int k = 0; k < 4; k++)
                for (int h = 1; h <= 8; h++)   /* harmonic series: give AGE something to eat */
                    v += sinf(2*M_PI*f0[k]*h*t) / (4.0f * h * 1.7f);
            input[2*n]   = v * env * 0.5f;
            input[2*n+1] = v * env * 0.5f * (0.9f + 0.1f*sinf(2*M_PI*0.3f*t));
        }
        if (feed_sec < 0) feed_sec = 4.0f;
    } else {
        unsigned ch, sr;
        drwav_uint64 fr;
        float *raw = drwav_open_file_and_read_pcm_frames_f32(in_path, &ch, &sr, &fr, NULL);
        if (!raw) { fprintf(stderr, "failed to read %s\n", in_path); return 1; }
        if (sr != ZF_SAMPLE_RATE)
            fprintf(stderr, "warning: input is %u Hz, engine assumes 44100 (no resampling)\n", sr);
        in_frames = fr;
        input = calloc(fr * 2, sizeof(float));
        for (drwav_uint64 n = 0; n < fr; n++) {
            float l = raw[n*ch];
            float r = (ch > 1) ? raw[n*ch+1] : l;
            input[2*n] = l; input[2*n+1] = r;
        }
        drwav_free(raw, NULL);
        if (feed_sec < 0) feed_sec = (float)fr / ZF_SAMPLE_RATE;
    }

    /* ---- engine ---- */
    zf_state_t zf;
    if (zf_init(&zf)) { fprintf(stderr, "alloc failed\n"); return 1; }
    zf_set_loop_len_sec(&zf, len);
    zf_set_feedback(&zf, fb);
    zf_set_age(&zf, age);
    zf_set_drive(&zf, drive);
    zf_set_mix(&zf, mix);
    zf_set_record(&zf, 1);
    zf.monitor_input = 1;

    drwav_uint64 feed_frames = (drwav_uint64)(feed_sec * ZF_SAMPLE_RATE);
    if (feed_frames > in_frames) feed_frames = in_frames;
    drwav_uint64 tail_frames = (drwav_uint64)(tail_sec * ZF_SAMPLE_RATE);
    drwav_uint64 total = feed_frames + tail_frames;

    float *outbuf = calloc(total * 2, sizeof(float));
    float blk_in[BLOCK*2], blk_out[BLOCK*2];
    int16_t blk_i16[BLOCK*2];

    fprintf(stderr, "len=%.2fs fb=%.3f age=%.2f drive=%.2f mix=%.2f | feed %.1fs + tail %.1fs%s\n",
            len, fb, age, drive, mix, feed_sec, tail_sec, int16_rt ? "" : " (float ref)");

    drwav_uint64 done = 0;
    int last_sec = -1;
    while (done < total) {
        int n = (int)((total - done) < BLOCK ? (total - done) : BLOCK);
        memset(blk_in, 0, sizeof(blk_in));
        for (int i = 0; i < n; i++) {
            drwav_uint64 src = done + i;
            if (src < feed_frames) {
                blk_in[2*i]   = input[2*src];
                blk_in[2*i+1] = input[2*src+1];
            }
        }

        if (done == feed_frames || (done < feed_frames && done + n >= feed_frames)) {
            zf_set_record(&zf, done + n > feed_frames ? 0 : 1);
        }
        if (done >= feed_frames) zf_set_record(&zf, 0);

        if (int16_rt) {
            /* int16 round trip on input, process, round trip on output —
             * mirrors the audio_fx in-place int16 block */
            for (int i = 0; i < n*2; i++) {
                float v = blk_in[i];
                v = v > 1.f ? 1.f : (v < -1.f ? -1.f : v);
                blk_i16[i] = (int16_t)lrintf(v * 32767.f);
                blk_in[i] = blk_i16[i] / 32768.f;
            }
            zf_process(&zf, blk_in, blk_out, n);
            for (int i = 0; i < n*2; i++) {
                float v = blk_out[i];
                v = v > 1.f ? 1.f : (v < -1.f ? -1.f : v);
                blk_i16[i] = (int16_t)lrintf(v * 32767.f);
                blk_out[i] = blk_i16[i] / 32768.f;
            }
        } else {
            zf_process(&zf, blk_in, blk_out, n);
        }

        memcpy(outbuf + done*2, blk_out, (size_t)n*2*sizeof(float));
        done += n;

        if ((int)zf.generation != last_sec) {   /* per-generation: scan full loop */
            last_sec = (int)zf.generation;
            double acc = 0.0;
            for (int f = 0; f < zf.loop_len; f++) {
                acc += (double)zf.buf[2*f]*zf.buf[2*f] + (double)zf.buf[2*f+1]*zf.buf[2*f+1];
            }
            float db = 20.f * log10f((float)sqrt(acc / (zf.loop_len*2)) + 1e-9f);
            fprintf(stderr, "t=%5.1fs  gen=%4u  loop=%7.2f dB %s\n",
                    (float)done/ZF_SAMPLE_RATE, zf.generation, db,
                    done < feed_frames ? "[feeding]" : "");
            if (db < -80.f && done > feed_frames) {
                fprintf(stderr, "loop fully decayed, stopping early\n");
                total = done;
            }
        }
    }

    /* ---- write ---- */
    drwav_data_format fmt = {
        .container = drwav_container_riff,
        .format = DR_WAVE_FORMAT_IEEE_FLOAT,
        .channels = 2, .sampleRate = ZF_SAMPLE_RATE, .bitsPerSample = 32
    };
    drwav w;
    if (!drwav_init_file_write(&w, out_path, &fmt, NULL)) {
        fprintf(stderr, "failed to open %s for write\n", out_path); return 1;
    }
    drwav_write_pcm_frames(&w, done, outbuf);
    drwav_uninit(&w);
    fprintf(stderr, "wrote %s (%.1f s)\n", out_path, (float)done / ZF_SAMPLE_RATE);

    free(outbuf); free(input); zf_free(&zf);
    return 0;
}
