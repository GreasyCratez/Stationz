# Stationz

![Stationz](docs/screenshots/stationz.png)

A ROM-playback synth for Akai MPC standalones, by GreasyCratez, in the spirit of the hardware sound modules of the turn
of the century: four-layer presets, 50 filter types, patch cord modulation, 16 real-time knobs, a pattern arpeggiator
and two effects, on a violet panel with lilac control plates and a green backlit LCD.

It ships with its own original ROM (52 instruments, 24 presets) and loads **your** sound banks: SoundFont 2 files
(`.sf2`) and folders of WAV multisamples. It contains no ROM data from any hardware maker, and it does not download or
read any.

**Status:** 0.1.0, tested on an MPC Key 61 (MPC OS 3.11.0.12).

## Requirements

- MPC OS 3.10.1 or later; turn on Preferences → Enhancements (Beta) → Enable Enhancements and External Plugin Support.
- It is an instrument, so it does not run on the MPC Sample.

## Install

Copy the `GreasyCratez - VST - Stationz` folder from the release zip into a `VST2 Plugins` folder on a drive the MPC
reads (32-bit MPCs: the `armv7` zip; 64-bit MPCs: the `aarch64` zip; the `sdk` zip holds one folder for both).

## Your ROMs

Put banks in a folder named `Stationz ROMs` at the top of a USB drive or SD card (or in `Content/Banks` inside the plugin folder; an update replaces that
folder, so keep a copy):

- **SoundFont 2** (`.sf2`): every preset becomes a Stationz preset, every instrument a layer instrument.
- **WAV folders**: one folder = one instrument. A file's root note comes from its `smpl` chunk, or from a note name in
  the file name (`Piano_C3.wav`, C3 = MIDI 60); loops come from the `smpl` chunk; `v1`, `v2`, ... or `pp` to `ff` in a name
  make velocity layers. A folder of such folders is one bank.

Then on the ROMS page: tap RESCAN, pick a BANK FILE, choose slot 2, 3 or 4, tap LOAD. Slot 1 is always the built-in
Station ROM. Up to 256 MB of sample data a bank. A project remembers which banks were in which slots and reloads
them. Layers can mix instruments from any slot.

What is **not** supported: raw ROM chip images and other samplers' own bank formats. Convert those to SoundFont with a
tool you have the rights to use.

## Pages

Function keys (press a key again for its next page):

| Key | Pages |
|---|---|
| PLAY | KNOBS (real-time knobs A–P), PRESET (ROM, preset, volume, tuning, transpose, bend, tempo, voices, arp, FX), ROMS |
| LAYER | SOUND (instrument, level, tuning, chorus, submix, loop, start, solo, group), RANGE (key / velocity / real-time windows with fades, bend, glide), LFO |
| ENV | FILTER (filter type, freq, Q + filter envelope), AMP ENV, AUX ENV (six-stage rate/level envelopes) |
| CORDS | six pages of four layer patch cords (source, destination, amount) |
| ARP | the arpeggiator |
| FX | FX A and FX B with their four sends, then three pages of preset patch cords |

The LAYER, ENV and CORDS pages edit the layer chosen with the four EDIT LAYER keys in the header, like the single edit view of
the hardware modules. Every page is laid out in columns of four, one Q-Link bank per column.

## What it does

- 4 layers per preset with key, velocity and real-time windows and crossfades; 64 voices (Voices sets the limit).
- 50 filter types (low-pass, high-pass, band-pass, swept, vowel/formant morph, phaser, flanger, comb) plus Off.
- 3 six-stage envelopes (Factory / Time / Tempo), 2 LFOs with 17 shapes, key sync, delay and variation.
- 24 patch cords per layer and 12 per preset, with the sources and destinations of the hardware modules (velocity, key, wheel,
  pressure, knobs A–P, envelopes, LFOs, lag processors, summing/switch/DC sources, ...).
- Solo modes (multi-trigger, melody, synth, fingered glide), glide with curves, assign groups, chorus doubling, sample
  start delay and offset, 12 tunings.
- Arpeggiator: 8 modes including 32 patterns of our own, note values 4/1 to 1/32, gate, velocity, extensions,
  pre-delay / duration / post-delay / recycle, latch, key range, keyboard thru; follows the MPC's tempo.
- FX A (44 reverbs, delays and combinations) and FX B (32 choruses, flangers, phasers, delays, distortion), four sends
  each, B into A.
- 24 built-in programs in the MPC's preset menu.

## Not implemented

Beats mode and the sequencer, multitimbral parts, preset links, MIDI out, saving edited presets back into a bank
(edits are saved with the project), loaders for the other bank formats above.

## Honest notes

- The filter and effect algorithms are our own designs that aim at the character of that hardware; they are not copies.
- The envelope-rate and LFO-rate curves use the documented end points (1 ms to 160 s, 0.08 to 18 Hz) with our own
  curves in between.
- CPU: about 0.9% of a desktop core on the default test; 32 heavy voice-layers about 7%. On the MPC's ARM expect
  several times that; lower Voices if a dense preset crackles. There is no measured CPU figure for an MPC.
- Tested on an MPC Key 61. The 64-bit build is made from the same source and has not been run on a 64-bit MPC.

## Changes

* 0.1.1 (2026-12-31): also finds your banks in `Content/Banks` in the plugin folder. Tested on the MPC Key 61 (MPC OS 3.11.0.12).
* 0.1.0 (2026-12-20): first public release.

## Build

```
python tools/build_all.py
```

Runs the tests, the skin (`tools/make_skin.py`), native + arm32 + arm64 builds, host_sim, the preset-report check and
the page previews. The built-in ROM is regenerated with `python tools/make_content.py`.

## Contact

Found a bug? Open an issue here with the plugin version, your MPC model and MPC OS version.
Anything else: [support@greasy.wtf](mailto:support@greasy.wtf). New releases and announcements:
[Discord](https://greasy.wtf/discord). Made something with it? We love being tagged:
[X @GreasyCratez](https://x.com/GreasyCratez) · [Instagram @greasy.wtf](https://instagram.com/greasy.wtf) ·
[Reddit u/GreasyCratez](https://www.reddit.com/user/GreasyCratez/),
or post it in #show-and-tell on [Discord](https://greasy.wtf/discord).
All GreasyCratez plugins: [greasy.wtf/cratez](https://greasy.wtf/cratez) and [mpcplug.com](https://mpcplug.com).
The plugins are free. [Leave a tip](https://ko-fi.com/greazy).

## Licence

MIT (see LICENSE). The built-in sounds are original and free to use (`Content/ROM/README.txt`). Fonts: Barlow and
Archivo Black, SIL Open Font License. The SoundFont reader is written from the public SoundFont 2.04 specification.
