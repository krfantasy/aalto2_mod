# Oscillator probe results (Task 7)

The absolute index readings at the last dumped call, at the top as the plan requires. The static scenarios dump settled calls 589:604, timbre_step dumps calls 1:200 of in1..in6.

- `base`: index reading +0
- `pitch`: index reading +0
- `ratio`: index reading +0
- `index`: index reading +11
- `index_half`: index reading +5.5
- `timbre`: index reading +0
- `timbre_half`: index reading +0
- `shape`: index reading +0
- `noise`: index reading +0
- `offset`: index reading +0
- `timbre_step`: index reading +0

## Facts (measured, per the controller's rulings)

- Geometry: the oscillator runs **4 processCore calls per 64-frame host block** (each call writes 64 core samples, i.e. 192,000 core samples per second at a 48 kHz host); the discarded warm-up block runs its calls too, which is why settled dumps start at call 589.
- The timbre control arrives on **in2** as the raw knob position (0..1): base -> 0, timbre_half -> 0.499999881, timbre -> 0.999999762. No reciprocal mapping before the core; the plan's kTimbreRecipA/kTimbreRecipB are dropped.
- The step probe shows both half-block buffers **redrawn in full on every call**: consecutive calls differ in both halves, and the rise continues across the invocation's internal call boundary. The two shapes are the two half-blocks' resampled control rows, with the oscillator invoked twice per host block on identical input rows — not a half-written buffer, so in-place editing is safe.
- The parameter store holds **real units**: osc/index reads 11 at norm 1 and 5.5 at norm 0.5, and the voice and the core helper read the same value per call.

## Mean of the last dumped call, per buffer and scenario

| buffer | base | pitch | ratio | index | index_half | timbre | timbre_half | shape | noise | offset | timbre_step |
|---|---|---|---|---|---|---|---|---|---|---|---|
| row0 | +0 | +0 | +0 | +0 | +0 | +0 | +0 | +0 | +0.5 | +0 | - |
| row1 | +1 | +1 | +8 | +1 | +1 | +1 | +1 | +1 | +1 | +1 | - |
| row2 | +0 | +0 | +0 | +0 | +0 | +0 | +0 | +0 | +0 | +0.00333333 | - |
| row3 | +0 | +0 | +0 | +11 | +5.5 | +0 | +0 | +0 | +0 | +0 | - |
| row4 | +0 | +0 | +0 | +0 | +0 | +1 | +0.5 | +0 | +0 | +0 | - |
| row5 | +0.00458333 | +0.00458333 | +0.00458333 | +0.00458333 | +0.00458333 | +0.00458333 | +0.00458333 | +0.00458333 | +0.00458333 | +0.00458333 | - |
| row6 | +0 | +0 | +0 | +0 | +0 | +0 | +0 | +0 | +0 | +0 | - |
| row7 | +0 | +0 | +0 | +0 | +0 | +0 | +0 | +0.72 | +0 | +0 | - |
| in1 | +0.00458333 | +0.00458333 | +0.00458333 | +0.00458333 | +0.00458333 | +0.00458333 | +0.00458333 | +0.00458333 | +0.00458333 | +0.00458333 | +0.00458333 |
| in2 | +0 | +0 | +0 | +0 | +0 | +1 | +0.5 | +0 | +0 | +0 | +0.0347207 |
| in3 | +0 | +0 | +0 | +0 | +0 | +0 | +0 | +0.72 | +0 | +0 | +0 |
| in4 | +0.00458333 | +0.00458333 | +0.00458333 | +0.0603744 | +0.033592 | +0.00458333 | +0.00458333 | +0.00458333 | +0.00458333 | +0.00458333 | +0.00458333 |
| in5 | +0.00458333 | +0.00458333 | +0.00458333 | +0.00458333 | +0.00458333 | +0.00458333 | +0.00458333 | +0.00458333 | +0.00458333 | +0.00458333 | +0.00458333 |
| in6 | +0.00458333 | +0.00458333 | +0.0366667 | +0.00458333 | +0.00458333 | +0.00458333 | +0.00458333 | +0.00458333 | +0.00458333 | +0.00791667 | +0.00458333 |
| in7 | +0 | +0 | +0 | +0.0504166 | +0.0252083 | +0 | +0 | +0 | +0 | +0 | - |
| in8 | +0 | +0 | +0 | +0 | +0 | +0 | +0 | +0 | +0.25 | +0 | - |
| in9 | +0.00984272 | +0.00984272 | +0.0388387 | +0.00984272 | +0.00984272 | +0.00984272 | +0.00984272 | +0.00984272 | +0.00984272 | -0.0048021 | - |
| carrier | +0.645457 | +0.645457 | +0.645457 | -0.186232 | +0.140972 | -0.0313301 | -0.367438 | +0.319226 | +0.645457 | +0.645457 | - |
| mod | +0.752362 | +0.752362 | -0.0465642 | +0.752362 | +0.752362 | +0.752362 | +0.752362 | +0.752362 | +0.566733 | +0.274952 | - |

## Assertions

- PASS: exactly one in-buffer follows the timbre knob at the settled call 604: in2 — it differs between base and timbre and between base and timbre_half, and is identical between base and each of shape, noise and offset.
- PASS: in2 carries the timbre knob position itself: base -> 0, timbre_half -> 0.499999881, timbre -> 0.999999762 — all within 0.001 of 0, 0.5 and 1.0. There is no reciprocal mapping before the core.
- PASS: in2 first moves away from 0 at call 193; every following dumped call up to 200 differs from its predecessor in both halves [0:32] and [32:64] — the buffer is redrawn in full on every call — and the rise continues across the invocation's internal call boundary (first sample of call n+1 >= last sample of call n for each odd n). The invocation repeats (even -> next odd) restart the same half-block row, as the identical input rows predict. The buffer may be edited in place.
- PASS: voice and core readings agree per call; the index readings are 11 and 5.5 (within 1e-06 of 11.0 and 5.5). The parameter store holds real units.
