# Command line contract (`navmaker`)

The interface, scripts and tests all use this program. UTF-8 everywhere. Nothing is written except the files named
by the options.

```
navmaker generate <map.bsp> --game <id> -o <out.nav> [--analyze] [--optimize] [options]
navmaker analyze  <map.nav> [--bsp <map.bsp>] [options]
navmaker optimize <map.nav> --bsp <map.bsp> (--dry-run | -o <out.nav>) [options]
navmaker info     <file.bsp | file.nav>
navmaker view     <map.bsp> [--nav <file.nav>]... -o <file.nmview>
navmaker games                     lists installed Source games found through Steam
navmaker defaults --game <id>      generation settings with their default values
```

| Option | Meaning |
|---|---|
| `--game gmod\|tf2\|css\|hl2mp` | target format and constants |
| `--content <dir>` | folder with gameinfo.txt; repeatable; default: the game folder that holds the BSP, else the installed game |
| `--set name=value` | any generation setting by its `nm_gen_params` name, e.g. `--set slope_limit=0.65` |
| `--seed x,y,z` | extra walkable start position; repeatable |
| `--quick` | skip the analysis passes (hiding spots, encounters, sniper spots, visibility, occupy times) |
| `--skip <change>` | optimizer step to leave out: `merge`, `remove-duplicate`, `add-link`, `remove-link`, `fix-height`; repeatable |
| `--threads N` | 0 or absent: all logical processors |
| `--report <file.json>` | full analyzer report |
| `--force` | allow `-o` to replace an existing file. Without it an existing file is an error |
| `--json` | one JSON object per line on stdout (below). Without it: readable text |

Exit codes: 0 done, 1 failed, 2 wrong usage, 3 cancelled. Cancel: Ctrl+C, or a line `cancel` on stdin when `--json`.
Closing stdin does not cancel.

## JSON lines (`--json`)

Every line has `"t"`. Numbers are plain JSON numbers. Unknown `t` values and fields must be ignored by readers.

```
{"t":"start","command":"generate","version":"0.1.0","threads":12}
{"t":"log","level":"debug|info|warn|error","msg":"..."}
{"t":"progress","stage":"sample","done":1200,"total":0,"areas":0,"connections":0,"elapsed":1.25,"memory":104857600}
{"t":"stage","stage":"sample","seconds":3.1}
{"t":"summary", ...}        command result; fields below
{"t":"end","status":"ok|failed|cancelled","error":"...","seconds":12.5}
```

Progress lines arrive at most ten times per second. `elapsed` is seconds since start, `memory` is the process working
set in bytes. Stages, in order: `bsp`, `content`, `collision`, `sample`, `areas`, `connect`, `merge`, `ladders`,
`hiding`, `encounters`, `sniper`, `visibility`, `occupy`, `quality`, `optimize`, `validate`, `save`. The optimizer
analyzes between its steps, so `quality` and `optimize` can come more than once.

`summary` of generate, analyze and optimize:

```
{"t":"summary","output":"...","areas":0,"connections":0,"ladders":0,"components":0,"largestComponent":0,
 "walkableArea":0,"coveredArea":0,"propsMissing":0,
 "issuesByKind":{"isolated":0,...},"issuesBySeverity":{"critical":0,...},
 "changesByKind":{"merge":0,...}}
```

## Report file (`--report`)

```
{"file":"...","bsp":"...","game":"gmod","seconds":0,"memory":0, <summary fields>,
 "settings":{...},
 "issues":[{"kind":"missing-link","severity":"medium","area":12,"other":40,"dir":1,"pos":[0,0,0],"value":0,"link":"ok"}],
 "changes":[{"kind":"merge","area":12,"other":13,"dir":1,"pos":[0,0,0],"value":0}],
 "uncovered":[[x,y,z],...]}
```

`other`, `dir` and `link` are left out when they do not apply.

## View file (`.nmview`), little endian

For the map viewer. A header, then chunks until the end of the file. Skip unknown chunks.

```
char magic[4] = "NMVW"; u32 version = 1;
chunk: char id[4]; u32 size_in_bytes; payload
```

| Chunk | Payload |
|---|---|
| `BNDS` | f32 mins[3], maxs[3] of the collision geometry |
| `TRIS` | u32 count; then count x { f32 v[9]; u32 contents; u8 kind; u8 walkable; u8 pad[2] }. kind: 1 world, 2 displacement, 3 static prop, 4 entity. walkable: 1 when the slope limit lets an NPC stand on it |
| `SPWN` | u32 count; then count x { f32 pos[3] } player spawns |
| `NAVM` | one per `--nav`, in order: u32 area_count, then per area: u32 id, u32 attributes, f32 corners[12] (NW, NE, SE, SW), u32 component, u32 link_count, link_count x { u32 to_area; u8 dir; u8 two_way; u8 pad[2] }; then u32 ladder_count, per ladder: u32 id, f32 top[3], bottom[3], width, u32 dir |
