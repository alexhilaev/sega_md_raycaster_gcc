# Sector floors and ceilings

The portal renderer now uses `PortalSector.floor` and `.ceiling`, top/bottom
column clipping, flat-colored floor/ceiling surfaces, and mirrored-brick upper
and lower wall bands around openings. These are horizontal sector planes, not
slopes. Floor and ceiling textures, dynamic doors, and jumping are not implemented.

## Configure the original grid level

Edit [sector_heights.json](sector_heights.json), then run:

```sh
./gcc/build.sh
```

Each region has inclusive grid bounds `[x0,y0,x1,y1]` and optional integer `floor`
and `ceiling`. Later regions override earlier ones. One height unit is the old
stair increment; a normal wall is six units tall. Valid heights are -32 through
32, with ceiling >= floor. Equal values describe a closed sector.

Without overrides, floor comes from the grid tile and ceiling is floor + 6.
Regions split grid sectors wherever height pairs differ. Generated files must
not be edited manually. Current overrides give the courtyard a taller ceiling,
the north gallery a lower ceiling, and the raised exit room more headroom.
The courtyard ceiling is solid, not an outdoor sky opening.

## Movement

The camera eye is three units above the current sector floor. The player body
requires four units of clearance and can climb at most one unit per update.
Passage clearance uses the overlap of source/destination height intervals.
The camera follows the destination floor immediately; descending is not gravity
simulation. Grid/diagonal collision remains in use—this is not arbitrary-vector
collision or JSON map integration. The DDA fallback remains unchanged.

## Tests

```sh
python3 -I gcc/test_heights.py
python3 -I gcc/test_portals.py
python3 -I gcc/test_import_svg.py
```

The height suite exercises production projection/traversal with host substitutes
for 68000 instructions. It tests 2,000 two-room height combinations, negative
floors, raised/lowered ceilings, zero-height openings, clearance, and clipping
without overdraw. An independent center-column reference checks 144,000 pixels.
It also runs the existing whole-map horizontal projection regression suite.
These tests do not establish cycle-accurate speed or real-hardware operation.

A BlastEm smoke check displayed the rebuilt scene; its starting-view counter was
approximately 4 FPS. Additional clipping/surface work costs performance; this
change does not achieve the 10–12 FPS goal.
