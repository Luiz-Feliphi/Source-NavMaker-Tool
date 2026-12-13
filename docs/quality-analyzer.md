# Quality analyzer

`Core/Diagnostics` finds what would hurt NPC movement in a mesh that is otherwise valid. It never changes the mesh. NPC
size, step, jump, drop and slope come from `nm_gen_params`. Without a map (`world == NULL`) only the graph checks run.

Severity says how much movement suffers, not how certain the finding is. There is no overall score.

| Kind | Found when | Severity |
|---|---|---|
| isolated, component | a weakly connected group other than the largest one. A one-way drop counts as a connection | high from 10 % of the mesh surface, medium from 1 %, else low |
| no-exit / no-entry | a group that can only be entered / only be left | high / medium from 1 % of the surface, else medium / low |
| missing-link | touching areas, `nm_test_link` passes, no link, and no way round of 2 links or less | high between parts that are not connected, else by the length of the way round |
| bad-link | the target does not exist | critical: the engine crashes while loading |
| | too high, too low, or further away than 4.5 steps | high |
| | blocked by geometry | medium |
| | the areas only meet at a corner; the engine makes these links itself | low |
| narrow | the link passes only for a body narrower than `human_width` | by the length of the way round |
| steep | a link that rises more than `jump_height`. The engine links up to `climb_height` and bots refuse such links | info |
| | an area steeper than the slope limit plus tolerance | low |
| in-solid | half of the samples, or one step square of them, lie in solid | high for half, else low |
| off-ground | half of the samples are more than `step_height` from the ground | high |
| partly-off-ground | at least one step square of them is | low |
| oversized | more than 16 step squares, and a quarter of the samples are half a step height off | low |
| low-ceiling | half of the area needs a crouch it does not ask for / does not fit at all | medium / high |
| overlap | two areas on the same floor | medium when half of the smaller one is shared, else low |
| bottleneck | one area joins two parts of at least 10 % each | low below two bodies wide, else info |
| uncovered | ground a body can walk to from the mesh, in step squares, that no area covers | by its share of the covered ground |
| tiny | smaller than half a step square, or without a surface | low / medium |
| redundant | could merge with the neighbour: one rectangle, same nature, heights within 1 unit, shared side open | info |

## On shipped files (2026-12-13)

`test_all_quality_maps <map>...` compares the NAV a game ships with ours. Coverage is 99.2 to 99.98 % on the six maps
tried (koth_viaduct, ctf_2fort, pl_badwater, cp_dustbowl, cp_granary, gm_construct), in 0.02 to 0.09 s per mesh.

`narrow` is by far the most frequent kind. It is true for the generator's rule: the engine samples with a hull that is
almost a point, so it links gaps that a 32 unit wide body does not fit through.

Not settled: a few `in-solid` and `off-ground` areas per map, one step or smaller, also exist in our own meshes. They
were sampled, not traced one by one.
