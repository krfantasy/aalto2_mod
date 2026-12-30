# aalto2mod

FM, AM and timbre toggles for Aalto 2. A binary mod of the owner's own licensed copy of
Madrona Labs Aalto 2 (VST3, build 2.0.3, Apple Silicon), built **for fun**: a
worked, end-to-end showcase of what plugin modding is, from reading a shipped binary to
a re-signed bundle that a bit-identity test suite vouches for ("Why this repository
exists" below).

## Why this repository exists

This is a for-fun project. It was built to work out, and then show, what modding a
shipped plugin actually takes — the whole path is in the repository, so the method can
be read start to finish:

- **Reverse engineering.** `docs/research/aalto-2.0.3-arm64.md` is the map of the
  vendor binary: the structures, the oscillator call, the GUI builder, the hook sites,
  and the corrections the probe later made to the first reading. Addresses were read
  with a disassembler and checked against the running plugin.
- **Measurement over guesswork.** `tools/probe_oscillator.py` renders scenarios through
  the real plugin and dumps the oscillator's input and output buffers call by call;
  `docs/probe-results.md` records what the binary was measured to do — the input rows
  and the real parameter units; the AM and timbre routes below then run the plugin's
  own vactrol code, `ml::Vactrol`, rather than a port of it.
- **The patch.** One added load command pulls a dylib into a copy of the vendor's
  bundle. Eight hooks, one at each of eight sites, each checked against the instruction
  word it expects, hand moments of the plugin's audio and UI paths to the dylib through
  branch stubs in the binary's own code cave; the patched pages are made writable,
  changed, and made executable again; the bundle is re-signed ad hoc. The modded build
  also reports its own identity: the plugin descriptor's `name` pointer is retargeted to
  `Aalto 2 Modded` in the arm64 slice's header padding, its in-place id string is
  overwritten with the same-width `Aalto2-Mod` (the wrapper's `plugin_create` also
  compares against that string directly), and the bundle's `Info.plist` name and bundle
  identifier are changed to match. The VST3 class id is derived from the CLAP plugin id,
  so the modded build gets its own VST3 class id too.
- **State for the audio thread.** The routes need per-oscillator memory: a lock-free
  table of 256 entries whose owner, pin count and generation share one atomic word. A
  thread reads or resets an entry only while it holds a pin on it; the voice hook pins
  its oscillator's entry for the whole invocation, the timbre-meter hook at the end of
  its stage releases it, and the AM-meter hook in the publisher reads the range of
  carrier amplitude the AM route left. On the audio thread no allocation, no lock, no
  logging, no throwing — ever.
- **UI and parameters in a closed binary.** The three toggles are real VST3 parameters
  (automatable, saved in presets) drawn with the plugin's own widget classes, with the
  stock popup — locks and arrows — working.
- **Proof.** An offline VST3 harness (`harness/`) renders notes through the real modded
  plugin and the pristine one and compares them bit for bit; the offline suite pins the
  behaviour it can exercise — the routes, the crossfades, the toggle edges, the state
  round trips and the state table's pin and reclamation rules — to tests that run
  before any install. Live, real-editor and other host checks are marked separately
  where the README describes them.

The result is three new toggles in a closed commercial binary, installed alongside the
vendor's plugin, undoable with one script — and, more usefully to the next reader, a
complete worked example of the method.

## What it adds

Three toggles in the Complex Oscillator. Each switches one route of the modulation
oscillator to the carrier: to its pitch, its amplitude or its timbre. The **mod index**
is the depth they all share, the knob and whatever the patcher feeds into it: half is
half the depth, and at zero the AM and timbre routes change nothing.

| Toggle | Parameter | Default | Switched on |
|---|---|---|---|
| `fm` | `osc/fm` | on | The stock behaviour: the mod index knob sets the pitch modulation. Switched **off**, the mod index no longer reaches the carrier's pitch; the modulation's depth fades over about 25 ms, to 21 dB down, and is back within a millisecond. |
| `am` | `osc/am` | off | Ring modulation: the carrier is crossfaded toward the carrier times the modulator, as deep as the mod index stands. |
| `timbre` | `osc/timbre_mod` | off | The modulator is added to the carrier's fold amount, around the timbre knob's position, as deep as the mod index stands. At the full mod index it swings the knob's whole range to either side. |

- With the defaults the plugin renders bit for bit as the vendor's does, so every existing
  preset sounds exactly as before. The test suite proves it for the default patch, at
  44.1 and 48 kHz, and for one patch with several knobs away from their defaults (timbre,
  noise, waveshape and an envelope). The rest follows: with the default toggles the hooks
  change nothing in the oscillator's buffers, whatever the patch is.
- The three are real parameters: the host lists them under the names above, they are
  saved with the preset and they can be automated.
- **The mod index knob's modulation display is the plugin's own**, whatever the toggles.
  With an envelope or an LFO patched into the knob, the needle sweeps across the dial as
  in the vendor's plugin, with FM off as with FM on. It shows what modulates the knob, so
  it sweeps with all three toggles off as well.
- **What is patched into the mod index drives the AM and timbre routes too.** A route
  takes its depth from the mod index as the patch leaves it, sample by sample, whatever
  the source: an envelope patched into the mod index moves the route as it moves the FM,
  with the knob at zero or anywhere else. As in the vendor's plugin, a cord into the mod
  index adds nothing at its default amount, half: the patch amount has to be turned up
  or down before the cord is heard. And a route takes the row no deeper than the full
  knob, as the oscillator takes it for the FM: a cord can drive the mod index to 20,
  where the knob's own range ends at 11, and nothing sweeps further than at 11.
- **The timbre dial shows the timbre route.** With `timbre` on, the dial's trail follows
  the timbre as the modulator moves it, each voice on its own, the way the pitch dial
  moves under FM. It is the plugin's own display: the mod feeds it the timbre the
  oscillator is actually using, where the knob stands and what is patched into it plus
  the modulator's swing, in place of the knob's position alone. So with `timbre` on, both
  knobs at zero and envelope 2 patched into the mod index at full amount, the dial moves
  as the envelope opens. Measured in the harness with the editor's flag set by the
  debugger: the pair behind the dial is 0 … 0 in the first two blocks of the note,
  0 … 0.18 at 13 ms, 0.37 … 0.52 at 16 ms and 0 … 0.99 at 80 ms. With the route off the
  dial shows what it shows in the vendor's plugin. Not yet looked at in Live.
- **The carrier-out dial shows the AM route.** The upper of the two little dials at the
  right edge of the oscillator panel is `osc/carrier_out`, the carrier's output level. With
  `am` on, its trail follows the carrier's amplitude as the modulator swings it: for
  each block the dial gets the carrier-out level times the magnitude of the AM factor
  `(1 − r) + r · mod` the route applied, least and greatest over the block and across
  whatever voices are sounding, clamped to the dial's 0 … 1 range. So the trail opens
  downward from the level the knob stands at as the mod index turns up, the negative
  half of a ring-modulated swing counted at its magnitude, and with AM off the dial
  shows its stock smoothed level. That dial is a one-voice dial and its stock pair is
  the block's smoothed `osc/carrier_out` parameter, not a voice meter row, so a new
  eighth hook replaces the pair in `AaltoSynth::processBlock`'s publisher just before it
  is checked and published; the audio path and the parameter signal are not touched.
  Measured in the harness with the editor's flag set by the debugger, FM off and the
  carrier-out knob at its default 0.5: with AM off the pair settles at 0.5 … 0.5; with
  AM on and the mod index at half it reads 0.015 … 0.375 at block 20 and 0.171 … 0.496
  at block 25, and at the full index 0.002 … 0.470 at block 20 and 0.002 … 0.492 at
  block 25. At carrier-out 0.25 the same full-index render reads 0.001 … 0.246. Not yet
  looked at in Live.
- **On the panel**: three small squares with the captions `am`, `timbre` and `fm`, from
  left to right, in the bottom row of the Complex Oscillator between the MODULATOR and
  CARRIER labels. Each toggle's clickable area is its `bounds`, a 0.29 × 0.28-cell
  rectangle that covers the caption as well as the square, so clicking on the caption
  toggles the parameter just as clicking on the square does. The caption is a separate
  `TextLabel` above the square. No stock widget is moved.
- **Their popups are as a stock toggle's.** Right-click one for the popup every control
  has. In it `locks` and the two arrows are enabled, as they are for a stock toggle such
  as `loop`: a lock left on keeps a preset from overwriting the parameter, and the
  toggle is then drawn with the plugin's lock icon. The arrows step from the
  oscillator's `mod out` through `am`, `timbre` and `fm` on to the gate, and back.
  Checked in the editor host; not yet looked at in Live.
- Switching AM or timbre during a held note is a crossfade through the plugin's own
  `ml::Vactrol`, not a smoother of the mod's own, run the way the plugin runs the one
  that smooths its FM depth. The plugin keeps two of them in every oscillator, for its
  index row and its timbre row; it tunes each for the host's rate and steps it once per
  voice block, the whole row at a time, through the vactrol's block form. Each route
  keeps one too, laid out as the plugin's, tuned by the plugin's own `calcCoeffs` for
  the same rate and stepped by the same block form, once per voice block, over the
  route's mod depth: the mod index as the patch leaves it, taken as 0…1 — the depth the
  routes have always had, half the knob being half depth. (The index's 0…11 is the FM's
  scale, and the oscillator's own vactrol's to work in.) The result is a vactrol's fast
  attack and slow, slowing release, after the vactrols of the Buchla 259 this
  oscillator descends from: in time the rise is 63 % done in 0.21 ms and 99 % in
  0.88 ms; the release is half done in 7 ms, a tenth is left in 48 ms and then ever
  slower, a hundredth in 424 ms (`docs/research/aalto-2.0.3-arm64.md`, "ml::Vactrol",
  has the code and the measurements). The AM edges make no step larger than the
  waveform's own at 44.1, 48 or 96 kHz, and timbre switched off does not at 44.1 and
  48 kHz. Timbre switched on is a brief transient, and at 96 kHz timbre switched off a
  slightly larger step ("Known limits"). The plugin never cuts a vactrol off and
  neither does the mod: a release only slows down, and what is left of it stops
  reaching the output about thirteen seconds after a switch-off, fifteen for timbre
  ("Known limits").

## What you need

- macOS on Apple Silicon, with Aalto 2 **2.0.3** (VST3) installed in
  `/Library/Audio/Plug-Ins/VST3`. No other build is accepted ("One build only" below).
- Xcode's command line tools, CMake 3.21 or newer, and `python3` on the PATH. Only its
  standard library is used.
- The VST3 SDK (3.7.11). Its place is per machine: `cmake/vst3sdk.local.cmake` names it
  and is never committed; without that file it is looked for at `third_party/vst3sdk`.

The commands below are written as run from the repository's folder, and most of them
are relative: change into that folder first. The scripts find the repository from their
own place, so they also run from any folder when they are given their full path.

## Build

```sh
tools/build.sh
```

This builds the mod, makes the two bundles under `build/`, builds the editor host when
the build tree has it, and runs the full test suite. It stops at the first failure with a
non-zero exit status.

| Path | What it is |
|---|---|
| `build/libaalto2mod.dylib` | the mod itself |
| `build/pristine/Aalto 2.vst3` | a copy of the vendor's bundle |
| `build/modded/Aalto 2 Modded.vst3` | that copy under the modded name and plugin name, with one load command added to its arm64 slice and the dylib inside |
| `backup/Aalto 2.vst3.orig` | the backup of the vendor's bundle that `tools/install_mod.sh` keeps |

The modded bundle is named `Aalto 2 Modded.vst3` and reports `Aalto 2 Modded` as its
plugin name to the host, so a DAW lists it under that name rather than `Aalto 2`. Inside,
the executable is still `Contents/MacOS/Aalto 2` (what `Info.plist`'s `CFBundleExecutable`
names) and the version is the vendor's 2.0.3. Its plugin id is `Aalto2-Mod`, which
gives it its own VST3 class id (`415471CE…`) and its bundle identifier is
`com.madronalabs.aalto2.modded`, so a host can list it beside the vendor's `Aalto 2`
(`31DA39A2…`) instead of taking one for the other.

`build/modded` carries a content stamp of the dylib, the pristine executable, the
patcher sources and the bytes the build wrote. `tools/bundles.py` rebuilds it on any
mismatch; merely touching a file or restoring an old timestamp does not fool it.

## Test

```sh
tools/run_tests.sh
```

This builds, makes sure that no part of the build is older than its sources, then runs
the C++ unit tests and the Python tests. The Python tests render notes through an
offline VST3 host (`harness/`) and compare them with the vendor's plugin bit for bit,
and run the install and restore scripts on temporary folders. A pass ends with
`PASSED … FAILED 0` and `OK`.

The suite checks the mod outside Live. In Live 13 Beta the mod was checked on
2026-12-08, with the build of commit `96a5db5`, the one before the toggles were
reordered: Live loads the plugin with all five hooks that build had installed, and the
page protection the hooks need works in Live. Confirmed there by ear and eye: the
toggles, the three routes, switching AM or timbre during a held note, the saved toggle
states and the stock presets behave as described above. The commits after that build —
the popups (`f582c3e`), the smoother (`468cc77`), reusing the plugin's `ml::Vactrol`
(`e444d68`), following the patched mod index (`778c42d`) and stepping the routes'
vactrols through the plugin's own block form (`4099961`) — pass the same offline
suite, as do the later changes. Give each new build the same listen in Live before
trusting it. Any trouble in Live is undone with `tools/restore_original.sh`
("Troubleshooting").

## The editor without Live

From the repository's folder:

```sh
cmake -S . -B build -DSMTG_ENABLE_VST3_HOSTING_EXAMPLES=ON
cmake --build build --target editorhost
arch -arm64 build/bin/Release/editorhost.app/Contents/MacOS/editorhost "$PWD/build/modded/Aalto 2 Modded.vst3"
```

The VST3 SDK's editor host opens the modded editor: the toggles can be seen and clicked.
The program stays in the foreground; stop it when done. The `editorhost` target is not
there by default: the first command creates it, and `tools/build.sh` and
`tools/run_tests.sh` configure the tree again without undoing it. `cmake --build build
--target clean` removes the host's program; the second command makes it again.

## Install

1. Quit Live and every other program that uses VST3 plugins.
2. Run `tools/build.sh` once, so that `build/modded` is current.
3. Run `tools/install_mod.sh`, as yourself. Not with `sudo`: the script asks for your
   password by itself where it needs it.
4. It says what it is about to do. Because the target is the real plugin folder, it asks
   for `y` before it does anything.
5. Start Live and let it rescan the plugins.

What the script does:

- It refuses a bundle that is neither the vendor's 2.0.3 nor a modded one, and leaves it
  untouched: that could be a newer Aalto 2.
- The first time, it copies the vendor's bundle to `backup/Aalto 2.vst3.orig` and checks
  the copy by the SHA-256 of its binary. A later run checks that backup and never
  overwrites it. A modded bundle is replaced only while that backup is there, because
  `tools/restore_original.sh` restores from it.
- It copies the modded bundle into the folder beside the old one and checks the copy.
  Two renames then exchange the two, and the old one is removed last: the folder holds a
  bundle at every moment apart from the instant between the two renames.
- The vendor's bundle belongs to root, so the script asks for the password once, before
  it changes anything. On a folder that is yours it does not.
- It checks that the dylib inside `build/modded` is the one that was built, and installs
  nothing when it is not.
- It prints the SHA-256 of the binary it installed, and how to undo the install.

To install into another folder: `AALTO2MOD_INSTALL_DIR=/some/folder tools/install_mod.sh`.
No question is asked for other folders. `AALTO2MOD_BACKUP_DIR` moves the backup folder
the same way; the tests use both.

**Keep a second copy of the backup, outside the repository.** The scripts use two copies
of the vendor's bundle: `backup/Aalto 2.vst3.orig`, which `tools/restore_original.sh`
restores from, and `build/pristine/Aalto 2.vst3`, which `tools/bundles.py` makes the
modded bundle from. After the install the bundle in the plugin folder is the modded one.
Every copy of the vendor's bundle that this repository holds is ignored by git, and
`git clean -fdx` deletes everything git ignores. So copy `backup/Aalto 2.vst3.orig`
somewhere outside the repository, and do not clean ignored files: without the backup,
`tools/restore_original.sh` has nothing to restore from.

## Install beside the original, in your user folder

`tools/install.sh` installs the built modded bundle as `Aalto 2 Modded.vst3` in
`~/Library/Audio/Plug-Ins/VST3/`. It is a user-level install: no sudo, no backup and no
restore, and the vendor's `Aalto 2.vst3` in that folder, if there is one, is left alone.
The host lists the installed plugin as `Aalto 2 Modded`.

1. Quit Live and every other program that uses VST3 plugins.
2. Run `tools/build.sh` once, so that `build/modded/Aalto 2 Modded.vst3` is current.
3. Run `tools/install.sh`.
4. Start Live and let it rescan the plugins.

What the script does:

- It makes `build/modded/Aalto 2 Modded.vst3` current with `tools/bundles.py`, and
  checks that the dylib inside is the one that was built.
- It creates `~/Library/Audio/Plug-Ins/VST3/` if it does not exist.
- It copies the bundle into the folder under a temporary name, checks the copy, exchanges
  it with an older `Aalto 2 Modded.vst3` if there is one, and removes the old copy last.
- It refuses to replace anything at `Aalto 2 Modded.vst3` that is not a modded Aalto 2.
- It prints the SHA-256 of the installed binary and the command to remove it.

To install into another folder: `AALTO2MOD_INSTALL_DIR=/some/folder tools/install.sh`.
To remove the modded bundle:
`rm -rf "$HOME/Library/Audio/Plug-Ins/VST3/Aalto 2 Modded.vst3"`.

## Restore

```sh
tools/restore_original.sh
```

With Live quit. The script puts the backup back the same way, checks that the SHA-256 of
the installed binary is the vendor's (`058cf759…ff500`) and prints it. With the original
already in place it has nothing to do. It refuses when there is no backup, when the
backup is not the vendor's build, or when the bundle in the folder is neither the
vendor's nor a modded one. It asks for `y` as the install does, and for the
password only when what it replaces is not yours to change. The restored bundle is a copy
of the backup: the same bytes as the vendor's, owned by your user account where the
installer's was owned by root.

## One build only: 2.0.3

Every address the mod uses was read from the arm64 slice of Aalto 2 **2.0.3** (SHA-256 of
the whole binary `058cf759642f0285856a04ee587612a746a96cfa796fd70ab3e8d92c022ff500`) and
holds for no other build.

- The tooling accepts that build alone. It checks the whole binary's SHA-256 before it
  copies or patches anything, and the install and restore scripts refuse any other.
- The dylib checks each of its eight hook sites for the instruction word it expects and
  skips a hook whose site holds another word. `/tmp/aalto2mod.log` then has a `skip …`
  line where an installed hook gives `installed …`.
- A vendor update replaces the plugin with a build that all of this refuses. The mod
  does not work on it until the addresses in `mod/src/aalto_build.hpp` are derived again
  for the new build.

## Known limits

- **Only the arm64 slice is modded.** The code and data of the x86_64 slice are the
  vendor's still (including its `Aalto 2` name and vendor class id), so a host running
  under Rosetta loads the stock plugin. Signing the patched bundle signs both slices: in
  the x86_64 slice the signature and three header fields differ from the vendor's file.
- **AM at exactly a 1:1 ratio, in phase, gives a DC offset.** Carrier times modulator is
  a one-sided signal then (mean +0.100 at full depth, measured). Nothing removes it.
- **The vactrol is the plugin's own, and so is its tail.** It is tuned for the host's
  rate and stepped once per voice block, as the plugin steps its own, so its curve is
  the same in time at every host rate. The plugin never cuts one of its own off, and
  the mod does not either: a release only ever slows down, and never comes back to
  exactly zero (in a float it stops moving 91.6 s after the switch). So a route keeps
  running from its first use on, and what is left of its release stops reaching the
  output once it is under a bit of it: a render with AM switched off is bit-identical
  to one with it off all along from 12.6 s after the switch, and one with timbre
  switched off, the knob at the bottom of its range, from 15.0 s (48 kHz). It is
  inaudible long before. What is left of a route, under the dry sound's peak, 50 ms,
  200 ms and a second after the switch: AM 14, 27 and 44 dB; timbre 3, 10 and 25 dB —
  it does not fade linearly.
- **Switching timbre on in a held note is a brief transient** at the full mod index.
  The vactrol rises in under a millisecond, which spreads the change of waveform itself
  over about twenty samples instead of hiding it: the largest step between two samples
  is up to 2.68 times the waveform's own at 48 kHz, at one of the eight measured
  instants (1.38 at most at the other seven). Without the crossfade the same edges step
  up to 4.4 times the waveform's own. Measured by the same probe outside the suite at
  the other rates: 1.92 at 44.1 kHz and 1.60 at 96 kHz; and timbre switched off, 1.04
  to 1.11 at 44.1 kHz, but 1.29 to 1.38 at 96 kHz, its release passing through
  waveforms with more high-frequency content in the wider band. The sound itself also
  swells as the sweep starts. Measured with FM off, so that the knob feeds the timbre
  route alone, in one-period RMS windows against the settled swept sound: +19 % above
  it, back within 5 % of it in 6.5 ms at 48 kHz (+27 % in 11 ms at 44.1 kHz, +29 % in
  12 ms at 96 kHz). There the toggle also steps the loudness itself, dry to swept, by
  +43 % in RMS at 48 kHz (+58 % at 44.1 kHz, +36 % at 96 kHz) — the swept sound is
  simply the louder one.
- **One instance holds four entries of a table of 256.** Each oscillator invocation pins
  its entry from the voice hook until the timbre-meter hook at the end of its stage; a
  pinned entry is never reclaimed or reset by another thread. An unpinned entry is
  reused once its oscillator has not been processed for a second, so loading and
  unloading instances does not fill the table. If the table is full of fresh entries,
  the oldest unpinned one is reused: the oscillator that owned it starts its AM or
  timbre crossfade over when it is processed again. More than 64 instances in flight at
  the same moment have to share the table; if all 256 entries are pinned at once, a
  further voice call runs dry for that invocation — the plugin's own ungated block
  reaches the oscillator and neither AM nor timbre runs — until it can claim an entry
  on a later call. (The timbre-meter hook is what releases an invocation's pin; if that
  hook alone is skipped, the pin is reused and released when the same oscillator next
  calls the voice hook, or stays if it never does.) Once the window has passed, an entry
  is given to the next owner reset. One thing remains: an instance that starts within
  that second at the address of one that had AM or timbre on carries the rest of that
  fade-out — 27 dB under the dry sound's peak after 200 ms of it, for AM, and out of
  the output after about thirteen seconds of it, fifteen for timbre at the bottom of
  its range — and it is heard only if a note sounds in that time.
- **The toggles are additions to the oscillator panel.** No stock widget is moved.
  Each toggle's click rectangle covers its caption and its square, so clicking the
  caption toggles the parameter as clicking the square does.
- **The modded bundle is signed ad hoc**, not by Madrona Labs: no signature of theirs
  survives a change to the binary.
- **The place of the VST3 SDK is per machine** (`cmake/vst3sdk.local.cmake`, never
  committed). Another machine needs the SDK at `third_party/vst3sdk`.

## Troubleshooting

- **Any trouble in Live: run `tools/restore_original.sh`.** Live crashes, Live refuses
  the plugin, a preset sounds wrong: quit Live, run the script, and the vendor's bundle
  is back.
- **Live does not show the toggles or the three parameters.** Look at the last lines of
  `/tmp/aalto2mod.log`: a `skip …` line names a hook the mod did not install.
- **A second copy of the modded bundle runs as the stock plugin.** In one host process
  the dylib of a copy at another path finds the plugin image of the copy loaded first,
  sees its hook sites already patched, and installs nothing: `/tmp/aalto2mod.log` then
  says `skip params` for it. Keep to the one installed copy.
- **`install_mod.sh` says the bundle is neither the vendor's nor a modded one.** The
  plugin folder holds another build, probably a vendor update. The script leaves it
  alone; see "One build only".
- **`restore_original.sh` says there is no backup.** Install Aalto 2 again with the
  vendor's installer: that puts the original back.
- **A script says a former run stopped.** It names what was left behind and what to do
  with it. Nothing is lost: the backup and the bundles under `build/` are untouched.
- **The editor host is missing.** Run `cmake --build build --target editorhost`.
- **`run_tests.sh` says "still stale after a clean build".** A source is dated in the
  future. `touch` it and run again.

## License
It's Public domain, see [THE-LICENSE.txt](THE-LICENSE.txt).
