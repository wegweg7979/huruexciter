# huruexciter — Aphex-style aural exciter

![huruexciter window](docs/screenshot.png)

An exciter in the spirit of the Wikipedia *Exciter (effect)* / Aphex Aural
Exciter: a high-passed exciter path generates low-order odd and even
harmonics above a threshold, adds the high-pass filter's phase shift and is
blended with the dry signal. Pure C DSP core + CLI + LADSPA plugin + PipeWire
chain + a Qt6/QML window shaped like the vintage stereo hardware face (two VU
meters, MODE / METER / INPUT / AX MIX / OUTPUT, analog mains + noise, plus a
MODEL button opening the band-split / per-band tuning panel), drawn
in the Omarchy theme used by the sibling plugins.

This is a clean-room approximation of the circuit behaviour, not an Aphex or
Waves product and not affiliated with either.

```
make
make install                # huruexciter + huruexciter.so -> ~/.local, ctl + presets
./huruexciter --list-modes
./huruexciter --preset vocal in.wav out.wav
./huruexciter --raw --rate 48000 --preset aux --mode ax < in.raw > out.raw
./huruexciter --print-config --preset vintage --ax-mix 6.5
./huruexciter --emit-conf --plugin "$HOME/.local/lib/ladspa/huruexciter.so" --target SINK
huruexciter-ctl on          # PipeWire filter chain (restarts audio ~2 s)
bin/gui-build               # build the window in the Qt image
bin/gui-test                # ctest + offscreen render of the hardware face
bash bin/exc-check          # numeric + CLI + LADSPA + private PipeWire + ctl checks
```

## What it does

Signal path per channel, frame-major (with `stereo = ms` the channels are
M and S, and the hiss/hum add-ons stay in the L/R domain — see
“Mid/side stereo” below):

```
in * input gain
  -> HPF (2nd-order Butterworth, hp_hz = 800 Hz; or the zero-phase FIR
     with linear_phase on, see below)                        = band h
  -> peak envelope -> 12 dB threshold gate                  (dynamic excitement)
  -> asymmetric tanh harmonic creator (drive/bias), oversampled 1/2/4x
  -> linear h <-> nonlinear f crossfade by the gate
  -> DC blocker
  -> MIX2 allpass (solved so HPF + allpass land at 180 deg at phase_hz)
  -> mode blend with dry (dry is delayed by the oversampler latency)
  -> + Big Bottom sidechain (see below; added only when bb > 0)
  -> + modeled analog hiss / 50|60 Hz mains hum
  -> * output gain
```

With `bands = 2` or `bands = 3` the band `h` is LR4-split (once or twice)
and each sub-band runs its own gate/shaper chain with its own amount —
see “Two-band split” and “Three-band split” below; the diagram above is
the default single-band path.

### Modes (MODE switch)

| Mode | What it models | Output |
| --- | --- | --- |
| `BP` | Hardware bypass — not a pure bypass | Dry through a lightly colored amplifier path (0.42 % THD at 4 kHz, −0.03 dB level), no excitement |
| `MIX1` | Clean parallel insert blend | `dry + mix * wet` where `mix = AX MIX / 10` |
| `MIX2` | Original MIX phase-blend behavior | `dry + 0.45*mix * allpass(wet)`; mid dip at `phase_hz` (1250 Hz), treble boost above it |
| `AX` | Aux send/return, 100 % wet | High-passed excited signal only; `AX MIX` is ignored (and the knob dims in the window) |

`AX MIX` is functional in `MIX1`/`MIX2` only, matching the original's
insert-vs-aux distinction. The LADSPA `Bypass` control port is a true
sample-transparent bypass (0 differing samples), separate from `BP` mode.

### Harmonic creator

- **Above threshold**: asymmetric `tanh(drive*h + bias)` normalized to unity
  small-signal slope, so it generates low-order odd **and** even harmonics
  (measured at 4 kHz, 0.30 amplitude: H2 0.0300, H3 0.0174, THD 14.4 %).
- **Below threshold**: the 12 dB gate crossfades to the linear band; a
  −54 dBFS 4 kHz tone has THD 0.0000 % (noise/hum off).
- **Dynamic**: peak envelope on the high-passed band (0.8 ms attack,
  120 ms release), so louder/transient material gets more excitement.
- **Oversampled** 1×/2×/4× (default 4×) with the halfband cascade from the
  `hurusat` core: 9 kHz at 30 dB drive folds down to −9.9 dB relative at 1×
  and −43.8 dB at 4×. Latency is 0 / 47 / 54.5 frames at 48 kHz.
- **Phase**: the 2nd-order high-pass supplies the original's frequency-
  dependent phase shift. `MIX2`'s allpass centre is solved numerically so
  HPF + allpass reach 180° at `phase_hz`; measured −4.69 dB dip at 1250 Hz
  for AX MIX 10, +2.46 dB at 4 kHz and +2.99 dB at 8 kHz. `MIX1` is +3.42 dB
  at 1 kHz, +5.94 dB at 4 kHz and +5.98 dB at 8 kHz at AX MIX 10, leaving
  100 Hz at −0.13 dB.

### Big Bottom (low-frequency enhancer)

The later-Aphex-units bass processor, as a preset/CLI model tuning (not on
the hardware face): per channel, the delay-aligned dry signal (after the
input gain, so it sums in phase with the main path) feeds a sidechain —
tuneable low-pass → resonant sustain / allpass phase shaper → soft
compressor — whose output is mixed back after the mode blend (all modes,
before the analog hiss/hum and the output gain). Channels are fully
independent (no cross-channel leak).

- **Controls**: `bb` 0..10 (0 = off, default) is the amount (sidechain
  scale `0.24·bb`, i.e. ×2.4 at 10); `bb_freq` 50..190 Hz (default 110) is
  the low-pass tune. Preset keys `bb` / `bb_freq`, CLI `--bb` / `--bb-freq`.
  `bb` blends over the ~10 ms control ramp like AX MIX (rounded per frame
  so a live ramp has no steps); `bb_freq` is tuning and re-applies instantly.
- **Filters** (all at `bb_freq`): a 2nd-order Butterworth low-pass
  (Q 0.707), a resonant low-pass sustain stage (Q 18; its decay at 110 Hz
  is ~52 ms) and a 2nd-order allpass phase shaper (Q 12). Together they are
  a steep (24 dB/oct) low band with the phase transition at the tune freq.
- **Compressor**: a peak envelope (0.8 ms attack, 250 ms release) drives
  the soft gain `1/sqrt(1+(env/0.07)²)`. Quiet lows get nearly the full
  ×2.4 sidechain gain; loud lows are compressed, and the sidechain
  saturates near 0.17 amplitude, so peaks stay bounded.
- **Off is off**: at `bb = 0` the sidechain mix is skipped entirely and the
  output is bit-identical to a build without Big Bottom (the filter state
  still tracks the input, so ramping `bb` up live starts settled).

Measured on the clean baseline used by the harness (MIX1, AX MIX 0,
input/output 0 dB, noise/hum off, oversampling 4×, 48 kHz, `bb_freq`
110 Hz): at `bb = 10` a 50 Hz sine at −30 dBFS gains **+10.54 dB**, a
1 kHz sine at −30 dBFS gains **+0.003 dB**, and the 50 Hz boost at
−6 dBFS is only +2.00 dB (quiet lows boosted 8.55 dB more than loud ones).
The response peaks near the tune frequency (+16.0 dB at 110 Hz, −30 dBFS,
where the compressor keeps the absolute level bounded). A 50 Hz tone at
0 dBFS peaks at 1.264 (incl. the onset). After a 100 ms 60 Hz burst at
−12 dBFS, the 100–300 ms tail measures −40.51 dBFS RMS vs digital silence
at `bb = 0` — the longer-bass sustain. The +10.54 dB figure is the same at
44.1 / 48 / 96 kHz. Bundled preset `bass_bb.exc` exercises it (bb 7.5 at
100 Hz over a clean MIX1 exciter).

### Mid/side stereo (`stereo = ms`)

A preset/CLI model tuning (not on the hardware face), like Big Bottom:
`stereo = lr|ms` (default `lr`, the existing per-channel behaviour; a
preset file without the key loads as `lr`, and an unknown preset value
clamps to `lr`). CLI: `--stereo lr|ms`. It is a topology change, so a
live switch applies instantly on the next block (like mode/oversample),
not in the ~10 ms blend.

In `ms` mode each frame's stereo pair is transformed to
M = (L+R)/2 (channel 0) and S = (L−R)/2 (channel 1); the whole exciter
path — input gain, HPF, gate envelope / oversampled harmonic creator,
DC blocker, MIX2 allpass, the BP/MIX1/MIX2/AX mode blend and the Big
Bottom sidechain — runs on M/S through exactly the per-channel state
machinery LR mode uses on L/R. The processed pair is reconstructed
L = M′ + S′, R = M′ − S′ (the linear output gain applies equivalently
in either domain). Because the shaper and gate act per channel, the
order matters once the path is nonlinear: excitement is driven by the
mid and side energies separately, not by L and R. Mono (`ch == 1`)
ignores the setting.

The modeled hiss and mains hum stay in the L/R domain: they are added
to the reconstructed L/R outputs from the same per-channel generators
(seeds, hiss colouring one-pole, hum phase) LR mode uses, so toggling
`stereo` never changes the noise model — on silence the hiss+hum output
is bit-identical in both modes. The VU metering likewise reports L/R.
`stereo = lr` (the default) renders bit-identically to a build without
the mode (no transform is applied).

Measured (MIX1, input/output 0 dB, noise/hum off, oversampling 4×,
48 kHz; probe L = A + B, R = A − B with A a 1 kHz tone at 0.20 and B a
4 kHz tone at 0.15): in the linear setting (AX MIX 0) the MS output
matches LR to a max diff of 5.96e-08. At AX MIX 7 / drive 14 dB the MS
render equals the LR engine fed (A, B) and recombined a′+b′ / a′−b′ to
a max diff of 4.68e-07 (−116.9 dB rel. RMS) — and the same holds with
Big Bottom on M/S (50 Hz A, bb 7.5 at 110 Hz: max diff 4.92e-07). The
LR render of the same input differs from MS by an RMS diff of 0.0247
(−20.05 dB rel.) in that nonlinear setting. A mono input (L == R) keeps
L == R exactly and a pure-side input (L = −R) keeps L == −R exactly in
MS (MIX1, noise/hum off — the zero-preserving path; BP's shaper has a
zero-input offset, so that symmetry is not claimed for BP). A live
lr → ms → lr switch settles finite with no NaNs (settled level back at
the LR warm-up level). The shared-state schema bumped HXE2 → HXE3
(schema 3) for the new field; an old shared file is backed up and reset
to defaults, as with a corrupt file.

### Two-band split (`bands = 2`)

A preset/CLI model tuning (not on the hardware face), like Big Bottom and
mid/side: `bands = 1|2` in this section (default 1, the single-band
exciter above; a preset file without the key loads as 1, and an invalid
value clamps to 1; `bands = 3` is the three-band split below),
`split` 500..10000 Hz (default 2500; the key `split_hz` is also accepted)
and `hi_mix` 0..10 (default 5.0). The low band's harmonic amount is the
existing `ax_mix`; `hi_mix` is the high band's. CLI: `--bands 1|2`,
`--split HZ`, `--hi-mix N`. These are topology changes, so a live switch
(including `hi_mix`) applies instantly on the next block, like mode.

With `bands = 2` the exciter band `h` (after the HPF at `hp_hz`, as today)
is split at `split_hz` by a complementary Linkwitz-Riley 4th-order
crossover: the low band is two identical 2nd-order Butterworth low-passes
(Q = 0.70710678) in cascade, the high band the same two high-passes.
LP4 + HP4 sum to an allpass — unity magnitude with a phase rotation, not
to `h` itself (measured in linear AX below). Each sub-band then runs its
own complete chain on its own signal: its own peak envelope/gate (same
0.8 ms / 120 ms constants and `thresh_db`, on that band's signal), its own
oversampled harmonic creator (its own halfband state and delay lines, one
per channel per band) and its own linear-band delay alignment, all sharing
`bias`, `oversample` and the rest of the tuning — and the shared
`drive_db` / `thresh_db` unless the per-band overrides below are set. Per band the
wet formula is the familiar `wet_b = h_b_d + g_b·(f_b − h_b_d)`. The DC
blocker runs once, on the summed wet, before the MIX2 allpass / AX / MIX1
use; `ax_sig` metering follows the mode's wet contribution as today, and
latency is unchanged (the crossover adds no delay, both shapers share the
oversampler latency, and dry alignment is as before):

```
MIX1:  y = dry_d + (ax_mix/10)·wet_lo + (hi_mix/10)·wet_hi
MIX2:  y = dry_d + 0.45·AP[(ax_mix/10)·wet_lo + (hi_mix/10)·wet_hi]
AX:    y = wet_lo + wet_hi        (both bands, unity; mixes ignored)
BP:    unchanged (dry-only coloration path)
```

With `bands = 1` every formula reduces exactly to the single-band path:
the default `vocal`/`bass`/`air` renders are bit-identical to the previous
build (verified by sha256), and the crossover/per-band state is not
advanced at all.

Measured (MIX1, input/output 0 dB, noise/hum off, oversampling 4×,
48 kHz, `drive` 18 dB, split 2500 Hz; probe = 1 kHz tone A + 4 kHz tone B,
each 0.10 peak ≈ −20 dBFS, measured over the settled second half):
single-band gives A3 (3 kHz) 0.0118 and B8 (8 kHz) 0.0052 — the 3 kHz
reading also carries B−A intermodulation from the shared shaper, which the
split removes. Two-band at `ax_mix = hi_mix = 10` gives A2 0.0077,
A3 0.0040, B8 0.0078, B12 0.0022, so both bands excite at once. With
`hi_mix = 0` the B harmonics collapse (8 kHz −40.7 dB, 12 kHz −46.6 dB vs
both=10) while A's stay (3 kHz −0.71 dB, 2 kHz −0.01 dB); with
`ax_mix = 0` the A harmonics collapse (3 kHz −22.0 dB, 2 kHz −63.0 dB)
while B's stay (8 kHz −0.08 dB). The amount is linear in the wet mix:
isolating the high-band wet by subtracting the `hi_mix = 0` render,
`hi_mix = 5` is 0.500× the `hi_mix = 10` wet at both 8 and 12 kHz.
Per-band gating: with A loud (0.10) and B quiet (0.002 peak, −54 dBFS,
its band below the −42 dBFS threshold) A3 measures 0.0019 while B8 is
1.3e-06; swapped, B8 is 0.0077 and A3 is 1.4e-05. In AX the two mixes are
ignored bit-for-bit and both bands sum unweighted; linearly (small
signal) the AX magnitudes match single-band exactly (4 kHz −0.01 dB,
1 kHz −1.48 dB from the HPF), as the allpass sum predicts. At extreme
settings (drive 36 dB requested — clamped to the 30 dB maximum — in/out
+18 dB, `stereo = ms`, all modes) the output stays finite, peak 12.9.
The shared-state schema bumped HXE3 → HXE4 (schema 4) for the new fields;
an old shared file is backed up and reset to defaults.

#### Per-band tuning (`lo_drive` / `hi_drive` / `lo_thresh` / `hi_thresh`)

Also preset/CLI model tuning (not on the hardware face), `bands = 2`
(the mid-band pair is added by `bands = 3` below):
each sub-band's harmonic-creator drive and gate threshold can be overridden
independently — `lo_drive` / `hi_drive` (0..30 dB, like `drive`) and
`lo_thresh` / `hi_thresh` (−60..0 dBFS, like `thresh`). CLI:
`--lo-drive DB|inherit`, `--hi-drive DB|inherit`, `--lo-thresh DB|inherit`,
`--hi-thresh DB|inherit`. Every override defaults to **inherit**: the shared
`drive` / `thresh_db`, stored as a sentinel and written back as `inherit` in
preset text and `--print-config` (an old preset without the keys loads
inherit; a number equal to the shared value renders bit-identically to
inherit). Out-of-range numbers clamp to the same bounds as `drive`/`thresh`;
the sentinel always reads back as `inherit`. With `bands = 2` the low band
uses (`lo_drive`, `lo_thresh`) when set and the high band (`hi_drive`,
`hi_thresh`) when set, each falling back to (`drive`, `thresh`) independently.
Everything else stays shared exactly as above: `bias`, `hp_hz`, `ax_mix` /
`hi_mix`, oversampling, phase, modes, Big Bottom, stereo, linear-phase and
noise/hum; with `bands = 1` the overrides are unused and the single band
keeps using `drive`/`thresh` exactly as before. A live override change
follows `drive_db`/`thresh_db` in the control update — those are topology
tunings there, not part of the ~10 ms blend — so it applies instantly on the
next block, like `hi_mix`.

Measured (same probe and baseline as the two-band figures above: MIX1,
`ax_mix = hi_mix = 10`, split 2500 Hz, shared drive 18 dB, shared thresh
−42 dBFS, settled second half; all deltas vs all-inherit): drive
`lo_drive = 30` / `hi_drive = 0` gives A3 **+6.3 dB**, B8 **−24.5 dB** and
B12 **−32.5 dB**; swapped (`lo_drive = 0` / `hi_drive = 30`) A3 **−19.0 dB**,
B8 −4.9 dB (the normalised tanh saturates at this level) and B12 **+12.2 dB**.
Threshold `lo_thresh = −45` / `hi_thresh = −6` dBFS leaves only the low band
exciting (A3 −0.71 dB, B8 −40.7 dB, B12 −46.6 dB); swapped
(`lo_thresh = −6` / `hi_thresh = −45`) only the high band excites
(B8 −0.08 dB, A3 −22.0 dB, A2 −63.0 dB). Inherit semantics are exact:
`lo_drive = hi_drive = 18` dB with both thresholds at −42 dBFS renders
bit-identically to inherit (0 differing samples), `lo_drive = hi_drive = D`
renders bit-identically to a preset using `drive = D`, and extreme
overrides with `bands = 1` are ignored bit-for-bit. A live
`hi_drive` inherit(12 dB) → 24 dB change applies instantly, stays finite
and settles with the 12 kHz line +20.2 dB up; a live `lo_thresh`
inherit(−42 dBFS) → −6 dBFS applies instantly and settles 3 kHz −17.4 dB
down; returning both to inherit resettles at +0.00 dB vs the inherit
warm-up. `bands = 2` with all four keys absent renders bit-identically to
the build without per-band tuning (verified by sha256 on the raw render,
as are the default `vocal`/`bass`/`air` renders). The shared-state schema
bumped HXE5 → HXE6 (schema 6) for the new fields; an old shared file is
backed up and reset to defaults.

#### Three-band split (`bands = 3`)

Also preset/CLI model tuning (not on the hardware face): `bands = 3`
splits the exciter band at two crossovers into low / mid / high
sub-bands. `split` is the low/mid crossover (500..10000 Hz, default
2500, as above) and the new `split2` is the mid/high crossover
(500..10000 Hz, default 6000; the preset key `split_hi` is also
accepted, as is `split2_hz`, and the CLI flags are `--split2` /
`--split-hi`). **Ordering rule:** the mid/high crossover must sit above
the low/mid one, so after both are clamped to 500..10000 Hz, if
`split2 <= split` then `split2` is raised to `min(10000, 2·split)` — an
octave above `split`, capped at the 10000 Hz maximum (at
`split = 10000` the cap leaves the two crossovers coincident). The rule
is applied unconditionally in `hx_preset_clamp()`, so a preset that
later switches to `bands = 3` is already ordered. The new `mid_mix`
(0..10, default 5.0) is the mid band's harmonic amount — the low band
uses `ax_mix`, the high band `hi_mix` — and the new `mid_drive`
(0..30 dB) / `mid_thresh` (−60..0 dBFS) are the mid band's per-band
overrides with the same `inherit` sentinel and presentation as
`lo_*`/`hi_*` above (CLI `--mid-mix`, `--mid-drive DB|inherit`,
`--mid-thresh DB|inherit`). These are topology tunings like `split` /
`hi_mix`, so a live change (including `mid_mix`) applies instantly on
the next block.

The split is a two-crossover LR4 tree (each crossover = two cascaded
2nd-order Butterworth sections, Q = 0.70710678, as for the single
split):

```
low  = LP4(split)(h)
mid  = LP4(split2)( HP4(split)(h) )
high = HP4(split2)( HP4(split)(h) )
```

i.e. the `HP4(split)` intermediate feeds both split2 sides. Each
sub-band then runs the complete per-band chain of the two-band mode on
its own signal: its own effective drive (`mid_drive` override or
inherit for the mid band, likewise `lo_`/`hi_`), its own gate envelope
with its own effective threshold (`mid_thresh` or inherit, likewise),
its own oversampled harmonic creator (its own halfband/delay state) and
its own band delay alignment, with the same wet formula
`wet_b = h_b_d + g_b·(f_b − h_b_d)` per band (`wet_lo`, `wet_mid`,
`wet_hi`). The per-band state is held in arrays sized for three
sub-bands (slot 1 is the high band for `bands = 2` and the mid band for
`bands = 3`; any live `bands` change resets the split state, as for
1↔2). The DC blocker still runs once, on the summed wet, before the
MIX2 allpass, and latency is unchanged. Big Bottom, stereo,
linear-phase, noise/hum and the post-wet processing are unchanged.
The mode blends are:

```
MIX1:  y = dry_d + (ax_mix/10)·wet_lo + (mid_mix/10)·wet_mid + (hi_mix/10)·wet_hi
MIX2:  y = dry_d + 0.45·AP[same weighted sum]     (the one MIX2 allpass, as today)
AX:    y = wet_lo + wet_mid + wet_hi              (all bands unity; mixes ignored)
BP:    unchanged (dry-only coloration path)
```

One consequence to know: each crossover pair (`LP4 + HP4`) sums to an
allpass, but the *nested* three-band sum is not flat between the
crossovers — unlike the two-band sum it is not an allpass overall
(measured below: about −1.6 dB at 4 kHz for split 2500 / split2
6000 Hz). With `bands = 1` and `bands = 2` every formula above reduces
exactly to the previous paths: the default `vocal`/`bass`/`air` renders
and the `bands = 2` renders (including an old preset file without the
new keys) are bit-identical to the build without three-band support
(verified by sha256 on raw renders captured before the change).

Measured (MIX1, input/output 0 dB, noise/hum off, oversampling 4×,
48 kHz, drive 18 dB, thresh −42 dBFS, split 2500 Hz, split2 6000 Hz;
probe = 1 kHz A + 4.2 kHz B + 9 kHz C, each 0.07 peak, measured over the
settled second half): at `ax_mix = mid_mix = hi_mix = 10`, bands = 3
gives A3 (3 kHz) 0.00066, B8.4 0.00321, B12.6 0.00048 and C18 (18 kHz)
0.00426 — all three bands excite at once, and the render differs from
both bands = 2 (A3 0.00066, B8.4k 0.00287, C18k 0.00375) and bands = 1
(A3 0.00039, B8.4k 0.00286, C18k 0.00284). Amount isolation (all deltas
vs all mixes 10): `hi_mix = 0` suppresses C18 by **−34.7 dB** while A3
(−0.00 dB) and B8.4k (−0.30 dB) stay; `mid_mix = 0` suppresses B8.4k /
B12.6k by **−30.5 / −39.5 dB** while A3 (+0.00 dB) and C18 (−0.16 dB)
stay; `ax_mix = 0` suppresses A3 / A2 by **−96.5 / −65.7 dB** while
B8.4k (+0.06 dB) and C18 (+0.00 dB) stay. Per-band drive: `mid_drive`
30 vs 0 dB moves B8.4k **+18.6 dB** and B12.6k **+49.7 dB** while A3
(+0.37 dB) and C18 (−0.06 dB) do not move. Per-band threshold (arranged
so only one band's gate passes: −6 dBFS on the shut bands, −45 dBFS on
the open one): mid-only leaves B8.4k −0.23 dB with A3 −95.2 dB and
C18 −34.7 dB; swapped to low-only, A3 +0.00 dB with B8.4k −36.3 dB and
C18 −96.8 dB; swapped to high-only, C18 −0.16 dB with A3 −111.4 dB and
B8.4k −29.5 dB (all vs all-inherit). Inherit is exact for the mid band
too: `mid_drive = 18` dB / `mid_thresh = −42` dBFS renders
bit-identically to inherit (0 differing samples), and
`lo_drive = mid_drive = hi_drive = 24` dB renders bit-identically to
shared `drive = 24` dB. In AX the three mixes are ignored bit-for-bit
(0 differing samples between all-0 and all-10) with all bands present;
BP is unchanged (bit-identical to bands = 1). MIX2's form was verified
sample-by-sample: reconstructing `dry_d + 0.45·AP[wet]` from the
all-zero-mix MIX1 render (dry), the AX render (the wet the allpass
sees) and the engine's own allpass coefficients reproduces the MIX2
render with a max diff of 0.0. Linearly (small-signal AX, gates shut)
the nested sum dips between the crossovers as noted above: 4 kHz
measures −1.64 dB for bands = 3 vs −0.01 dB for bands = 1, while
1 kHz matches (−1.50 vs −1.48 dB). Clamps: `bands` 0/4 → 1 (3 kept);
`split2` 100 → 5000 Hz at split 2500 (clamped to 500, then raised by
the ordering rule), 99999 → 10000, 2000 → 5000, and
`split = split2 = 6000` → `split2` 10000; `mid_mix` 99/−1 → 10/0,
`mid_drive` 99/−5 → 30/0 dB, `mid_thresh` 10/−90 → 0/−60 dBFS, with the
inherit sentinel preserved and defaults split2 6000 / mid_mix 5 /
inherit. A live bands 2 → 3 switch applies instantly and settles with
8.4 kHz present (0.0032 vs 0.0029 in bands = 2); a live `mid_mix`
10 → 0 kills the mid band (−30.5 dB settled at 8.4 kHz); switching
back to bands = 2 resettles at −0.00 dB vs the bands = 2 warm-up. At
extreme settings (drive 36 dB requested — clamped to 30, in/out
+18 dB, `stereo = ms`, `linear_phase = on`, noise/hum/bb on, all modes)
the output stays finite, peak 16.2, and chunk size (512/7-frame chunks)
does not change the render. The shared-state schema bumped
HXE6 → HXE7 (schema 7) for the new fields; an old shared file is
backed up and reset to defaults.

### Linear-phase high-pass (`linear_phase = on`)

A preset/CLI model tuning (not on the hardware face), like Big Bottom,
mid/side and the two-band split: `linear_phase = on|off` (default `off`, the
existing 2nd-order Butterworth minimum-phase HPF; a preset file without the
key loads as `off`, and anything but `on` clamps to `off`). CLI:
`--linear-phase on|off`. It is a topology change, so a live switch applies
instantly on the next block (like mode/oversample), not in the ~10 ms blend.

With `linear_phase = on` the exciter band's high-pass becomes a zero-phase
(linear-phase) FIR of the same magnitude response: a fixed odd-length
symmetric FIR (N = 1025 taps, centre/delay D = 512 samples at every sample
rate) designed by frequency sampling the 2nd-order Butterworth magnitude
|HP2(f)| = (f/fc)² / sqrt(1 + (f/fc)⁴) at fc = `hp_hz` (the passband reaches
unity — no gain change at high frequencies relative to the biquad), with a
Kaiser taper (beta 0.5, deliberately mild: the target magnitude is already
smooth, so a conventional beta ≈ 5–9 window mostly smears the corner — at
N = 1025 beta 5 leaves >10 dB of error at 20 Hz for a 200 Hz corner, against
0.57 dB at beta 0.5). Coefficients are designed into preallocated state at
parameter change; the audio path only convolves (symmetry-exploiting, four
partial sums). Everything after the HPF — gate, oversampled harmonic
creator, DC blocker, MIX2 allpass, mode blend incl. Big Bottom, the two-band
split, stereo, noise/hum — runs unchanged. (One consequence to know: the
MIX2 allpass keeps the design solved against the biquad's phase lead, so
with the FIR's zero phase the MIX2 dip no longer lands exactly at
`phase_hz`; use MIX1 or AX when the exact dip placement matters.)

The FIR runs in the wet path before the gate, so its D = 512 samples of
delay are always present with the option on: the dry path's alignment delay
grows by exactly D (the linear band keeps only the oversampler alignment),
keeping dry and wet sample-aligned in every mode (the LADSPA `Bypass` port
stays a sample-transparent immediate copy). Total output latency with the
option on is therefore the existing oversampler latency + 512 frames:

| oversample | 44.1 kHz | 48 kHz | 96 kHz |
| --- | --- | --- | --- |
| 1× (512 frames) | 11.61 ms | 10.67 ms | 5.33 ms |
| 2× (559 frames) | 12.68 ms | 11.65 ms | 5.82 ms |
| 4× (566.5 frames) | 12.85 ms | 11.80 ms | 5.90 ms |

The LADSPA descriptor has no latency-reporting mechanism (no latency field
or port), so — as with the oversampler latency today — this is documented
here rather than reported to the host; `hx_total_latency(os, linear_phase)`
exposes the number in the DSP core. CPU: the full engine with the FIR on
measures a ~32× realtime factor at 4× oversampling in the harness (2 s of
audio in ~0.063 s CPU); the FIR convolution alone (on-minus-off at 1×) runs
at ~58× realtime.

Measured (AX, gate shut — thresh 0 dBFS, 0.002-peak probe — oversample 1×,
48 kHz; the DC blocker in the AX path divided out analytically): the
coefficient DTFT matches |HP2| to a max error of **0.570 dB** (fc 200 Hz),
**0.568 dB** (1000 Hz) and **0.577 dB** (6000 Hz) over 20 Hz..18 kHz, with
the corner at −3.01 dB at fc in each case (magnitudes −3.016/−3.011/−3.010
dB); engine sine probes at 0.1..4×fc match to 0.570/0.023/0.001 dB. The
group delay relative to the centre is constant to <1e-12 samples across
0.1fc..10fc (the impulse response is exactly symmetric), against 12.58
samples of variation for the minimum-phase biquad at fc 1000 Hz; the engine
tone phase at 2 kHz (2×fc, fc 1000 Hz) is +0.0000 rad corrected for the FIR
delay with the option on, vs +0.7524 rad (43.1° of biquad lead) off — an
on–off difference of −0.7524 rad. Dry/wet alignment: with MIX1 at AX MIX 10
and the gate shut, the 4 kHz gain is +6.02 dB, i.e. dry + wet exactly in
phase (a D-sample misalignment would comb). The dry-path impulse centroid
lands at 566.50 frames at 4× (54.5 oversampler + 512 FIR). A live
off → on switch is finite with a single-sample jump of 0.199 (vs 0.101
steady-state) on the two-tone probe — both filter states track the input
throughout, so nothing re-fills; switching back settles exactly at the
warm-up level. With `bands = 2` the split still splits the linear-phase
band (both bands excite; the linear LR4 sum matches the single-band FIR
magnitude), and it composes with `stereo = ms`, Big Bottom and noise/hum
(silence hiss+hum bit-identical on/off). `linear_phase = off` renders
bit-identically to a build without the option. The shared-state schema
bumped HXE4 → HXE5 (schema 5); an old shared file is backed up and reset to
defaults. Use it when the HPF's frequency-dependent phase shift would comb
against the dry signal in a parallel sum and a constant 512-sample delay is
acceptable (mastering-style parallel chains, phase-critical blends).

### Model tuning (presets / CLI and the window's MODEL panel)

The hardware face keeps the original controls; the window's `model ▾` button
opens a tuning panel for the band topology and per-band settings — `bands`,
`stereo`, `linear_phase`, `split`, `split2`, `hi_mix`, `mid_mix`, the shared
`drive`/`thresh` and the per-band drive/threshold overrides (an override
shows `inherit` until edited; double-click it to return to inheriting the
shared value). The remaining model keys (`hp`, `bias`, `phase`,
`oversample`, `bb`, `bb_freq`) are presets/CLI only. These
optional preset keys are available (also saved and parsed):

| Key | Range | Default | Meaning |
| --- | --- | --- | --- |
| `hp` | 200..6000 Hz | 800 | exciter high-pass corner |
| `drive` | 0..30 dB | 12 | harmonic-creator drive |
| `bias` | 0..0.8 | 0.35 | waveshaper asymmetry (even/odd balance) |
| `thresh` | −60..0 dBFS | −42 | harmonic gate threshold |
| `phase` | 400..4000 Hz | 1250 | MIX2 dip/phase centre |
| `oversample` | 1, 2, 4 | 4 | harmonic-creator oversampling |
| `stereo` | `lr`, `ms` | `lr` | stereo processing: L/R or mid/side (see above) |
| `bb` | 0..10 | 0 | Big Bottom amount (0 = off) |
| `bb_freq` | 50..190 Hz | 110 | Big Bottom low-pass tune |
| `bands` | 1, 2, 3 | 1 | exciter sub-bands: 1 = single-band, 2 = split at `split`, 3 = low/mid/high split at `split`/`split2` |
| `split` | 500..10000 Hz | 2500 | low/mid LR4 crossover (`bands >= 2` only; `split_hz` alias accepted) |
| `split2` | 500..10000 Hz | 6000 | mid/high LR4 crossover (`bands = 3` only; `split_hi` alias accepted; raised to `min(10000, 2·split)` when `<= split`) |
| `hi_mix` | 0..10 | 5 | high-band harmonic amount (`bands >= 2` only; the low band uses `ax_mix`) |
| `mid_mix` | 0..10 | 5 | mid-band harmonic amount (`bands = 3` only) |
| `lo_drive` / `hi_drive` | 0..30 dB or `inherit` | `inherit` | per-band harmonic-creator drive override (`bands >= 2` only; inherit = `drive`) |
| `mid_drive` | 0..30 dB or `inherit` | `inherit` | mid-band drive override (`bands = 3` only; inherit = `drive`) |
| `lo_thresh` / `hi_thresh` | −60..0 dBFS or `inherit` | `inherit` | per-band gate threshold override (`bands >= 2` only; inherit = `thresh`) |
| `mid_thresh` | −60..0 dBFS or `inherit` | `inherit` | mid-band gate threshold override (`bands = 3` only; inherit = `thresh`) |
| `linear_phase` | `on`, `off` | `off` | zero-phase FIR exciter HPF instead of the minimum-phase biquad (adds 512 frames of latency; see above) |

### Analog panel

- **NOISE** (0 = off .. 10 = `orig`): band-shaped white hiss, decorrelated
  per channel and deterministic; at `orig` it measures −52.0 dBFS RMS on
  silence. Off is exactly silent when no input/hum is present.
- **MAINS** (`off` / `50` / `60`): power-supply hum with fundamental plus 2nd
  and 3rd harmonics (fundamental amplitude 0.0005 ≈ −66 dBFS); `off` removes
  it completely.
- Noise and hum are added before the output gain, so `OUTPUT` scales them
  like a real output stage.

### VU meters and levels

- Two stereo VU meters, scale −20..+3 VU, **0 VU = −18 dBFS** (18 dB
  headroom), red zone +1..+3 VU, red clip LED at 0 dBFS peak.
- **METER** selects `IN` (after input gain), `OUT` (after output gain, noise
  and hum) or `AX` (the exciter signal actually added: `mix*wet` in MIX1,
  `0.45*mix*allpass(wet)` in MIX2, `wet` in AX, 0 in BP), measured per
  channel as RMS plus peak.
- The plugin publishes levels, peaks and the log-spaced spectrum into the
  shared mmap file every block; the window's audio thread does the same.

## PipeWire chain (`huruexciter.so`, `huruexciter-ctl`)

The LADSPA plugin (`src/huruexciter_ladspa.c`) is a stereo class
`huruexciter_ax` (unique id 25001, MIT) with 2 audio in, 2 audio out and one
`Bypass` control port. Everything else rides the shared mmap file:

- the window (or any writer) writes the full `HxPreset` to
  `$XDG_RUNTIME_DIR/huruexciter-<uid>.shared` (`$HURUEXCITER_SHARED`
  overrides) under a seqlock;
- the plugin snapshots it at the top of every `run()` and calls
  `hx_apply_rt()` when the sequence changed — continuous gains/AX MIX/noise/
  Big Bottom blend over ~10 ms (measured max sample jump 0.0327 vs 0.0334 steady when
  stepping output −9 dB; settles at −9.00 dB), topology changes apply on the
  next block. No PipeWire restart;
- plugin output is bit-identical to the standalone CLI on the same preset
  (0 differing samples over 47 104 frames in `tools/hx_host_check`).

`huruexciter-ctl on|off|use|unuse|retarget|bypass|latency|sources|sinks|input|output|status`
works like the sibling ctls: `on` writes
`~/.config/pipewire/pipewire.conf.d/90-huruexciter-sink.conf` from
`huruexciter --emit-conf`, restarts PipeWire/pipewire-pulse/wireplumber
(reset-failed first + 2.1 s cadence floor, verifies all three are active) and
routes the default sink through the `huruexciter.sink` node; `off` removes the
config and restores the hardware sink. `HURUEXCITER_CTL_DRYRUN=1` tests the
script without touching the session.

- `bypass` / `use`: true routing bypass without a restart (source mode mutes
  the processed output instead).
- `latency 256` / `latency auto`: pin/release the graph quantum live through
  `pw-metadata` (`pw-metadata` ships in `pipewire-utils`; a missing binary is
  named explicitly).
- The emitted chain requests `node.latency = "256/48000"` (≈5.3 ms;
  `$HURUEXCITER_LATENCY` frames at emit time, `0` disables). As in the
  sibling projects this is a request, not a guarantee — the driver owns the
  quantum; confirm with `pw-top`'s QUANT column or `keep quantum:<n>` in the
  daemon's `PIPEWIRE_DEBUG=4` log.
- `sources|sinks` list selectable devices; `input NAME` taps a mic or sink
  monitor through the exciter (default `system` presents `huruexciter.sink`);
  `output NAME` selects the playback sink. A `<sink>.monitor` name is
  emitted as the native sink tap (`stream.capture.sink = true` +
  `target.object = <sink>`, never the Pulse-layer `.monitor` name); a mic is
  a plain `target.object`. Names are validated against the live list even in
  a dry run. A selection made while the chain is **off** is recorded only.
  Re-selecting the current device is a no-op.
- While `huruexciter_ax` is a slot in the `hururack` rack, the rack owns
  routing: the window pickers and refresh are disabled/dimmed with a
  `slot N — in/out follow the chain (routing is set in hururack)` hint and
  `huruexciter-ctl input|output|retarget` refuse without touching state,
  config or the session (use `hururack-ctl input|output`); bare reads and
  `status` still work. The chain/bypass buttons then drive the rack's chain.
- While the chain is on, the standalone preview Play is refused; its own
  ffmpeg → paplay path would otherwise process audio twice.

## Window (`huruexciter-gui`)

```bash
bin/gui-build                 # builds in the Qt image (host has no Qt6 -devel)
bin/gui-test                  # ctest + offscreen hardware-face render
make install-gui              # huruexciter-gui -> ~/.local/bin, desktop entry + icon
huruexciter-gui               # window; source defaults to generated pink noise
huruexciter-gui --source song.wav --play
```

- **Hardware face** (`HardwarePanel.qml`): two VU meters (`VuMeter.qml`),
  brand block with STEREO badge, `MODE` and `METER` rotary selectors
  (`SelectorKnob.qml`), `INPUT` / `AX MIX` / `OUTPUT` knobs (`Knob.qml`),
  and an `ANALOG` box with `MAINS` and `NOISE`. All colours/fonts come from
  the live Omarchy `Theme` (same watcher/rounding plumbing as the siblings).
  Knobs are grouped undo steps (`editStarted`/`editEnded`); AX MIX dims in
  `BP`/`AX`.
- **Header**: `huruexciter` wordmark, preset button (load/save `.exc`),
  undo/redo, and current MODE / METER indicators.
- **Footer**: PipeWire chain on/off, bypass (when on), rack hint, play/stop,
  open file… (ffmpeg-decoded, looped), source name, live in/out levels,
  status line, and the in/out device pickers + refresh (same Binding-based
  picker fix as the other windows). While racked they are disabled/dimmed.
- **Audio thread** (`ExcEngine`): reads the shared file, runs `hx_process`,
  publishes levels/peaks/spectrum into the same file, and pipes f32 stereo to
  `paplay --raw --latency-msec=80`. `HURUEXCITER_PLAYER=null` runs the thread
  without an output device (tests); `HURUEXCITER_PLAYER=/path/script`
  replaces the writer. Live preset edits apply through `hx_apply_rt()`.
- **Presets** live in `presets/*.exc` or `~/.config/huruexciter/presets/`.
  The window starts from `vocal` when present; `--demo --shot` seeds the
  `vintage` preset and synthetic meter levels for an offscreen render.

## Presets

Plain `key = value` text files (`.exc`). Example:

```
# huruexciter - pushed 1970s unit: MIX2, hum, circuit hiss
mode = mix2
meter = out
input = 1.50
ax_mix = 8.50
output = -3.00
noise = 2.50
mains = 50
hp = 750.0
drive = 14.50
bias = 0.450
thresh = -44.0
phase = 1250.0
oversample = 4
stereo = lr
bb = 0.00
bb_freq = 110.0
bands = 1
split = 2500.0
split2 = 6000.0
hi_mix = 5.00
mid_mix = 5.00
lo_drive = inherit
hi_drive = inherit
mid_drive = inherit
lo_thresh = inherit
hi_thresh = inherit
mid_thresh = inherit
linear_phase = off
```

Bundled presets: `vocal`, `air` (factory default balance), `presence`
(MIX2 dip), `vintage` (MIX2 + noise + 50 Hz hum), `bass` (420 Hz low-harmonic
synthesis for small speakers), `bass_bb` (Big Bottom at 100 Hz),
`aux` (100 % wet AX), `tri_band` (three-band split: low/mid/high mixes with a
high-band drive override).

CLI overrides start from the selected preset: `--mode`, `--meter`,
`--input-db`, `--ax-mix`, `--output-db`, `--noise`, `--mains off|50|60`,
`--hp`, `--drive`, `--bias`, `--thresh`, `--phase`, `--oversample`,
`--stereo`, `--bb`, `--bb-freq`, `--bands`, `--split`, `--split2`
(or `--split-hi`), `--hi-mix`, `--mid-mix`,
`--lo-drive`, `--hi-drive`, `--mid-drive`, `--lo-thresh`, `--hi-thresh`,
`--mid-thresh` (`DB|inherit`),
`--linear-phase`.

## Verification

`bin/exc-check` (C side, all passing) covers:

- `tools/exc_harness`: 158 numeric checks — AX high-pass −36.3 dB at 100 Hz /
  unity at 4 k and 12 k; AX ignores AX MIX (0 vs 10 bit-identical); MIX1
  low-end flat/HF boost and AX MIX 0 = dry; MIX2 dip at phase_hz, recovery
  above it and dip depth growing with mix; BP subtle THD; even+odd harmonics
  above threshold and clean below; MIX1 harmonics in the mix; gain accuracy ±18
  dB; oversampler latency centroids 0 / 47 / 54.5 and alias suppression
  (−9.9 → −43.8 dB); hiss level/determinism/L-R decorrelation; 50/60
  Hz hum lines and clean off; extreme settings finite (peak 306); Big Bottom
  at bb 0 bit-identical to a preset without the keys (and the MIX1 4 kHz
  reference still +5.94 dB), bb 10 boosts 50 Hz −30 dBFS by +10.54 dB vs
  bb 0 with 1 kHz at +0.003 dB, quiet-vs-loud 50 Hz diff 8.55 dB, 50 Hz
  0 dBFS peak 1.264, 100–300 ms burst tail −40.51 dBFS vs silence, left-only
  tone leaves R bit-identical, same boost at 44.1/48/96 kHz, and bb/bb_freq
  clamp + save/parse/print round-trip; mid/side linear commutation
  (max diff 5.96e-08), the M/S decomposition recombining to the LR result
  (4.68e-07, also 4.92e-07 with Big Bottom on M/S), the nonlinear
  discriminator (rms diff 0.0247 / −20.05 dB rel), exact mono/pure-side
  symmetry in MIX1, bit-identical hiss+hum on silence, ch==1 passthrough,
  and stereo clamp + old-file/unknown-value + save/parse/print round-trip;
  two-band on the 1 kHz + 4 kHz probe (split 2500 Hz, drive 18 dB): differs
  from single-band (A3 0.0040 vs 0.0118, B8 0.0078 vs 0.0052), `hi_mix = 0`
  suppresses B8/B12 by −40.7/−46.6 dB while A3 stays (−0.71 dB),
  `ax_mix = 0` suppresses A3/A2 by −22.0/−63.0 dB while B8 stays (−0.08 dB),
  both at 10 together (A2 0.0077, A3 0.0040, B8 0.0078, B12 0.0022),
  isolated hi-wet linearity (`hi_mix` 5 = 0.500× 10 at 8/12 kHz), per-band
  gate (loud/quiet 0.10/0.002 swapped: A3 0.0019 vs B8 1.3e-06, and
  B8 0.0077 vs A3 1.4e-05), AX ignoring both mixes with both bands present,
  linear LR4-allpass magnitudes matching single-band, extreme bands=2 in
  MS/all modes finite (peak 12.9), chunk-size invariance (512/7-frame
  chunks bit-identical), and bands/split/hi_mix clamp + save/parse/print
  round-trip + `split_hz` alias + old-file-exactly-bands=1; per-band tuning
  on the same probe (shared drive 18 dB / thresh −42 dBFS): drive
  lo=30/hi=0 (A3 +6.3 dB, B8 −24.5 dB, B12 −32.5 dB vs inherit) and the swap
  lo=0/hi=30 (A3 −19.0 dB, B12 +12.2 dB, B8 −4.9 dB), threshold lo=−45/hi=−6
  dBFS (A3 −0.71 dB, B8 −40.7 dB, B12 −46.6 dB) and the swap lo=−6/hi=−45
  (B8 −0.08 dB, A3 −22.0 dB, A2 −63.0 dB), inherit == numbers equal to
  drive/thresh and lo=hi=24 == drive=24 bit-identical, bands=1 ignoring the
  overrides bit-identically, extreme per-band values with stereo=ms +
  linear_phase in all modes finite (peak 14.4), chunk invariance, and
  lo/hi drive+thresh clamp (99/−5 and 10/−90) with the sentinel
  preserved/default + save/parse/print round-trip (numbers and `inherit`)
  + old-file-loads-inherit rendering exactly as inherit; three-band on the
  1 kHz + 4.2 kHz + 9 kHz probe (split 2500 / split2 6000 Hz, drive 18 dB):
  differs from bands=2 and bands=1 (A3 0.00066, B8.4k 0.00321 vs
  0.00287 in bands=2, C18k 0.00426 vs 0.00375), amount isolation
  (`hi_mix = 0`: C18k −34.7 dB; `mid_mix = 0`: B8.4k −30.5 dB, B12.6k
  −39.5 dB; `ax_mix = 0`: A3 −96.5 dB, with the other bands within
  0.3 dB), mid_drive 30 vs 0 (B8.4k +18.6 dB, B12.6k +49.7 dB, A3
  +0.37 dB, C18k −0.06 dB), per-band threshold arranged to pass only one
  band at a time and swapped (mid-only: B8.4k −0.23 dB, A3 −95.2 dB,
  C18k −34.7 dB; low-only and high-only likewise), mid inherit ==
  numbers equal to drive/thresh and lo=mid=hi=24 == drive=24
  bit-identical, AX ignoring all three mixes with all bands present, BP
  bit-identical to bands=1, MIX2 reconstructed as dry + 0.45·AP[wet]
  with max diff 0.0, the linear nested-sum dip between crossovers
  (4 kHz −1.64 dB vs bands=1 −0.01 dB, not an allpass), bands/split2/
  mid_mix/mid_drive/mid_thresh clamps incl. the split2 ordering rule
  and the sentinel, preset round-trip + print + `split_hi` alias +
  old-file loads (bands=1 defaults rendering exactly as bands=1, and a
  no-new-keys bands=2 file rendering exactly as bands=2), extreme
  bands=3 with stereo=ms + linear_phase + noise/hum + bb in all modes
  finite (peak 16.2), and chunk invariance (512/7-frame chunks
  bit-identical); linear-phase at
  hp 200/1000/6000 Hz on the AX gate-shut probe: coefficient-DTFT magnitude
  vs |HP2| max 0.570/0.568/0.577 dB over 20 Hz..18 kHz with the −3.01 dB
  corner at fc, engine tone probes at 0.1..4×fc to 0.570/0.023/0.001 dB,
  exactly symmetric impulse response, centred group-delay variation
  <1e-12 samples (vs 12.58 samples for the biquad at fc 1000 Hz), tone phase
  at 2×fc +0.0000 rad on vs +0.7524 rad off, dry delay +512 exactly (54 →
  566 at 4×, band delay unchanged), dry centroid 566.50, total latency
  12.85/11.80/5.90 ms at 44.1/48/96 kHz, MIX1 dry+wet in-phase +6.02 dB at
  4 kHz, two-band split of the FIR band (A3/B8 present; linear LR4 sum
  matches single-band), exact mono symmetry in MS, bit-identical silence
  hiss+hum, extreme settings finite in all modes (peak 13.1), chunk
  invariance, ~32× realtime factor, and linear_phase clamp + save/parse/
  print round-trip + old/unknown-file loads off.
- `tools/hx_smooth_check`: first `hx_apply_rt` equals `hx_apply` bit-for-bit;
  live output-gain and AX MIX changes ramp without clicks and settle; a live
  bb 0 → 10 change ramps click-free (max jump 0.0025 vs 0.0016 steady) and
  settles +3.81 dB at 50 Hz, bb_freq re-applies instantly, and a live
  stereo lr → ms → lr switch applies instantly (topology), stays finite
  and settles back to the warm-up level (−15.24 dBFS); live bands 1 → 2,
  `hi_mix` 10 → 0 and split 2500 → 3500 Hz all apply instantly (topology),
  stay finite, the hi_mix change settles with 8 kHz −40.7 dB down, and
  bands 2 → 1 resettles (+0.00 dB at 8 kHz vs the bands=1 warm-up); live
  per-band `hi_drive` inherit(12 dB) → 24 dB and `lo_thresh`
  inherit(−42 dBFS) → −6 dBFS apply instantly (topology, like
  `drive`/`thresh`), stay finite and settle (12 kHz +20.2 dB, 3 kHz
  −17.4 dB), and returning both to inherit resettles at +0.00 dB at
  12 kHz; a live bands 2 → 3 switch applies instantly (topology), stays
  finite and settles with 8.4 kHz present (0.0032 vs 0.0029 in bands=2),
  a live `mid_mix` 10 → 0 applies instantly and settles with 8.4 kHz
  −30.5 dB down, and bands 3 → 2 resettles (−0.00 dB at 8.4 kHz vs the
  bands=2 warm-up); a live linear_phase off → on switch applies instantly, grows
  the dry delay by
  exactly 512, stays finite with a 0.199 max sample jump (vs 0.101 steady —
  the phase-step transient) and settles, and on → off resettles exactly at
  the warm-up level (−17.08 dBFS).
- CLI checks: all presets parse; every override (incl. `--stereo`,
  `--bb`/`--bb-freq`, `--bands`/`--split`/`--split2` (and the
  `--split-hi` alias)/`--hi-mix`/`--mid-mix`,
  `--lo-drive`/`--hi-drive`/`--mid-drive`/`--lo-thresh`/`--hi-thresh`/
  `--mid-thresh` incl. `inherit`,
  `--linear-phase`) appears in
  `--print-config`; raw render of the `aux`
  preset adds H2/H3 harmonics to a 4 kHz tone; raw Big Bottom render
  boosts 50 Hz and leaves 1 kHz; raw mid/side render commutes in the
  linear setting, differs nonlinearly (rms diff 0.0247), and leaves the
  silence hiss+hum bit-identical; raw two-band render separates the probe
  bands (`hi_mix = 0` puts B8 −40.7 dB down, `ax_mix = 0` puts A3 −22.0 dB
  down); raw per-band render separates by drive (lo=30/hi=0: A3 +6.3 dB,
  B8 −24.5 dB vs inherit) and by threshold (lo=−45/hi=−6: B8 −40.7 dB;
  swapped A3 −22.0 dB), with numbers equal to drive/thresh bit-identical
  to inherit; raw three-band render separates the probe bands
  (`hi_mix = 0` puts C18k −34.7 dB down, `mid_mix = 0` puts B8.4k
  −30.5 dB down, mid_drive 30 vs 0 moves B8.4k +18.6 dB with A3/C18k
  within 0.4 dB), with mid numbers equal to drive/thresh bit-identical
  to inherit; raw linear-phase render at fc (AX 1 kHz, hp 1000: −3.01 dB target
  matched, corrected phase ~0, differs from off); ffmpeg wav→wav round-trip; emit-conf
  monitor/mic/system/label shapes.
- `tools/hx_host_check`: 21 checks — LADSPA descriptor id 25001,
  `huruexciter_ax`, 5 ports; plugin output bit-identical to CLI; live shared-
  file edit steps output by exactly −9.000 dB; bypass transparent and flag
  published/cleared; per-channel in/out/ax levels+peaks and 96 spectrum bins
  published; deactivate clears running.
- `tools/shared_lifecycle_check`: 36 checks — create/default, reopen,
  short-file extension, corrupt backup/reset, `create=0` untouched/missing,
  and an old HXE6/schema-6 file backed up and reset to the HXE7 defaults
  (including bands=1/split 2500/split2 6000/hi_mix 5/mid_mix 5/
  linear_phase off and the six per-band overrides at inherit).
- `bin/chain-check`: private PipeWire host accepts the emitted config, maps
  Bypass as control 0 and audio ports 0/1 in, 2/3 out.
- `bin/ctl-check`: full `huruexciter-ctl` dry-run suite (on/off/use/unuse,
  bypass/latency without restart, device listing/selection/validation,
  monitor→native tap, source-mode mute, recorded-while-off, racked locks).

`bin/gui-test` passes both Qt suites: model tests (defaults/clamping incl.
bands/split/split2/hi_mix/mid_mix/linear_phase and the per-band
drive/thresh overrides incl. the mid pair,
undo/redo grouping, preset round-trip incl. tuning
fields, bb/bb_freq, stereo, bands/split/split2/hi_mix/mid_mix,
linear_phase and the
per-band overrides incl. inherit, shared round-trip incl.
stereo, the three-band fields, linear_phase and the per-band overrides,
live engine with test noise and a WAV, chain/device dry-run, racked routing)
the MODEL panel's model API (band topology, per-band overrides + inherit
sentinel/reset, clamp + split2 ordering rules, undo/redo grouping and
preset round-trip) and QML wiring tests (hardware face objects, clicking
MODE/METER/MAINS, AX MIX dim in BP/AX, knob drag → shared file + single
undo, MODEL panel: bands selector reveals split/split2 and enables the
mid/high mix knobs, stereo/linear-phase selectors, split knob drag, per-band
override drag + double-click reset to inherit, popup closes again, demo VU
meters binding to the selected meter source, device picker Binding refresh,
racked pickers lock). It also writes `build/smoke.png`.

## Notes / not doing yet

- No external sidechain, more than three bands, or analog component
  modeling beyond hiss/hum. The two- and three-band splits, per-band
  tuning (per-sub-band drive/threshold overrides) and the linear-phase
  HPF themselves are in (see above);
  what remains for linear phase is only the fixed 1025-tap design (no
  per-band linear-phase crossover).
- Plugin latency is the harmonic-creator oversampler's 0/47/54.5 frames
  (1×/2×/4×), plus 512 frames with `linear_phase = on` (the LADSPA
  descriptor has no latency-reporting mechanism, so this is documented,
  not reported; `hx_total_latency()` carries the number in the core);
  hosts/filter-chain do not compensate it. The ctl's `node.latency`
  request is a graph-quantum setting, not plugin PDC.
- Preset keys not on the face (`hp`, `drive`, `bias`, `thresh`, `phase`,
  `oversample`, `stereo`, `bb_freq`, `bands`, `split`, `split2`, `hi_mix`,
  `mid_mix`, `lo_drive`, `hi_drive`, `mid_drive`, `lo_thresh`, `hi_thresh`,
  `mid_thresh`, `linear_phase`) apply
  instantly when changed (`bb` blends like AX MIX; `hi_mix`/`mid_mix` and
  the per-band drive/threshold overrides are topology tunings and apply
  instantly too, like `drive`/`thresh`); the window's MODEL panel exposes
  `stereo`, `linear_phase`, `bands`/`split`/`split2`, `hi_mix`/`mid_mix`,
  the shared `drive`/`thresh` and the per-band drive/threshold overrides.
  `hp`, `bias`, `phase`, `oversample` and Big Bottom (`bb`/`bb_freq`) stay
  presets/CLI.

## Layout

```
src/huruexciter_dsp.{c,h}      exciter DSP core: HPF (biquad or linear-phase
                               FIR), oversampled harmonic creator, gate, DC
                               blocker, MIX2 allpass, Big Bottom sidechain,
                               mid/side transform, two-/three-band LR4 split +
                               per-band tuning, linear-phase FIR, noise/hum,
                               gain metering
src/huruexciter_presets.c      preset defaults/clamp/parser/printer
src/huruexciter_shared.{c,h}   GUI <-> plugin mmap struct + seqlock helpers
src/huruexciter_ladspa.c       LADSPA plugin (id 25001, label huruexciter_ax)
src/huruexciter_cli.c          offline renderer (ffmpeg) + --raw + --emit-conf
src/gui/                       ExcModel, ExcEngine, Theme, Main/HardwarePanel/
                               VuMeter/SelectorKnob/Knob QML
src/ladspa_min.h               vendored 32-bit-safe LADSPA header
tools/exc_harness.c            numeric checks
tools/hx_smooth_check.c        live-change smoothing checks
tools/hx_host_check.c          dlopen the .so, bit-identical/live edit/bypass
tools/shared_lifecycle_check.c shared file lifecycle checks
tests/gui_tests.cpp            model tests
tests/qml_wiring_tests.cpp     real Main.qml mouse/knob/picker tests
bin/                           huruexciter-ctl, exc-check, ctl-check,
                               chain-check, gui-build, gui-test
presets/*.exc                  bundled presets
```
