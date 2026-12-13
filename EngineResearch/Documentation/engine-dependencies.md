# What the generator needs from the engine

Who uses this file: authors of Core/Bsp, Core/Collision and Core/Generation, and whoever writes the limits in the user
manual. Rules and references are in [generation-algorithm.md](generation-algorithm.md) (section numbers below).

## 1. Services to rebuild

| Engine service | Used by | Source of the data | Must be exact about |
|---|---|---|---|
| Hull and line trace against brushes | everything | BSP brushes, planes, sides, nodes | 0.03125 surface gap, end point equal to the request at fraction 1, start-solid, normals |
| Trace against displacements | everything | displacement lumps | one-sided surfaces (4.7), "hit a displacement" flag |
| Trace against static props | everything | game lump `sprp` plus `.phy` (or the box) from VPK, GMA or the BSP's own files | solid type; contents SOLID |
| Trace against brush entities | everything | entity lump and brush models | position, rotation, the ignore rules in 3.3 |
| Trace against solid models (prop_dynamic...) | stairs, visibility only | entity lump plus `.phy` | see 3.2 |
| PVS | visibility | visibility lump, leaf clusters | a map without vis data sees everything |
| Entity list | seeds, CS occupy times | entity lump | order of entities |
| Surface flags | sampling | texinfo | SKY, SKY2D |
| Game rules | masks, hull, spawn class | constants per game | table 1.3 |

Content bits that the collision module needs in addition to the solid ones: BLOCKLOS (0x40), and the
IGNORE_NODRAW_OPAQUE (0x2000) trace flag, both for visibility.

## 2. What can be dropped

| Engine part | Why |
|---|---|
| Frame slicing, progress panel, map reload | no effect on the mesh |
| Players, bots, NPCs | ignored by every nav trace |
| Collision groups | no effect, except TF2's func_croc (3.3) |
| Light | compiled out; write 1.0 |
| Cliff flag | disabled in code; only an editor command sets it |
| Left 4 Dead parts | other games |
| nav_edit, nav_merge, nav_simplify | manual commands |
| Danger, player counts, blocked state | run time only, not in the file |

## 3. Limits of working offline

The engine generates in a running map. The map has already spawned, scripts have run, and several minutes pass. We see
only the initial state.

| Not known offline | Effect on the result | Suggested handling |
|---|---|---|
| Brushes moved or toggled by logic at map start (func_movelinear, func_tracktrain, func_rotating, func_brush) | floor or wall in the wrong place. Doors, toggled func_brush and breakables are ignored by sampling anyway | use the entity lump state; warn with the entity's name and position |
| func_tracktrain, which teleports to its first path_track | floor at the place where it was drawn, not at its track | place it at its `target` track; say so |
| Entities a script or Lua creates (GMod props, walls, floors) | missing floor or obstacle | impossible; let the user add seeds or edit |
| prop_dynamic and prop_physics | none for sampling: the engine ignores them too. They do change stairs and visibility | include solid prop_dynamic at its start position; prop_physics after it has settled is only approximate |
| Physics props that fell during the run | small changes in visibility | accept |
| prop_door_rotating, func_door | none for sampling. Closed doors cut jump-down links, and visibility (both kinds) | closed state from `spawnpos` / `ajar` |
| Ladders | nothing lost: these games build none | optional extension, marked as not from the engine |
| Missing models (content not installed) | static prop without collision: areas pass through it | list the missing models as a warning, never in silence |
| Teleports, lifts, jump pads, rocket jumps | unconnected islands. The engine has the same limit | extra seeds |
| Light values that need a player | nothing: default is 1.0. Two GMod maps have other values | write 1.0 |
| `nav_mark_walkable` marks of the original author | parts of the map not reached by our file but present in the official one | extra seeds; report the difference as coverage |
| Manual edits in official files | no byte-for-byte match possible | compare coverage and reachability |
| Random order of the visibility list | none in meaning | fixed order |

## 4. Where a small error grows

1. **Trace end points.** The walk compares floats for equality (4.4) and limits such as 18 and 0.7 decide whether a node
   exists. One wrong node changes the shape of every rectangle around it. Test the trace module first.
2. **Static prop collision.** Most props have convex pieces from `.phy`. Using the bounding box instead closes
   doorways and covers stairs.
3. **Node order.** Rectangles depend on the order of creation (6.1). A parallel sampler must replay the serial order.
