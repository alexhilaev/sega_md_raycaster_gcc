# Courtyard Loop — original compact map

An original level designed directly on the Mega Drive renderer's geometry grid.
It does not use geometry from an existing commercial level.

## Build and play

From the workspace root:

```sh
./gcc/build.sh --map gcc/courtyard_loop.json --height-scale 1 \
  --spawn 768 3072 --angle 0
./blastem/blastem gcc/game.bin
```

From inside `gcc/`, use:

```sh
./build.sh --map courtyard_loop.json --height-scale 1 --spawn 768 3072 --angle 0
```

No `--fit` or `--simplify` is required. Heights in this map are already native
engine units, so **keep `--height-scale 1`**. The default scale is 1. Every source
horizontal coordinate is a multiple of 256 runtime units, exactly representable
by the renderer's 16-runtime-unit grid.

The map build replaces the ROM, not the default grid-map source. Running
`./gcc/build.sh` without map arguments builds the previous courtyard instead.

## Layout and route

- Arrival room: floor 0, facing east toward the entry passage.
- Bent approach: east, then north, then east into the courtyard.
- Courtyard: four connected convex areas around a solid rectangular planter;
  ceiling height 10.
- Optional side rooms: south of the entry and north of the first bend.
- Short loop: the north side room connects back into the courtyard's northwest
  corner through an upper passage.
- Raised gallery: two shallow steps at the courtyard's north side lead to a
  floor-3 gallery, then east through an approach into the exit chamber.
- Alternate exit route: the courtyard's east side room connects to a second
  two-step ascent and a raised return corridor, entering the exit chamber from
  the south. Both routes can be traversed in either direction.
- Southern detour: a short passage opens into a lower store room.

The exit is currently a named room, **not an end-level trigger**. There are no
animated doors, enemies, pickups, or switches. Walls use the engine's existing
mirrored brick texture; floors and ceilings are flat-colored surfaces.

## Geometry and budget

- 23 convex sectors.
- 127 directed boundary spans, including reciprocal portal sides.
- 4,014 bytes of generated geometry/sector/minimap tables in ROM.
- Compiler estimate: 36,202 bytes RAM including an 8 KiB stack reserve.
- No overlapping sector interiors; the planter is outside all walkable sectors.
- Every adjacent floor transition is at most one unit upward, with enough
  overlapping headroom for the four-unit player body.

RAM figures are compiler estimates, not measured peak hardware usage. The map
is intentionally compact, but no FPS improvement is promised.

## Edit and regenerate

[generate_courtyard_loop.py](generate_courtyard_loop.py) contains the authored
room rectangles, names, and heights. It splits shared sides at all relevant
endpoints and creates exact reciprocal portals. Bounds are in 256-runtime-unit
cells. Do not introduce overlapping room rectangles.

Generate into a new file (existing files are not overwritten):

```sh
python3 -I gcc/generate_courtyard_loop.py /tmp/courtyard-loop-new.json
```

The checked-in playable asset is [courtyard_loop.json](courtyard_loop.json).

## Validation

```sh
python3 -I gcc/test_courtyard_loop.py
python3 -I gcc/test_compile_portal_json.py
```

Map-specific tests check reproducible generation, all-room reachability, player
clearance at room centers, both directions of every portal crossing, the solid
planter, and 368 native rendered views. Native rendering uses the production
renderer with host arithmetic shims and undefined-behavior sanitization.
These sampled views do not cover every possible camera position; the renderer's
known very-close grazing/near-plane limitation still applies.
