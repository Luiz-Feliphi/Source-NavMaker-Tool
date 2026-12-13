# NAV file format

Little endian throughout. Sources are in `source-sdk-2013/src/game/server/` unless noted: `nav_file.cpp` (CNavMesh::Save and Load,
CNavArea::Save and Load, PlaceDirectory), `nav_ladder.cpp` (CNavLadder::Save, Load), `nav_mesh.cpp` (HidingSpot::Save, Load),
`tf/nav_mesh/tf_nav_area.cpp` and `tf_nav_mesh.cpp`, and for Counter-Strike: Source `hl2_src-2018/game/server/cstrike/cs_nav_area.cpp`
and `cs_nav_mesh.cpp`. The code that reads and writes it is `Core/Serialization/navfile.c`; the model is `Core/Navigation/mesh.c`.

## Layout, current version 16 (CNavMesh::Save)

| Field | Type | Since | Notes |
|---|---|---|---|
| magic | u32 | | `0xFEEDFACE` |
| version | u32 | | engine reads 1 to 16; we read 5 to 16 and write 16 |
| subversion | u32 | 10 | owner is the game's mesh class (see "Games") |
| bsp size | u32 | 4 | size in bytes of the BSP the mesh was built from |
| analyzed | u8 | 14 | `m_isAnalyzed` |
| place count | u16 | 5 | PlaceDirectory |
| places | u16 length (includes the NUL), bytes | 5 | name, NUL terminated. The reader keeps at most 256 bytes, so a longer name desynchronises the rest of the file. |
| has unnamed areas | u8 | 12 | |
| (mesh pre-area custom data) | | 10 | `SaveCustomDataPreArea`: empty in every class we found |
| area count | u32 | | the engine rejects 0 (`NAV_INVALID_FILE`) |
| areas | | | see below |
| ladder count, ladders | u32, ladder records | 6 | below version 6 the engine builds ladders itself |
| (mesh custom data) | | 10 | `SaveCustomData`: empty in `CNavMesh`, `CTFNavMesh`, `CSNavMesh` |

Area record, in order (CNavArea::Save; Load in the same order):

| Field | Type | Since |
|---|---|---|
| id | u32 | |
| attribute flags | u8 up to 8; u16 for 9 to 12; i32 from 13 | width by version |
| nw corner x y z, se corner x y z | 6 x f32 | |
| ne z, sw z | 2 x f32 | the other two corner heights |
| connections | 4 x (u32 count, count x u32 area id), directions N E S W | count is **32-bit** |
| hiding spot count | **u8** | the engine clamps to 255 when saving and warns |
| hiding spots | count x (u32 id, 3 x f32, u8 flags) | version 1 had a bare vector |
| approach areas | u8 count, count x (u32, u32, u8, u32, u8) | only below 15; read and discarded by `CNavArea::Load` |
| encounter count | u32 | |
| encounters | from u32, fromDir u8, to u32, toDir u8, spot count **u8**, spots (u32 hiding spot id, u8 t) | `t` is 255 times the parameter |
| place index | u16 | 5; 0 none, else 1-based into the directory |
| ladders | 2 x (u32 count, count x u32 ladder id), up then down | 7 |
| earliest occupy time | 2 x f32 | 8 |
| light intensity | 4 x f32, corners NW NE SE SW | 11 |
| visible area count, entries | u32, count x (u32 area id, u8 flags) | 16; flags 0 not visible (an override), 1 potentially, 2 completely |
| inherit visibility from | u32 area id, 0 none | 16 |
| game data | per sub-version | after everything above |

Ladder record (CNavLadder::Save): id u32, width f32, top 3 x f32, bottom 3 x f32, length f32, direction u32 (0 to 3, N E S W),
[version 6 only: one byte "dangling"], top forward, top left, top right, top behind, bottom area (5 x u32, 0 none). 60 bytes.

Version history (comment in `CNavMesh::Save`): 1 vector hiding spots, 2 HidingSpot objects, 3 encounters use spot ids, 4 BSP size,
5 places, 6 ladders, 7 ladder ids in areas, 8 occupy times, 9 u16 attributes, 10 sub-version, 11 light, 12 unnamed-areas flag,
13 i32 attributes, 14 analyzed flag, 15 approach areas removed, 16 visibility.

Not implemented by the reader: versions 1 to 4 (no places; the engine reads them, nobody ships them), and the version-3 branch that
reads and throws away old encounters. Values missing in an older file (occupy times below 8, light below 11, visibility below 16) are
zero in our model; the engine recomputes occupy times for versions below 8.

## Games

| Game | Mesh class | version | sub-version | per-area data | mesh-level data |
|---|---|---|---|---|---|
| Garry's Mod, HL2:DM | CNavMesh | 16 | 0 | none | none |
| Team Fortress 2 | CTFNavMesh | 16 | 2 | u32: TF attribute flags (`m_attributeFlags & TF_NAV_PERSISTENT_ATTRIBUTES`) | none (`SaveCustomData` is empty) |
| Counter-Strike: Source (hl2_src-2018 tree) | CSNavMesh | 16 | 1 | u8 approach count (at most 16), count x 14 bytes (here u32, prev u32, how u8, next u32, how u8) | none |

- TF sub-version 1 has no data, 0 and 1 load `m_attributeFlags = 0`, 2 loads the u32 **over** the generic attribute flags (the generic
  flags stored in the file are replaced after loading). A sub-version above 2 is refused by `CTFNavArea::Load`.
- CS:S: `CCSNavArea::Load` switches on the sub-version: 1 reads the approach block, 0 nothing, anything else is `NAV_INVALID_FILE`.
  For versions below 15 it goes through `LoadLegacy` (approach areas live inside the base record, in the "eaten" block above).
- **Is CS:S version 9?** The tree has a second `CNavMesh::Save` in `cs_nav_file.cpp` with `NavCurrentVersion = 9`, but the whole file is
  inside `#if 0` and `server_cstrike.vpc` builds `nav_mesh.vpc` (the shared `nav_file.cpp`, version 16) plus `cs_nav_mesh.cpp`. So the
  source says version 16, sub-version 1. Not proven against a shipped CS:S NAV: none is installed here. The writer therefore writes
  only 16 and a CS:S mesh is 16/1 with an empty approach block (count 0 per area). Meshes made by the original 2004 CS tools may
  well be version 9 on disk; reading them works (5 to 15), writing them back in that version is not offered.
- The sub-version number alone cannot tell CS:S sub-version 1 from an old TF sub-version 1 (no data). The reader tries the CS layout
  first and keeps it when it consumes the file exactly; otherwise it reads "no data". No such TF file was seen.

## What the engine does on load (and our reader and writer follow)

- `CNavMesh::Load` returns an error for: wrong magic, version above 16 (`NAV_BAD_FILE_VERSION`), a sub-version read failure, **zero areas**.
  A BSP size that differs from the installed BSP only sets `m_isOutOfDate` (a warning); it does not stop the load. An unanalyzed
  mesh (`analyzed` = 0, version 14 and up) only prints "needs a full nav_analyze".
- Reads past the end of the buffer return 0 and mark the buffer invalid; the loader keeps going on zeros. Our reader treats it as an error.
- After reading, `CNavArea::PostLoad` resolves ids. **A connection to an id that does not exist dereferences NULL** (`connect->area->GetCenter()`),
  so such a file crashes the game. A missing encounter area or hiding spot, an invalid visibility entry and a missing inherited area are
  tolerated (message, entry dropped or NULL). Self connections and repeated ladder ids are silently dropped. The place index is
  looked up with `IndexToPlace`; an index past the directory means "no place".
- Direction bytes (encounters, ladders) are used as array indices and are not checked by the engine. We refuse values above 3.
- Inheritance (`inherit visibility from`): the area's own visible entries override the inherited area's (a flags-0 entry hides one);
  entries of the inherited area that the area does not list are added. Only one level is followed. `nm_mesh_remove_areas` expands this
  before deleting the donor.

## What our writer refuses (contract of `nm_nav_write`)

Version other than 16; unknown sub-version; zero areas; area or ladder id 0 or repeated; repeated hiding spot id; connection to a
missing area or to the area itself; encounter with a missing area, a direction above 3 or a hiding spot id that no area holds; ladder
reference to a missing ladder or the same ladder twice in a list; visibility entry or inherit id of a missing area (or itself); ladder
with a missing area or direction above 3; place index beyond the directory, empty or over-255-character place name, more than 65535
places; non-finite corner; more than 255 hiding spots or encounter spots (the engine would truncate); game data of the wrong size for
the sub-version (TF 4 bytes, CS:S `1 + 14 x count` with count at most 16); mesh data before the areas (unknown to every game).
Nothing is clamped silently. Bytes after the ladders are kept and written back (`custom_post`).

## Measured on real files (2026-12-12)

50 files: 46 TF2 (extracted from `tf2_misc_dir.vpk`) and 4 Garry's Mod (`gm_construct`, `gm_flatgrass`, addons `anarchycell_l01_escape`,
`gm_prosperity`). All read and written back **byte for byte identical**, and the engine's own `Load` code accepts them
(see `Tests/Compatibility/engine_reader`).

| | TF2 (46) | GMod (4) |
|---|---|---|
| version / sub-version | 16 / 2 | 16 / 0 |
| analyzed | 46 of 46 | 3 of 4 (`anarchycell` is not) |
| areas | 86325 (169 to 4323 per map) | 16165 |
| areas with generic attribute bits | 4115 (bits 0, 12, 13, 14, 15, 29, 31) | 857 (0, 12, 13, 14, 28) |
| areas with a TF word | 244 non-zero (bits 11, 13, 14, 15, 17, 21, 29, 30) | |
| places, encounters, approach areas, ladder lists | none | none (1 ladder in `gm_construct`) |
| hiding spots | 41587 (at most 4 per area; flags 1 cover, 8 exposed only) | 5211 (same flags) |
| visible entries | 12141599 (at most 1052 per area; flags 0, 1, 2, 3 all occur) | 1990562 (at most 1745) |
| areas that inherit visibility | 35237 (41 percent) | 2281 |
| occupy times | all zero | all zero |
| light intensity | set in every area | set in every area |
| connections per area | at most 28 | at most 29 |
| trailing bytes after the ladders | none | none |
| self connections, dangling ids | none | none |

Visibility is the bulk of the file. Unmeasured: files from other games (CS:S, HL2:DM, L4D), and anything below version 16: those paths
are tested only with bytes built from the engine's code (`Tests/NAV/test_serialize_oldversions.c`).

## Unproven

- CS:S on-disk version and sub-version (source says 16/1; no shipped file available).
- Whether any game adds mesh-level custom data: none of the classes read here do.
- Encounter, place and approach data paths against real files: absent from all 50 files; tested with synthetic meshes through the
  engine's code instead.
