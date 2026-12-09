#!/usr/bin/env python3
"""Convert the existing cell map to convex rooms and reciprocal edge portals."""
from pathlib import Path
import re
import json

base = Path(__file__).resolve().parent
text = (base / 'doom_map.h').read_text().split('doom_map[40][64] = {', 1)[1].split('};', 1)[0]
text = re.sub(r'/\*.*?\*/', '', text, flags=re.S)
values = list(map(int, re.findall(r'\d+', text)))
assert len(values) == 64 * 40
cells = [values[y*64:(y+1)*64] for y in range(40)]
owner = [[-1]*64 for _ in range(40)]
polys, floors, ceilings = [], [], []
# Height unit = one existing stair increment; a normal room is six units tall.
height_file = base / 'sector_heights.json'
config = json.loads(height_file.read_text()) if height_file.exists() else {}
height_cells = [[(f, f+6) for f in
                 ({0:0,4:1,5:2,6:3}.get(cells[y][x],0) for x in range(64))]
                for y in range(40)]
for region in config.get('regions', []):
    x0,y0,x1,y1 = region['bounds']
    assert 0 <= x0 <= x1 < 64 and 0 <= y0 <= y1 < 40
    for y in range(y0,y1+1):
        for x in range(x0,x1+1):
            old_floor,old_ceiling = height_cells[y][x]
            f,c = region.get('floor',old_floor),region.get('ceiling',old_ceiling)
            assert type(f) is int and type(c) is int and -32 <= f <= c <= 32
            height_cells[y][x] = (f,c)
# Greedy rectangles merge only equal-height ordinary floor cells.
for y in range(40):
    for x in range(64):
        tile = cells[y][x]
        if owner[y][x] >= 0 or tile not in (0, 4, 5, 6):
            continue
        w = 1
        while x+w < 64 and cells[y][x+w] == tile and height_cells[y][x+w] == height_cells[y][x] and owner[y][x+w] < 0:
            w += 1
        h = 1
        while y+h < 40 and all(cells[y+h][xx] == tile and height_cells[y+h][xx] == height_cells[y][x] and owner[y+h][xx] < 0 for xx in range(x,x+w)):
            h += 1
        sid = len(polys)
        # Unit edges allow exact portal matching at rectangle T-junctions.
        points = ([(xx,y) for xx in range(x,x+w)] +
                  [(x+w,yy) for yy in range(y,y+h)] +
                  [(xx,y+h) for xx in range(x+w,x,-1)] +
                  [(x,yy) for yy in range(y+h,y,-1)])
        polys.append(points)
        floors.append(height_cells[y][x][0]); ceilings.append(height_cells[y][x][1])
        for yy in range(y,y+h):
            for xx in range(x,x+w):
                owner[yy][xx] = sid
# A diagonal is a two-sided wall, not a solid half-cell: retain BOTH triangles.
triangles = {}
for y in range(40):
    for x in range(64):
        tile = cells[y][x]
        if tile == 2:
            parts = [[(x,y),(x+1,y),(x,y+1)], [(x+1,y),(x+1,y+1),(x,y+1)]]
        elif tile == 3:
            parts = [[(x,y),(x+1,y),(x+1,y+1)], [(x,y),(x+1,y+1),(x,y+1)]]
        else:
            continue
        ids = []
        for points in parts:
            ids.append(len(polys)); polys.append(points); floors.append(height_cells[y][x][0]); ceilings.append(height_cells[y][x][1])
        owner[y][x] = ids[0]
        triangles[(x,y)] = ids
edges = {}
for sid, points in enumerate(polys):
    for a,b in zip(points, points[1:]+points[:1]):
        assert (a,b) not in edges
        edges[a,b] = sid
walls, sectors = [], []
for sid, points in enumerate(polys):
    start = len(walls)
    pending = []
    for a,b in zip(points,points[1:]+points[:1]):
        # Never join the two sides of an internal diagonal wall.
        neighbor = edges.get((b,a), -1) if a[0] == b[0] or a[1] == b[1] else -1
        if pending and pending[-1][1] == a and pending[-1][2] == neighbor:
            pa,pb,pn = pending[-1]
            if (pb[0]-pa[0])*(b[1]-a[1]) == (pb[1]-pa[1])*(b[0]-a[0]):
                pending[-1] = (pa,b,neighbor); continue
        pending.append((a,b,neighbor))
    walls.extend(pending)
    sectors.append((start,len(pending),floors[sid]))
# All portals must have a reciprocal edge covering the same boundary.
for (a,b), sid in edges.items():
    if (b,a) in edges and (a[0] == b[0] or a[1] == b[1]):
        assert edges[b,a] != sid
out = ['/* Generated from doom_map.h by generate_portals.py. */\n',
       'typedef struct { short x0,y0,x1,y1,next; } PortalWall;\n',
       'typedef struct { u16 first,count; short floor,ceiling; } PortalSector;\n']
out.append('static const PortalWall portal_walls[] = {\n')
for a,b,n in walls:
    out.append('{%d,%d,%d,%d,%d},\n' % (a[0]*16,a[1]*16,b[0]*16,b[1]*16,n))
out.append('};\nstatic const PortalSector portal_sectors[] = {\n')
out.extend('{%d,%d,%d,%d},\n' % (*s,ceilings[i]) for i,s in enumerate(sectors))
out.append('};\nstatic const short portal_cells[2560] = {\n')
for row in owner:
    out.append(','.join(map(str,row))+',\n')
out.append('};\n')
# Second triangle IDs are consecutive; the runtime chooses by local position.
(base / 'portals_generated.h').write_text(''.join(out))
print(f'Portal map: {len(sectors)} convex sectors, {len(walls)} boundary spans')
