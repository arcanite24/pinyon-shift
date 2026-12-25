---
title: UI, HUD and input
section: Reverse engineering
order: 11
description: Forza Horizon's Anark Gameface (UI4) interface: the BGF, BSG and FBF scene files, how text is bound, the pause menu's data model and action switch, event hubs, string tables and fonts, movies, and controller, wheel and system UI input.
---

# UI, HUD and input

The front end, the pause menu and the HUD are **Anark Gameface** scenes, called UI4 in the code. Each scene is authored data in `media/UI.zip`: three binary members that describe its items, its scene graph and its native objects, plus Lua scripts for its logic. Text comes from the string tables, bound to named text elements at run time. About 600 `ForzaUI` classes in the executable own the screens and feed them data.

{{diagram:game-ui-scene|What one UI4 scene is made of. The three members must agree: BGF items and BSG nodes refer to object IDs that only the FBF defines, which is why adding a row to a menu means changing all three.}}

For a developer this splits the work cleanly:

- **Changing text** needs no scene edit. A mod replaces a string table entry with `set_ui_string`, and the next load of the table uses it.
- **Changing what a menu does** is code: the screen class owns a data model and an action switch (the pause menu's are below).
- **Changing a scene's layout** means editing the three members together. Same-length relabels and hiding rows are safe; new rows are experimental.

The tools for each:

```sh
# The keys and text of a string table, to pick a key for set_ui_string
python tools/fh1-strings.py --archive <game>/media/StringTables/EN.zip --table PauseMenu.str --grep resume

# A scene's native objects, checked against its items and scene graph
python tools/fh1-ui-fbf.py 925_PAUSE_MENU.fbf --bgf 925_PAUSE_MENU.bgf --bsg 925_PAUSE_MENU.bsg

# A catalogue of the UI archives, fonts and textures, written under .local
python tools/inspect-fh1-ui.py --game-root <game> --output .local/ui-catalog
```

```c
/* In rex_mod_create, so the first load of the table already uses it.
   KEY is the 16-bit key fh1-strings.py printed for the entry. */
api->set_ui_string("PauseMenu.str", KEY, "RESUME DRIVING");
```

## UI system

{{findings:ui/UI system}}

## Scene files

The scene format was worked out from the readers named below and checked against all 230 retail scenes with `tools/fh1-ui-fbf.py` and `tools/re/uiscenes.py` ([Files and formats](game-files.md) covers the archives they come in; full clean-room specification in [UI_SCENES.md](https://github.com/arcanite24/pinyon-shift/blob/dev/docs/formats/UI_SCENES.md)).

- **Layout and cropping**: `SUPER_STACKER` (`CSuperStackerCtrl`) and `SUPER_STACKER_LINKAGE` run in C++ to reflow horizontal text deltas across up to 20 elements and resize up to 10 background scalers (Mode 0 geometry scale, Mode 1 `UVMAGIC` U-offset crop, Mode 2 proportional scale + U), while `CMenuCtrl` drives vertical list heights via `"SIZE%u"` events. `BigPane01` is a plain 18-vertex unit quad (not a 9-slice mesh) cropped horizontally in local space by a two-texture `CLAMP`/`WRAP` pass and vertically against `BIGPANE01.TGA`'s transparent rim, positioned using BGF node `position`/`pivot` overrides over stale BSG transforms.
- **Slides and projection**: BGF slide `flags` encode 2-bit `loop_count`, `paused` (bit 2, `+0x3C`), `ping_pong` (bit 3, `+0x38`, which reverses odd cycles and suppresses completion so `flags = 9` plays once and holds at end), and `play_through` (bit 4, `+0x38`, triggering `COMMAND_GOTONEXTSLIDE`). `GotoSlide` snapshots dynamic curves, applies Master Slide 0 (`active` -> flag `0x2000`), applies the target slide on top, and resets time to `0`; newly activated components always enter slide `1`. Of 296 retail BGF cameras, 263 are orthographic (center origin, Y up, Z negated, D3D9 half-pixel offset) and 33 are perspective (`fov = 60°`).

{{findings:ui/Scene files}}

## Pause menu

{{findings:ui/Pause menu}}

## Event hubs and Rally screens

{{findings:ui/Event hubs and Rally screens}}

## HUD and map

{{findings:ui/HUD and map}}

## Strings and fonts

{{findings:ui/Strings and fonts}}

## Movies and camera shots

{{findings:ui/Movies and camera shots}}

## Input and system UI

{{findings:ui/Input and system UI}}
