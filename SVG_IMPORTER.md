# SVG wall importer

[import_svg.py](import_svg.py) is a standalone, standard-library-only Python 3 CLI.
It exports `convex_portal_sectors_v1` JSON; it does **not** replace the current
level, compile runtime C tables, or change the ROM build.

## Run

From the workspace root:

```sh
python3 -I gcc/import_svg.py gcc/svg_import_example.svg /tmp/original-sectors.json
python3 -I gcc/test_import_svg.py
```

The output filename must not already exist. To export another version, choose a
new filename. Input geometry is validated before an output file is created.

## Drawing rules

- Red strokes (`#ff0000`, `#f00`, `red`, or equivalent supported `rgb()` notation)
  are walls. All other stroke colors, including brown `#660000`, are ignored.
- Use **closed, simple, non-intersecting wall loops**. Separate line elements
  may form a loop. Each snapped vertex must have exactly two incident walls.
- The even-odd fill convention determines walkable space: inside an outer loop
  is floor, inside its nested loop is a solid obstacle, inside a third nested
  loop is floor again. Separate outer loops create disconnected floor regions.
- Concave outer boundaries and obstacle holes are supported. Branching interior
  wall chains, touching loops, T-junctions, overlapping walls and intersections
  are rejected. An interior wall must currently be represented by a closed
  obstacle outline; this importer does not polygonize arbitrary wall networks.
- Brown guides do not participate in closure. An incomplete red outline is an
  error, even if a brown segment visually closes it.
- SVG `fill`, stroke width, visibility and display attributes do not determine
  floor geometry. Red geometry is imported even if hidden by those attributes.

Supported elements: `line`, `polyline`, `polygon`, square-corner `rect`, and
straight `path` commands `M/L/H/V/Z` (absolute or relative). Stroke inheritance
through groups and inline `style="stroke:..."` are supported. Curves must first
be flattened to line segments by the authoring tool. Stylesheets and `use`
instances must be inlined/expanded; nested SVG viewports are rejected.

Transforms: `matrix`, `translate`, `scale`, and `rotate`, including nested groups.
Coordinates remain in root SVG user units, with **Y increasing downward**;
`viewBox` is not rescaled into physical display pixels. Lengths must be unitless.
No external images or resources are fetched.

## Options

```sh
python3 -I gcc/import_svg.py original.svg new-sectors.json \
  --snap 0.01 --floor 0 --ceiling 128
```

`--snap` is an endpoint quantization grid, not a distance-based weld tolerance.
Coordinates round to the nearest grid multiple (ties follow Python rounding).
Endpoints close in distance but on opposite grid-cell boundaries may remain
separate. Inspect the drawing rather than increasing snap until errors vanish:
quantization can alter geometry. Collapsed walls are rejected and intersections
are checked after snapping. Floor and ceiling are uniform metadata, not inferred
from SVG colors or layers.

## Output and decomposition

A vertical-slab decomposition creates convex triangles and trapezoids, preserving
holes. Shared edges are subdivided at incident vertices so portals match exactly
in reverse, including where differently sized cells meet. Collinear polygon
vertices are retained for these portal subdivisions. Source wall segments always
remain walls. Internal seams become reciprocal portals.

Geometry predicates and seam matching use integer/rational arithmetic after
snapping; JSON coordinates are floating-point numbers in source units. Sector
IDs are contiguous indices. No texture assets, lighting, player spawn, or door
behavior are inferred. The algorithm favors correctness and no dependencies over
minimal sector count; large drawings can be slow because several validation and
edge-splitting passes are quadratic or worse.

Before runtime integration, a separate compiler must normalize coordinates into
the 68000 fixed-point range, revalidate quantized geometry, select a valid spawn,
and emit runtime tables. Arbitrary vector geometry also requires sector/wall
collision instead of the current grid collision. The renderer does not yet
support the full variable-floor/ceiling semantics of general portal-map formats.
