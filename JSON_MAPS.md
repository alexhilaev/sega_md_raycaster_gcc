# JSON portal map compiler

## Build a map ROM

From the workspace root:

```sh
./gcc/build.sh --map /absolute/path/to/original.json
```

This compiles the map into a temporary C header, builds `gcc/game.bin`, then
removes the temporary header. The default grid map and generated grid-sector
header are not replaced. Running `./gcc/build.sh` restores the default courtyard
ROM; `./gcc/build.sh --dda` still builds the old DDA fallback.

Compiler arguments can follow the map path:

```sh
./gcc/build.sh --map original.json --scale 2 --height-scale 0.046875 \
  --spawn 300 200 --angle 64
```

`--map` does not combine with `--run` or `--dda`. Launch the resulting ROM with
`./blastem/blastem gcc/game.bin` if desired. A failed compilation leaves the
previous ROM intact (strip generation may already have refreshed its tables).

## Complete original SVG example

Choose a new temporary directory and run:

```sh
mkdir /tmp/my-original-map
python3 -I gcc/import_svg.py gcc/svg_import_example.svg /tmp/my-original-map/map.json
./gcc/build.sh --map /tmp/my-original-map/map.json --scale 8
```

The example is small in SVG units, so it needs `--scale 8` to provide room for
the player's collision radius. It contains a concave room and a solid planter.

## Standalone compiler

```sh
python3 -I gcc/compile_portal_json.py original.json --output /tmp/new-map.h
```

The output must not already exist. No JSON parser or floating-point math runs
on the Mega Drive. Texture and lighting metadata are ignored; walls use the
engine's mirrored bricks, with flat-colored horizontal surfaces.

## Direct SVG builds and conservative simplification

For an original or authorized map, the complete pipeline can run in one command:

```sh
./gcc/build.sh --svg gcc/svg_import_example.svg --simplify --fit
```

`--svg` uses the same red-wall / ignored-brown rules as the standalone SVG
importer. It imports into a temporary JSON file, then uses the JSON compiler.
SVG snap and initial floor/ceiling use importer defaults; for custom importer
options, import separately first. Compiler arguments follow the SVG path, just
as with `--map`. Neither mode combines with `--run` or `--dda`.

For existing JSON:

```sh
./gcc/build.sh --map original.json --simplify --fit \
  --simplified-output /tmp/simplified-map.json --report /tmp/map-budget.json
```

All saved outputs must use new, distinct paths. Source files are never
modified. Simplified JSON keeps source coordinate units; reuse the scale in the
report, or pass `--fit` again when compiling it.

### What simplification changes

- Validates source convex geometry, interior non-overlap, and reciprocal portals
  before merging. Source calculations use exact rational coordinates.
- Merges rooms across explicit portals only when their **source floor and ceiling
  heights match exactly** and the union remains convex. Different-height rooms,
  concave unions, obstacles and solid wall/wall boundaries remain intact.
- Removes exactly collinear subdivisions only when edge type and target remain
  unchanged. Portal subdivisions are removed on both sides together, including
  subdivisions across a polygon's first/last edge.
- Remaps sector IDs. Per-sector/edge cosmetic metadata is not retained; the
  renderer already ignores textures and lighting from JSON.
- Runs the normal strict compiler on the result. Simplified JSON is saved only
  after successful compilation.

The simplifier accepts up to 4096 source sectors so compatible rooms can be
merged before enforcing the runtime limit of 512 sectors and 8192 spans. This
is an offline tool with pairwise overlap checks, not a fast large-map optimizer.
Merging is greedy, not guaranteed to find the smallest decomposition.

### Precision and budgets

`--fit` selects the largest uniform scale within the 496×368 header-unit
extent. It overrides `--scale`; it does **not** guarantee that every tiny feature
survives quantization. The horizontal grid remains 16 runtime units, with at
most 8 runtime units rounding error per axis. Nonredundant tiny corners, narrow
rooms, obstacles, and height transitions are never deleted just to fit. If they
collapse, the compiler reports an error; redesign or split the source map rather
than expecting automatic topology changes.

The optional JSON report contains before/after counts, merge and redundant-span
counts, selected scale, source extents, engine limits, ROM table bytes, visibility
RAM, and a conservative RAM estimate including an 8 KiB stack reserve. RAM
figures are estimates, **not measured linker usage or a real-hardware guarantee**.
The compiler prints a summary even without `--report`. Precision/validation
failures are recorded in the report when its path can be created, without writing
a map header or replacing the previous ROM. Some counts are unavailable when
source validation fails early.

## Coordinates and heights

- `--scale`: runtime position units per source coordinate unit, default 1.
  One grid cell in the engine is 256 runtime units.
- Header coordinates are runtime positions divided by 16, rounded to integers.
  The compiler translates the minimum X/Y to a one-cell margin automatically.
- Maximum post-translation header coordinates are X=512 and Y=384. These limits
  bound camera-space arithmetic and fit the existing minimap. Reduce scale if
  rejected. Small details can collapse; the compiler rejects duplicate vertices
  and invalid quantized polygons rather than silently removing them.
- `--height-scale`: height units per source vertical unit, default `6/128`.
  A conventional 128-unit room becomes six height units. The player needs four
  height units of headroom, with the camera eye at three above the floor.
- Heights round to integers in [-32,32]. A ceiling equal to floor remains a
  closed sector; doors are not animated or silently opened.
- To retain engine-native heights already in JSON, pass `--height-scale 1`.
- Numeric Y coordinates are retained; no automatic Y-up/Y-down reflection is
  inferred from metadata. Positive engine Y points downward on the minimap.
- `--spawn X Y` uses **source** coordinates, before translation/scaling. Without
  it, the compiler selects the first sector vertex-average point that passes
  clearance checks. Spawn must be strictly inside one sector, with four height
  units of headroom and a 64-runtime-unit margin from every edge.
- `--angle` is an engine angle from 0..255 (wrapped): 0 faces +X, 64 faces +Y.

## Validation and input contract

Format must be `convex_portal_sectors_v1`, with 1..512 sectors. Each sector has
unique integer `id`, `polygon`, matching ordered `edges`, `floor_height`, and
`ceiling_height`. Arbitrary sector IDs are remapped to contiguous indices.
Clockwise polygons are reversed, including edge metadata. Collinear seam
vertices are retained.

Every edge must follow consecutive polygon vertices and be either a `wall`
with null target or a `portal` with a valid `target_sector_id`. Portal targets
must contain an exact reversed edge with a reciprocal target after quantization.
Partial shared edges are rejected: split them first in the authoring/import
stage. Wall/wall boundaries remain solid, even if coincident. The compiler does
not invent missing portal links. Quantized polygons must be convex with no
self-intersections or overlapping interiors. Sector count, visibility RAM
budget, coordinate range and boundary count are bounded.

Validation does not prove every room is reachable from spawn, that all height
transitions can be walked, or that a large map will run quickly. Disconnected
rooms and closed portals are permitted.

## Runtime movement and rendering

The portal viewport is 160x104 physical pixels: 80 rendered columns doubled
horizontally and 104 scanlines without vertical duplication. It uses 20x13 VDP
tiles and an 8320-byte framebuffer/DMA transfer. The view starts at (80,40);
the unchanged 224x32 status bar is centered directly below it at (48,144).
`viewport.h` defines the layout and the vertical projection scale; the generated
span assembly and background clear are specialized for this format. Rebuild with
`build.sh` after renderer changes. The legacy `--dda` layout is unchanged.
Portal builds use extended display blanking for framebuffer DMA. `present()`
programs the transfer and arms a request; the level-4 H-Int handler starts it on
scanline 176, immediately below the status bar. It disables display, transfers
8320 bytes, waits for DMA completion, then restores display before releasing the
main thread. An idle H-Int performs no VDP accesses, so normal two-word VDP
commands cannot be split by the handler. The V-Int handler remains a tick counter;
no display restoration depends on an interrupt during a stalled DMA.

BlastEm NTSC/PAL checks observe transfer start on line 176 and completion on line
217 (before VBlank at 224). These are emulator observations, not real-hardware
validation or an FPS guarantee. `PORTAL_BLANK_LINE` and the compile-time timing
limits are in `viewport.h`. Revalidate timing before changing viewport/DMA size.
The upper minimap/FPS area remains visible. Legacy `--dda` leaves H-Int disabled.
Diagnostics available in an emulator debugger: `portal_dma_begin_hv`,
`portal_dma_end_hv` (high byte is vertical count), `portal_dma_transfers`, and
`portal_dma_pending`. Run `python3 -I gcc/test_video_dma.py` with an X11 DISPLAY
to build a temporary ROM and verify 16 successive transfers in NTSC and PAL.
An optional `--screenshot /new/path.png` captures only the test emulator window.

Vector builds use convex-sector point lookup and wall-based collision, not the
rasterized minimap. Movement checks step height and overlapping vertical
clearance. Wall clearance is a conservative circular approximation: diagonal
walls can block slightly farther away than a true circle (up to about 12%).
The rasterized occupancy array is for the existing minimap only, so small
features can be absent from that display without affecting collision.

Sector lookup and collision currently scan geometry. Large maps will need a
spatial index/cached sector traversal for speed; this feature is not a
performance optimization. Exact shared-edge camera starts are handled, but
very close, grazing views within the renderer's 16-runtime-unit near plane can
still leave unresolved columns. This known rendering limitation also needs a
higher-precision near-portal clipping path; the compiler does not eliminate it.
Sprites, dynamic doors, slopes, and textured floors
or ceilings remain unsupported. Real-hardware operation is untested.

## Optional SVG tiny-edge cleanup

From `gcc/`, use `./build.sh --svg original.svg --min-edge 4 --simplify --fit`.
The standalone importer also accepts `--min-edge 4`. The default is zero (off).
The threshold is in transformed SVG user-coordinate units, not screen pixels
or engine units. Edges strictly shorter than the threshold are contracted to
one endpoint before decomposition. Each contraction is printed with source
coordinates and recorded in the generated JSON under `tiny_edge_cleanup`.
The SVG file is never modified.

This is a lossy, opt-in boundary edit: it can change corners and corridor widths.
Simple closed-loop validation runs after each proposed contraction; cleanup
refuses to erase a whole loop or introduce duplicate/crossing/touching walls.
A loop can still become much smaller, so use a small threshold and inspect the
reported edits. This does not remove tiny generated decomposition seams or
guarantee successful engine-grid quantization. Collapse errors now identify
source vertex coordinates, their common grid coordinate, and grid spacing.

## Mark grid problems in an SVG copy

From `gcc/`:

```sh
python3 -I mark_svg_problems.py original.svg original_marked.svg --simplify --fit
```

Match the build's `--simplify`, `--fit` (or `--scale`), and `--min-edge`
options. The output must be a new file; the input is never overwritten.
A separate green Inkscape layer numbers collapsed vertex pairs, zero-area
sectors, non-convex rounded polygons, and out-of-extent sectors. Console output
and SVG element titles include sector IDs and source coordinates. Reprocessing
a marked copy replaces this tool's old layer instead of duplicating marks.
The importer ignores green annotations. Diagnostics are not a complete compiler
validation: a green mark can identify a generated seam inside a wide room,
not necessarily a narrow drawn corridor. With `--min-edge`, diagnostics use the
cleaned geometry but the red outline remains the original for comparison.

## SVG water floors

Pure blue **fill** (`#0000ff`, `#00f`, or `blue`) marks water; red **stroke**
still marks solid walls. Use closed straight-sided polygons/paths or rectangles
with `stroke="none"`. Dry ground uses the configurable `FLOOR_RGB` color and
three depth-based coverage bands; water is flat dark navy. Near ground is solid;
mid/far ground mixes the floor color with black using a screen-fixed 4x4 ordered
dither (one physical scanline per logical row). Change `FLOOR_MID_DITHER` /
`FLOOR_FAR_DITHER` in `generate_wall_texture.py` (integer colored-pixel counts
from 0 to 16; defaults 8/4) and regenerate the palette to tune coverage.
Floor distance thresholds are in `portal_renderer.h` and account for the camera
height above each sector floor.
The rendered water surface sits 0.625 height units below its sector floor
(about one tenth of a standard six-unit wall), exposing textured banks at
land boundaries. This is visual only: movement and collision heights remain
unchanged. Water is not animated.

For now water boundaries must be disjoint simple closed loops strictly inside
the walkable red outline: do not touch/cross walls or other water boundaries.
Leave a gap large enough to survive the engine grid. Curves must be flattened.
Water edges create reciprocal open portals, not collision walls. The importer
uses even-odd filling for water loops. JSON sectors store
`"floor_surface": "ground"` (default) or `"floor_surface": "water"`.
Simplification will not merge across a material change. Extra material sectors
can cost rendering time; existing grid-precision limitations still apply.

Original example, from the project root:

```sh
./gcc/build.sh --svg gcc/svg_water_example.svg --simplify --scale 4
./blastem/blastem gcc/game.bin
```

The map-marking script includes blue region boundaries in its diagnostics.
Run `python3 -I gcc/test_water.py` for material-transition pixel regression.

## Tests

```sh
python3 -I gcc/test_compile_portal_json.py
python3 -I gcc/test_heights.py
python3 -I gcc/test_portals.py
python3 -I gcc/test_import_svg.py
```

Compiler tests cover winding, bad references, overlap, collapse, numeric limits,
spawn selection, conservative merges, paired/cyclic edge reduction, preserved
height/solid boundaries, budget reports, and a native production-renderer/collision
fixture. The runtime
fixture checks 80 rendered views including exact shared-edge starts and movement
through a portal in both directions. Native builds use undefined-behavior
sanitization and C replacements only for the 68000 hardware arithmetic wrappers.
