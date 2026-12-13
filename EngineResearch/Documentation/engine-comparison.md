# Engine and game comparison

Who uses this file: anyone deciding per-game settings for NavMaker. The rules themselves are in
[generation-algorithm.md](generation-algorithm.md).

Labels: no label = read in source. **[measured]** = counted in real files. **[GMod binary]** = strings, defaults and
constants in the installed `GarrysMod/bin/server.dll`. **[inference]** = not proven.

## 1. Repositories

Local copies in `C:\Users\banke\dev-ref`. Read only; nothing is copied into this project.

| Copy | What it is | Navigation code |
|---|---|---|
| `source-sdk-2013/src` | official SDK, current | complete: base, TF2, NextBot, HL2MP bots. **Main reference** |
| `hl2_src-2018` | 2018 tree, with the engine | complete: base, TF2, **CS:S**; also the trace and PVS code |
| `source-engine` (nillerusr) | a few sound files only | none. Not evidence of what the full repository holds |

The generation code is the same in both. Comparing the files:

| File | Difference, SDK against 2018 |
|---|---|
| nav.h, nav_node, nav_ladder, nav_edit, nav_merge, nav_simplify | none |
| nav_generate.cpp | 2 lines: variables now initialised |
| nav_area.cpp | 2 lines |
| nav_mesh | VScript functions; the visibility pair hash uses 64-bit pointers |
| nav_file.cpp | backup when saving, clean map name |
| nav_entities | a Toggle input |

## 2. Where the code lives

Paths under `game/server`.

| Subject | File |
|---|---|
| Sampling, areas, stages, analysis states | nav_generate.cpp |
| Area geometry, links, hiding, encounters, visibility | nav_area.cpp |
| Nodes, crouch test | nav_node.cpp |
| Grid, lookups, ground height, visibility compression | nav_mesh.cpp |
| File format, occupy times | nav_file.cpp |
| Constants, "walkable entity" rules | nav.h |
| Ladders | nav_ladder.cpp |
| TF2 | tf/nav_mesh/ |
| CS:S | cstrike/cs_nav_mesh, cs_nav_area, cs_nav_generate, cs_nav_path |
| Manual commands only | nav_edit.cpp, nav_merge.cpp, nav_simplify.cpp |

`cstrike/cs_nav_file.cpp`, `cs_nav_node.cpp` and `cs_nav_edit.cpp` are leftovers of the older CS code. They are not in
`server_cstrike.vpc`. Do not use them as a reference.

## 3. Which games use a .nav

`nav_mesh.vpc` adds the code and defines USE_NAV_MESH. Creating and loading the mesh sits inside that define
(gameinterface.cpp:739 and 1139-1142).

| Game project | Includes nav_mesh.vpc |
|---|---|
| server_hl2mp, server_tf | yes, in both trees |
| server_cstrike | yes (2018) |
| server_hl2, server_episodic, server_lostcoast | **no** |
| server_portal, server_dod, server_hl1 (2018) | **no** |

**HL2 single player does not use .nav.** Its server neither compiles nor loads it. Its NPCs use the node graph
`maps/graphs/<map>.ain` (ai_networkmanager.cpp:255, 506), and no `ai_*` file refers to the mesh. A .nav next to an HL2,
Episode One, Episode Two, Lost Coast or Portal map has no effect. The project's "HL2" target therefore means HL2:
Deathmatch or a mod built on it.

DoD:S: not in this source. The retail game may differ; not checked.

**Garry's Mod** (private source):

| Who | Uses | Evidence |
|---|---|---|
| NextBots (`base_nextbot`) | .nav | `gamemodes/base/entities/entities/base_nextbot/sv_nextbot.lua:217` calls `navmesh.Find`; sandbox `nb_example.lua:26` calls `navmesh.GetNearestNavArea` |
| HL2 NPCs (npc_combine_s, npc_zombie...) | .ain | `maps/graphs/gm_construct.ain` and `gm_flatgrass.ain` are shipped, the server reads `maps/graphs` [GMod binary]; in public source these NPCs know no mesh. That GMod did not change them is [inference] |
| Lua addons | either | the `navmesh` library is open to any script |

So in GMod a generated .nav helps NextBots and Lua. It does not make citizens or Combine soldiers walk.

## 4. Differences that change the result

| | HL2MP | GMod | TF2 | CS:S |
|---|---|---|---|---|
| Generation mask | NPC clip | NPC clip [GMod binary] | **player clip** | NPC clip |
| Jump / climb / drop | 64 / 200 / 400 | same [GMod binary] | same | **58 / 58 / 200** |
| Seed entity | info_player_deathmatch | info_player_start [GMod binary] | info_player_teamspawn | info_player_terrorist |
| Crouch hull (seeds, stairs) | 36 | 36 [inference] | 62 | 45 |
| Version, subversion | 16, 0 | 16, 0 [measured] | 16, 2 [measured] | 16, 1 |
| Extra bytes per area | none | none [measured] | 4: TF flags, 0 when generated | approach areas, count 0 with quicksave |
| Occupy times | 0 | 0 [measured] | 0 [measured] | 120, or computed without quicksave |
| Ladders from entities | none | none [GMod binary] | none [measured: 0 in 46 files] | none |
| nav_generate_jump_connections | yes | absent; jump-down code present [GMod binary] | yes | yes |

Automatic ladders exist only under the Left 4 Dead compile switch (`func_simpleladder`). In these games a ladder in a
.nav was made with `nav_build_ladder`.

**CS:S** mesh generation is the shared code with other constants. What CS:S adds is the approach-area pass and the
occupy times. We had no CS:S file to measure. Its column is from the 2018 source only.

## 5. What real files contain [measured]

| | TF2, 46 files | GMod, 4 files |
|---|---|---|
| Areas | 86325 | 16165 |
| Version / subversion | 16 / 2 | 16 / 0 |
| Encounter paths, sniper flags | 0 | 0 |
| Hiding spots | yes | yes, where analysed |
| Visibility | yes, 35237 areas inherit | yes, where analysed |
| Corner light other than 1.0 | 0 areas | 700 areas, in the two official maps |
| Ladders | 0 | 1, in gm_construct |
| Places | 0 | not checked |

The official files were made with nav_quicksave at its default of 1. Two of the GMod files are community addons, so the
GMod column is a small sample.
