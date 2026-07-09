# Zerfallen

Destructive generational loop degradation for [Schwung](https://schwung.dev) on Ableton Move.

A feedback looper whose feedback path *is* a degradation chain. Every pass through the loop is re-filtered, re-saturated, re-damaged — and the decay is irreversible. Inspired by William Basinski's *Disintegration Loops*: a process, not a tape machine.

**Status: v0.1 prototype — desktop DSP validation phase.**

## Quick start (desktop prototype)

```bash
cd proto && make
./zf_proto --tone /tmp/test.wav --len 4 --fb 0.99 --age 0.25 --tail 180
./zf_proto your_loop.wav out.wav --feed 8 --fb 1.0 --age 0.3
```

Feeds audio into the loop, closes it, and lets it disintegrate — printing per-generation loop RMS so you can watch it die.

## Params (v0.1)

| Param | Range | What it does |
|---|---|---|
| length | 0.1–60 s | Loop length |
| feedback | 0–1.05 | Per-generation level; >1 regenerates (contained by saturation) |
| age | 0–1 | Per-generation LP/HP corner creep — the disintegration control |
| drive | 0–1 | Loop-path saturation (unity small-signal gain) |
| mix | 0–1 | Dry/wet |
| record | off/on | Gate input into the loop |
| clear | — | Erase the loop |

## Building for Move

```bash
./scripts/build.sh && ./scripts/install.sh
```

See CLAUDE.md for architecture, invariants, and roadmap.

## License

MIT. Built on the Schwung framework by Charles Vestal and contributors.
