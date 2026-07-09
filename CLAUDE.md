# Zerfallen

Instructions for Claude Code / Cursor when working with this repository.

Zerfallen (German: "to disintegrate, fall apart" — sibling to *Schwung*) is a
Schwung audio_fx module for Ableton Move: a **destructive, generational loop
degradation instrument**. A feedback looper whose feedback path IS a
degradation chain — every generation through the loop is re-filtered,
re-saturated, and re-damaged, and the decay is irreversible. The Basinski
*Disintegration Loops* model: a process, not a tape-machine emulation.

Conceptual sibling of the Norns script "Disintegrate" (softcut-based, separate
project). Norns thinking *informs* this but does not define it — this is a
from-scratch C engine designed for Schwung's constraints.

## Positioning (why this exists)

The Schwung catalog already has: Magneto (tape looper), PALETTE (reorderable
FX + feedback), Ambiotica (rolling looper chain), Tapescam/CHOWTape
(degradation color). Zerfallen's differentiator is **compounding generational
loss in the feedback path** — nothing in the catalog is a disintegration
*process*. Do not drift toward tape emulation; drift toward process music.

Inspiration (not spec): Recurse by lese (docs.lese.io/Plugins/recurse/) —
feedback loop containing effects. We deliberately simplify its reorderable
4-effect chain to placement toggles (see Roadmap).

## Architecture

```
zerfallen/
  proto/                 # Desktop prototype harness (native macOS/Linux)
    harness.c            # WAV in/out, 128-frame blocks, int16 round-trip
    Makefile             # `make` → ./zf_proto (auto-fetches dr_wav.h)
  src/
    module.json          # Schwung module metadata + ui_hierarchy + knobs
    dsp/
      zerfallen_core.h   # Pure DSP engine — NO plugin API deps, NO I/O
      zerfallen_core.c   #   shared verbatim between proto and module
      zerfallen.c        # audio_fx_api_v2 wrapper (int16<->float, params, state)
      audio_fx_api_v2.h  # vendored from schwung (palette-move copy)
      plugin_api_v1.h    # vendored from schwung
  scripts/
    build.sh             # Docker ARM64 cross-compile → dist/zerfallen-module.tar.gz
    install.sh           # scp to move.local
    Dockerfile
```

**The core/wrapper split is load-bearing.** All DSP goes in
`zerfallen_core.{h,c}`; it must stay compilable with plain `cc -lm`, no
Schwung headers. The wrapper (`zerfallen.c`) only does int16 conversion,
param string plumbing, and state serialization. Iterate sound in `proto/`
(seconds), deploy to hardware only to verify feel (minutes).

## Signal flow (per frame, per channel)

```
   input ──────────────────────────────┐ (record gate)
                                       ▼
┌─► read loop[pos] ─► AGE (LP→HP) ─► DRIVE (softclip) ─► DC block ─┐
│                        × feedback                                │
└── write loop[pos] ◄──────────────────────────────────────────────┘

   out = dry·(1−mix) + read·mix → safety limiter (always on)
```

## Hard-won invariants — do not break these

1. **Unity small-signal gain through every loop-path stage.** The drive
   stage is `softclip15(x·g)/g` — exact makeup. Any stage with net gain >1
   inside the loop turns it into an oscillator (this bug shipped in the very
   first prototype build; feedback grew at fb=0.98). Feedback and age are
   the ONLY decay/growth controls.
2. **Safety is not a parameter.** Softclip bounds the fb path, the buffer
   clamps at ±2, the output limiter is always on. fb up to 1.05 must
   saturate into a stable drone, never explode. This runs on hardware with
   speakers.
3. **Realtime safety** (Schwung rule): `zf_process` and `process_block`
   allocate nothing, take no locks, do no I/O, no logging. All allocation
   in `create_instance`/`zf_init`.
4. **Aging compounds because it's in the feedback path.** Age sets per-pass
   corner frequencies (LP 20k→1.2k, HP 5→300, exponential). Small values
   compound dramatically over minutes — that compounding is the instrument.
   Never move the aging filters outside the loop.
5. Head jumps (length change, clear) crossfade over ZF_XFADE_SAMPLES
   (equal-power). No hard jumps → no clicks in a signal that recirculates
   forever.
6. int16 round-trip in the proto harness stays ON by default — its
   quantization noise is part of the real device sound (and suits the
   module). `--no-int16` exists for A/B only.

## Schwung integration notes

- `component_type: audio_fx`, `api_version: 2`, entry
  `move_audio_fx_init_v2`. **Shared lib MUST be `zerfallen.so`** (chain host
  loads `modules/audio_fx/<id>/<id>.so`, ignores module.json's `dsp` field).
- `capabilities.requires_continuous_processing: true` — without it the
  chain host idle-parks the DSP during silence and the loop freezes.
- Audio: 44100 Hz, 128-frame blocks, stereo interleaved int16, in-place.
- State contract: `get_param("state")` returns a self-contained CSV;
  `set_param("state", …)` restores it. This powers slot autosave AND the
  User Presets system for free. Keep it round-trip-complete when adding
  params (append fields, tolerate short CSVs on read for fwd compat).
  NOTE: loop AUDIO is not part of state (by design — decay is ephemeral).
- Tempo sync (v0.2): implement `on_midi`, derive BPM from 0xF8 MIDI clock
  at 24 ppqn + 0xFA/0xFC transport. Reference: `palette.c` in
  filliformes/palette-move (`clock_interval_sm` pattern). Then switch
  `length` to Schwung's `rate` param type with `include_bars`.
- Meter/introspection params exposed: `loop_db`, `generation` (for a future
  decay-meter canvas UI).
- Main schwung repo fork lives at ../schwung. Its CLAUDE.md + docs/MODULES.md
  + docs/API.md are the authority on host behavior.

## Prototype workflow

```bash
cd proto && make
./zf_proto --tone /tmp/out.wav --len 4 --fb 0.99 --age 0.25 --tail 180   # synth test
./zf_proto input.wav out.wav --feed 8 --len 8 --fb 1.0 --age 0.3         # real material
```

Prints per-generation full-loop RMS in dB. **The listening test that decides
everything:** feed 8 bars of harmonic material, close the loop (record off),
let it run 5+ minutes. Does it die beautifully, or just get muddy? Tune
coefficients against that question.

Validated decay regimes (harmonic-rich tone, len 4s):
- fb=0.99 age=0.25 → steady ~-0.15 dB/generation, monotonic
- fb=1.00 age=0.35 → decay from aging alone (spectral death, level ~held)
- fb=1.02          → slow regeneration, contained by saturation

Note: with fb=1.0 and spectrally-poor input (pure low sines), the loop
sustains ~forever — correct physics, not a bug. Aging can only eat content
in the loss bands.

## Roadmap

- **v0.1 (current)**: looper + feedback + age + drive + limiter. Params:
  length, feedback, age, drive, mix, record, clear. On-hardware validation.
- **v0.2**: WARP (slow random read-position modulation via fractional-delay
  interp → generational pitch drift), DROPOUT (probability-gated amplitude,
  rate/variance), DUST (impulse noise into the loop). Tempo-synced length.
  Per-effect placement toggle (`In Loop / Post / Off`) instead of PALETTE-
  style reordering — reassess whether reordering is even needed.
- **v0.3**: performance capture rules (steps as punch-in: momentary reverse,
  freeze, clear), decay-meter canvas UI, maybe a small post-loop verb send.
  Reverb INSIDE the loop is deliberately out of scope until proven safe.
- **Release**: tag v0.x → GitHub Actions builds tarball → release.json →
  PR to charlesvestal/schwung adding a module-catalog.json entry (external
  modules live in their own repos; the PR only touches the catalog).

## Build / deploy (hardware)

```bash
./scripts/build.sh        # Docker ARM64 cross-compile
./scripts/install.sh      # scp module to move.local
```

Debug on device: `touch /data/UserData/schwung/debug_log_on`, then
`ssh ableton@move.local tail -f /data/UserData/schwung/debug.log`.

## Code style

C, snake_case. Core prefixed `zf_`. Comments explain *why* (especially
anything touching invariants above). Keep zerfallen_core.c dependency-free.
