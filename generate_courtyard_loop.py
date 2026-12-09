#!/usr/bin/env python3
"""Generate the original Courtyard Loop map on the engine's exact geometry grid."""
import json
from pathlib import Path

# Bounds are in 256-runtime-unit cells; heights are engine-native units.
# Each rectangle is a convex room, not a rasterized collision tile.
ROOMS = [
    ('Arrival room',       (1,10,5,14),   0,6),
    ('Entry passage',      (5,11,8,13),   0,6),
    ('Northward bend',     (6,7,8,11),    0,6),
    ('Courtyard approach', (8,7,11,9),    0,6),
    ('Courtyard north',    (11,5,19,8),   0,10),
    ('Courtyard west',     (11,8,14,10),  0,10),
    ('Courtyard east',     (16,8,19,10),  0,10),
    ('Courtyard south',    (11,10,19,13), 0,10),
    ('South side room',    (6,13,10,16),  0,6),
    ('North side room',    (4,4,8,7),     0,6),
    ('Upper loop passage', (8,4,11,6),    0,6),
    ('Gallery step one',   (16,4,18,5),   1,8),
    ('Gallery step two',   (16,3,18,4),   2,9),
    ('Raised gallery',     (13,1,21,3),   3,10),
    ('Exit approach',      (21,1,23,3),   3,9),
    ('Exit chamber',       (23,1,26,5),   3,10),
    ('East side room',     (19,9,23,13),  0,7),
    ('South passage',      (12,13,14,15), 0,6),
    ('Lower store room',   (10,15,16,18), 0,7),
    ('East step one',      (23,10,25,12), 1,8),
    ('East step two',      (25,10,27,12), 2,9),
    ('Raised return',      (25,7,27,10),  3,10),
    ('Exit return bend',   (24,5,27,7),   3,10),
]


def make_map():
    polygons=[]
    for name,(x0,y0,x1,y1),floor,ceiling in ROOMS:
        polygons.append([(x0*256,y0*256),(x1*256,y0*256),
                         (x1*256,y1*256),(x0*256,y1*256)])
    vertices={p for poly in polygons for p in poly}
    sectors=[]
    for sid,(poly,room) in enumerate(zip(polygons,ROOMS)):
        # Split at every boundary endpoint so shared partial sides become exact
        # reversed edges. No floating-point snapping or triangulation is needed.
        points=[]
        for a,b in zip(poly,poly[1:]+poly[:1]):
            dx,dy=b[0]-a[0],b[1]-a[1]
            cuts=[p for p in vertices
                  if dx*(p[1]-a[1])-dy*(p[0]-a[0])==0
                  and 0<=(p[0]-a[0])*dx+(p[1]-a[1])*dy<dx*dx+dy*dy]
            points.extend(sorted(cuts,key=lambda p:(p[0]-a[0])*dx+(p[1]-a[1])*dy))
        sectors.append(dict(id=sid,name=room[0],floor_height=room[2],ceiling_height=room[3],
                            polygon=[list(p) for p in points],edges=[]))
    owners={}
    for s in sectors:
        poly=s['polygon']
        for a,b in zip(poly,poly[1:]+poly[:1]):
            key=(tuple(a),tuple(b))
            if key in owners: raise ValueError('Duplicate directed boundary')
            owners[key]=s['id']
    for s in sectors:
        poly=s['polygon']
        for a,b in zip(poly,poly[1:]+poly[:1]):
            target=owners.get((tuple(b),tuple(a)))
            s['edges'].append(dict(v1=a,v2=b,type='wall' if target is None else 'portal',
                                   target_sector_id=target))
    return dict(map_name='Courtyard Loop',format='convex_portal_sectors_v1',
                coordinate_system='svg_y_down',total_convex_sectors=len(sectors),
                description='Original layout; one source unit = one runtime horizontal unit. Heights are engine-native.',
                sectors=sectors)


if __name__=='__main__':
    import argparse
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('output',type=Path)
    args=parser.parse_args()
    with args.output.open('x') as stream:
        json.dump(make_map(),stream,indent=2)
        stream.write('\n')
    print(f'Generated {len(ROOMS)} original convex rooms -> {args.output}')
