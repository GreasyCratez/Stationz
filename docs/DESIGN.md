# Stationz design notes

## Look
Violet since 2026-12-16 (the owner asked for a purple reskin): a powder-coated violet body, charcoal rubber cheeks,
lilac plates with a lime edge (one per Q-Link column, the same box as its rectangle), lime and pale print, a green LCD in
a navy hood, black fluted knobs with white pointers, glossy black keys with red LEDs. The brushwork is our own:
broadcast waves from a station at the lower left, painted bristle by bristle in `brush_waves()`. No maker names, model
names, logos or copied lettering: our STATIONZ wordmark and the Greasy.wtf mark. Only art changed: controls, pages,
parameter bindings and Q-Links.json are the same as before.

An earlier orange-gold skin is kept locally only (not in the repository).

Everything is drawn from code by `tools/make_skin.py` (Pillow + numpy, no Blender), so it rebuilds identically.

## Pages and Q-Links
20 tabs on 6 function keys (sub-pages: press the key again). 4 x 4 controls, vertical columns of four, one Q-Link bank
per column (house rule). Program-mode Q-Links = the 16 real-time knobs.

## The edit set
Four layers x 155 parameters cannot each have pages (32 tabs at most) and Q-Link maps are fixed per page. So the layer
pages show a fifth copy, the "Layer ..." parameters (ids `e_*`, appended after the layers), and the plugin keeps it equal
to the layer chosen with Edit Layer (Stationz.cpp `syncEdit`, audio thread, no allocation):
- Edit Layer changes: that layer is copied into the edit set (reported up to 48 a block).
- An edit control changes: the value goes to that layer (reported).
- A layer changes from outside (preset pick, automation, program change): it is copied into the edit set.
Tested in tests/plugin_test.cpp.

## Status text
The MPC shows at most 31 characters of a parameter's text, so the status is two parameters (Status, Status Detail) and
every display string is fitted (`fit()`).
