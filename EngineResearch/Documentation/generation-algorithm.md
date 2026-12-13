# Source navigation mesh generation: full specification

Who uses this file: the authors of `Core/Generation` (nm_generate), `Core/Collision` (filters, masks) and the
diagnostics. It describes behaviour in our own words. It contains no engine source.

## 0. How to read it

**References.** `G:4363` means line 4363 of `nav_generate.cpp`. All line numbers are from
`source-sdk-2013/src/game/server/`:

| Letter | File | Letter | File |
|---|---|---|---|
| G | nav_generate.cpp | F | nav_file.cpp |
| A | nav_area.cpp | E | nav_edit.cpp |
| M | nav_mesh.cpp | L | nav_ladder.cpp |
| N | nav_node.cpp | H | nav.h |

Other files are named in full. "2018" is the tree `hl2_src-2018`.

**Labels.** Everything is read directly in source unless it carries a label:

- **[measured]** counted in real files: the 46 TF2 NAVs, or the 4 GMod NAVs found (gm_construct, gm_flatgrass,
  gm_prosperity, anarchycell_l01_escape).
- **[GMod binary]** read from strings, ConVar defaults and constants in the installed 32-bit `GarrysMod/bin/server.dll`.
  GMod's source is private, so this is the best evidence available. Nothing was decompiled.
- **[inference]** a conclusion without direct proof.
- **[quirk]** surprising engine behaviour that changes the result. Reproduce it, unless the text says otherwise.

**Directions and corners** (H, nav.h enums). `N=0 (-y)`, `E=1 (+x)`, `S=2 (+y)`, `W=3 (-x)`.
`opposite(d)=(d+2)%4`, `right(d)=(d+1)%4`, `left(d)=(d+3)%4`. Corners: `NW=0, NE=1, SE=2, SW=3`.
Corner `d` is the start, and corner `(d+1)%4` the end, of side `d` when walking clockwise.
North is the direction in which y decreases.

**Two meanings of "node corner".** `crouch[c]`, `blocked[c]`, `ground[c]` on a node describe the quadrant around the
node that lies towards corner `c`. They do not describe the corners of a cell.

---

## 1. Constants and ConVars

`CS` below means `CSTRIKE_DLL`. "All" means HL2MP, GMod (inference), TF2 and CS:S.

### 1.1 Compile-time constants

| Name | Value | CS:S | Where | Used for |
|---|---|---|---|---|
| GenerationStepSize | 25 | = | H:22 | grid step |
| JumpHeight | 41.8 | = | H:25 | not used by generation |
| JumpCrouchHeight | 64 | 58 | H:25-29 | crouch test range, jump-down minimum |
| StepHeight | 18 | = | H:32 | traversable step |
| DeathDrop | 400 | 200 | H:35-39 | maximum drop |
| ClimbUpHeight | 200 | 58 | H:41-45 | maximum climb |
| CliffHeight | 300 | = | H | only in a disabled test |
| HalfHumanWidth | 16 | = | H | crouch quadrant, ladder offset |
| HalfHumanHeight | 35.5 | = | H | trace offsets |
| HumanHeight | 71 | = | H | standing space |
| HumanEyeHeight | 62 | = | H | encounters, sniper (standing) |
| HumanCrouchHeight | 55 | = | H | trace hull height |
| HumanCrouchEyeHeight | 37 | = | H | sniper (crouched) |
| Trace hull (NavTrace) | (-0.45,-0.45,0) to (0.45,0.45,55) | = | G:48-49 | nearly every generation trace |
| MaxTraversableHeight | 18 | = | G:52 | obstacle threshold |
| MinObstacleAreaWidth | 10 | = | G:53 | obstacle-top areas |
| Off-plane tolerance | 5.0 | = | G:2923 | TestArea |
| Commutative link tolerance | 50.0 | = | G:4111 | AddNode |
| Node Z tolerance | 11.25 (0.45 * 25) | = | N:413 | GetNode |
| Grid cell | 300 | = | M:68 | spatial lookup |
| Roughly-square aspect | 1/3.01 to 3.01 | = | A:1857 | SquareUpAreas |
| Stair: sample step, flat normal, normals dot | 5, 0.97, 0.95 | = | G:1275, 1279, 1404 | stairs |
| Hiding: corner gap, inset, spacing | 20, 12.5, 30 | = | A:3754, 3691, 3615 | hiding spots |
| Cover: up ray, range, rays, needed | 20, 100, 16, 8 | = | A:3640-3660 | hiding flags |
| Sniper: minimum range, long range, ideal area | 1000, 1500, 200x200 | = | A:3873, 3941-3942 | sniper flags |
| Encounter: step, range, cos | 25, 2000, 0.7071 | = | A:4020-4021, 4073 | encounters |
| Visibility eye height | 53.25 (0.75 * 71) | = | A:5324 | visibility |
| CS player speed, longest time | - | 240, 120 | F:865-872 | occupy times |

### 1.2 ConVars

| ConVar | Default | Where | Effect |
|---|---|---|---|
| nav_slope_limit | 0.7 | G:37 | minimum ground normal z |
| nav_slope_tolerance | 0.1 | G:38 | MarkJumpAreas band |
| nav_displacement_test | 10000 | G:39 | look-up height of the "under a displacement" test |
| nav_generate_fencetops | 1 | G:40 | the three obstacle-top stages |
| nav_generate_fixup_jump_areas | 1 | G:41 | delete JUMP areas |
| nav_generate_jump_connections | 1 | G:42 | jump-down links and JumpConnector |
| nav_generate_incremental_range / _tolerance | 2000 / 0 | G:43-44 | incremental only |
| nav_area_max_size | 50 | G:45 | in steps: 1250 units |
| nav_quicksave | **1** | M:48 | skips sniper, encounter, CS occupy times, CS approach areas |
| nav_max_vis_delta_list_length | 64 | M:55 | visibility inheritance |
| nav_coplanar_slope_limit | 0.99 | A:53 | merge |
| nav_coplanar_slope_limit_displacement | 0.7 | A:54 | merge on displacements |
| nav_max_view_distance | 6000 | A | visibility radius; 0 means 1500 for the collection step |
| nav_potentially_visible_dot_tolerance | 0.98 | A | skips nearly collinear rays |
| nav_solid_props | 0 | E:44 | 0: the test in 3.3 does not ignore `prop_*` |
| nav_snap_to_grid | 0 | E:37 | irrelevant: while generating, the grid is always 25 (E:61-65) |
| nav_split_place_on_ground | 0 | A | manual editing only |

GMod has the same ConVars with the same defaults [GMod binary], with one exception: `nav_generate_jump_connections` does
not exist there. The jump-down limits (64 and 400) are in its code, so the feature is there without a switch
[inference].

### 1.3 Values that change with the game

| Value | HL2MP / base | TF2 | CS:S | GMod |
|---|---|---|---|---|
| Generation trace mask | NPCSOLID_BRUSHONLY (nav_mesh.h:1355) | **PLAYERSOLID_BRUSHONLY** (tf_nav_mesh.h:221) | NPCSOLID_BRUSHONLY (no override) | NPCSOLID_BRUSHONLY: a virtual function returns it, in the nav code's table [GMod binary] |
| Spawn class that seeds | info_player_deathmatch (hl2mp_gamerules.cpp:1067) | info_player_teamspawn (tf_gamerules.cpp:20211) | info_player_terrorist (2018 cs_bot_manager.cpp:420) | info_player_start: the only spawn name the nav code refers to [GMod binary] |
| Crouch hull z (`VEC_DUCK_HULL_MAX.z`) | 36 (hl2mp_gamerules.cpp:78) | 62 (tf_gamerules.cpp:1349) | 45 (2018 cs_gamerules.cpp:93) | [inference] 36 |
| Jump / climb / drop | 64 / 200 / 400 | same | 58 / 58 / 200 | 64 / 200 / 400; the value 58 does not occur in the nav code [GMod binary] |
| Subversion | 0 | 2 | 1 | 0 [measured] |
| Bytes after each area | none | 4 (TF flags) | approach areas | none [measured] |

Only four masks matter. `GRATE` and `WINDOW` are in the three solid ones.

| Mask | Contents (public/bspflags.h) | Where nav uses it |
|---|---|---|
| NPCSOLID_BRUSHONLY | SOLID, MOVEABLE, WINDOW, MONSTERCLIP, GRATE | base generation; **in every game**: crouch tests, GetGroundHeight, GetSimpleGroundHeight, hiding, encounters |
| PLAYERSOLID_BRUSHONLY | SOLID, MOVEABLE, WINDOW, PLAYERCLIP, GRATE | TF2 generation |
| NPCSOLID | NPCSOLID_BRUSHONLY plus MONSTER | stairs (G:1311, 1327) |
| NAV_VISION | SOLID, MOVEABLE, BLOCKLOS (0x40), MONSTER, IGNORE_NODRAW_OPAQUE (0x2000) | visibility (A:5245) |

The sniper pass uses its own set: SOLID, MOVEABLE, PLAYERCLIP (A:3895).

**[quirk]** In TF2 the sampler obeys player clips and ignores NPC clips, but the crouch test (section 5) always obeys
NPC clips and ignores player clips. Pass the mask per call; do not keep one mask for the whole run.

---

## 2. Order of everything

1. `nav_generate` fires an event, kicks bots, destroys the old mesh (area IDs restart at 1), builds ladders, adds the
   seed (G:3418-3485).
2. Sampling (section 4).
3. `CreateNavAreasFromNodes` (G:3294), in this order:

| Step | Function | Section |
|---|---|---|
| 1 | greedy rectangles | 6 |
| 2 | spatial grid over the areas | 10.5 |
| 3 | ConnectGeneratedAreas | 7.1 |
| 4 | MarkPlayerClipAreas: does nothing outside Left 4 Dead (G:610) | - |
| 5 | MarkJumpAreas | 7.2 |
| 6 | MergeGeneratedAreas | 7.3 |
| 7 | SplitAreasUnderOverhangs | 7.4 |
| 8 | SquareUpAreas | 7.5 |
| 9 | MarkStairAreas | 7.6 |
| 10 | StichAndRemoveJumpAreas | 7.7 |
| 11 | HandleObstacleTopAreas (raise, create, remove overlaps) | 7.8 |
| 12 | FixUpGeneratedAreas (corners, then connections) | 7.9, 7.10 |
| 13 | ConnectGeneratedLadder for each ladder | 8 |

4. Analysis (G:3635 on): hiding, encounter, sniper, visibility, occupy times, light, custom. Section 11.
5. Save, then the map reloads (G:3994).

The work is time-sliced across frames, but nothing carries a time dependency, except that moving entities keep
moving between frames (section 12).

---

## 3. Traces

### 3.1 Numbers

`RoundToUnits(v, u)` (H:391): add `u/2` when v is positive, subtract it when negative; cast to int; integer-divide by
`(int)u`; multiply by u. It rounds halves away from zero. `SnapToGrid(x)` during generation is `RoundToUnits(x, 25)`
(E:60-123). `AddWalkableSeed` calls RoundToUnits again, which changes nothing (G:4648).

### 3.2 What can be hit at all

Order in the engine (2018 engine/enginetrace.cpp:1680-1830): the world (brushes and displacements) first. If the trace
starts solid in the world, it stops there. Otherwise the ray is shortened to the world hit and tested against solid
entities and static props.

- **Static props never reach the game's filter.** The nav filters have trace type "everything", so a static prop is
  hit whenever its contents match the mask (enginetrace.cpp:1782-1800). Static props carry CONTENTS_SOLID.
- **Any entity whose model is not a brush model is skipped when the mask has no MONSTER bit** (`StandardFilterRules`,
  game/shared/util_shared.cpp:241-271). So for both BRUSHONLY masks, `prop_dynamic`, `prop_physics` and
  `prop_door_rotating` are invisible, whatever their class rules are.
- The exceptions are the NPCSOLID and NAV_VISION masks. **[quirk]** The stair test and the visibility test do hit
  solid `prop_dynamic`, `prop_physics` and `prop_door_rotating`.
- A mask without WINDOW skips entities whose render mode is not normal. This affects NAV_VISION and the sniper set.
- All nav masks contain MOVEABLE, so doors and platforms (MOVETYPE_PUSH) are tested.

### 3.3 The filters

| Filter | Ignores, besides the above | 
|---|---|
| Plain (`NULL` entity) | nothing more; players and NPCs lack a brush model, so BRUSHONLY masks skip them anyway |
| NoNPCsOrPlayer (util_shared.cpp:341) | NPCs, players, entities of class "player ally" |
| Walkable (H:473) | all of the above, then everything `IsEntityWalkable` accepts for the given flags |
| Ground (M:1307) | first `prop_door`, `prop_door_rotating`, `func_breakable` by name (any state), then Walkable |

`IsEntityWalkable(entity, flags)` (H:409-466); tests in order. A trailing `*` is the only wildcard, case-insensitive.

| Entity | Ignored when |
|---|---|
| worldspawn, player | never |
| func_door* (also func_door_rotating) | FUNC_DOORS flag |
| prop_door* | PROP_DOORS flag |
| func_brush | solidity "always": never; "never": always; "toggle": TOGGLE_BRUSHES flag |
| func_breakable | BREAKABLES flag, health not 0, and it takes damage |
| func_breakable_surf | BREAKABLES flag and it takes damage |
| func_playerinfected_clip | always |
| prop_* | only when nav_solid_props is 1 |
| anything else (func_wall, func_movelinear, func_tracktrain, func_rotating, func_lod...) | never: solid |

With nav_solid_props at its default, `prop_*` gives false (solid), which has no effect with BRUSHONLY masks.

**Collision groups.** Two groups appear: NONE and PLAYER_MOVEMENT.

- Both games' rules let brush entities of group NONE collide with both groups. An entity in group DEBRIS is never hit,
  because no nav mask has the DEBRIS contents (baseentity_shared.cpp:619).
- PLAYER_MOVEMENT against PUSHAWAY never collides outside HL2MP (gamerules.cpp:685).
- TF2: `func_respawnroomvisualizer` and `func_forcefield` collide only with PLAYER_MOVEMENT and only when the mask has
  the team bit (tf/func_respawnroom.cpp:494, tf/func_forcefield.cpp:74). No nav mask has it, so they are never hit.
  `func_croc` with a team is hit by PLAYER_MOVEMENT traces (tf/func_croc.cpp:148).

So the group can be ignored offline, apart from `func_croc`.

### 3.4 Which trace uses what

`GEN` is the game's generation mask. `NPCB` is NPCSOLID_BRUSHONLY. `HULL` is the NavTrace hull. "Everything" means all
WALK_THRU flags.

| Trace | Mask | Filter | Shape | Ref |
|---|---|---|---|---|
| FindGroundForNode | GEN | Walkable, everything | HULL | G:4196 |
| TraceAdjacentNode, StayOnFloor | GEN | Walkable, everything | HULL | G:4241, 4264 |
| climb loop, displacement test | GEN | Walkable, everything | HULL | G:4467-4603 |
| IsNodeOverlapped | GEN | Walkable, everything | cube +-0.5 | G:4319 |
| node crouch | **NPCB** | Walkable, everything | quadrant box | N:280-305 |
| TestForValidCrouchArea | GEN | Walkable, everything | (0,0,0)-(25,25,55) | G:2711 |
| findFirstAreaInDirection, testJumpDown | GEN | **Plain** | HULL | G:119, 1768-1789 |
| LadderEndSearch | GEN | **Plain** | HULL | G:4178 |
| ladder top and bottom search | GEN | **Plain** | line | G:191-343 |
| stairs | **NPCSOLID** | NoNPCsOrPlayer | 5x16x1 box | G:1289-1327 |
| GetGroundHeight | NPCB | Ground, everything | line | M:1337 |
| GetSimpleGroundHeight | NPCB | Plain | line | M:1382 |
| hiding cover | NPCB | Plain | line | A:3641-3652 |
| encounter | NPCB | Plain | line | A:4066 |
| sniper | SOLID, MOVEABLE, PLAYERCLIP | Plain | line | A:3895 |
| visibility | NAV_VISION | NoNPCsOrPlayer | box, line | A:5369-5697 |

**[quirk]** Sampling walks through doors, breakables and toggled brushes, but the jump-down links are blocked by them.

### 3.5 Ground height

`GetSimpleGroundHeight(p)` (M:1373): line from p down 9999.9. Fails only when it starts solid. Returns the end height
and the plane normal, even if nothing was hit.

`GetGroundHeight(p)` (M:1331) finds ground with 35.5 units of room above it:

```
to   = p.z - 10000
from = p.z + 35.5 + 0.001
while to - p.z < 100:
    t = line(from -> to)
    if not t.startsolid and (t.fraction == 1 or from - t.end.z >= 35.5):
        return t.end.z, normal (0,0,1 if the plane normal is zero)
    to   = from if t.startsolid else t.end.z
    from = to + 35.5 + 0.001
return fail (height 0)
```

`to` climbs and never returns to the original depth, so each retry looks only just above the last surface.

---

## 4. Sampling

### 4.1 Seeds

1. Positions placed with `nav_mark_walkable` come first (M:2677). Each is snapped to 25, then FindGroundForNode.
2. `AddWalkableSeeds` (G:3394) adds **one** more: the first entity of the game's spawn class, with x and y snapped.
   Rotation, team and enabled state are ignored. "First" is the order of the entity list, in practice the order of the
   BSP entity lump [inference].
3. No valid seed: generation stops.

`FindGroundForNode(p)` (G:4194): HULL from `p.z + duckHull - 0.1` to `p.z - DeathDrop`. The position becomes the end
point and the normal the plane normal. It fails only when all-solid. **[quirk]** If nothing is hit, it succeeds with a
point in mid-air and a zero normal.

A spawn point in a closed room seeds only that room. Mappers fix this with extra marks.
Our `extra_seeds` option covers it, but a faithful run must use one seed.

### 4.2 The loop

`SampleStep` (G:4363) is a depth-first walk. One call tests one direction of one node.

```
loop:
    if current is null:
        current = next seed node
        if null: for each ladder, from the first one: current = end_search(bottom) or end_search(top)
        if null: sampling is complete
    d = first direction in N, E, S, W not marked visited on current
    if none: current = current.parent; continue
    mark d visited on current
    step(current, d)
    return
```

**Next seed** (G:4660). Takes the next seed. If a node already exists there, it returns null.
**[quirk]** The loop reads that null as "no more seeds", goes to the ladders, and with no ladders ends sampling. Later
seeds are then lost. Example: marks A and B in the same room, then the spawn C in another: B already has a node, so C
is never used. Recommended: try the following seed instead, because it only adds coverage. Log the difference.

**Ladder ends** (G:4147). Only when ladders exist (section 8). Base = end + 16 in the ladder's direction. Try the base,
then 25 units in N, E, S, W, then 50 units in N, E, S, W. For each: add 25 to z, snap x and y, GetGroundHeight; HULL
from base+4z to the point+4z must be clear. If no node exists there, create one without a parent and start from it.

### 4.3 One step

```
step(cur, d):
    target = (snap(cur.x), snap(cur.y)) moved 25 in d, at z = cur.z      -- x and y pass through int
    obstacle = (height 0, start 0, end 25)
    if trace_adjacent(depth 0, cur.pos -> target, limit DeathDrop, result):
        to, normal = result.end, result.normal
    else:
        to, normal, obstacle = climb(cur.pos, target) or give up
    if result.surface has SKY or SKY2D: give up                          -- see quirk 1
    if all four diagonals are overlapped (4.6): give up
    on_displacement = result.hit is a displacement                       -- see quirk 1
    if under_displacement(to): give up                                   -- 4.7
    if obstacle.height < 18 or (to.z - cur.z) > obstacle.height - 2:
        obstacle = (0, 0, 25)
    add_node(to, normal, d, cur, on_displacement, obstacle)
```

"Give up" leaves the direction marked visited and creates nothing.

**[quirk 1]** `result` is only filled by `trace_adjacent`. After a successful climb, it still holds the last trace of
the failed walk: usually the wall that blocked it, not the ground reached. The sky flag and the displacement flag of a
climbed node come from that old trace. Keep it, because `on_displacement` changes merging (7.3).

### 4.4 Walking: trace_adjacent

`TraceAdjacentNode(depth, start, end, limit)` (G:4260):

```
t = HULL(start -> end)
if t.startsolid: fail
if t.end.x == end.x and t.end.y == end.y: return stay_on_floor(t, limit)
if depth > 0 and squared 2D progress < 1: fail
if not stay_on_floor(t, limit): fail                    -- floor under the point where we were stopped
up   = HULL(t.end -> t.end + 18 z)                       -- t.end is now the floor point
return trace_adjacent(depth + 1, up.end -> (end.x, end.y, up.end.z), limit = DeathDrop)
```

- `stay_on_floor(t, limit)` (G:4235): HULL from `t.end` down by `limit`, and the result **replaces** t. Fails on
  start-solid, on no hit, and on normal z < 0.7.
- The x and y comparison is exact equality of floats. The collision module must return exactly `end` at fraction 1.
- The first attempt (depth 0) has no minimum progress. This is what lets a node right against a step climb it.
- **[quirk]** The recursion drops the caller's limit and uses DeathDrop. Only 7.9 passes another limit (18).
- There is no depth limit. Progress of at least 1 unit per level bounds it to about 25 levels.

### 4.5 Climbing

When walking fails (G:4479-4539):

```
start_dist, end_dist = 0, 25
for h = 18; h <= ClimbUpHeight; h += 1:
    t = HULL(cur + h  ->  target + h)
    if t not startsolid and t.fraction == 1:
        if not stay_on_floor(t, DeathDrop): fail
        to, normal = t.end, t.normal
        if HULL(cur -> cur + h).fraction < 1: fail       -- no headroom above the start
        return to, normal, obstacle (h, start_dist, end_dist)
    else if |t.end - (cur + h)| <= 25:
        r = HULL(target + h -> cur + h)                  -- look back from the other side
        if not r.startsolid and r.fraction < 1 and |r.end - (cur + h)| <= 25:
            start_dist = |t.end - (cur + h)|
            end_dist   = |r.end - (cur + h)|, or 25 when it is 0
fail
```

- The first clear height decides. A failed floor or headroom test ends the loop; greater heights are not tried.
- The distances are those of the last blocked height that had a thin obstacle: the top of a fence. They are measured
  with the hull, so they include its 0.45 half-width.
- The returned height is the climb, not the obstacle's own height. For an obstacle of 40.2, h is 41.
- The second condition in 4.3 clears the obstacle when the height gained by the node explains it (a ledge, not a
  fence).
- The CS:S climb limit of 58 tests 41 heights; other games test 183.

### 4.6 Overlap test

`IsNodeOverlapped(to, (sx, sy))` (G:4305), for the diagonals SE, SW, NE, NW. In a full generation there are no areas
yet, so only the traces matter:

```
a = cube(to + 35.5z -> that + (25 sx, 25 sy, 0))
overlapped if startsolid, allsolid or fraction < 0.1
b = cube(a.end -> (requested end x and y) - 71 z)         -- slanted if the first trace was cut short
overlapped if startsolid, allsolid, fraction == 1 or normal.z < 0.7
```

The node is rejected only if all four are overlapped: an isolated point with no floor around it.

### 4.7 Under a displacement

G:4590. HULL from `to` up by 10000. If the fraction is above 0, trace from that end back down to `to`. If this return
trace is stopped (fraction < 1) more than 18 above `to`, reject the node. This works because displacements have one
side: the upward ray passes through them from below and the downward ray does not. The 18 tolerance is for static props.

### 4.8 Adding a node

`AddNode` (G:4092):

```
node = get_node(to)                          -- same x and y exactly, |dz| < 11.25, newest first
if none: node = new(to, normal, parent = cur, on_displacement); becomes current
cur.link[d] = node, cur.obstacle[d] = obstacle
dz = cur.z - to.z
if |dz| < 50:
    h = obstacle.height > 0 ? max(obstacle.height + dz, 0) : 0
    node.link[opposite d] = cur, node.obstacle[opposite d] = (h, 25 - end, 25 - start)
    mark opposite d visited on node
check_crouch(node)                           -- every time, also for a node that existed
```

- For an existing node the walk stays at the current node and continues with its next direction.
- When |dz| is 50 or more, the node tests the way back by itself. A drop of 50 to 400 thus becomes one-way unless the
  climb works.
- The cliff test is disabled (G:1903 always returns false). NAV_MESH_CLIFF (0x8000) is never generated, but 58 TF2
  areas carry it [measured], so an editor set it, for example with the command nav_gen_cliffs_approx (G:4950).

A node holds: position, normal, 4 links, 4 obstacle triples, crouch and blocked bits for 4 quadrants, ground height
for 4 quadrants, attributes, parent, visited bits, displacement flag, area, covered bit.

**Node order.** The global list is a stack: newest first (N:83). Section 6 walks it in that order.

---

## 5. Crouch and blocked quadrants

`CheckCrouch` (N:335), for the quadrants NW, NE, SE, SW. Box: 16x16 units in that quadrant starting at the node, mask
NPCB in every game.

```
top = HULL(node -> node + JumpCrouchHeight).end.z - node.z
for h = 0; h <= top; h += 1:
    if box(h .. h+55) is free:                     -- zero-length trace, test startsolid
        ground[q] = h
        if box(h .. h+71) is free: standing        -- the node stays as it is
        else: crouch[q] = true; attributes = CROUCH
        next quadrant
ground[q] = JumpCrouchHeight; blocked[q] = true; crouch[q] = true; attributes = CROUCH
```

- A quadrant is "crouch" also when it is blocked.
- `ground[q] > 0` means a low object fills the quadrant. FixConnections uses it.
- **[quirk]** The attributes are replaced, not added (N:383). Nothing else sets node attributes, so there is no loss.
- **[quirk]** A seed node is created without this check. It is checked only if a later AddNode reaches it. Its
  `ground` values are uninitialised memory until then. Use 0, or check the seed at creation (the same result as a later
  visit, because the world does not move).

---

## 6. Greedy rectangles

### 6.1 Order of attempts

`CreateNavAreasFromNodes` (G:3294-3328):

```
w = h = 50; uncovered = number of nodes
while uncovered > 0:
    for node in list (newest first):
        if not covered and test_area(node, w, h): uncovered -= build_area(node, w, h)
    if w >= h: w -= 1 else h -= 1
    if w <= 0 or h <= 0: stop
```

Sizes: 50x50, 49x50, 49x49, 48x49, ... 1x2, 1x1. Width is never greater than height. Wider shapes come later, from
merging. `uncovered` rarely reaches 0, because nodes on south and east borders are covered by no one.

Speed: every size walks every uncovered node. A faster search must return the same choices in the same order.

### 6.2 test_area(node, w, h)

G:2907. `node` is the NW corner. A `w x h` area spans `(w+1) x (h+1)` nodes. Plane: through the node, with the node's
own normal (the ground normal at that point).

Reject if `blocked[SE]` of the node. `want = node.crouch[SE]`. `attr = node.attributes without CROUCH`.

For each cell, y from 0 to h-1, x from 0 to w-1, node `n`:

1. Compute crouch and blocked from the quadrants of n that lie inside the area:

| Position, tested in this order | Quadrants |
|---|---|
| y=0 and x=0 | SE |
| y=0 and x=w-1 | SE, SW |
| y=h-1 and x=0 | SE, NE |
| y=h-1 and x=w-1 | all |
| y=0 | SE, SW |
| y=h-1 | all |
| x=w-1 | all |
| x=0 | SE, NE |
| inside | all |

   "All" for crouch is the node's CROUCH attribute; for blocked, any blocked quadrant. The first matching row wins: with
   w=1, the cell at y=0 uses row 1, and the cells in between use row 7 ("all").
2. Reject if any listed quadrant is blocked, if crouch differs from `want`, if the other attributes differ from
   `attr`, if n is already covered, or if n is not a closed cell.
3. Closed cell (N:475): n is bi-linked S and E, its E node is bi-linked S, its S node is bi-linked E, and both routes
   reach the same SE node. Bi-linked: the link exists and its reverse points back.
4. Obstacles (G:3173), only when w > 1 or h > 1. Reject if height > 18 for: W when x > 0, N when y > 0, E when x < w-1,
   S when y < h-1.
5. Step E. If w > 1 or h > 1, reject when the new node is more than 5 units from the plane.

After each row: obstacle test on the node at x = w. Step S from the row start; plane test (if larger than 1x1).

If larger than 1x1, walk the last row (y = h): obstacle test at each node, step E, plane test; then the obstacle test
on the last one.

Finally, if `want` is true: for every cell, box (0,0,0)-(25,25,55) swept from the node up by JumpCrouchHeight; reject
if **all-solid** (G:2706). This finds a pillar between four free nodes.

The 1x1 shape has no plane test, so every closed, uncovered, unblocked cell becomes an area, whatever its slope.

### 6.3 build_area

G:3201. Cover the `w x h` nodes that start at the NW one (not the E and S borders). The area's corners are its four
corner nodes with their heights. Those same `w x h` nodes get `node.area = this area`.

- attributes = the NW node's attributes.
- If any corner node has an obstacle > 18 towards another corner of the area (8 checks): add NO_MERGE. Only a 1x1 area
  can reach this state.
- If the attributes have CROUCH but `node.crouch[SE]` is false: remove CROUCH.

---

## 7. Stages after the rectangles

"List" is the global area list. New areas go to its end. Removing an area keeps the order of the others.

### 7.1 Connections

`ConnectGeneratedAreas` (G:1940). For each area in list order. `try(node, d)`:

```
adj = node.link[d]
if adj and adj.area and adj.link[opposite d] == node: connect(area -> adj.area, d)
else: a = jump_down_area(node.pos, d); if a and a != area: connect(area -> a, d)
```

In this order (it decides the order of the connection lists, which is the file order):

1. North: nodes from NW east to NE, NE excluded: `try(node, N)`.
2. West: nodes from NW south to SW, SW excluded: `try(node, W)`.
3. South: start at `SW.link[N]`, end (excluded) at `SE.link[N]`, going E: `try(node, S)`. These nodes belong to us; the
   border nodes belong to the neighbour.
4. South border itself: nodes from SW to SE, SE excluded, that have **no** area. Skip if the node, or its S neighbour,
   has any blocked quadrant. If there is no S neighbour or it has no area: only the jump-down test.
5. East: start at `NE.link[W]`, end at `SE.link[W]`, going S: `try(node, E)`.
6. East border itself, like 4.

All links are created one way at a time. A two-way link exists because both areas find each other.

**jump_down_area(p, d)** (G:1802). Off when nav_generate_jump_connections is 0.

```
s = p + 35.5 z + 12.5 in d
q = s
repeat 4 times:
    q += 25 in d
    if HULL(s -> q) is not clear: none
    a = get_nav_area(q, beneath = DeathDrop); if a: stop
to = (q.x, q.y, a.z at q)
return a if can_drop(p, to)
```

**can_drop(from, to)** (G:1740):

```
drop = from.z - to.z; need JumpCrouchHeight < drop < DeathDrop            -- both strict
for up = 1 .. ClimbUpHeight step 1:
    t = HULL(from -> from + up); if fraction <= 0 or startsolid: continue
    z = t.end.z - 0.5
    if HULL((from.xy, z) -> (to.xy, z)) is clear: found
if not found: false
t = HULL((to.xy, z) -> (to.xy, to.z + 2)); if fraction <= 0 or startsolid: false
return t.end.z <= to.z + 2 + 18
```

So a drop of 18 to 64 that could not be walked gets no link here: it is normally a climb link from sampling.

Cost: up to 200 pairs of traces per border node. When the upward trace is capped by a ceiling, all later heights
repeat the same test and can be skipped with the same result.

### 7.2 Jump areas

`MarkJumpAreas` (G:636). For areas with nodes: `low = min(normal z from the NW corner, normal z from the SE corner)`.

- `low < 0.7`: add JUMP and NO_MERGE.
- `0.7 <= low < 0.8`: GetSimpleGroundHeight at centre + 35.5. If `|ground normal z - low| > 0.1`: same flags.

### 7.3 Merging

`MergeGeneratedAreas` (G:2106). Scan the list from the start; after **any** merge, start again from index 0.

For an area with nodes and without NO_MERGE, look through its connections in the direction order **N, S, W, E**, each
in list order. Merge with `adj` when all are true:

- adj has nodes and no NO_MERGE;
- the sizes along the merge axis add up to at most 1250;
- the shared side has the same two corner **nodes** in both;
- attributes are equal;
- `area` is coplanar with `adj` (10.4).

The area takes over adj's far corner nodes, its geometry is rebuilt from its 4 corner nodes, adj's nodes are assigned
to it, connections are merged (10.2), and adj is destroyed. The surviving area keeps its ID and its place in the list.

The restart makes this quadratic. An index that yields the same first candidate is enough; the order must not change.

### 7.4 Areas under overhangs

`SplitAreasUnderOverhangs` (G:2545). Repeat the whole scan until a pass makes no split.

For each area, direction d, connection `other`:

1. They must overlap strictly in 2D, and one must be wholly more than 55 above the other: `lo.z > other.hi.z + 55`,
   either way round (extents use the lowest and highest of the corners).
2. `below` and `above` by lowest z. `dir` = direction from above to below: opposite(d) if `area` is below, else d.
3. Axis: for E or W, x; for N or S, y. With lo and hi along that axis:
   - if `above.hi < below.hi`: split at `above.hi`, `len = above.hi - below.lo`;
   - else split at `above.lo`, `len = below.hi - above.lo`.
4. If `len < 25`: skip when `len < 7.5` or when `below` is at most 50 long on the axis. Otherwise move the split by
   `25 - len`, negative for N or W, positive for S or E.
5. Remember which of the two directed links exist (below to above, above to below) and cut them.
6. Split `below` there (10.3). The part not under the overhang is the first half (N or W) when dir is N or W, else the
   second.
7. On success: if above had a link to below, link above to the free part in `dir`. Restart.

**[quirk]** The engine also tries to restore the link from below to above, but calls it on the area that the split has
just destroyed (G:2684): undefined behaviour that does not reach the new area. Recommended: do not create it.

**[quirk]** If the split fails (position within 1 unit of an edge), the links stay cut and the scan goes on.

### 7.5 Square up

`SquareUpAreas` (G:1598). Index i over the list, incremented before the work. For an area with nodes whose ratio
`sizeX / sizeY` is outside [1/3.01, 3.01]: split along the longer axis, recursively:

```
split(area): if roughly square: return
    at = snap(start + size / 2)
    if at is within 0.1 of either end: return
    a, b = split_edit(area, at); split(a); split(b)        -- always the axis chosen first
```

**[quirk]** The split removes the area from position i, so the following element moves to the index that was already
consumed and is skipped. Skipped areas keep their shape. The new halves are visited later, at the end of the list. This
partly explains that 2970 of the 86325 TF2 areas are longer than 3.01:1 [measured]; hand edits explain others.

### 7.6 Stairs

`TestStairs` (G:1393), for every area. First clear STAIRS. Skip areas of at most 25x25. Skip if the two corner normals
have a dot product below 0.95.

Test 6 lines, inset 5 units from the edges, at interpolated corner heights: N edge (W to E), S edge (W to E), W edge
(N to S), E edge (N to S), middle of N to middle of S, middle of E to middle of W. Result starts as "maybe"; "no" is
final.

One line (G:1270):

```
if |start.z - end.z| <= 18: unchanged
box: 5 wide, z 0..1; the axis along the line is +-8 instead of +-2.5 (x when |dx| > |dy|, else y)
off = duck hull height of the game
prior = floor under start: box(start + off -> start - off); startsolid or a displacement: NO
for t = 0; t <= 1; t += 5 / length2D:
    p = start + t (end - start);  f = box(p + off -> p - off)
    startsolid or displacement: NO
    t == 0 and |f.end.z - start.z| > 18: NO
    t == 1 and |f.end.z - end.z| > 18: NO              -- rarely reached, t is a float sum
    f.normal.z < 0.97: NO
    dz = |f.end.z - prior|
    5.10 <= dz <= 18: YES (so far);  dz > 18: NO
    prior = f.end.z
```

5.10 is `5 * tan(acos(0.7))`: a rise steeper than a legal slope.

If the final answer is YES, **[quirk]** the attributes are set to STAIRS alone (G:1446). CROUCH, NO_MERGE and JUMP are
lost; a JUMP area that is also stairs survives the next stage.

The off value differs by game (62 in TF2, 36 in HL2MP), so the same staircase can give different answers.

### 7.7 Jump areas are removed

`JumpConnector` (G:496), then `RemoveJumpAreas` (G:1480). For each JUMP area in list order, for each side `in` from 0 to
3, with `out = opposite(in)`:

```
dest    = adjacent areas of jump on side out
sources = incoming-only areas on side in, then adjacent areas on side in     -- two separate passes
bridge(sources, dest):
    for s in sources:
        if s has no link to jump in direction out: continue
        if s is JUMP: bridge(incoming of s on side in, dest); bridge(adjacent of s on side in, dest); continue
        for t in dest:
            if t is JUMP: continue
            centre, half = portal(s, t, out);  if half <= 0: continue
            p, q = closest points of s and t to centre
            if s is STAIRS and p.z + 18 < q.z: continue
            if 2D distance(p, q) < 75: connect(s -> t, out)
```

- "Incoming" is the list of areas that link to this one without a link back (10.2). It is indispensable here.
- In the recursion, the link test is always against the original jump area (G:551), so only an `s` further back that
  links directly to it passes. There is no guard against cycles in the engine; add one.
- Then all JUMP areas are destroyed, in list order, with their connections.

None of the TF2 files has a JUMP area [measured].

### 7.8 Obstacle tops

Fence tops, railings, thin walls. Off when nav_generate_fencetops is 0.

**adjust(start, end, max)** (G:694): if `end - start < 10`: `start = max(start - (10 - width)/2, 0)`; `end = start + 10`;
if `end > max`, move both back by the excess.

#### 7.8.1 Raise (G:742)

For each area of exactly 25x25. For each direction i, the two edges that run in direction i start at corners
`(i+3)%4` and `(i+2)%4`. An edge is blocked when that node has an obstacle > 18 in direction i; its top is
`node.z + height`.

```
need = 2; if any connected area in direction i is STAIRS: near_stairs = true; need = 1
if blocked edges >= need and the highest top > best so far:
    best = it; dir = i; z[0], z[1] = tops of the two edges
    start = min of the blocked edges' start distances (25 at most)
```

`near_stairs` stays true for the rest of this area. Then:

- near_stairs and something found: the area is deleted after the loop.
- something found: shrink and raise.

**[quirk]** The engine sets `end = start` (G:830), so the real obstacle width is always lost and `adjust(start, start,
25)` always gives a strip 10 wide. Geometry, with the corners of the old area:

| dir | Result |
|---|---|
| N | N side at `S.y - end`, S side at `S.y - start` |
| S | N side at `N.y + start`, S side at `N.y + end`; swap z |
| W | W side at `E.x - end`, E side at `E.x - start`; swap z |
| E | **[quirk]** the case falls through into W: W side unchanged, E side at `W.x + 10`; swap z |

For E in detail: the E case sets `E1 = W + end`; then the W case runs on that value: the new W side is
`E1 - end = W`, the new E side is `E1 - start = W + (end - start) = W + 10`. The strip ends up against the west edge, not on the obstacle.

Heights: west corners = z[0], east corners = z[1], after the swap. For N and S this is right. For E and W, z[0] and z[1]
belong to the north and south edges, so a sloping fence gets its slope on the wrong axis [quirk].

Then: rebuild in the spatial grid, remove **all** links of the two sides left(dir) and right(dir) both ways (10.2),
attributes += NO_MERGE, OBSTACLE_TOP, -= JUMP, forget the 4 nodes. ID and list position stay.

#### 7.8.2 Create (G:920)

```
for area in list, including areas added during the loop:
    if area is JUMP or OBSTACLE_TOP: RETURN
    for d in N, E, S, W:
        n = number of links in d, read once
        for j in 0 .. n-1:
            other = link j in d
            if other is JUMP or OBSTACLE_TOP: continue
            make(area, other, d, single) or make(area, other, d, multi)
```

**[quirk]** It is a `return` (G:929), not a `continue`: the first OBSTACLE_TOP area in the list ends the stage. After
7.8.1 raised one area, every area after it is ignored. If none was raised, the first new area (at the end of the list)
ends it. Reproduce it for a faithful run. An option "process all areas" would give more fence tops than the engine.

**[quirk]** `make` removes link j (area to other) and adds the new area at the end while j advances, so the link that
moved into position j is skipped. Guard against j beyond the end of the list.

`make(area, other, d, multi)` (G:965):

```
centre, half = portal(area, other, d); if half <= 0: false
hmin = +inf, hmax = 0, dmin = 25, dmax = 0, first = last = 0, zfirst = zlast = 0
for node from area.node[d] to area.node[(d+1)%4], moving right(d):
    if 2D distance(node, centre) >= half + 1: next
    h, s, e = 0, node.obstacle[d].start, node.obstacle[d].end
    single: h = node.obstacle[d].height
    multi, when other does not contain node:
        n1 = node.link[d];  rise = n1.z - node.z
        if n1, rise > 18, and not (other contains n1 and |n1.z - other.z(n1)| < 2):
            n2 = n1.link[d]
            if n2, other contains n2, |node.z - n2.z| <= 18: h, s, e = rise, 20, 30
    hmin, hmax, dmin, dmax accumulate h, h, s, e
    if first == 0: first = h, zfirst = node.z
    last = h, zlast = node.z
if hmax <= 18 or hmin <= 18: false
if hmax > first and hmax > last: first = last = hmax
if d is S or W: swap first and last, and zfirst and zlast
adjust(dmin, dmax, multi ? 50 : 25);  width = dmax - dmin
centre += (dmin + width/2) in d
```

New area: for N or S, x = centre +- half and y = centre +- width/2; for E or W, x = centre +- width/2 and
y = centre +- half. Heights: NW and SW = zfirst + first; NE and SE = zlast + last. (For E and W the slope again falls on
the wrong axis.) "Contains" is the point test of 10.4.

Attributes = area's + NO_MERGE + OBSTACLE_TOP. Links, in this order: remove area to other; add area to new (d); add new
to area (opposite); add new to other (d); if other links to area: remove it, add other to new (opposite).

#### 7.8.3 Remove overlaps (G:1162)

Take all OBSTACLE_TOP areas in list order. For each `a`: if its lower corner normal z < 0.7, mark it. For each later `b`
that overlaps it strictly in 2D: if a contains b, mark b; else if b contains a, mark a; else mark the smaller one (a on a
tie). Contains here also needs `a.nw.z <= b.nw.z` and `a.se.z >= b.se.z` (A:1999). Delete the marked areas.

### 7.9 Corner-to-corner areas

`FixCornerOnCornerAreas` (G:2412). For each area, including those added in the loop; for each corner c with position P:

1. `R = c`, `L = (c+3)%4`: the two sides that meet at the corner. Skip the corner if the area has any adjacent **or
   incoming** link on either side.
2. For (u, v) in `(L, left(L))`, then `(R, right(R))`. u is the direction along the other area's edge, v along ours.
   - `A = P + 12.5 u`. `other = get_nav_area(A)`; none: next.
   - `trace_adjacent(P -> A, limit 18)` must succeed.
   - Corner `(c+2)%4` of other must equal P exactly, z included.
   - `B = P + 12.5 v`, `C = P + 12.5 u + 12.5 v`.
   - `trace_adjacent(A -> C, 18)` and `trace_adjacent(B -> C, 18)` must succeed.
   - `get_nav_area(C)` must find nothing.
   - C becomes the end point of the last trace (the floor there).
   - New 12.5x12.5 area from C, A, P, B (A, P and B keep the height of P), attributes = area's, added to the list and
     the grid.
   - Links: area to new (u), new to area (opposite u), other to new (v), new to other (opposite v).

After the first of the two (u, v) succeeds, the second is still tried.

[measured] 157 areas of 12.5x12.5 in the TF2 files, 85 in the GMod ones.

### 7.10 Connection fixes

`FixConnections` (G:2301), two passes.

**Stairs sides.** For STAIRS areas with nodes, each direction d where the two corners of side d differ by at least 18
(the sloping sides). For each linked `adj` with nodes: `P` = portal centre; `Q` = closest point of adj to P; `n` = our
border node on side d closest to P; `m` = adj's border node on its opposite side closest to Q (3D distance, first on a
tie). With `c0, c1` the corners of side d and `k0, k1` those of the opposite side (table below), cut the link
area to adj if any of:

- `n.ground[c0] > 18` or `n.ground[c1] > 18`;
- `m.z + m.ground[k0] > n.z + 18` or `m.z + m.ground[k1] > n.z + 18`.

Corner pairs (H:364): N: NW, NE. S: SW, SE. E: NE, SE. W: NW, SW.

Only our link is cut; adj keeps its link.

**Shortcuts.** For each area A, each direction d, each B linked in d, each C linked from B in d: if A also links to C in
d, remember C. After looking at all four directions, cut A to C **in every direction**. C may be A itself when the mesh
loops: the engine treats an area as connected to itself [quirk], and the cut then does nothing.

---

## 8. Ladders

### 8.1 What is built

`BuildLadders` (G:146) destroys old ladders and creates new ones only inside the Left 4 Dead compile block, from
`func_simpleladder`. **In HL2MP, TF2 and CS:S as compiled from these sources, nav_generate creates no ladders.** A
ladder exists only when somebody runs `nav_build_ladder`.

- [measured] The 46 TF2 files have 0 ladders.
- [measured] gm_construct has 1 ladder, and the map has 1 `func_useableladder`. But the ladder's two areas have corners
  off the 25 grid (for example x = -2936.2439), so they were drawn by hand, and its geometry (x = -2919.887) is not the
  entity's.
- [GMod binary] GMod's nav code has no reference to `func_useableladder`. It refers to `func_simpleladder` only in the
  two places that find the entity of an existing ladder (compare L:460), not in a loop that builds them. So GMod builds no
  ladders either.

NavMaker may offer ladders as an extension. The engine's steps for a given box follow.

### 8.2 From a box (G:167-272)

Input: mins and maxs of the climbable volume. `top` and `bottom` are the centre of the box at max z and min z.

1. If sizeX > sizeY, the ladder faces N or S: line from `bottom + 25 y + 12.5 z` to `top + 25 y - 12.5 z`. Blocked:
   the direction is N, else S. Width = sizeX. Otherwise the same with +25 x: blocked means W, else E. Width = sizeY.
2. Raise `bottom` in steps of 10 until a 32-unit line along the ladder's normal is clear. Then lower `top` the same
   way, over the original length. If no step is clear, the end stays.
3. Length = |top - bottom|. Areas empty. Connect (8.3). Add to the list. IDs start at 1.

### 8.3 Connecting (G:370-492)

Runs again at the end of generation. `F = opposite(dir)` (over the top), `L = left(dir)`, `R = right(dir)`.

1. Bottom: the nearest area (10.5: any z, distance 10000, no line of sight, with ground check) to
   `bottom + 25 z + 16 in dir`. The area gets "ladder up".
2. Top: from `c = top + 25 z + 16 in dir`, with beneath limit `min(120, top.z - bottom.z + 16)`,
   `findFirstAreaInDirection` (loop of 7.1) towards F, L, R for 75 units and towards `dir` for 150 units (the area
   behind). Any of them equal to the bottom area becomes empty. Each found area gets "ladder down".
3. The behind area is then disconnected on the ladder side, so `top_behind` ends as 0 in the file although the area
   keeps its "ladder down" entry [quirk].
4. If any found top area has its closest point above `bottom.z + 5`: `top.z` = the highest of them. Else no change.
5. If `bottom.z` is more than 71 above the bottom area's closest point, that area loses the ladder (dangling ladder).

---

## 9. What generation leaves in an area

ID, attributes (CROUCH, STAIRS, NO_MERGE, OBSTACLE_TOP), corners, links, ladders. Place 0. Light 1.0 in all corners.
Occupy times 0. No hiding spots, no encounters, no visibility.

**IDs.** A counter starting at 1 (A ctor; reset on full generation). Every created area takes one; destroyed areas leave
gaps. Nothing renumbers them at save time; only the command nav_compress_id does (M:2733).
[measured] In all 50 files the IDs ascend in file order. None of the 46 TF2 files is free of gaps (example: cp_badlands,
3193 areas, highest ID 10367). So file order is creation order, and our IDs should come from the same counter.

---

## 10. Area helpers

### 10.1 Geometry

- `centre` = half of the NW and SE corners, z included (NE and SW heights are ignored). It is stored: it does not change
  when corner heights change later, except in FinishMerge and in Build.
- `z(x, y)` (A:2141): bilinear over the four corners, with u and v clamped to 0..1. Degenerate area: NE height. It uses
  stored inverses `1/sizeX`, `1/sizeY`: multiply by the inverse instead of dividing to match the last bit.
- Normals (A:2008): first = `(dx, 0, ne-nw) x (0, dy, sw-nw)`; alternate = the same from SE, with sw and ne. Normalised.
- Closest point (A:2183): clamp x and y to the area, then z.
- Extent: the box over the four corners, with lowest and highest z.

### 10.2 Links

Each side has a list of outgoing links and a list of **incoming** ones. An area X is in the incoming list of Y on side d
when X links to Y, and Y has no link to X on side d. The file stores only outgoing links; the loader rebuilds the
incoming ones (F:1661-1711).

- `connect(A -> B, d)` (A:791): nothing if A is B or if the link exists. Append. Remove B from A's incoming on d. If B has
  no link to A on opposite(d), add A to B's incoming on that side.
- `cut(A -> B)` (A:846): on every side, remove the link. If B links back, B becomes incoming for A; otherwise remove A
  from B's incoming.
- `portal(A, B, d)` (A:2313): the line is A's side d. Interval = intersection of the two intervals, each end clamped to
  A's. Centre = middle, z from A. Half-width = half of `right - left`; it is 0 for areas that only touch at a corner and
  can be negative when they are apart.
- Closest point in portal (A:2448): intersection without clamping; each end moves in by 25 when B has no two-way link on
  that side; crossed ends collapse to the middle. Runtime only: not used by generation.
- Contiguous (A:2573): the portal centres of A to B and B to A are less than 18 apart (3D).
- Remove side links (A:2045): for left(d) then right(d): while there is a link, cut it both ways.

**When `keep` absorbs `gone`** (A:991): append gone's links side by side in N, E, S, W order, skipping both areas. Cut
keep to gone. Then for every other area X in list order, every side: if X links to gone on that side, cut X to gone, cut X
to keep, connect X to keep on that side. The link therefore moves to the end of X's list.

### 10.3 Split

`SplitEdit` (A:1115). Refuse if the position is within 1 unit of an edge. First half = N or W part, second = S or E. New
corner heights come from `z()` of the old area. Create the first, then the second (IDs in that order). Link them both
ways. Then finish the first, then the second (A:1380):

1. Attributes |= the old area's.
2. For each side except the cut one, in N, E, S, W order, for each link of the old area on it: if the new area overlaps
   that neighbour strictly on the axis of the side: link new to neighbour, and neighbour to new if the neighbour linked
   to the old area. Inside the same loop, every **incoming** area of that side that overlaps gets a link to the new area.
   **[quirk]** With no outgoing link on a side, its incoming links are never looked at and are lost.
3. Append to the list and the grid.
4. If the old area had nodes: take its 4 corner nodes; move the two of the cut side, one node at a time, until the first
   is within 12.5 of the new area; assign the inner nodes; **set the 4 corner heights to the node heights**. The stored
   centre is not recomputed.

Ladders go to the half whose closest point is nearer to the ladder's top; the second on a tie. The old area is destroyed.

`MergeEdit` (A:1721) is a manual command: the two areas must match on one axis within 1 unit; attributes are added; heights
come from `z()`. The generator does not use it. The optimizer may.

### 10.4 Predicates

| Predicate | Rule | Ref |
|---|---|---|
| overlaps(point, tol) | inclusive on all sides | A:1869 |
| overlaps(area), X, Y | strict: sharing a border is not an overlap | A:1882-1925 |
| contains(point) | overlaps it; `z - 18 <= p.z`; and no other area under the point (z <= p.z) is higher than this one | A:1973, 1929 |
| contains(area) | 2D inclusive, and nw.z <= , se.z >= | A:1999 |
| flat | first and alternate normals: dot > 0.99, or > 0.7 if any corner node is on a displacement | A:2067 |
| coplanar(A, B) | A flat unless on a displacement; B the same; dot of first normals > 0.99, or > 0.7 **if A** is on a displacement | A:2093 |
| side is an edge | no two-way link on it | A:2634 |
| roughly square | ratio within [1/3.01, 3.01] | A:1853 |
| has nodes | any of the 4 corner nodes is set | A:740 |

`coplanar` is not symmetric: A on a displacement may absorb B where B would refuse A.

### 10.5 Lookups

**Grid** (M:454): cells of 300 from the lowest x and y of the extent at step 3.2. Out-of-range coordinates are clamped. An
area is listed in each cell it touches, in order of insertion.

**get_nav_area(p, beneath = 120)** (M:694): in the cell of p, among areas that overlap p inclusively, with
`p.z - beneath <= z <= p.z + 5`: the highest. On equal z, the first in the cell.

**nearest area** (M:830): first get_nav_area. Else GetGroundHeight at p (if asked), then search rings of cells outwards;
the area whose closest point has the smallest 3D distance wins; one more ring after the first hit. Only ladders use it.

---

## 11. Analysis passes

### 11.1 Which ones run

| Pass | quicksave 1 (default) | quicksave 0 | Real files [measured] |
|---|---|---|---|
| Hiding spots | yes | yes | TF2: 41587 spots; 15322 cover, 26265 exposed |
| Encounters | empty | yes | 0 in all 50 files |
| Sniper flags | no | yes | no file has flags 2 or 4 |
| Visibility | yes | yes | all analysed files; not in anarchycell (not analysed) |
| Occupy times | CS: 120 and 120; others 0 | CS computed; others 0 | 0 and 0 in all |
| Light | off | off | 1.0 in all TF2; 700 areas of 2 GMod maps differ |
| Custom (TF2) | nothing | nothing | TF flags on few areas, hand-made |
| Custom (CS) | no approach areas | approach areas | no sample |

nav_quicksave has had the default 1 since Left 4 Dead (comment at M:48). **So a file equal to the official ones has
neither encounters nor sniper flags.** This should be our default for TF2 and GMod.

A full generation or nav_analyze sets the "analysed" byte to 1 (G:3996).

nav_analyze (G:3492) first removes and re-adds the areas of the list and then runs the same passes.

### 11.2 Hiding spots

`ComputeHidingSpots` (A:3731), for each area in list order. IDs count up in creation order **from 0** for a generated
mesh (M:3039) [measured: first ID 0, no gaps, in all 46 TF2 files].

Skip areas with JUMP or DONT_HIDE. `count[corner] = 0`. For each side d:

```
lo = +999999.9, hi = -999999.9
for each neighbour on side d that links back and is not JUMP:
    lo = min(lo, neighbour start on the side's axis);  hi = max(hi, neighbour end)
if lo - our start >= 20: count[corner at the start] += 1
if our end - hi  >= 20: count[corner at the end]   += 1
```

Start is W for N and S sides, N for E and W sides. A side without neighbours counts for both corners. Gaps between
neighbours in the middle are not seen.

For corners NW, NE, SE, SW with count 2: position = corner moved 12.5 inwards on x and y. If that is outside the area
(sides below 12.5), try in order: (12.5, half y), (half x, 12.5), (half x, half y), (1, 1), the corner itself. **z is the
corner's height** and is not corrected for slope. Skip if another spot of this area is closer than 30 (not tested for NW).

Flag: cover (1) or exposed (8). `cover(p)` (A:3629): from p + 35.5: a line 20 up hits something: cover. Otherwise 16
lines at angles k * 22.5 degrees to `(100 cos, 100 sin, +35.5)`; cover if at least 8 hit.

**[quirk]** The angle is a float accumulated with `+= pi/8` while `< 2 pi`. Float rounding could allow a 17th ray.
Use exactly the same float loop, or test that it runs 16 times.

### 11.3 Encounter spots (quicksave 0)

`ComputeSpotEncounters` (A:4100). For each link `f` (side by side, in order) and each link `t` in the same nested order,
with t not the same list entry as f: one path record (from area, side, to area, side).

Path: from the portal centre towards f to the portal centre towards t; heights are those of the **neighbour** areas at
those points, plus 62. `along` goes 0, 25, 50, ... and finally exactly `length`.

At each position, for every hiding spot of the whole mesh in ID order that has the cover flag and is not yet marked for
this path: `delta = spot + 62z - eye`. Skip if longer than 2000. Line eye to spot + 35.5z must be clear. Mark it. If
`|dot(direction, normalised delta)| < 0.7071` and along > 0: add (spot ID, `t = along / length`).

A spot seen first at along 0, or first seen ahead or behind, is marked and never added. Order: by along, then by spot ID.
The file stores `(byte)(255 * t)`, truncated, and at most 255 spots (F:308-334).

This is the most expensive pass: paths x steps x spots. A spatial index by 2000 units does not change the result.

### 11.4 Sniper spots (quicksave 0)

`ClassifySniperSpot` (A:3852). Eye = spot + 37, or + 62 if the area under it has STAND. For all areas in list order,
sample points every 25 from 12.5 (y outer, x inner), at `z + 35.5`. A clear line counts as visible.

`far` = greatest squared distance so far, in visiting order. Only when a point **increases** `far` and is at least 1000
away does it enlarge the 2D box. **[quirk]** The box thus depends on the order of the areas. If any point qualified: flag 4
(ideal) when the box area is at least 40000 or far >= 1500, else flag 2 (good).

### 11.5 Visibility

Always runs. It is the bulk of a file: 12.1 million entries in the TF2 files [measured].

**Pairs** (A:5580). For areas `a` in list order: collect the areas whose centres are within 6000 of a's centre (3D).
Remove pairs already computed (this excludes earlier areas, not a itself). For each remaining b:

- b = a: flag 2.
- Otherwise:

```
v1 = compute(a, b), with PVS check           -- stored on b, about a
v2 = 0
if b is not outside the PVS of a and (v1 or centre distance < 6000):
    v2 = compute(b, a), without PVS check    -- stored on a, about b
if only one of v1, v2 is non-zero: the other becomes 1
a.visible += (b, v2) if v2;   b.visible += (a, v1) if v1
```

[measured] Every full list contains its own area with flag 2.

**PVS** (A:5253): union of the PVS of the clusters at every grid point of a (12.5 + 25 n on both axes, height + 53.25). b
is outside if the box over its corners and centre, raised by 53.25, touches no visible cluster. A strip narrower than 25
has no grid points and therefore an empty PVS **[quirk]**: as `a`, it gets only its own entry. It still gets entries from
the areas before it in the list. [measured] In the TF2 files, full lists of areas narrower than 25 hold 66412 entries
about wider areas earlier in the list and 10 about later ones; for wider areas the split is even.

The engine's AddOriginToPVS uses only the cluster of the point itself, without the 8-unit margin its comment mentions (2018
engine/sv_main.cpp:1446-1494).

**compute(this, other)** (A:5305):

1. Centres more than 6000 apart: 0. PVS test if asked.
2. Sweep **this area's own box** (its x-y extent, its z range + 0.1, raised 53.25) from this centre to the point of other
   closest to it in 2D, at other's height + 53.25. If it is clear, or its end point is strictly inside other's x-y extent:
   return **2**.
3. `vis = 2`. Test the centre (+53.25): `other.partly_visible(eye)`: yes: `vis |= 1`; no: `vis &= ~2`.
4. For every grid point of this (y outer): if vis == 1, return 1. If the centres are over 1000 apart and the direction from
   this centre to the point has a dot product >= 0.98 with the direction from other's centre to this centre, skip. Test the
   point as in step 3.
5. Return vis: 0, 1 or 3. A result 2 is possible here only if no test ran, and the centre always runs.

So the flags in files mean: 2 = the whole-box sweep reached it; 3 = all test points see it; 1 = some do.
[measured] TF2: 4.82 M with 2, 3.32 M with 3, 3.78 M with 1, 0.22 M with 0 (removals in delta lists).

**partly_visible(eye)** (A:5667): clear line to the centre + 53.25: yes. Otherwise for each corner: skip it if its direction
(at + 53.25) has a dot product >= 0.98 with the direction to the centre; clear line to the corner + **106.5** z: yes.
**[quirk]** The offset is added twice (A:5687 and 5697).

Filter NoNPCsOrPlayer with the NAV_VISION mask: solid models such as prop_dynamic and prop_physics block vision (3.2).
BLOCKLOS brushes block it. Glass and grates do not.

**Compression** (M:3460). For areas in list order:

```
if some area already inherits from this one: keep the full list; next
best = none
for d in N, E, S, W, for each neighbour n:
    anchor = n, or the area n inherits from; if that is this area: next
    delta = difference(this, anchor)
    if best is none or delta is shorter: best = (anchor, delta)
if best and its length <= 64: inherit from anchor; the list becomes delta; anchor can no longer inherit
else keep the full list
```

`difference` (A:5444) = entries of this that the anchor lacks or has with another flag, in this order; then the anchor's
entries missing from this, with flag 0, in the anchor's order.

To read: an area's own entry wins over the inherited one; flag 0 means not visible. No chain: an anchor never inherits
[measured: 0 chains in 37518 cases, no delta over 64].

### 11.6 Occupy times

`ComputeEarliestOccupyTimes` (F:857). Non-CS: 0 and 0. CS: both 120; with quicksave 0, for each `info_player_terrorist`
(index `2 % 2 = 0`) and each `info_player_counterterrorist` (index `3 % 2 = 1`): travel distance to the area's centre by
path search with the shortest-path cost, divided by 240, keep the minimum.

### 11.7 Light

Compiled only with NAV_ANALYZE_LIGHT_INTENSITY, which no .vpc or header in either tree defines. Corners stay at 1.0. With the
code enabled, it moves a player around and reads rendered light, and the read itself is commented out (A:4231). Write 1.0.

### 11.8 Custom data

- TF2: the analysis is empty (tf_nav_area.cpp:457). After each area: one 32-bit integer, the TF attributes AND the persistent
  mask `0x767FF800` (tf_nav_area.h:58: bits 11-22, 25, 26 and 28-30). For a generated mesh: 0. They are set by hand in the editor.
- CS:S, subversion 1: after each area, a byte with the number of approach areas (up to 16), then per entry: here (u32), prev
  (u32), how (u8), next (u32), how (u8) (2018 cs_nav_area.cpp). With quicksave 1 the count is 0. The computation (2018
  cs_nav_generate.cpp:81) searches paths to every area of at least 200x200 that is not visible, both outwards and inwards,
  and records the area before the first invisible one.

### 11.9 File header

Magic 0xFEEDFACE, version 16, subversion, size of the BSP, analysed byte, places (u16 count), "has unnamed areas" byte
(1 for a generated mesh), areas, ladders (F:1080-1195). A size
that differs from the BSP only gives a developer warning and an "out of date" mark; the mesh still loads (F:1484-1507).

---

## 12. Order, time and randomness

| Place | Engine | Recommended |
|---|---|---|
| Directions, sampling, node stack, area list | deterministic | same order |
| Visibility list of an area | results of parallel jobs pushed on a lock-free stack: order changes from run to run (A:5529-5619) | fixed: entries by position in the area list |
| Choice of the visibility anchor | depends only on lengths | same; first wins on ties |
| ForAllAreasInRadius | a random starting marker, only to mark visits (nav_mesh.h:689) | no effect |
| Moving entities (doors, trains, physics) during a run of minutes | state at that moment | state at map start, see engine-dependencies.md |
| Seed node `ground` values | uninitialised memory | run the crouch check on seeds |
| Restored link in 7.4 | use after free | do not create it |
| A seed that already has a node | ends sampling | go on to the next one |
| `return` in 7.8.2 | deterministic | keep, optional switch |
| JumpConnector recursion | no cycle guard | visited set |
| CS approach areas, sniper box | depend on area order | same order |

**Floats.** The game code uses 32-bit floats. The official files come from older builds whose rounding we do not know. A climbing height, a snapped coordinate and a comparison with 18.0 are safe. Equality tests that need
care: `end.x == trace.end.x` (4.4), corner equality with z (7.9), and size exactly 25 (7.8.1).

**Parallelism.** `step(position, direction)` depends only on the static world, so its result can be computed ahead and
replayed in the order of 4.2. The same holds for crouch checks, jump-down tests (after the areas exist), stairs, hiding
flags and visibility pairs.

---

## 13. Checks against real files [measured]

| Property expected from the rules | TF2, 86325 areas | GMod, 16165 areas |
|---|---|---|
| Both sides a multiple of 25 | 99.1 % | 98.1 % |
| No side over 1250 | all | 1 exception, gm_construct, 1275 (older build or hand edit) |
| Ratio within 3.01 | 96.6 % | 98.0 % |
| Two-way links | 97.9 % | 98.7 % |
| Hiding spots inset by 12.5 on both axes | 99.0 % | 97.5 % |
| Areas 25x25 | 19.7 % | 21.8 % |
| Attributes | CROUCH 278, STAIRS 785, NO_MERGE 982, OBSTACLE_TOP 258 | 168, 34, 676, 191 |

Bits above 0x8000 in files: 0x20000000 (FUNC_COST) on 2014 TF2 areas, 0x80000000 (NAV_BLOCKER) on 1. They are set at run
time by entities such as func_nav_avoid and func_nav_prefer (the func_nav_cost family) and were in memory when the file was saved. A generator writes 0; an editor must
keep them.

The remaining differences are explained by manual editing, which TF2 meshes received, so a generated mesh must be compared
by coverage and reachability, not byte by byte.

## 14. Implementation notes (Core/Generation)

### 14.1 Points the sections above left open or had wrong

- **Stair test, `abs` of a float difference: no truncation.** nav_generate.cpp is C++ and gets `<math.h>` through
  cbase.h. MSVC and GCC 6 or later declare `abs(float)` there, and overload resolution picks it. [inference from the
  headers; the stair areas of the real files agree, see below]
- **Disconnect** (nav_area.cpp): when the removed link is one-way, the function overwrites its own search key with
  `this`. Links to the same area on later sides then stay. Reproduced in `area_cut`.
- **The area grid is stale after merging.** The grown area is not added to the cells it now covers, so GetNavArea
  misses it there. This matters in 7.8 and 7.9 and is reproduced. The visibility pass collects areas with the same
  grid; there we look at all areas, which can only add pairs near the 6000 unit limit.
- **CheckBoxInPVS** stops with "no" at the first leaf without a cluster, in traversal order, and reads at most 256
  leaves. Reproduced.
- **IGNORE_NODRAW_OPAQUE** has no effect in the NAV_VISION mask: the engine acts on it only together with OPAQUE.
- **Ledges above JumpCrouchHeight (64) normally get no link up**, although ClimbUpHeight is 200: the node in front of
  the wall is blocked in the quadrants that touch it, so no cell forms there. The way down comes from 7.1.

### 14.2 Deliberate differences

- A seed that is already reached is skipped; the engine stops seeding there.
- The JumpConnector recursion has a guard against cycles. The engine has none.
- After an overhang split, the link from the lower to the upper part that the engine makes by accident is not made.
- Seeds get the crouch check that the engine runs only on nodes reached by a step.
- Visibility lists are written in area order. The engine's order depends on its threads.
- Ladders are not built (section 8): neither game file examined has any.

### 14.3 Compared with the files the games ship [measured]

`Tests/Navigation/test_all_generate_compare.c`. "Identical" means all four corners within 0.1.

| Map | Real surface covered | Identical areas | Links of identical areas found / extra | Hiding spots found | Visibility flags equal |
|---|---|---|---|---|---|
| gm_flatgrass, 2 start positions | 99.95 % | 99.1 % | 100 % / 0 % | 93.6 % | 100 % |
| gm_construct, spawn only | 90.3 % | 87.0 % | 99.9 % / 0.3 % | 53.0 % | 99.9 % |
| koth_viaduct | 99.97 % | 94.7 % | 99.7 % / 4.8 % | 81.2 % | 99.9 % |
| koth_badlands | 99.5 % | 94.5 % | 99.8 % / 1.5 % | 95.3 % | 99.9 % |
| cp_dustbowl | 99.6 % | 68.3 % | 99.6 % / 0.5 % | 95.4 % | 100 % |
| ctf_2fort | 99.97 % | 96.0 % | 100 % / 0.4 % | 98.4 % | 100 % |
| cp_granary | 99.9 % | 91.6 % | 100 % / 1.2 % | 87.1 % | 99.9 % |
| koth_nucleus | 96.2 % | 95.2 % | 99.9 % / 0.4 % | 92.3 % | 98.3 % |
| pl_upward | 97.9 % | 47.6 % | 99.6 % / 1.4 % | 68.4 % | 99.9 % |

What the differences come from:

- **Start positions marked by hand.** gm_flatgrass (the plain) and gm_construct (roofs, 11 separate parts) cannot be
  reached from the spawn point. The marked place also decides the partition: on the flatgrass plain the share of
  identical areas goes from 17 % to 99 % with the place alone.
- **Areas deleted by hand.** In koth_viaduct, of our areas with an ID up to 1000, 521 have an identical one in the real
  file, all 521 with the same ID. The other 48 are mostly roofs and crouch corners, and 42 of their IDs are unused in
  the real file: the game made them and the author deleted them. cp_granary up to ID 3000: 193 of 212, among them the
  fence tops. pl_upward lacks the terrain around the map; its IDs differ from the start, so there this is an inference.
- **Files from a generator without JumpConnector.** koth_viaduct and cp_granary have nearly none of the links that
  7.7 makes across one removed cell (6 of 233 and 3 of 55). Without that step our extra links fall to 1.5 % and 0.4 %,
  and the hiding spots found rise to 97 % and 95 %. Other TF2 files do have these links.
- **gm_construct lacks about 20 links up** of 50 to 210 units across a removed cell, while the links down are there.
  One link of 192 up exists. Cause unknown; perhaps a limit in GMod's version of 7.7. Not reproduced.
- **Doors.** The platform and the four bridges of koth_nucleus are `func_door`s, the bridges with `spawnpos 1` (start
  open). The real file has floor at their closed place, 104 units high.
- **One node changes many areas.** The rectangles are taken greedily, so in cp_dustbowl and pl_upward a few nodes that
  differ move the borders of their neighbours. The surface and the links still agree.

### 14.4 Speed

Seconds with 12 threads / 1 thread (12 logical processors, other work running): gm_construct
8 / 46, pl_upward 15 / 130. Visibility takes 90 % and scales; sampling takes 0.8 and 1.0 s on one thread. Computing
the sampling steps ahead in parallel was built and measured: 0.6 s on gm_construct, but slower on gm_flatgrass (4.3
against 3.0 s), so it was removed.
