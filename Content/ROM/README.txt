Stationz built-in sound ROM
===========================

Every sound in this folder is original. It was synthesised by tools/make_content.py
(oscillators, additive / FM / modal / Karplus-Strong synthesis, filtered noise). No
samples, recordings or third-party material were used, and nothing was downloaded.

Free to use: MIT for the script, CC0-style for the sounds - use them in your own music,
plugins and sample packs without credit or permission.

Layout: one folder per instrument, "NN Name", each holding <Name>_<midi>.wav files. The
number in a file name is the MIDI root note (also stored as the unity note in the WAV's
'smpl' chunk). Sustaining sounds carry one forward loop in the 'smpl' chunk. Format:
44.1 kHz, 16 bit, mono (a few pads are stereo). "90 Station Kit" holds the drums with each
file's root set to its General-MIDI-style key. instruments.json lists everything.

Regenerate (deterministic, identical output each time):
    python tools/make_content.py
Verify the files (smpl chunks, loop bounds, loop-join discontinuity):
    python tools/make_content.py --check
