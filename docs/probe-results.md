# Oscillator probe results (Task 7)

The absolute index readings at the last dumped call, at the top as the plan requires. 11.0 and 5.5 would mean the parameter store holds real units; 1.0 and 0.5 would mean normalized ones. The absolute value is never a failure.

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

## Mean of the last dumped call, per buffer and scenario

| buffer | base | pitch | ratio | index | index_half | timbre | timbre_half | shape | noise | offset | timbre_step |
|---|---|---|---|---|---|---|---|---|---|---|---|
| row0 | +0 | +0 | +0 | +0 | +0 | +0 | +0 | +0 | +0 | +0 | - |
| row1 | +0.0282118 | +0.0282118 | +0.0282118 | +0.0282118 | +0.0282118 | +0.0282118 | +0.0282118 | +0.0282118 | +0.0282118 | +0.0282118 | - |
| row2 | -0.00199834 | -0.00199834 | -0.00199834 | -0.00199834 | -0.00199834 | -0.00199834 | -0.00199834 | -0.00199834 | -0.00199834 | -0.00199834 | - |
| row3 | +0 | +0 | +0 | +0 | +0 | +0 | +0 | +0 | +0 | +0 | - |
| row4 | +0 | +0 | +0 | +0 | +0 | +0 | +0 | +0 | +0 | +0 | - |
| row5 | +0.000326563 | +0.000326563 | +0.000326563 | +0.000326563 | +0.000326563 | +0.000326563 | +0.000326563 | +0.000326563 | +0.000326563 | +0.000326563 | - |
| row6 | +0 | +0 | +0 | +0 | +0 | +0 | +0 | +0 | +0 | +0 | - |
| row7 | -0.431641 | -0.431641 | -0.431641 | -0.431641 | -0.431641 | -0.431641 | -0.431641 | -0.431641 | -0.431641 | -0.431641 | - |
| in1 | +0.000487332 | +0.000487332 | +0.000487332 | +0.000487332 | +0.000487332 | +0.000487332 | +0.000487332 | +0.000487332 | +0.000487332 | +0.000487332 | +0.00140551 |
| in2 | +0 | +0 | +0 | +0 | +0 | +0 | +0 | +0 | +0 | +0 | +0 |
| in3 | -0.644141 | -0.644141 | -0.644141 | -0.644141 | -0.644141 | -0.644141 | -0.644141 | -0.644141 | -0.644141 | -0.644141 | -0.512109 |
| in4 | +0.000487332 | +0.000487332 | +0.000487332 | +0.000487332 | +0.000487332 | +0.000487332 | +0.000487332 | +0.000487332 | +0.000487332 | +0.000487332 | +0.00140551 |
| in5 | +0.000487332 | +0.000487332 | +0.000487332 | +0.000487332 | +0.000487332 | +0.000487332 | +0.000487332 | +0.000487332 | +0.000487332 | +0.000487332 | +0.00140551 |
| in6 | -0.00296087 | -0.00296087 | -0.00296087 | -0.00296087 | -0.00296087 | -0.00296087 | -0.00296087 | -0.00296087 | -0.00296087 | -0.00296087 | -0.00176493 |
| in7 | +0 | +0 | +0 | +0 | +0 | +0 | +0 | +0 | +0 | +0 | - |
| in8 | +0 | +0 | +0 | +0 | +0 | +0 | +0 | +0 | +0 | +0 | - |
| in9 | -8.58688e-08 | -8.58688e-08 | -8.58688e-08 | -8.58688e-08 | -8.58688e-08 | -8.58688e-08 | -8.58688e-08 | -8.58688e-08 | -8.58688e-08 | -8.58688e-08 | - |
| carrier | +0.568433 | +0.568433 | +0.568433 | +0.568433 | +0.568433 | +0.568433 | +0.568433 | +0.568433 | +0.568433 | +0.568433 | - |
| mod | -0.432539 | -0.432539 | -0.432539 | -0.432539 | -0.432539 | -0.432539 | -0.432539 | -0.432539 | -0.432539 | -0.432539 | - |

## Assertions

- FAIL: at the last call in range (6), the in-buffers that differ between base and timbre are none, the ones that also differ for timbre_half are none, and those identical under shape/noise/offset are 6 of six (in1, in2, in3, in4, in5, in6). No single buffer can be identified as the timbre argument.
- FAIL: no timbre argument identified, so the reciprocal mapping cannot be evaluated.
- FAIL: no timbre argument identified, so the step rewrite test cannot run.
- PASS: voice and core readings agree per call; the settled index reading is 11 and index_half reads 5.5, exactly half.

## Supplementary diagnostics (why the assertions fail)

The three failures are measurement results, not tooling problems: the plan's
static expectations do not match what the oscillator actually receives. Each
number below comes from separate diagnostic renders (the standard scenario set
is untouched) with `AALTO2MOD_PROBE_CALLS` / `AALTO2MOD_PROBE_BUFFERS` widened.

### The call geometry differs from the plan's reading

- The oscillator runs **4 times per 64-frame host block** (604 calls in a
  0.2 s render = 151 blocks x 4): one call is 64 internal samples = 16 host
  frames, i.e. the core runs at 4x oversampling.
- Calls 1..4 are the discarded warm-up block: the voice's oscillator runs there
  (the `index` scenario's `index_param.txt` reads the store default 0.0 for
  calls 1..8 and 11.0 from call 9 on, one host block after the harness applied
  the change before the note phase).
- So the default range `1:6` lands inside the warm-up and the first note block,
  and `1:60` covers only host frames 0..960 (0.02 s) — before the 0.03 s step.

### The timbre argument is in2 and carries the raw knob value

At settled calls (diagnostic range 590:604, call 600; values constant within
the call, min = max = mean):

| buffer | base | timbre_half (0.5) | timbre (1.0) | follows |
|---|---|---|---|---|
| in2 | 0 | 0.4999999 | 0.9999998 | **timbre knob, raw** |
| in4 | 0.004583333 | 0.004583333 | 0.004583333 | index (11 -> 0.06037440, 5.5 -> 0.03359198) |
| in7 | 0 | 0 | 0 | index (11 -> 0.05041661 = 11 x 0.004583333, 5.5 -> 0.02520831) |
| in3 | 0 | 0 | 0 | waveshape (0.9 -> 0.72) |
| in8 | 0 | 0 | 0 | noise (0.5 -> 0.25) |
| in6, in9 | 0.004583333, 0.08196203 | same | same | offset (0.9 -> in6 0.007916667), ratio, offset |
| carrier, mod | audio | audio | audio | everything |

Exactly one in-buffer follows the timbre knob; it is in2, not in4. Its value is
the raw knob position (0, 0.5, 1), not `1/(a + b*u + 1)`: the plan's model with
`t0 ~= 1`, `a ~= 0`, `b ~= 125` is contradicted — t0 = 0 makes `1/t0 - 1`
undefined. The reciprocal mapping, if it exists, happens inside `processCore`,
not before it. (For reference, in1/in5 mean 0.0045833 like in4 — phase
increments; in9 carries audio in a feedback path.)

### The step rewrite test

With the step at 0.03 s (diagnostic range 1:200, buffers in1..in6): in2 stays
exactly 0 until call 193 and then ramps in control steps of ~64 host frames,
e.g. calls 193/194 mean 0.008819134/0.034720731 — and the two halves of the
buffer carry **different values** while ramping (call 193: [0:32] 0.003243080,
[32:64] 0.014395188). Two measured consequences:

- The knob change reaches in2 at call 193, i.e. host frame ~3072 (0.064 s),
  far outside the amended `1:60` dump range — the step is never seen there.
- Each `processCore` call rewrites only half of the 64-float buffer ([0:32] vs
  [32:64]); the halves agree only once the value has settled. For the later
  timbre route this is the plan's own warning: the buffer is not fully
  rewritten per call, so it must not be edited in place blindly. (For
  comparison, in the plain-timbre diagnostic the first movement is at call 9,
  the ramp reaches ~0.0902 by call 18 and 0.9999998 when settled.)

### What was confirmed

- The parameter store holds **real units**: `osc/index` reads 11.0 at norm 1
  and 5.5 at norm 0.5, exactly as the plan assumed (not normalized 1.0/0.5).
- `onVoiceOscillator` and `afterCore` read the same store value per call.
- With the hooks installed and the probe off, the default render stays
  bit-identical to the pristine build (tools/test_params.py, zero tolerance).

Status: `mod/src/dsp_facts.hpp` is deliberately left unfilled; the controller
rules on this evidence.
