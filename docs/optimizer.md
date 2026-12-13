# Optimizer

`Core/Optimization` applies what the analyzer found, where a change is safe. It works on a copy, so `--dry-run` lists
exactly the changes a real run makes, and an error or a cancel leaves the mesh as it was. Steps, in order:

| Change (`--skip` id) | Done when | Never |
|---|---|---|
| `remove-link` | the link leads nowhere (missing area or ladder), or geometry rules it out | when it is the last way from one area to the other |
| `fix-height` | an area floats or sinks by at most a jump, and its new corners lie on the ground | when a link that worked stops working |
| `remove-duplicate` | an area lies inside another one on the same floor, with the same attributes, place and custom data | when one of its links would get worse |
| `add-link` | the analyzer reports `missing-link`, which includes `nm_test_link` | |
| `merge` | the analyzer reports `redundant`; repeated until nothing is left | when a link of either area would get worse |

IDs, attributes, places and custom data of the areas that stay do not change. Hiding spots of a merged area move to the
area that takes it in. Visibility and encounter paths cannot be combined from two areas, so they are computed again when
the file had them and areas went away (1 to 10 s on the maps tried).

Measured on files made by the generator (`bad-link` before and after): cp_granary 39 to 15, pl_badwater 60 to 45,
koth_viaduct 20 to 18; on the shipped gm_construct 7 to 4. Coverage and the number of separate parts stayed the same.
