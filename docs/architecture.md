# Architecture and module contracts

NavMaker turns a `.bsp` into a `.nav` without running a game. It reads the game's content files (VPK, GMA, loose
folders) but never starts a game process.

## Ground rules for every contributor

1. Read `source-sdk-2013` first, then write. Each rule taken from the engine names its source file and function in
   `EngineResearch/Documentation/`.
2. The reference repositories in `C:\Users\banke\dev-ref\` are read-only and are never copied into this project.
   Implement the behaviour in new C code with its own structure; do not paste or transliterate engine source.
   - `source-sdk-2013` (official Valve SDK): main reference for NAV, BSP structs and game code.
   - `hl2_src-2018`: only for engine internals absent from the SDK (traces, displacement collision).
3. Game files under Steam are read-only. Never write in a game folder. Extracted samples go to `Tests/_data/`
   (git-ignored), because they are Valve's or a mapper's content.
4. Same BSP + same settings = same output bytes, for any thread count. No `rand()`, no time, no pointer values and no
   completion order in results.
5. Every index read from a file is checked before use. Files are untrusted input.
6. Public headers in `Core/include/navmaker/` are the contracts. Only the architect changes them; a contributor who
   needs a change describes it in the final report (a pure addition needed to finish may be made, and reported).
7. Each module owns its folder. Do not edit another module's folder; report the problem instead.
8. C17, 4 spaces, short functions, comments only for what the code cannot show. No third-party library in the core.

## Build

`./build.sh build/<your-name> --target <target>` (Git Bash). Use your own build folder. Tests are
`Tests/<Area>/test_<module>_<what>.c`, found automatically; `<module>` selects the library to link, `all` links all.
A test that needs real game files returns `NM_SKIP` when they are absent. Game root override: `NM_STEAM` environment
variable, default `C:/Program Files (x86)/Steam/steamapps/common`.

## Modules

| Library | Folder | Header | Does | Uses |
|---|---|---|---|---|
| nm_common | Common | nm_common.h | status, log, progress, cancel, parallel loop, atomic file write | - |
| nm_content | Content | nm_content.h | VPK, GMA, zip, LZMA, gameinfo search paths | common |
| nm_bsp | BSP | nm_bsp.h | selective, validated BSP lumps; final displacement vertices | content, common |
| nm_collision | Collision | nm_collision.h | brush, displacement, static prop and brush entity traces | bsp, content |
| nm_navigation | Navigation | nm_mesh.h | the mesh model and its edits | common |
| nm_serialize | Serialization | nm_navfile.h | NAV read and write, game formats | navigation |
| nm_generate | Generation | nm_generate.h | sampling, areas, connections, analysis passes | collision, navigation |
| nm_diagnose | Diagnostics | nm_quality.h | quality analyzer and report | generate, collision |
| nm_optimize | Optimization | nm_optimize.h | optimizer with dry run | diagnose |
| navmaker | Cli | docs/cli.md | command line; the only thing the interface talks to | all |

## Decisions

**The interface runs the core as a separate process** (`navmaker.exe`, JSON lines on stdout), not as a DLL. A crash on
a damaged map cannot take the window down, cancelling is safe because output files are written to a temporary name and
renamed, and the same executable serves scripts and servers. Cost: geometry for the viewer travels through a file.

**The interface is `NavMakerApp.exe`, never `NavMaker.exe`.** Windows ignores case, so the old name was the same as the
core's. The app found itself beside itself, started itself to list the games, and every copy did the same until the PC had
to be switched off (2026-12-13). Every core process is also started with `NAVMAKER_CORE_CHILD` set, and the app quits at
once when it sees that.

**Interface: Avalonia on .NET 10.** Tauri needs Rust and the MSVC tools, neither of which is installed. Electron
bundles a whole browser. Avalonia is already used by the sibling Soundscape tool, draws its own 2D scene and offers an
OpenGL surface for 3D. `docs/interface-choice.md` holds the comparison.

**Parallel sampling without losing the engine's order.** The engine explores depth first, and the order in which nodes
are created decides how areas are cut. One step (position, direction) is a pure function of the static world, so
workers compute steps ahead of time into a cache, and a single thread replays the engine's order using the cached
answers. The result is the same with 1 or 64 threads.

**Static props need game content.** The BSP holds only the prop's model name. Its collision is in `.phy`, so the tool
reads VPKs and the map's own pak lump. Without content it still works, and says which props were skipped.

## Where the generator leaves the engine on purpose

The engine's own steps gave 424 `bad-link` on a large terrain map (46000 areas) and 165 on a city map; now 1 and 0.

- Jumps down look for the area one unit inside the cell (`into_cell`), not exactly on its corner, where the engine also
  finds the area across the corner.
- On displacements, two areas merge only when every sampled node stays within a step of the merged area
  (`follows_ground`). The engine compares two slopes at a time, and one area ended up 80 units off the ground. Cost:
  92.5 instead of 94 % identical areas on koth_viaduct.
- Sampling also starts at every `info_teleport_destination`: rp_pop_kingdom_01a is zones joined only by teleporters, and
  from the spawns alone 17 of its 20 destinations had no mesh.
- Last, one-way jumps that a whole body cannot make are dropped (`drop_impossible_jumps`).

Large maps: the pak lump is read piece by piece from the file (over 1 GB in some maps), and a garbage edge is an error only
when a face uses it. `--quick` matters there: visibility compares pairs of areas, about 50 minutes (estimated from the
first 3 %) for 46000 areas against 25 s for everything else; 37 s for 16000 areas.

## Measured facts (2026-12-12)

- All 46 NAV files in TF2's VPK are version 16, subversion 2, analyzed. The 4 GMod NAVs found are version 16,
  subversion 0. Every one of the 246 BSPs inspected is version 20.
- 40 TF2 maps and `gm_construct`, `gm_flatgrass` have a NAV whose stored BSP size equals the installed BSP. They are
  the ground truth. TF2 meshes may have been edited by hand after generation, so they are not expected to match fully.
- The nav sources of the 2018 tree and of the official SDK are nearly identical (`nav_generate.cpp`: 2 lines differ).
