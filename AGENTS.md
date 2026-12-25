# Repository agent instructions

## Zero Guessing — 100% RE Source-of-Truth Only (MANDATORY)

Every renderer equation, shader constant, material flag, lighting/sky/fog/bloom/vignette/specular/headlight formula, HUD/minimap projection, audio parameter, physics curve, and guest memory offset MUST come **100% from verified retail reverse-engineering evidence** — **guessing is strictly prohibited**.

- **NEVER eyeball screenshots to invent or tune magic shader multipliers**, fake ambient floors, heuristic substring material classifiers, guessed camera/minimap projections, or unverified struct/vtable offsets.
- **Before changing any rendering, HUD, physics, or audio behavior**, establish ground truth from the retail sources on disk:
  1. **Xenos `.fxobj` microcode + live `FH1FRM01` dumps:** inspect the exact retail `.fxobj` (`media/shaders/*.fxobj` and `.local/re/world/all/shaders/track/*.fxobj`) with `tools/re/fxobj-inspect.py` (`XenosRecomp.exe`) and capture a live Xenos frame dump (`fh1_frame_dump_frame`) inspected via `tools/re/inspect-fh1-pixel.py` to read exact `c0..c255` constants, render states (`RB_COLORCONTROL`/`RB_BLENDCONTROL0`), and bound textures.
  2. **TU4 Ghidra + generated TU4 PPC C++:** trace CPU-side constant packing, struct offsets, vtables, and game logic in `C:\Users\neri\AppData\Local\PinyonRE\ghidra-tu4\fh1_tu4.gpr` (`ghidra-mcp.py --game fh1`) and `.local/generated-v4/`.
  3. **Retail asset bytes:** read exact `.rmb.bin`, `.pgeo`, `.carbin`, `.xml`, `.xds`, `.bix`, `947_HUD`, and `gamedb.slt` data directly from `.local/game/base/media/` + TU4 `media.zip`.
- If a value or formula cannot be verified from those sources, **stop and trace it first** — never ship a "looks close enough" constant.
- **Clean-room boundary:** Write only our own independent analysis and code; never commit disassembly listings, decompiled code, or retail game bytes (`docs/LEGAL.md`).

## Guest-Authoritative Single-Subsystem Operating Model (MANDATORY)

To prevent multi-system regressions and whack-a-mole patching in Native ForzaTech:

- **Single Authority Rule:** The running TU4 PowerPC engine is authoritative for **what exists, where it is, how it animates, which LOD/pass/material it uses, and when it is visible**. `shift-engine` owns high-resolution Vulkan residency, spec-exact retail asset decoding, `.fxobj`-family shading, and 4K/144fps GPU execution — never a second independently-simulated Forza Horizon world fighting the guest. Temporarily keep or restore guest render-prep/scene-walk decisions (`src/guest_native/scene_cull.cpp`) during subsystem migration and only elide guest work *after* structural equivalence is verified.
- **Zero Silent Fallbacks:** Never ship silent texture substitutions (`material_index % n_mt`), dropped `.bundle` slots, material deduplication key collisions, statistical UV guessing, or fabricated fallback actors (e.g., synthetic helicopters or hardcoded placements). Unresolved bindings/layouts must fail loudly in verification diagnostics.
- **One Vertical Slice at a Time:** Do NOT run 10-family or 15-bug mega-batches. Work on **one active subsystem** at a time following: **Repro fixture → Trace TU4 producer/consumer → Failing 4-level structural test (+ negative control) → Smallest authoritative implementation → Verify Scene/Submission/GPU/Motion + Lifecycle transitions → Retire competing heuristic code → Permanent regression test.**
- **4-Level Structural Xenos Oracle + Negative Controls:** Debug top-down (**1. Scene → 2. Submission → 3. GPU Bindings → 4. Object-Masked Visual & Temporal Output**). Every new structural verification gate MUST include a **negative control** (deliberately inject a defect — drop a sampler, remove a spectator, freeze a rotor, swap textures — and prove the test fails and names the object).
- **Honest Verification & Evidence Levels:** `tools/audit-fh1-render-coverage.py` is an **asset inventory only** (never cite it as behavioral coverage). `tools/run-global-parity.py` (`global_parity_loss`) is a **coarse smoke guard only** — never optimize it as a goal or accept an aggregate improvement when an individual frame/subsystem regresses. Track each subsystem by honest evidence level: `Uninvestigated` → `Asset decoded` → `Guest producer traced` → `Runtime capture established` → `Native connected` → `Structurally verified` → `Visually & temporally verified` → `Regression protected`.

## Target Platform & Native Renderer Contract

- **TU4 (`v4`) is the single required Forza Horizon 1 target** (USA base disc + retail TU4 package `tu00000001_00000000`). Do not add new `base`-only `0.0.0.10` hooks, dual-image `#if` branches, or base-only workarounds.
- **Native ForzaTech (`shift_forzatech_render.dll` + `shift_forzatech_audio.dll` from `shift-engine`)** is the promoted primary 3D renderer and audio engine; Xenos remains active strictly for frontend/menus/loading screens, World Map, Photo Mode, Stage 3 hybrid UI4 overlays (Pause, Rewind, Pre-Event grids, Garage/Showroom), lockstep `compare=1..5` / F12 dual-capture oracle verification, and explicit `--pinyon_shift_native_renderer=xenos` bisecting.
- **Full Modification Freedom in `shift-engine`:** The standalone `carview` native port in `shift-engine` was a past experiment; live `horizon1-recomp` is now the promoted product. Feel free to modify, refactor, simplify, or replace **anything** in `shift-engine` directly to eliminate competing standalone simulation and achieve true guest-authoritative parity.
- After rebuilding `shift-engine`'s `shift_forzatech_render.dll` or `shift_forzatech_audio.dll`, always copy the fresh DLL(s) into the active `out/build/<preset>/` directory before testing `pinyon_shift.exe`.

## Commit messages

Use Conventional Commits for every commit subject:

```text
<type>(optional-scope): <imperative summary>
```

- Use one of `feat`, `fix`, `perf`, `refactor`, `test`, `docs`, `build`, `ci`,
  or `chore` as the lowercase type.
- Keep the summary lowercase, imperative, free of a trailing period, and no
  longer than 72 characters including the type and optional scope.
- Keep each commit focused on one logical change. Use a scope only when it
  makes the affected subsystem clearer, such as `fix(rexglue): ...`.
- Add a body after a blank line when the reason or behavior is not obvious.
  Explain why the change is needed and wrap body text at 72 characters.
- End the body with `Tests: <commands or result>` when validation was run.
- Mark breaking changes with `!` before the colon and add a
  `BREAKING CHANGE: <description>` footer.
- Never credit an AI assistant: no `Co-Authored-By` trailer, "Generated
  with" line or other assistant attribution in commit messages, pull
  requests or release notes. Commits are authored by the maintainer only.

## Keep the docs site current

The site in `site/pages/` is published from `dev` on every push
(`.github/workflows/pages.yml`), so it must describe what `dev` does.
Update it in the same change, or in a `docs(site): ...` commit pushed
together with it, whenever work:

- changes how the recompiler, runtime, renderer or a platform port
  works, or changes a measured number a page quotes;
- keeps or rejects an optimization or technique after measuring it
  (kept results go on the matching Internals page, rejected ones in
  the "What didn't pay off here" table in `lessons.md`, so they are not
  retried without a new reason);
- finds a method or lesson that other Xbox 360 recompilation projects
  could reuse (`lessons.md`);
- adds or changes something players see: a setting, a feature, an
  install, build or troubleshooting step (the player pages and
  `site/features.toml`).

Before finishing, search `site/pages` for statements the change makes
wrong and fix them. Write for the reader, not the change log: say what
the thing does, why, and what it measured, with device and method; no
marketing language; link to `docs/` for detail; no disassembly,
decompiled code, or game data (`docs/LEGAL.md`).

Build the site with `python site/build.py` (or `.local/site-venv/Scripts/python site/build.py` if present) and verify that all links and anchors resolve in `site/_build`.

## Launching with the AppData save & `.local/` Hygiene

When a live save-backed gameplay run is needed, launch the locally built preview through `tools/launch-preview.ps1` and pass the installed preview state directory as `-StateRoot` (`C:\Users\neri\code\horizon1-recomp\.local\preview` is also the default when `-StateRoot` is omitted):

```powershell
.\tools\launch-preview.ps1 `
  -StateRoot 'C:\Users\neri\code\horizon1-recomp\.local\preview' `
  -GameArguments @(
    '--pinyon_shift_native_renderer=native',
    '--pinyon_shift_native_renderer_quality=4',
    '--pinyon_shift_native_renderer_bypass_stage=4'
  )
```

Before launching, verify that `$stateRoot\user` contains a `ForzaProfile\ForzaProfile` file and that no `pinyon_shift` process is already running. **Never move, delete, reset, or overwrite the live preview save (`C:\Users\neri\code\horizon1-recomp\.local\preview`), the HDD backup (`E:\fh1-recomp\source\0.1.0\.local\preview`), or `%LOCALAPPDATA%\PinyonShift\...`.**

**`.local/` Hygiene:** Never leave sprawling multi-GB scratch/parity runs in `.local/`. Reuse a single scratch directory (e.g. `.local/parity-work/`) for iterative tests and prune superseded `.state` and capture runs once a new verified baseline is recorded. Never recursively delete NTFS junctions (`.local\game`, `.local\toolchain`).

## Scripted render tests from a pinned seed

Scripted routes must not depend on live save progression. Use a read-only pinned seed snapshot (created via `tools/create-render-seed.py` under `.local/render-seeds/` or `.local/render-seed-quarantine/`) passed as `--state-root` to `tools/run-fh1-render-test.py` or `tools/run-global-parity.py`. The runner copies the seed into a private per-run directory, so neither the seed nor the live save is ever written.

## Record reverse-engineering findings

Whenever work identifies something about TU4 FH1 by reverse engineering (a guest function's purpose, a global, a struct layout or field offset, a vtable, a shader equation, a file format, or a cvar's effect on guest code), record it in the same change before moving on:

- Semantic symbols and offsets used by mod/bridge code go in `config/mod/fh1-symbols.toml`; all other findings go in `site/findings/<topic>.toml` under the matching page group (`{{findings:<topic>/<group>}}` must exist on the corresponding `site/pages/game-*.md` page).
- Record the TU4 (`v4`) address (and historical `base` address if known), a short name, what it does, how it was established (Ghidra xref, `XenosRecomp` shader disassembly, `FH1FRM01` dump, hook, trace), confidence (`confirmed`, `probable`, or `guess`), and `source`.
- Search `site/findings` before adding a record and extend existing entries instead of duplicating. Record negative results too.
- Write only our own analysis: no disassembly listings, decompiled code, or game data (`docs/LEGAL.md`).

## Sub-agents

For Antigravity sub-agents (`invoke_subagent`), always use `Model: "Gemini Neon (High)"` (or `Model: "inherit"` when the parent is already on Gemini Neon High) — do not default to `pro`, `flash`, or `flash_lite` unless explicitly requested by the user.
