#!/usr/bin/env python3
"""Compile convex_portal_sectors_v1 JSON into validated Mega Drive C tables."""
import argparse
import copy
from fractions import Fraction
import json
import math
from pathlib import Path


class MapError(ValueError):
    pass


def cross(a,b,c):
    return (b[0]-a[0])*(c[1]-a[1])-(b[1]-a[1])*(c[0]-a[0])


def number(v):
    if type(v) not in (float,int) or not math.isfinite(v):
        raise MapError('Expected finite numeric coordinates/heights')
    return v


def point(v):
    if not isinstance(v,list) or len(v)!=2:
        raise MapError('Expected [x,y] coordinate')
    return tuple(number(x) for x in v)


def inside(poly,p,strict=False):
    return all(cross(a,b,p)>0 if strict else cross(a,b,p)>=0
               for a,b in zip(poly,poly[1:]+poly[:1]))


def distance2(a,b,p):
    dx,dy=b[0]-a[0],b[1]-a[1]
    t=max(0,min(1,((p[0]-a[0])*dx+(p[1]-a[1])*dy)/(dx*dx+dy*dy)))
    return (p[0]-a[0]-t*dx)**2+(p[1]-a[1]-t*dy)**2


def memory_estimate(sectors,walls):
    """Conservative engine accounting, not a replacement for the ELF linker."""
    return dict(sectors=sectors,wall_spans=walls,
                geometry_rom_bytes=walls*10+sectors*8+2560,
                visibility_ram_bytes=sectors*14,
                estimated_ram_with_stack=25000+112*4*6+sectors*14+8192,
                reserved_stack_bytes=8192)


def fit_scale(data):
    points=[point(p) for s in data['sectors'] for p in s['polygon']]
    width=max(p[0] for p in points)-min(p[0] for p in points)
    height=max(p[1] for p in points)-min(p[1] for p in points)
    if width<=0 or height<=0:
        raise MapError('Cannot fit a zero-size map')
    return min(496*16/width,368*16/height)


def floor_surface(sector):
    value = sector.get('floor_surface', 'ground')
    if value not in ('ground', 'water'):
        raise MapError('floor_surface must be ground or water')
    return value


def simplify_map(data):
    """Exact convex unions across explicit portals; never erase solid walls.

    Source topology is validated before merging. Fractions prevent float
    roundoff from turning a concavity or a wall subdivision into a straight edge.
    Only runtime geometry/heights are emitted; unsupported cosmetic metadata is
    deliberately not used to prevent otherwise safe merges.
    """
    if not isinstance(data,dict) or data.get('format')!='convex_portal_sectors_v1':
        raise MapError('Unsupported map format')
    raw=data.get('sectors')
    if not isinstance(raw,list) or not 1<=len(raw)<=4096:
        raise MapError('Simplifier expects 1..4096 input sectors')
    if data.get('total_convex_sectors',len(raw))!=len(raw):
        raise MapError('Sector count disagrees with sectors array')
    rooms={}; heights={}; surfaces={}
    def exact(v):
        return tuple(Fraction(str(n)) for n in point(v))
    for sector in raw:
        if not isinstance(sector,dict) or not isinstance(sector.get('polygon'),list):
            raise MapError('Each sector needs a polygon')
        sid=sector.get('id')
        if type(sid) is not int or sid in rooms:
            raise MapError('Sector IDs must be unique integers')
        poly=[exact(p) for p in sector['polygon']]
        if len(poly)<3 or len(set(poly))!=len(poly):
            raise MapError(f'Sector {sid}: invalid source polygon')
        edges=sector.get('edges')
        if not isinstance(edges,list) or len(edges)!=len(poly):
            raise MapError('Polygon and edge counts disagree')
        boundary=[]
        for i,e in enumerate(edges):
            if not isinstance(e,dict): raise MapError('Expected edge object')
            a,b=poly[i],poly[(i+1)%len(poly)]
            if exact(e['v1'])!=a or exact(e['v2'])!=b:
                raise MapError('Edges must follow polygon vertex order exactly')
            kind,target=e.get('type'),e.get('target_sector_id')
            if kind=='wall' and target is None: pass
            elif kind=='portal' and type(target) is int and target!=sid: pass
            else: raise MapError('Invalid wall/portal target')
            boundary.append((a,b,target))
        area=sum(a[0]*b[1]-b[0]*a[1] for a,b,t in boundary)
        if area<0: boundary=[(b,a,t) for a,b,t in reversed(boundary)]
        if not area or any(cross(a,b,p)<0 for a,b,t in boundary for p in poly):
            raise MapError('Simplifier requires nonzero, convex source polygons')
        for i,(a,b,t) in enumerate(boundary):
            c=boundary[(i+1)%len(boundary)][1]
            if cross(a,b,c)==0 and sum((b[j]-a[j])*(c[j]-b[j]) for j in (0,1))<=0:
                raise MapError('Source boundary backtracks over itself')
        f=number(sector.get('floor_height',0)); c=number(sector.get('ceiling_height',128))
        if c<f: raise MapError('Ceiling below floor')
        rooms[sid]=boundary; heights[sid]=(f,c); surfaces[sid]=floor_surface(sector)
    # Reject overlapping interiors and malformed portal links before removing any
    # seam. Validation must not accidentally repair an invalid input graph.
    for sid,edges in rooms.items():
        for a,b,target in edges:
            if target is not None and (target not in rooms or (b,a,sid) not in rooms[target]):
                raise MapError('Non-reciprocal source portal; repair exporter first')
    ids=list(rooms)
    for i,sid in enumerate(ids):
        p=[a for a,b,t in rooms[sid]]
        for other in ids[i+1:]:
            q=[a for a,b,t in rooms[other]]
            separated=False
            for poly in (p,q):
                for a,b in zip(poly,poly[1:]+poly[:1]):
                    pp=[cross(a,b,v) for v in p]; qq=[cross(a,b,v) for v in q]
                    if max(pp)<=min(qq) or max(qq)<=min(pp):
                        separated=True; break
                if separated: break
            if not separated: raise MapError('Overlapping source sector interiors')
    before_sectors=len(rooms); before_walls=sum(map(len,rooms.values()))
    merges=0
    while True:
        merged=False
        for sid in sorted(rooms):
            candidates=sorted({t for a,b,t in rooms[sid] if t is not None and t>sid})
            for other in candidates:
                if heights[sid]!=heights[other] or surfaces[sid]!=surfaces[other]: continue
                boundary=[e for e in rooms[sid] if e[2]!=other]+[e for e in rooms[other] if e[2]!=sid]
                # A simple boundary has one outgoing and incoming edge per vertex.
                outgoing={a:(a,b,t) for a,b,t in boundary}
                if len(outgoing)!=len(boundary) or len({b for a,b,t in boundary})!=len(boundary):
                    continue
                ordered=[]; current=boundary[0][0]
                for _ in boundary:
                    edge=outgoing.get(current)
                    if edge is None or edge in ordered: break
                    ordered.append(edge); current=edge[1]
                if len(ordered)!=len(boundary) or current!=ordered[0][0]: continue
                poly=[a for a,b,t in ordered]
                if any(cross(a,b,p)<0 for a,b,t in ordered for p in poly): continue
                rooms[sid]=ordered
                del rooms[other]
                for key in rooms:
                    rooms[key]=[(a,b,sid if t==other else t) for a,b,t in rooms[key]]
                merges+=1; merged=True; break
            if merged: break
        if not merged: break
    # Remove subdivisions only when edge type and target stay identical. Portal
    # changes are paired on both sides; corners/T-junctions are never removed.
    removed=0
    changed=True
    while changed:
        changed=False
        for sid in sorted(rooms):
            edges=rooms[sid]
            if len(edges)<=3: continue
            for i in range(len(edges)):
                rotated=edges[i:]+edges[:i]
                a,b,t=rotated[0]; b2,c,t2=rotated[1]
                if b!=b2 or t!=t2 or cross(a,b,c)!=0: continue
                if t is not None:
                    reverse=rooms[t]
                    match=next((j for j in range(len(reverse))
                                if reverse[j]==(c,b,sid) and reverse[(j+1)%len(reverse)]==(b,a,sid)),None)
                    if match is None or len(reverse)<=3: continue
                    reverse=reverse[match:]+reverse[:match]
                    rooms[t]=[(c,a,sid)]+reverse[2:]
                    removed+=1
                rooms[sid]=[(a,c,t)]+rotated[2:]
                removed+=1; changed=True; break
            if changed: break
    remap={sid:i for i,sid in enumerate(sorted(rooms))}
    output=copy.deepcopy({k:v for k,v in data.items() if k!='sectors'})
    sectors=[]
    def coord(p): return [int(x) if x.denominator==1 else float(x) for x in p]
    for sid in sorted(rooms):
        edges=rooms[sid]
        sectors.append(dict(id=remap[sid],floor_height=heights[sid][0],ceiling_height=heights[sid][1],
                            floor_surface=surfaces[sid],
                            polygon=[coord(a) for a,b,t in edges],
                            edges=[dict(v1=coord(a),v2=coord(b),type='wall' if t is None else 'portal',
                                        target_sector_id=None if t is None else remap[t]) for a,b,t in edges]))
    output.update(sectors=sectors,total_convex_sectors=len(sectors))
    report=dict(input_sectors=before_sectors,input_spans=before_walls,
                convex_merges=merges,redundant_spans_removed=removed,
                **memory_estimate(len(sectors),sum(len(s['edges']) for s in sectors)))
    return output,report


def compile_map(data,scale=1.0,height_scale=6/128,spawn=None,angle=0):
    if not isinstance(data,dict) or data.get('format')!='convex_portal_sectors_v1':
        raise MapError('Unsupported map format')
    raw=data.get('sectors')
    if not isinstance(raw,list) or not raw or len(raw)>512:
        raise MapError('Expected 1..512 sectors')
    if data.get('total_convex_sectors',len(raw))!=len(raw):
        raise MapError('Sector count disagrees with sectors array')
    if scale<=0 or height_scale<=0 or not math.isfinite(scale+height_scale):
        raise MapError('Scales must be finite and positive')
    ids={}
    for i,s in enumerate(raw):
        if not isinstance(s,dict) or not isinstance(s.get('polygon'),list) or len(s['polygon'])<3:
            raise MapError('Each sector needs a polygon with at least three vertices')
        ident=s.get('id')
        if type(ident) is not int or ident in ids:
            raise MapError('Sector IDs must be unique integers')
        ids[ident]=i
    source=[list(map(point,s['polygon'])) for s in raw]
    xmin=min(p[0] for poly in source for p in poly)
    ymin=min(p[1] for poly in source for p in poly)
    # Keep a one-cell margin. Header coordinates are 1/16 of runtime positions.
    def quantize(p):
        return (round((p[0]-xmin)*scale/16)+16,round((p[1]-ymin)*scale/16)+16)
    polygons=[]; heights=[]; targets=[]
    for s,poly in zip(raw,source):
        p=list(map(quantize,poly))
        if len(p)<3 or len(set(p))!=len(p):
            pairs=[(i,j) for i in range(len(p)) for j in range(i) if p[i]==p[j]]
            detail='; '.join(f'vertices {j} {poly[j]} and {i} {poly[i]} -> grid {p[i]}'
                             for i,j in pairs[:4])
            raise MapError(f"Sector {s['id']}: collapsed/duplicate vertices: {detail}. "
                           f"Scale={scale:.9g}; one grid step={16/scale:.6g} source units. "
                           "Coordinates are in the imported/transformed SVG space; "
                           "a tiny edge may be a generated decomposition seam, not a drawn wall.")
        if any(not(16<=x<=512 and 16<=y<=384) for x,y in p):
            raise MapError('Map exceeds safe 496x368 header-unit extent; reduce --scale')
        area=sum(a[0]*b[1]-b[0]*a[1] for a,b in zip(p,p[1:]+p[:1]))
        if area==0:
            raise MapError('Zero-area sector after quantization')
        edges=s.get('edges')
        if not isinstance(edges,list) or len(edges)!=len(poly):
            raise MapError('Polygon and edge counts disagree')
        ts=[]
        for i,e in enumerate(edges):
            if point(e['v1'])!=poly[i] or point(e['v2'])!=poly[(i+1)%len(poly)]:
                raise MapError('Edges must follow polygon vertex order exactly')
            typ=e.get('type'); target=e.get('target_sector_id')
            if typ=='wall' and target is None:
                ts.append(-1)
            elif typ=='portal' and type(target) is int and target in ids and target!=s['id']:
                ts.append(ids[target])
            else:
                raise MapError('Invalid wall/portal target')
        if area<0:
            p.reverse()
            ts=[ts[(len(ts)-2-i)%len(ts)] for i in range(len(ts))]
        # Every vertex must be on the interior side of every boundary edge.
        # This also rejects stars/self-intersections with locally consistent turns.
        violation=next(((i,j,a,b,v) for i,(a,b) in enumerate(zip(p,p[1:]+p[:1]))
                        for j,v in enumerate(p) if cross(a,b,v)<0),None)
        if violation is not None:
            i,j,a,b,v=violation
            raise MapError(
                f"Sector {s['id']}: Non-convex or self-intersecting polygon after quantization; "
                f"normalized edge {i} {a}->{b}, vertex {j} {v} is outside "
                f"(indices are zero-based after winding normalization; coordinates are header units). "
                f"Scale={scale:.9g}, grid=16 runtime units. Extent fitting does not guarantee convexity.")
        floor=round(number(s.get('floor_height',0))*height_scale)
        ceiling=round(number(s.get('ceiling_height',128))*height_scale)
        if not -32<=floor<=ceiling<=32:
            raise MapError('Quantized heights must satisfy -32 <= floor <= ceiling <= 32')
        polygons.append(p); heights.append((floor,ceiling)); targets.append(ts)
    # Convex separating-axis test: touching is allowed, positive-area overlap is not.
    for i,p in enumerate(polygons):
        for q in polygons[i+1:]:
            separated=False
            for poly in (p,q):
                for a,b in zip(poly,poly[1:]+poly[:1]):
                    nx,ny=-(b[1]-a[1]),b[0]-a[0]
                    pp=[x*nx+y*ny for x,y in p]; qq=[x*nx+y*ny for x,y in q]
                    if max(pp)<=min(qq) or max(qq)<=min(pp):
                        separated=True; break
                if separated: break
            if not separated:
                raise MapError('Overlapping sector interiors after quantization')
    owners={}
    for sid,p in enumerate(polygons):
        for i,(a,b) in enumerate(zip(p,p[1:]+p[:1])):
            if (a,b) in owners:
                raise MapError('Duplicate directed boundary')
            owners[a,b]=(sid,i)
    for sid,p in enumerate(polygons):
        for i,(a,b) in enumerate(zip(p,p[1:]+p[:1])):
            target=targets[sid][i]
            if target>=0:
                reverse=owners.get((b,a))
                if reverse is None or reverse[0]!=target or targets[target][reverse[1]]!=sid:
                    raise MapError('Non-reciprocal portal or partial edge; split shared edges first')
    # Conservative accounting: bitmap/UI ~24 KiB, stack reserve and visibility.
    if len(raw)*14+112*4*6+25000>60000:
        raise MapError('Sector visibility exceeds RAM budget')
    walls=[]; sectors=[]
    for sid,p in enumerate(polygons):
        sectors.append((len(walls),len(p),*heights[sid]))
        walls.extend((*a,*b,t) for (a,b),t in zip(zip(p,p[1:]+p[:1]),targets[sid]))
    if len(walls)>8192:
        raise MapError('Too many boundary spans')
    def safe_spawn(p):
        hits=[i for i,poly in enumerate(polygons) if inside(poly,p,True)]
        if len(hits)!=1: return None
        sid=hits[0]
        if heights[sid][1]-heights[sid][0]<4: return None
        # Margin from every boundary, including portals, avoids ambiguous starts.
        if any(distance2(a,b,p)<4**2 for a,b in zip(polygons[sid],polygons[sid][1:]+polygons[sid][:1])):
            return None
        return sid
    if spawn is not None:
        start=quantize(point(list(spawn))); sid=safe_spawn(start)
        if sid is None: raise MapError('Spawn needs four units clearance and 64 runtime units boundary margin')
    else:
        start=None
        for poly in polygons:
            candidate=(round(sum(x for x,y in poly)/len(poly)),round(sum(y for x,y in poly)/len(poly)))
            if safe_spawn(candidate) is not None:
                start=candidate; break
        if start is None: raise MapError('No safe automatic spawn; provide --spawn X Y or adjust scale')
    rows=[]
    for y in range(40):
        row=[]
        for x in range(64):
            p=(x*16+8,y*16+8)
            row.append(0 if any(inside(poly,p) for poly in polygons) else 1)
        rows.append(row)
    out=['/* Generated by compile_portal_json.py; do not edit. */\n',
         '#define PORTAL_VECTOR_MAP 1\n',
         '#undef MAP_START_X\n#undef MAP_START_Y\n#undef MAP_START_ANG\n',
         f'#define MAP_START_X {start[0]*16}\n#define MAP_START_Y {start[1]*16}\n#define MAP_START_ANG {angle%256}\n',
         'typedef struct { short x0,y0,x1,y1,next; } PortalWall;\n',
         'typedef struct { u16 first,count; short floor,ceiling; } PortalSector;\n',
         'static const PortalWall portal_walls[] = {\n']
    out.extend('{'+','.join(map(str,w))+'},\n' for w in walls)
    out.append('};\nstatic const PortalSector portal_sectors[] = {\n')
    out.extend('{'+','.join(map(str,s))+'},\n' for s in sectors)
    out.append('};\nstatic const u8 portal_floor_water[] = {'+
               ','.join('1' if floor_surface(s)=='water' else '0' for s in raw)+
               '};\n#define PORTAL_FLOOR_IS_WATER(sid) (portal_floor_water[(sid)])\n'
               'static const u8 json_collision_map[2560] = {\n')
    out.extend(','.join(map(str,row))+',\n' for row in rows)
    out.append('};\n')
    return ''.join(out),len(sectors),len(walls)


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('input',type=Path)
    parser.add_argument('--output',type=Path,default=Path(__file__).with_name('json_map_generated.h'))
    parser.add_argument('--scale',type=float,default=1.0,help='Runtime horizontal units per source unit')
    parser.add_argument('--fit',action='store_true',help='Choose the largest scale within safe coordinate extents')
    parser.add_argument('--simplify',action='store_true',help='Merge compatible convex rooms and remove collinear subdivisions')
    parser.add_argument('--simplified-output',type=Path,help='Save simplified source JSON (requires --simplify)')
    parser.add_argument('--report',type=Path,help='Save size/precision report, including compilation failures')
    parser.add_argument('--height-scale',type=float,default=6/128,help='Height units per source unit')
    parser.add_argument('--spawn',type=float,nargs=2,metavar=('X','Y'))
    parser.add_argument('--angle',type=int,default=0)
    args=parser.parse_args()
    if args.simplified_output and not args.simplify:
        parser.error('--simplified-output requires --simplify')
    report={}
    try:
        paths=[p.resolve() for p in (args.output,args.simplified_output,args.report) if p is not None]
        if len(paths)!=len(set(paths)):
            raise MapError('Output paths must be distinct')
        for path in paths:
            if path.exists(): raise MapError(f'Output already exists: {path}')
        data=json.loads(args.input.read_text())
        if args.simplify:
            data,report=simplify_map(data)
            print(f"Simplified: {report['input_sectors']} -> {report['sectors']} sectors, "
                  f"{report['input_spans']} -> {report['wall_spans']} spans")
        scale=fit_scale(data) if args.fit else args.scale
        points=[point(p) for s in data['sectors'] for p in s['polygon']]
        report.update(scale=scale,header_grid_runtime_units=16,
                      source_extent=[max(p[i] for p in points)-min(p[i] for p in points) for i in (0,1)],
                      max_coordinate_rounding_error_runtime_units=8,
                      limits=dict(sectors=512,wall_spans=8192,header_extent=[496,368],ram_bytes=65536))
        text,sectors,walls=compile_map(data,scale,args.height_scale,args.spawn,args.angle)
        report.update(memory_estimate(sectors,walls),status='ok')
        if args.simplified_output:
            with args.simplified_output.open('x') as output:
                output.write(json.dumps(data,indent=2)+'\n')
        with args.output.open('x') as output: output.write(text)
        print(f'Compiled {sectors} sectors, {walls} spans, scale {scale:.9g} -> {args.output}')
        print(f"Estimated RAM including stack reserve: {report['estimated_ram_with_stack']} / 65536 bytes; "
              f"map tables: {report['geometry_rom_bytes']} ROM bytes")
    except (ValueError,KeyError,TypeError,OSError,OverflowError) as exc:
        report.update(status='failed',error=str(exc))
        if args.report and not args.report.exists() and args.report.resolve()!=args.input.resolve():
            try:
                with args.report.open('x') as output: output.write(json.dumps(report,indent=2)+'\n')
            except OSError: pass
        parser.exit(1,f'Compile failed: {exc}\n')
    if args.report:
        with args.report.open('x') as output: output.write(json.dumps(report,indent=2)+'\n')


if __name__=='__main__': main()
