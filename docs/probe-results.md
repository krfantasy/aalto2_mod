# Oscillator probe results (Task 7)

The index readings at the top are each the reading of the last core call of the scenario's render, call 1208. The static scenarios dump buffers of settled calls 589:604; timbre_step dumps calls 1:200 of in1..in6 to follow the ramp.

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

## Facts (measured)

- The timbre control arrives on **in2** as the raw knob position (0..1): knob 0.0 -> 0, knob 0.5 -> 0.499999881, knob 1.0 -> 0.999999762. No reciprocal mapping before the core; the plan's kTimbreRecipA/kTimbreRecipB are dropped.
- The step probe shows both half-block buffers **redrawn in full on every call**: consecutive calls differ in both halves, and the rise continues across each invocation's internal call boundary (first half-block, then second). The even -> next odd boundary repeats the row because the next voice starts its first half-block on identical input rows. In-place editing is safe.
- The parameter store holds **real units**: osc/index reads 11 at norm 1 and 5.5 at norm 0.5, and the voice and the core helper read the same value on every line.
- Geometry (derived from index_param.txt): **8 processCore calls and 4 oscillator invocations per 64-frame host block**, 2 core calls of 64 samples per voice block — 1208 core lines and 604 voice lines over 151 host blocks (one warm-up, 150 note blocks). Core sample rate **96000 per second per voice**. On the pitch scenario, row5 and in1 of the sounding voice read note / 48000 at both notes, 220 Hz and 440 Hz. The earlier record of 4 calls per host block and 192,000 samples per second counted voice lines as core calls.
- The input rows are in **real knob units**: row3 is the index knob (11 / 5.5 at norm 1 / 0.5) and row4 the timbre knob (1 / 0.5); row5 is the pitch increment. Rows that follow each knob: pitch -> row5; ratio -> row1; index -> row3; index_half -> row3; timbre -> row4; timbre_half -> row4; shape -> row7; noise -> row0; offset -> row2. The handoff document had index and timbre one row off.

## Which voice each column reads

- base: no distinguishable sounding voice in host block 74 (counting from 0 at the discarded warm-up block): all 4 voices read row5 = 0.00458333; every voice in the block dumps the same values, so the cells are the sounding voice's as well
- pitch: sounding voice 593 in host block 74 (counting from 0 at the discarded warm-up block) (row5 = 0.00916667 against 0.00458333 for the other voices)
- ratio: no distinguishable sounding voice in host block 74 (counting from 0 at the discarded warm-up block): all 4 voices read row5 = 0.00458333; every voice in the block dumps the same values, so the cells are the sounding voice's as well
- index: no distinguishable sounding voice in host block 74 (counting from 0 at the discarded warm-up block): all 4 voices read row5 = 0.00458333; every voice in the block dumps the same values, so the cells are the sounding voice's as well
- index_half: no distinguishable sounding voice in host block 74 (counting from 0 at the discarded warm-up block): all 4 voices read row5 = 0.00458333; every voice in the block dumps the same values, so the cells are the sounding voice's as well
- timbre: no distinguishable sounding voice in host block 74 (counting from 0 at the discarded warm-up block): all 4 voices read row5 = 0.00458333; every voice in the block dumps the same values, so the cells are the sounding voice's as well
- timbre_half: no distinguishable sounding voice in host block 74 (counting from 0 at the discarded warm-up block): all 4 voices read row5 = 0.00458333; every voice in the block dumps the same values, so the cells are the sounding voice's as well
- shape: no distinguishable sounding voice in host block 74 (counting from 0 at the discarded warm-up block): all 4 voices read row5 = 0.00458333; every voice in the block dumps the same values, so the cells are the sounding voice's as well
- noise: no distinguishable sounding voice in host block 74 (counting from 0 at the discarded warm-up block): all 4 voices read row5 = 0.00458333; every voice in the block dumps the same values, so the cells are the sounding voice's as well
- offset: no distinguishable sounding voice in host block 74 (counting from 0 at the discarded warm-up block): all 4 voices read row5 = 0.00458333; every voice in the block dumps the same values, so the cells are the sounding voice's as well
- timbre_step: no complete host block of voice dumps in its range; the core cells are the last dumped call, 200

## Mean per buffer and scenario

Cells are the mean of one dump: the input rows of the voice named above, and the core buffers of that voice's last call of its block (call 594 for the static scenarios), or for timbre_step the last dumped call (200). A dash marks a buffer that was not dumped or that the voices of the block disagree on.

| buffer | base | pitch | ratio | index | index_half | timbre | timbre_half | shape | noise | offset | timbre_step |
|---|---|---|---|---|---|---|---|---|---|---|---|
| row0 | +0 | +0 | +0 | +0 | +0 | +0 | +0 | +0 | +0.5 | +0 | - |
| row1 | +1 | +1 | +8 | +1 | +1 | +1 | +1 | +1 | +1 | +1 | - |
| row2 | +0 | +0 | +0 | +0 | +0 | +0 | +0 | +0 | +0 | +0.00333333 | - |
| row3 | +0 | +0 | +0 | +11 | +5.5 | +0 | +0 | +0 | +0 | +0 | - |
| row4 | +0 | +0 | +0 | +0 | +0 | +1 | +0.5 | +0 | +0 | +0 | - |
| row5 | +0.00458333 | +0.00916667 | +0.00458333 | +0.00458333 | +0.00458333 | +0.00458333 | +0.00458333 | +0.00458333 | +0.00458333 | +0.00458333 | - |
| row6 | +0 | +0 | +0 | +0 | +0 | +0 | +0 | +0 | +0 | +0 | - |
| row7 | +0 | +0 | +0 | +0 | +0 | +0 | +0 | +0.72 | +0 | +0 | - |
| in1 | +0.00458333 | +0.00916667 | +0.00458333 | +0.00458333 | +0.00458333 | +0.00458333 | +0.00458333 | +0.00458333 | +0.00458333 | +0.00458333 | +0.00458333 |
| in2 | +0 | +0 | +0 | +0 | +0 | +1 | +0.5 | +0 | +0 | +0 | +0.0347207 |
| in3 | +0 | +0 | +0 | +0 | +0 | +0 | +0 | +0.72 | +0 | +0 | +0 |
| in4 | +0.00458333 | +0.00916667 | +0.00458333 | +0.0603744 | +0.033592 | +0.00458333 | +0.00458333 | +0.00458333 | +0.00458333 | +0.00458333 | +0.00458333 |
| in5 | +0.00458333 | +0.00916667 | +0.00458333 | +0.00458333 | +0.00458333 | +0.00458333 | +0.00458333 | +0.00458333 | +0.00458333 | +0.00458333 | +0.00458333 |
| in6 | +0.00458333 | +0.00916667 | +0.0366667 | +0.00458333 | +0.00458333 | +0.00458333 | +0.00458333 | +0.00458333 | +0.00458333 | +0.00791667 | +0.00458333 |
| in7 | +0 | +0 | +0 | +0.0504166 | +0.0252083 | +0 | +0 | +0 | +0 | +0 | - |
| in8 | +0 | +0 | +0 | +0 | +0 | +0 | +0 | +0 | +0.25 | +0 | - |
| in9 | +0.081962 | +0.0756131 | -0.025927 | +0.081962 | +0.081962 | +0.081962 | +0.081962 | +0.081962 | +0.081962 | +0.0722438 | - |
| carrier | -0.63085 | -0.562977 | -0.63085 | +0.00890309 | -0.520035 | +0.815754 | +0.97953 | -0.307562 | -0.63085 | -0.63085 | - |
| mod | -0.736703 | -0.287696 | +0.12287 | -0.736703 | -0.736703 | -0.736703 | -0.736703 | -0.736703 | -0.532037 | -0.240633 | - |

## Assertions

- PASS 1: exactly one in-buffer follows the timbre knob at the settled call 594: in2 — it differs between base and timbre and between base and timbre_half, and is identical between base and each of shape, noise and offset.
- PASS 2: in2 carries the timbre knob position itself: knob 0.0 -> 0, knob 0.5 -> 0.499999881, knob 1.0 -> 0.999999762 — all within 0.001 of their knob. There is no reciprocal mapping before the core.
- PASS 3: in2 first moves away from 0 at call 193; every following dumped call up to 200 differs from its predecessor in both halves [0:32] and [32:64] — the buffer is redrawn in full on every call — and the rise continues across each invocation's internal call boundary (first sample of call n+1 >= last sample of call n for every odd n). The buffer may be edited in place.
- PASS 4: voice and core readings agree on every line; the index readings are 11 and 5.5 (within 1e-06 of 11.0 and 5.5). The parameter store holds real units.
- PASS 5: geometry derived from index_param.txt: 1208 core lines and 604 voice lines per render over 151 host blocks = 8 processCore calls and 4 oscillator invocations per 64-frame host block, 2 core calls per voice block; the core sample rate is 96000 per second per voice (2 x 64 x 48000 / 64), and row5 and in1 of the sounding voice read note / 48000 at both notes (0.00916666631 at 440 Hz, 0.00458333315 at 220 Hz).
- PASS 6: the input rows are in real knob units — row3 follows the index knob and row4 the timbre knob: pitch -> row5; ratio -> row1; index -> row3; index_half -> row3; timbre -> row4; timbre_half -> row4; shape -> row7; noise -> row0; offset -> row2.
