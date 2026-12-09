#!/usr/bin/env python3
"""Annotate engine-grid geometry problems in a copy of an original SVG map."""
import argparse
import math
from pathlib import Path
import runpy
import xml.etree.ElementTree as ET

# Load trusted sibling tools by absolute path, including under python3 -I.
BASE = Path(__file__).resolve().parent
IMPORT = runpy.run_path(str(BASE / 'import_svg.py'))
COMPILER = runpy.run_path(str(BASE / 'compile_portal_json.py'))
SVG = 'http://www.w3.org/2000/svg'
INK = 'http://www.inkscape.org/namespaces/inkscape'
LAYER_ID = 'grid-collapse-marks'
ET.register_namespace('', SVG)
ET.register_namespace('inkscape', INK)
ET.register_namespace('sodipodi', 'http://sodipodi.sourceforge.net/DTD/sodipodi-0.dtd')


def find_problems(data, scale):
    if not math.isfinite(scale) or scale <= 0:
        raise ValueError('--scale must be finite and positive')
    points = [p for s in data['sectors'] for p in s['polygon']]
    xmin = min(p[0] for p in points)
    ymin = min(p[1] for p in points)
    problems = []
    for sector in data['sectors']:
        p = sector['polygon']
        q = [(round((v[0]-xmin)*scale/16)+16,
              round((v[1]-ymin)*scale/16)+16) for v in p]
        collapsed = False
        for i in range(len(p)):
            for j in range(i):
                if q[i] == q[j]:
                    collapsed = True
                    problems.append((sector['id'], 'collapsed vertices', [p[j], p[i]]))
        area = sum(a[0]*b[1]-b[0]*a[1] for a,b in zip(q,q[1:]+q[:1]))
        if not collapsed:
            if area == 0:
                problems.append((sector['id'], 'zero area after rounding', p))
            else:
                oriented = q if area > 0 else list(reversed(q))
                if any(COMPILER['cross'](a,b,v) < 0
                       for a,b in zip(oriented,oriented[1:]+oriented[:1]) for v in oriented):
                    problems.append((sector['id'], 'non-convex after rounding', p))
        if any(not (16 <= x <= 512 and 16 <= y <= 384) for x,y in q):
            problems.append((sector['id'], 'outside engine extent', p))
    return problems


def annotate(source, output, simplify=False, fit=False, scale=1., min_edge=0., snap=.01):
    if source.resolve() == output.resolve():
        raise ValueError('Choose a separate output SVG; the source is never overwritten')
    if output.exists():
        raise ValueError(f'Output already exists: {output}')
    if not math.isfinite(snap) or snap <= 0:
        raise ValueError('--snap must be finite and positive')
    segments = IMPORT['svg_segments'](source, snap)
    segments, _ = IMPORT['eliminate_tiny_edges'](segments, min_edge, snap)
    data = IMPORT['decompose'](segments, snap, source.stem, 0, 128,
                               IMPORT['svg_segments'](source, snap, water=True))
    if simplify:
        data, _ = COMPILER['simplify_map'](data)
    if fit:
        scale = COMPILER['fit_scale'](data)
    problems = find_problems(data, scale)
    tree = ET.parse(source)
    root = tree.getroot()
    # Replace only this tool's annotations, including the earlier manual layer.
    for parent in list(root.iter()):
        for child in list(parent):
            if child.get('id') == LAYER_ID:
                parent.remove(child)
    layer = ET.SubElement(root, f'{{{SVG}}}g', {
        'id': LAYER_ID, f'{{{INK}}}groupmode': 'layer',
        f'{{{INK}}}label': 'Green: grid geometry problems',
        'fill': 'none', 'stroke': '#00cc44', 'pointer-events': 'none'})
    ET.SubElement(layer, f'{{{SVG}}}desc').text = (
        f'Quantization diagnostics: scale={scale:.9g}, simplify={simplify}, '
        f'min-edge={min_edge}. Generated seams may collapse inside wide rooms. '
        'Marks do not imply narrow corridors. This is not a complete map validator.')
    points = [p for s in data['sectors'] for p in s['polygon']]
    extent = max(max(p[k] for p in points)-min(p[k] for p in points) for k in (0,1))
    radius = max(extent / 100, snap * 2)
    for n,(sid,kind,points) in enumerate(problems,1):
        x = sum(p[0] for p in points)/len(points)
        y = sum(p[1] for p in points)/len(points)
        group = ET.SubElement(layer, f'{{{SVG}}}g', {'id': f'grid-problem-{n}'})
        label = f'{n}: sector {sid}, {kind}; SVG coordinates {points}'
        ET.SubElement(group, f'{{{SVG}}}title').text = label
        ET.SubElement(group, f'{{{SVG}}}polyline', {
            'points': ' '.join(f'{a},{b}' for a,b in points),
            'stroke-width': str(radius / 5)})
        ET.SubElement(group, f'{{{SVG}}}circle', {
            'cx': str(x), 'cy': str(y), 'r': str(radius), 'stroke-width': str(radius / 8)})
        ET.SubElement(group, f'{{{SVG}}}text', {
            'x': str(x+radius*1.3), 'y': str(y-radius*.5),
            'fill': '#00cc44', 'stroke': 'none', 'font-size': str(radius),
            'font-family': 'sans-serif'}).text = str(n)
        print(label)
    with output.open('xb') as stream:
        tree.write(stream, encoding='utf-8', xml_declaration=True)
    print(f'Marked {len(problems)} problems: {output}; scale={scale:.9g}, '
          f'grid spacing={16/scale:.6g} SVG units. Red walls unchanged.')
    return problems


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('input', type=Path)
    parser.add_argument('output', type=Path)
    parser.add_argument('--simplify', action='store_true')
    parser.add_argument('--fit', action='store_true')
    parser.add_argument('--scale', type=float, default=1.)
    parser.add_argument('--min-edge', type=float, default=0.)
    parser.add_argument('--snap', type=float, default=.01)
    args = parser.parse_args()
    try:
        annotate(args.input, args.output, args.simplify, args.fit,
                 args.scale, args.min_edge, args.snap)
    except (ValueError, OSError, KeyError, TypeError, ET.ParseError) as exc:
        parser.exit(1, f'Marking failed: {exc}\n')


if __name__ == '__main__':
    main()
