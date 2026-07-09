# Zerfallen Controls Reference

Canonical reference for all Zerfallen parameters — shipped, planned, and reserved. Update this alongside any control change; treat it as the source of truth for what the module exposes and why.

Companion to `CLAUDE.md` (architecture, invariants) and `README.md` (user quickstart). When any of the three disagree, this doc wins for controls, `CLAUDE.md` wins for invariants, `README.md` follows.

---

## Current — v0.1.2 (shipped)

| Control | Range | Default | Unit | On knob? | Purpose |
|---|---|---|---|---|---|
| **length** | 0.1 – 60 | 8.0 | seconds | ✓ | Loop length. Sets how much material recirculates and therefore how many generations happen per minute. Short loops = fast disintegration; long loops = patient decay. Crossfaded on change (no clicks). |
| **feedback** | 0.0 – 1.05 | 0.95 | (ratio) | ✓ | Per-generation level survival. <1 = decay; 1.0 = held; >1 = regenerative, contained by saturation. The primary decay-rate control. |
| **age** | 0.0 – 1.0 | 0.15 | % | ✓ | Per-generation band-narrowing (LP 20k→1.2k, HP 5→300 Hz, exponential). Compounds inside the feedback path — the "spectral disintegration" control. |
| **drive** | 0.0 – 1.0 | 0.1 | % | ✓ | In-loop soft-knee saturation (`softdrive`). Knee shrinks from 1.0 (transparent) toward ~0.048 as drive increases, so more of the signal saturates toward a fixed ±1 ceiling — grittier, never quieter. Unity small-signal gain, non-expansive (output never exceeds input). |
| **mix** | 0.0 – 1.0 | 0.5 | % | ✓ | Dry/wet. When a source file is loaded, behaves as wet-only (dry monitor forced off). |
| **record** | Off / On | On | enum | ✓ | Input gate. On = input feeds the loop; Off = loop plays back sealed. Auto-Off when a WAV is loaded; auto-clears source-file flag when turned back On. |
| **playing** | Stop / Play | Play | enum | ✓ | Transport. Stop freezes the loop position exactly and silences loop output (dry passthrough continues in live-input mode); Play resumes seamlessly from the same position. Buffer and filter state untouched while stopped. |
| **clear** | – / Clear! | – | enum | – | Wipes the loop buffer and all filter/DC state to silence. Menu-only. |
| **source_file** | filepath | (empty) | filepath | – | Load a WAV file directly into the loop buffer. Auto-sets loop length to the file length, disables record, engages wet-only mix, auto-plays. Resampled to 44.1k if needed. Menu-only via file browser. |

**Knob layout** (7 of 8 mapped): length, feedback, age, drive, mix, record, playing. One knob slot reserved for v0.2.

**Meter/introspection params** (not user-editable, exposed for future UI):
- `loop_db` — smoothed RMS of loop content in dB, for decay meter
- `generation` — count of loop-wrap events since load/clear

---

## Planned — v0.2 (next build)

The stochastic damage layer. This is where Zerfallen stops being "faded" and starts being "broken."

| Control | Range | Type | On knob? | Purpose |
|---|---|---|---|---|
| **dropout** | 0.0 – 1.0 | float | ✓ | Probability-gated amplitude cuts. 0.0–0.35: soft breathing (short gentle ducks). 0.35–0.7: crossover zone (deeper cuts, harder edges). 0.7–1.0: hard silences and glitch punctuation. One knob spans "the loop is breathing" to "the loop is being shredded." Rate and depth are baked into the single-knob curve. |
| **warp** | 0.0 – 1.0 | float | ✓ | Write-path fractional-delay modulation. Damage is baked into the buffer, so pitch/time errors compound across generations — the loop drifts apart from itself over minutes. Deliberate divergence from Norns Disintegrate (which uses read-path warp). |
| **dust** | 0.0 – 1.0 | float | ✓ | Sparse spectrally-shaped impulse noise added to the write path. Tape crackle, oxide flakes, accumulating debris. Density scales with the knob. |
| **rate** | -2.0 – +2.0 (approx) | float + presets | ✓ | Variable-speed loop read (both directions). Musical presets at ±2x, ±1x, ±0.5x, ±0.25x, with continuous smooth override in between. Composes with warp for pitched instability. Read-rate approach (proper pitch shift, like a tape deck). |
| **freeze** | Off / On | enum | (tbd) | Position stops advancing but the loop keeps *reading* — output becomes a sustained slice of whatever's under the playhead, still running through age/drive/feedback. Distinct from Stop (silent): freeze is "grab this moment and hold it as a drone." |

**v0.2 knob layout** (all 8 mapped): length, feedback, age, drive, dropout, warp, dust, rate.

**`record` and `playing` move to step-button toggles** in v0.2 — natural for punch-in gestures and frees knob slots for the damage controls. `mix`, `clear`, `source_file` stay in the menu. `freeze` likely joins them as a button once step-button plumbing exists.

---

## Planned — v0.3+ (later)

| Control | Range | Type | Purpose |
|---|---|---|---|
| **source scan pos** | 0.0 – 1.0 | float | Scan position through a long loaded source file (longer than the loop length). Buffer plays a window; scan slides the window forward or backward over time. |
| **source scan rate** | -1.0 – +1.0 | float | How fast (and which direction) the scan window moves. 0 = static (current v0.1.x behavior). Positive = forward, negative = reverse. Basinski's tape-fragment workflow lives here. |
| **performance captures** | — | pad triggers | Momentary reverse, freeze, clear — punch-in gestures via step buttons. Only active while Zerfallen has UI focus. Uses Schwung's capture rules system. |
| **performance page** | — | UI layout | A curated knob page for live use (the controls you actually reach for mid-performance), separate from the full sculpting page. Worth designing once the full v0.2 control set exists and we know which ones get touched live vs. set-and-forget. |
| **verb send** | 0.0 – 1.0 | float | Small post-loop reverb send. Not in-loop — that's a stability minefield (see Feedback & Safety Philosophy below). Optional; user can always chain a proper verb after. |
| **tempo sync** | modes | enum | Switches `length` from seconds to a rate-typed param with bar/beat divisions. Requires implementing `on_midi` clock handling (24 ppqn). Reference: palette-move's `clock_interval_sm` pattern. |
| **decay meter UI** | — | canvas | Fullscreen visualization of `loop_db` over generations. Watch the disintegration curve in real time. Uses Schwung's canvas overlay system. |

---

## Design invariants — same across all versions

1. **Loop stability**: no stage inside the feedback path has small-signal net gain >1. Feedback and age are the only decay/growth mechanisms.
2. **Safety is not a parameter**: soft-knee drive ceiling + buffer clamp + always-on output limiter, all unconditional.
3. **Realtime-safe**: no allocation, no I/O, no locks in `process_block`. All state setup in `create_instance` / `zf_init`.
4. **Aging compounds** because it's in the feedback path. Never move it outside.
5. **Crossfaded head jumps** on length change and clear. Equal-power over `ZF_XFADE_SAMPLES`.
6. **State contract** for slot autosave and User Presets: `get_param("state")` returns a self-contained CSV including source_file path and transport state. Backward-tolerant on read.

---

## Control-design principles (why controls look the way they do)

- **Every control produces musical results across its full range.** No knobs with a useful range of 0.2–0.4 and dead zones either side. Exponential mappings where perception is logarithmic (frequency, time constants).
- **One knob does one clearly-nameable thing** — even when internally that's several parameters cross-faded. Dropout is the exemplar: rate, depth, and edge-shape all move together because the user thinks in "amount of dropout," not in three orthogonal controls.
- **Everything on the front panel is a knob or enum** the Move can present via `ui_hierarchy`. Complex state (file paths, canvas overlays) goes in the menu, not on knobs.
- **Defaults should be *doing something* immediately.** Load Zerfallen with all defaults and material coming in and you should hear disintegration within a minute. No "you have to turn things up to get any effect."
- **The physics do the right thing at extreme settings.** Everything to max on a short loop = fast destruction. Everything low on a long loop = patient drift. The controls don't need explicit "fast mode" / "slow mode" — the time budget scales naturally with loop length.

---

## Feedback & Safety Philosophy

Prompted by reading lese's Recurse "Feedback Handling Tips" (docs.lese.io)
and checking Zerfallen against it. Their core stance — guardrails should
catch the hardware-damage floor, not fence off the creative ceiling — is
exactly the stance we want, and it's worth writing down explicitly so
every future control gets checked against it, not just the ones that
existed when this was written.

**Feedback goes past unity on purpose.** Recurse caps around 100% and
recommends staying under 50% "in most settings." Zerfallen's `feedback`
goes to **1.05** — deliberately past unity, into genuine regeneration.
That's not an oversight to fix; it's an interesting zone (slow bloom/swell
rather than decay) that we want available. The output limiter and buffer
clamp exist so that when a user does push into that zone, the result is a
saturated, stable drone — never a blown speaker. The safety net's job is
to make the dangerous zone survivable, not to prevent access to it.

**Aging cuts, never boosts.** Recurse's filter advice — cut what you don't
want rather than boost what you do — is how `age` is already built, by
construction rather than by choice avoidance: it's LP+HP narrowing the
band inward (20kHz/5Hz → 1.2kHz/300Hz), never a boost at any setting.
Independently aligned with Recurse's stability reasoning. Any future
tone-shaping control should default to the same posture: narrowing/cutting
is safe to make unconditional; boosting needs its own gain-staging thought
each time.

**Reverb stays out of the loop until it earns a place.** Recurse's
warning that a reverb's decay is itself tied to internal feedback — i.e.
you'd be stacking two feedback systems — is exactly why in-loop reverb is
"deliberately out of scope until proven safe," and why the v0.3+ plan is
a post-loop send instead. This is the one point where an explicit hard
"no" is warranted, because the risk isn't a loud transient, it's an
unbounded interaction between two regenerative systems.

**The drive bug was the failure mode this philosophy warns against.**
The v0.1.1 drive stage crushed level toward silence at high settings —
not because we intended a limit, but because the unity-gain makeup math
had an unexamined side effect that behaved like an accidental guardrail.
That's the trap: a "safety" mechanism that quietly neuters the creative
range without anyone deciding it should. The v0.1.2 soft-knee fix removes
that side effect while keeping the *actual* safety property (non-expansive,
unity small-signal gain) intact. Lesson for dropout/warp/dust: verify each
new stage's behavior at its extremes empirically (see the sandbox
sweep-and-measure approach used to catch and fix the drive bug) — don't
assume a stage is safe just because the math looks unity-preserving on
paper.

**The rule going forward:** every explicit hard limit in the DSP
(drive's ±1 ceiling, buffer clamp ±2, output limiter, the reverb
in-loop ban) should be traceable to a specific hardware-safety or
stability reason, statable in one sentence. If a control feels
disappointing or dead at its extreme and the reason isn't one of
those, that's a bug to fix, not a guardrail to defend.
