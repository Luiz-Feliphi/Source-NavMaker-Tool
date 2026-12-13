# BSP reading (Core/BSP, Core/Content)

What the loader reads, what it does not, and what real maps contain. Measured on the 247 installed maps (TF2 and
Garry's Mod) by `Tests/BSP/test_bsp_corpus.c`.

## Container

- Header "VBSP", version, 64 lump entries `{offset, length, version, fourCC}`, map revision. Versions 19 to 21 are
  accepted; other versions return `NM_ERR_VERSION`. All 247 real maps are v20.
- A lump with fourCC != 0 is LZMA compressed: 17 bytes `LZMA` header (actual size, compressed size, 5 props bytes)
  then the stream. fourCC is the uncompressed size and must equal the size in the header, or the lump is refused.
  188 of 247 maps compress every lump (all GMod maps and the newer TF2 ones); the rest store lumps plain.
- Limits: a raw lump up to 512 MB, an unpacked lump up to 1 GB, and an unpacked size beyond 16384 times the packed
  size plus 64 KB is refused before allocating (no real stream expands that far). Every offset and length is checked
  against the file; every index read from a lump is checked against the table it points into.
- The 247 maps load in about 30 s on 4 threads, peak 500 MB (the corpus test uses 4 threads; it used 12 and 5.2 GB).

## Lumps read

| Lump | Stride | Real versions | Use |
|---|---|---|---|
| ENTITIES (0) | text | 0 | KeyValues entity list; repeated keys kept in order |
| PLANES (1) | 20 | 0 | |
| NODES (5) | 32 | 0 | BSP tree |
| TEXINFO (6) | 72 | 0 | surface flags |
| FACES (7) | 56 | 1 | edges, dispinfo link |
| LEAFS (10) | 56 (v0) or 32 (v1) | 1 in all maps | contents, leaf brush range |
| EDGES, SURFEDGES, VERTEXES | 4, 4, 12 | 0 | face corners (displacements) |
| MODELS (14) | 48 | 0 | brush models; model 0 is the world |
| LEAFBRUSHES, BRUSHES, BRUSHSIDES | 2, 12, 8 | 0 | solid geometry |
| DISPINFO (26) | 176 | 0 | 244 of 247 maps have it |
| DISP_VERTS (33), DISP_TRIS (48) | 20, 2 | 0 | |
| GAME_LUMP (35) | | 0 | static props (sprp) |
| PHYSCOLLIDE (29) | | 0 | .phy data of brush entities (first solid) |
| PAKFILE (40) | zip | 0 | mounted as a content source for the map |

Displacement vertices are rebuilt the way the engine does when it loads a map (corner order by nearest start
position, linear grid, offset vector times distance), with the same float operation order so positions are
bit-identical. Displacements on faces without 4 edges get no collision, as in the engine (logged as a warning).

## Static props (game lump `sprp`)

Dictionary (128-byte names), leaf list, then the records. The record size depends on the lump version:

| sprp version | record bytes | seen in real maps |
|---|---|---|
| 4 | 56 | none |
| 5 | 60 | 1 map (+1 with no props) |
| 6 | 64 | 38 maps |
| 7 | 72 | 1 map |
| 8, 9 | 72 | none |
| 10 | 72 | 206 maps (188 of them in a compressed game lump) |

The record size is checked against the lump length. A game lump entry flagged compressed is LZMA unpacked first.
Props with solid 0 have no collision. A solid prop whose .mdl has no .phy gets no collision: the engine logs
"SOLID_VPHYSICS static prop with no vphysics model!" and sets the prop non-solid (`staticpropmgr.cpp`,
`CStaticProp::CreateVPhysics`). About 6 % of solid prop models are in that state (172031 of 183346 prop instances
found a .phy). The bounding box used for SOLID_BBOX props is the model's view box when non-zero, else the hull box.

## Not read, and why

- Visibility, lighting, cubemaps, overlays, occlusion, area portals, VIS leaves ambient data: no effect on traces.
- Face geometry of ordinary faces (only displacement faces are read): collision uses brushes.
- LUMP_PHYSDISP and the physics displacement data: the engine traces displacements through its own triangle data,
  which we rebuild from DISPINFO.
- Detail props, detail sprites, static prop lighting: no collision.
- Entity I/O (outputs): entities are classified by their keys at load time; runtime events are not simulated.

## Content sources (Core/Content)

- Loose folders, VPK v1 and v2 (directory file, preload bytes, numbered `_000.vpk` archives, archive index 0x7FFF
  means the data is in the directory file), GMA v1 to v3 (plain, and packed in LZMA as the Workshop ships them: only
  the file table is unpacked at mount, the body on first read, under one global mutex), zip (stored, deflate, and
  LZMA in the Valve layout and the standard layout, `..` refused).
- `gameinfo.txt` SearchPaths: `|gameinfo_path|`, `|all_source_engine_paths|` (sibling games), `custom/*` wildcard, in
  file order. A missing folder gives `NM_ERR_IO`.

## Tests

`Tests/BSP/test_content_formats.c` covers inflate (stored, fixed, dynamic), LZMA, zip, VPK, GMA, gameinfo, with
truncation and byte-flip loops. `test_collision_bsp_damage.c` builds a synthetic v20 map (entity parser cases:
repeated keys, quotes, comments, missing `}`, junk, model `*N`, case) and flips or cuts bytes of it and of
`cp_cloak.bsp`: 2.5 thousand damaged copies, no crash, indices valid whenever the map loads, peak 4 MB.
`test_bsp_corpus.c` loads all real maps.
