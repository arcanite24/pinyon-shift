---
title: Saves and profile
section: Reverse engineering
order: 10
description: What Forza Horizon writes to a profile, how it encrypts and decrypts its secure files, the self-describing layout of the ForzaProfile body, the values that gate career progress, and why a v4 save cannot go back to the base game.
---

# Saves and profile

A player's progress is a **profile directory** of about a dozen files. `ForzaProfile` holds the player's values and career state; `PlayerDatabase` is a small SQLite database of owned cars, tunes and parts; `VersionFlags`, liveries and thumbnails complete it. The secure files are encrypted through the console's `XeKeysAesCbcUsingKey` with keys the title derives, so they are opaque to ordinary tools (they can be opened offline, below), but the game decrypts each one into a plaintext body in memory before it reads it, and builds a plaintext body before it encrypts one. Both points are hook sites, and both are exposed to mods.

{{diagram:game-save-pipeline|The two save paths. A mod sees the plaintext body on both: before encryption on save, and after decryption on load, before the game parses it.}}

To get plaintext bodies to study, run with save tracing on: the host then writes every body it sees to `<state>/logs/save-snapshots` as `payload-<kind>-<size>-<hash>.bin`, where the kind is `plaintext` on save and `loaded` on load.

```powershell
$env:PINYON_SHIFT_M5_SAVE_TRACE = "1"
.\tools\launch-preview.ps1 -StateRoot <private copy of a state root>
```

`tools/fh1-profile.py` reads and edits the profile body's self-describing section, and re-encodes it byte for byte:

```sh
python tools/fh1-profile.py dump body.bin           # every field as JSON
python tools/fh1-profile.py get body.bin Main/Credits
python tools/fh1-profile.py set body.bin Main/Credits 1000000 --output edited.bin
python tools/fh1-profile.py check body.bin          # decode, encode, compare
```

A mod changes a save while it loads, through `PINYON_HOOK_SAVE_AFTER_DECRYPT`, editing the body in place without changing its size. Editing the outgoing body instead does not last: the running game keeps its own copy of every value and writes it again on the next save ([Modding](modding.md)). Work on copies of a save, never on the only one.

## Save files

On the pinned base-disc bus profile, the decrypted `PlayerDatabase` body
starts with three big-endian 32-bit words: uncompressed size, compressed
size, uncompressed size. Raw DEFLATE starts at byte 12; decoding it with
`zlib.decompress(body[12:], -15)` yields SQLite. Comparing its
`Career_Garage` and `Career_PurchasedParts` rows before and after recovery
checks that the title kept the existing cars, tunes and parts, beyond
merely reaching free roam. The selection itself is the profile body's
`Main/CareerCar` garage instance ID. The [recovery tool](https://github.com/arcanite24/pinyon-shift/blob/dev/docs/HIDDEN_CARS.md)
backs up the complete encrypted profile and lets the title perform that
change through its existing load hook. This exact recovery request selects
the isolated profile without enabling the trainer or dormant cheat settings.

The four newly purchased hidden player variants' `cxds` thumbnails inflate
from byte 20 with raw DEFLATE. The word at byte 16 repeats the uncompressed
size, 884,788 bytes. Decoding that result as `.xds` with the existing host UI
texture decoder gives a 768x288 image; reviewing the pixels establishes
that the intended model rendered, beyond merely checking file creation.

### Reading a save without running the game

The secure files can also be opened offline. Each is an HMAC-SHA256
digest, a 20-byte header whose words XOR to the plaintext size and whose
last 16 bytes are the IV, and an AES-128-CBC body. Both keys are derived
from 96 bytes of the executable and the profile owner's XUID (the user
folder's name), so a save is not tied to a console. `tools/re/profile-export.py`
reads those bytes from the player's own decoded executable, verifies the
digest and writes the plaintext profile body and the inflated SQLite
database to a folder outside the checkout; `summary` prints the counts the
native engine's import is checked against (signs, barns, garage, results,
installed DLC). The full layout, including the class-serialised tail and
the 19 database tables, is the [FORMAT-PROFILE spec](https://github.com/arcanite24/pinyon-shift/blob/dev/docs/formats/PROFILE.md).
Liveries use the same envelope with a key not yet found.

{{findings:saves/Save files}}

## Encryption and loading

{{findings:saves/Encryption and loading}}

## Profile values

{{findings:saves/Profile values}}

## Career progress

{{findings:saves/Career progress}}
