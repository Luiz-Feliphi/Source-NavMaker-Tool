# Collision (Core/Collision)

`nm_trace_box`, `nm_trace_line`, `nm_point_contents` over the world, static props and entities. Behaviour follows
the engine's `cmodel.cpp`, `staticpropmgr.cpp`, `vcollide`/IVP and `trace.cpp` as read from the SDK sources; the
code is new.

## Trace semantics

- Order: world brushes and displacements, then static props, then entities; the nearest hit wins, ties keep the
  earlier source. Result: fraction, endpos, normal, contents, surface flags, start/all solid, hit kind and index.
- Back-off: a hit stops 1/32 unit before the plane (DIST_EPSILON). A box resting on a floor gets z = top + 0.03125.
- Miss: fraction is 1 and `endpos` is exactly the requested end (bit for bit). It used to be start + delta, which
  differs by float round-off and when the box is off-centre. Fixed in `trace.c`.
- Start inside solid: `startsolid` is set; `allsolid` when the whole sweep stays inside. A start exactly on a face
  is not inside.
- Compiled brushes carry bevel planes (vbsp AddBrushBevels); box sweeps use them, point rays skip them.
- A thin wall is hit from either side; grazing a face at 1/32 or less distance does not hit.
- Masks: a brush is tested when its contents intersect the mask. Entity filter follows `StandardFilterRules`: a
  non-brush model entity needs CONTENTS_MONSTER, translucent needs CONTENTS_WINDOW, push entities need MOVEABLE.
  `nm_collision.h` has BLOCKLOS 0x40, OPAQUE 0x80, IGNORE_NODRAW_OPAQUE 0x2000 and `NM_MASK_NAV_VISION`.
- Walk-through flags (doors, breakables, toggled brushes) drop entities from the trace. `NM_WALK_THRU_GROUND_NAMES`
  (0x10) is not a game flag: it reproduces CTraceFilterGroundEntities (ignore prop_door, prop_door_rotating,
  func_breakable by class name in any state). Pass `NM_WALK_THRU_EVERYTHING | NM_WALK_THRU_GROUND_NAMES` for ground
  height.

## Displacements

Power 2 to 4, grid vertices from `bsp_build_disps`. Each cell is two triangles; the split depends on `n & 1` with
n = y * w + x (flipping it drops pl_upward from 87 % to 53 %, so it is right). Point rays use a ray/triangle test
against one side only (hit from above, none from below); boxes use a swept test over the triangle's faces and
edges. Flags NO_RAY and NO_HULL from the DISPINFO min-tess field skip point or box traces. A displacement counts
only when its contents match the mask (point rays also need WINDOW or OPAQUE). Reported surface is
"**displacement**" with no flags.

## Models (.phy)

Verified format: header, then IVP compact surface: a list of convex ledges (triangles + points), first solid only.
Units are metres in IVP space with y down; the loader converts to inches with the engine's axis map. Brush
entities may carry their own physics (LUMP_PHYSCOLLIDE). A model with a .mdl and no .phy is non-solid. Static props
get a convex per ledge with extra edge planes (`cl_convex_add`).

## Entity solidity (entity.c, `g_rules`)

Source: the entity's `Spawn`/`SetSolid` in the SDK (`func_*` in `triggers.cpp`, `doors.cpp`, `func_break.cpp`,
`func_brush.cpp`, `props.cpp`). BSP = brush solid with the BSP hull, VPHYSICS = brush model with physics, off = the
spawnflag that makes it non-solid.

| Class | Solid | Notes |
|---|---|---|
| func_wall, func_plat, func_platrot, func_trackchange, func_trackautochange, func_conveyor, func_train, func_button, func_recharge, func_healthcharger, func_guntarget, func_extinguishercharger | BSP | angles ignored for most; `func_plat*` and `func_trackchange` placed at their top/bottom per spawnflags |
| func_breakable, func_breakable_surf | BSP | ground filter ignores them; breakable with health and no "unbreakable" flag is walk-through for nav |
| func_brush, func_monitor, func_reflective_glass | VPHYSICS, BSP when `solidbsp` | `Solidity` 1 = none; `StartDisabled` makes it none unless Solidity 2; Solidity 0 is a toggle brush |
| func_door, func_door_rotating, func_lookdoor, momentary_door | VPHYSICS | spawnflag 8 (non solid) turns it off; doors walk-through for nav |
| func_tracktrain, func_tanktrain, func_movelinear, func_rotating, func_rot_button, momentary_rot_button, func_weight_button | VPHYSICS | flags as in the table in `entity.c` |
| func_tank* | VPHYSICS | spawnflag 0x8000 turns it off |
| func_physbox*, func_pushable | VPHYSICS | `notsolid` key; pushable with flag 0x80 is BSP |
| func_lod | BSP | `Solid` key not 0 makes it none |
| func_dustcloud, func_dustmotes, func_water* | volume contents, not solid | |
| prop_dynamic, prop_physics, prop_door_rotating, prop_* | model | VPHYSICS needs a .phy, OBB uses the hull box, BBOX uses the world box; a missing model is none |
| base_boss | none | |

Matches section 3.3 of generation-algorithm.md. Not modelled: func_croc (group PLAYER_MOVEMENT).

## Measured agreement with real NAV files

Share of NAV area corners whose z equals the ground found by a ±0.45 hull trace (`Tests/Geometry/
test_all_nav_agreement.c`; the test's minimum shares are set a little below these):

| Map | Agreement |
|---|---|
| gm_flatgrass | 100.00 % |
| gm_construct | 99.65 % |
| koth_viaduct | 98.72 % |
| koth_badlands | 98.57 % |
| ctf_2fort | 97.96 % |
| cp_dustbowl | 96.06 % |
| pl_upward | 87.19 % |

Over the 46 TF2 maps that ship a NAV: 14 are at 98 % or more, 12 at 95 to 98 %, 4 at 90 to 95 %, 16 below 90 %.

### Why pl_upward (and the low maps) disagree

1341 of 10468 corners miss: about 700 on displacements, 250 on the world, 175 on props, 43 with no ground at all
(the payload track area). Evidence that the fault is not in our code:

- gm_construct has 6143 of 6147 displacement corners right (6119 within 0.002), so displacement geometry is correct,
  and flipping the triangle split makes pl_upward worse, not better.
- The hull is right: a zero-width hull gives 36 %.
- Hit rate does not depend on area size (1x1: 88.7 %, strips 88.1 %, big 85.9 %), so interpolated merge/split
  corners are not the cause.
- Misses cluster in shared nodes whose NAV z is consistent but differs from the current ground (areas floating 32
  units above ground).
- Maps that are event, MvM or re-skinned variants score low: koth_lakeside_event 35 %, koth_viaduct_event 53 %,
  plr_hightower_event 63 % (4210 corners with no ground), cp_manor_event 62 %, mvm_* 61 to 80 %. The NAV's stored
  BSP size equals the installed BSP in all of them, but that proves nothing: re-saving a NAV re-stamps it.

Conclusion (supported, not proven): the NAV was generated on an earlier or different version of the geometry and/or
hand edited. This is a hypothesis; no bug of ours was found.

## Speed

Single thread, `nm_trace_box` on real maps, short vertical hull traces from NAV corners: 281k to 484k per second
(gm_construct 312k, gm_flatgrass 360k, koth_viaduct 403k, cp_dustbowl 281k, pl_upward 284k, ctf_2fort 305k,
koth_badlands 484k). On random points in pl_upward (mostly empty space, entities on) 4.5 to 6.7 million per second.
Nothing stood out in a flat profile, so no optimisation was made and results are unchanged.

## Known gaps

- Static props whose corners all miss. Over the 46 TF2 NAVs, 12281 of 13478 prop corners agree (91 %). A prop agrees
  is ignored as a whole: 1192 of 1535 props have no miss, and only one has three or more corners of both sorts. `wood_stairs128`
  agrees on 303 corners in other maps and on none for prop 561 of pl_upward, where a trace without props lands exactly
  on the stored heights: a clip ramp just under the prop. The same happens with the `medieval_stairs_stone*` props,
  seen in mvm_rottenburg only, whose `.phy` has nothing unusual. So our hull shape is not the cause. The likely reason
  is that the prop, or its collision model, changed after the NAV was made. That is inference: a rule of the engine
  that skips exactly these props is not excluded, but nothing in the model or prop data points to one.
- func_croc and other PLAYER_MOVEMENT-group entities are not modelled.
- Test worlds built by hand carry vbsp-style bevels, so box sweeps against polytopes are one-sided against the
  brute-force reference (the library fraction is never smaller); box-only worlds agree exactly.
- Entity movement (doors, trains) is evaluated at the spawn state only.
