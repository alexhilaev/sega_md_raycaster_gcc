#!/usr/bin/env python3
"""Import closed red SVG wall loops into convex portal JSON (standard library only)."""
import argparse
import json
import math
from pathlib import Path
import re
import xml.etree.ElementTree as ET


class ImportError(ValueError):
    pass


NUMBER = r'[-+]?(?:\d*\.\d+|\d+\.?\d*)(?:[eE][-+]?\d+)?'
IDENTITY = (1, 0, 0, 1, 0, 0)


def numbers(text):
    rest = re.sub(NUMBER, '', text)
    if rest.strip(' ,\t\r\n'):
        raise ImportError(f'Invalid numeric list: {text!r}')
    values = [float(v) for v in re.findall(NUMBER, text)]
    if not all(math.isfinite(v) for v in values):
        raise ImportError('Non-finite coordinate')
    return values


def compose(a, b):
    x, y, z, w, u, v = a
    A, B, C, D, E, F = b
    return (x*A+z*B, y*A+w*B, x*C+z*D, y*C+w*D,
            x*E+z*F+u, y*E+w*F+v)


def transform(text):
    result = IDENTITY
    pattern = r'([A-Za-z]+)\s*\(([^()]*)\)'
    if re.sub(pattern, '', text).strip(' ,\t\r\n'):
        raise ImportError('Invalid SVG transform')
    for name, args in re.findall(pattern, text):
        n = numbers(args)
        if name == 'matrix' and len(n) == 6:
            m = tuple(n)
        elif name == 'translate' and len(n) in (1, 2):
            m = (1, 0, 0, 1, n[0], n[1] if len(n) == 2 else 0)
        elif name == 'scale' and len(n) in (1, 2):
            m = (n[0], 0, 0, n[-1], 0, 0)
        elif name == 'rotate' and len(n) in (1, 3):
            c, s = math.cos(math.radians(n[0])), math.sin(math.radians(n[0]))
            m = (c, s, -s, c, 0, 0)
            if len(n) == 3:
                m = compose(compose((1, 0, 0, 1, n[1], n[2]), m),
                            (1, 0, 0, 1, -n[1], -n[2]))
        else:
            raise ImportError(f'Unsupported transform: {name}')
        result = compose(result, m)
    return result


def is_red(color):
    color = color.lower().replace(' ', '')
    return color in ('red', '#f00', '#ff0000', 'rgb(255,0,0)', 'rgb(100%,0%,0%)')


def path_segments(data):
    tokens = re.findall(r'[A-Za-z]|' + NUMBER, data)
    if re.sub(r'[A-Za-z]|' + NUMBER, '', data).strip(' ,\t\r\n'):
        raise ImportError('Invalid SVG path')
    segments, current, start = [], (0., 0.), None
    i, command = 0, None
    while i < len(tokens):
        if tokens[i].isalpha():
            command = tokens[i]
            i += 1
            if command not in 'MmLlHhVvZz':
                raise ImportError('Red paths support only M/L/H/V/Z; flatten curves first')
            if command in 'Zz':
                if start is None:
                    raise ImportError('Path close without move')
                if current != start:
                    segments.append((current, start))
                current = start
                command = None
                continue
            if i == len(tokens):
                raise ImportError('Incomplete SVG path command')
        if command is None:
            raise ImportError('Missing SVG path command')
        size = 1 if command in 'HhVv' else 2
        if i+size > len(tokens) or any(t.isalpha() for t in tokens[i:i+size]):
            raise ImportError('Incomplete SVG path command')
        n = [float(t) for t in tokens[i:i+size]]
        i += size
        x, y = current
        if command in 'Hh':
            target = (n[0] + (x if command.islower() else 0), y)
        elif command in 'Vv':
            target = (x, n[0] + (y if command.islower() else 0))
        else:
            target = (n[0] + (x if command.islower() else 0),
                      n[1] + (y if command.islower() else 0))
        if command in 'Mm':
            start = target
            command = 'l' if command == 'm' else 'L'
        else:
            if start is None:
                raise ImportError('Path must begin with move')
            segments.append((current, target))
        current = target
    if command in ('M', 'm'):
        raise ImportError('Incomplete SVG move')
    return segments


def svg_segments(path, snap, water=False):
    root = ET.parse(path).getroot()
    segments = []

    def visit(node, matrix=IDENTITY, stroke='none', fill='black'):
        tag = node.tag.split('}')[-1]
        if tag in ('defs', 'metadata', 'title', 'desc'):
            return
        if tag in ('style', 'use'):
            raise ImportError('CSS stylesheets and <use> are unsupported; inline/expand them first')
        style = dict(part.split(':', 1) for part in node.get('style', '').split(';') if ':' in part)
        style = {k.strip(): v.strip() for k, v in style.items()}
        stroke = style.get('stroke', node.get('stroke', stroke))
        fill = style.get('fill', node.get('fill', fill))
        matrix = compose(matrix, transform(node.get('transform', '')))
        if tag == 'svg' and node is not root:
            raise ImportError('Nested SVG viewports are unsupported')
        raw = []
        selected = (fill.lower().replace(' ', '') in ('blue', '#00f', '#0000ff', 'rgb(0,0,255)', 'rgb(0%,0%,100%)')) if water else is_red(stroke)
        if selected:
            if water and tag in ('line', 'polyline'):
                raise ImportError('Blue water must be a closed polygon, rectangle, or path')
            def scalar(key):
                n = numbers(node.get(key, '0'))
                if len(n) != 1:
                    raise ImportError(f'Invalid {key}')
                return n[0]
            if tag == 'line':
                raw = [((scalar('x1'), scalar('y1')), (scalar('x2'), scalar('y2')))]
            elif tag in ('polyline', 'polygon'):
                n = numbers(node.get('points', ''))
                if len(n) < 4 or len(n) % 2:
                    raise ImportError('Invalid SVG points')
                points = list(zip(n[::2], n[1::2]))
                if tag == 'polygon':
                    points.append(points[0])
                raw = list(zip(points, points[1:]))
            elif tag == 'rect':
                if scalar('rx') or scalar('ry'):
                    raise ImportError('Rounded red rectangles are unsupported')
                x, y, w, h = (scalar(k) for k in ('x', 'y', 'width', 'height'))
                if w <= 0 or h <= 0:
                    raise ImportError('Rectangle dimensions must be positive')
                p = [(x,y), (x+w,y), (x+w,y+h), (x,y+h), (x,y)]
                raw = list(zip(p, p[1:]))
            elif tag == 'path':
                data = node.get('d', '')
                raw = path_segments(data)
                if water:
                    try:
                        validate(raw)
                    except ImportError as exc:
                        raise ImportError(
                            f"Blue water path {node.get('id', '(unnamed)')}: "
                            f"boundary must form closed simple loops; close it with Z "
                            f"or return exactly to its starting point. {exc}") from exc
            elif tag not in ('svg', 'g'):
                raise ImportError(f'Unsupported red element: {tag}')
        a, b, c, d, e, f = matrix
        def point(p):
            x, y = p
            q = ((a*x+c*y+e)/snap, (b*x+d*y+f)/snap)
            if not all(math.isfinite(v) for v in q):
                raise ImportError('Non-finite transformed coordinate')
            return tuple(round(v) for v in q)
        for p, q in raw:
            p, q = point(p), point(q)
            if p == q:
                raise ImportError('Wall collapsed after snapping; reduce --snap')
            segments.append((p, q))
        for child in node:
            visit(child, matrix, stroke, fill)
    visit(root)
    return segments


def cross(a, b, c):
    return (b[0]-a[0])*(c[1]-a[1])-(b[1]-a[1])*(c[0]-a[0])


def on_segment(a, b, p):
    return cross(a,b,p) == 0 and all(min(a[k],b[k]) <= p[k] <= max(a[k],b[k]) for k in (0,1))


def validate(segments):
    if not segments:
        raise ImportError('No red walls found')
    degree, unique = {}, set()
    for a,b in segments:
        key = tuple(sorted((a,b)))
        if key in unique:
            raise ImportError(f'Duplicate wall: {a} -> {b}')
        unique.add(key)
        for p in (a,b):
            degree[p] = degree.get(p, 0)+1
    for p,n in degree.items():
        if n != 2:
            raise ImportError(f'Boundary at {p} has degree {n}, expected 2; close loops and remove branches')
    for i,(a,b) in enumerate(segments):
        for c,d in segments[i+1:]:
            common = set((a,b)) & set((c,d))
            touches = any(on_segment(a,b,p) for p in (c,d)) or any(on_segment(c,d,p) for p in (a,b))
            crossing = cross(a,b,c)*cross(a,b,d) < 0 and cross(c,d,a)*cross(c,d,b) < 0
            if crossing or (touches and not common):
                raise ImportError('Intersecting walls or T-junction; provide disjoint simple closed loops')
            if common:
                if any(on_segment(a,b,p) for p in (c,d) if p not in common) or any(on_segment(c,d,p) for p in (a,b) if p not in common):
                    raise ImportError('Overlapping collinear walls')


def eliminate_tiny_edges(segments, minimum, snap):
    """Contract short boundary edges only when simple closed loops survive.

    Coordinates here are integer multiples of snap. Never delete a whole loop.
    Both endpoints are tried deterministically; crossings/contacts are rejected.
    """
    if not math.isfinite(minimum) or minimum < 0:
        raise ImportError('--min-edge must be finite and nonnegative')
    validate(segments)
    removed = []
    while minimum:
        short = sorted((math.hypot(b[0]-a[0], b[1]-a[1])*snap, a, b)
                       for a,b in segments
                       if math.hypot(b[0]-a[0], b[1]-a[1])*snap < minimum)
        if not short:
            break
        changed = False
        for length,a,b in short:
            for keep,drop in ((a,b),(b,a)):
                candidate = [(keep if u == drop else u, keep if v == drop else v)
                             for u,v in segments if set((u,v)) != set((a,b))]
                try:
                    validate(candidate)
                except ImportError:
                    continue
                segments = candidate
                removed.append(dict(from_point=[v*snap for v in drop],
                                    to_point=[v*snap for v in keep],length=length))
                changed = True
                break
            if changed:
                break
        if not changed:
            a,b = short[0][1:]
            raise ImportError(f'Cannot safely remove tiny edge '
                              f'{tuple(v*snap for v in a)} -> {tuple(v*snap for v in b)}; '
                              'would collapse a loop or create intersecting walls. Reduce --min-edge')
    return segments, removed


def decompose(segments, snap, name, floor, ceiling, water_segments=()):
    # Vertical slabs: the even-odd rule identifies floor intervals, including holes.
    # Every cell is a convex trapezoid or triangle. No third-party triangulator.
    from fractions import Fraction as F
    # Water is a material boundary, never a solid wall. For this first version
    # require disjoint closed water loops strictly inside the red boundaries.
    water_segments = list(water_segments)
    all_segments = list(segments) + water_segments
    if water_segments:
        validate(all_segments)
    def contains(edges, x, y):
        return sum(1 for a,b in edges if (a[0] <= x < b[0] or b[0] <= x < a[0])
                   and F(a[1])+F(b[1]-a[1],b[0]-a[0])*(x-a[0]) > y) % 2 == 1
    for a,b in water_segments:
        if not contains(segments, F(a[0]+b[0],2), F(a[1]+b[1],2)):
            raise ImportError('Blue water boundaries must lie strictly inside walkable red loops')
    xs = sorted({p[0] for edge in all_segments for p in edge})
    polys = []
    water_flags = []
    for left,right in zip(xs,xs[1:]):
        mid = F(left+right,2)
        active = [(a,b) for a,b in all_segments if min(a[0],b[0]) < mid < max(a[0],b[0])]
        def y(edge,x):
            a,b = edge
            return F(a[1])+F(b[1]-a[1],b[0]-a[0])*(x-a[0])
        active.sort(key=lambda edge:y(edge,mid))
        if len(active)%2:
            raise ImportError('Odd wall crossing count')
        for low,high in zip(active,active[1:]):
            sample_y = (y(low,mid)+y(high,mid))/2
            if not contains(segments,mid,sample_y):
                continue
            wet = contains(water_segments,mid,sample_y)
            p = [(F(left),y(low,left)), (F(right),y(low,right)),
                 (F(right),y(high,right)), (F(left),y(high,left))]
            p = [v for i,v in enumerate(p) if v != p[i-1]]
            if len(p) >= 3:
                polys.append(p)
                water_flags.append(wet)
    # Split all slab seams at every incident vertex for exact reciprocal portals.
    # Split at source endpoints too: a cell side can span several collinear
    # source walls whose intermediate vertices are absent from slab corners.
    vertices = {p for poly in polys for p in poly}
    vertices.update(p for edge in all_segments for p in edge)
    split = []
    for poly in polys:
        points = []
        for a,b in zip(poly,poly[1:]+poly[:1]):
            cuts = [p for p in vertices if on_segment(a,b,p)]
            cuts.sort(key=lambda p:(p[0]-a[0])*(b[0]-a[0])+(p[1]-a[1])*(b[1]-a[1]))
            points.extend(cuts[:-1])
        split.append(points)
    owners = {}
    for sid,poly in enumerate(split):
        for a,b in zip(poly,poly[1:]+poly[:1]):
            if (a,b) in owners:
                raise ImportError('Overlapping output cells')
            owners[a,b] = sid
    def coord(p):
        return [float(p[0])*snap, float(p[1])*snap]
    sectors = []
    for sid,poly in enumerate(split):
        edges = []
        for a,b in zip(poly,poly[1:]+poly[:1]):
            wall = any(on_segment(c,d,a) and on_segment(c,d,b) for c,d in segments)
            target = None if wall else owners.get((b,a))
            if not wall and target is None:
                raise ImportError('Unmatched decomposition seam')
            edges.append(dict(v1=coord(a),v2=coord(b),type='wall' if wall else 'portal',target_sector_id=target))
        sectors.append(dict(id=sid,floor_height=floor,ceiling_height=ceiling,
                            floor_surface="water" if water_flags[sid] else "ground",
                            polygon=[coord(p) for p in poly],edges=edges))
    return dict(map_name=name,format='convex_portal_sectors_v1',
                coordinate_system='svg_y_down',fill_rule='evenodd',snap=snap,
                total_convex_sectors=len(sectors),sectors=sectors)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('input', type=Path)
    parser.add_argument('output', type=Path)
    parser.add_argument('--snap', type=float, default=0.01, help='Endpoint quantization grid in SVG user units')
    parser.add_argument('--min-edge', type=float, default=0, help='Contract boundary edges shorter than this many SVG user units (changes geometry)')
    parser.add_argument('--floor', type=float, default=0)
    parser.add_argument('--ceiling', type=float, default=128)
    args = parser.parse_args()
    try:
        if not math.isfinite(args.snap) or args.snap <= 0:
            raise ImportError('--snap must be finite and positive')
        if not all(math.isfinite(v) for v in (args.floor,args.ceiling)) or args.ceiling <= args.floor:
            raise ImportError('Ceiling must be finite and above floor')
        if args.output.exists():
            raise ImportError('Output exists; choose a new output filename')
        segments = svg_segments(args.input,args.snap)
        segments, removed = eliminate_tiny_edges(segments,args.min_edge,args.snap)
        for change in removed:
            print(f"Removed tiny edge: {change['from_point']} -> {change['to_point']} "
                  f"(length {change['length']:.6g} SVG units)")
        result = decompose(segments,args.snap,args.input.stem,args.floor,args.ceiling,
                           svg_segments(args.input,args.snap,water=True))
        result['tiny_edge_cleanup'] = dict(min_edge=args.min_edge, contractions=removed)
        with args.output.open('x') as stream:
            json.dump(result,stream,indent=2,allow_nan=False)
            stream.write('\n')
        print(f"Imported {len(segments)} walls into {len(result['sectors'])} convex sectors: {args.output}")
    except (ValueError, OSError, ET.ParseError) as exc:
        parser.exit(1,f'Import failed: {exc}\n')


if __name__ == '__main__':
    main()
