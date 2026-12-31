"""Read the Rescue C plot subset from disk. Rebuild copper, drill and network connectivity."""
import json, re, sys
from pathlib import Path
from shapely.geometry import Point, box, LineString
from shapely.ops import unary_union
from shapely import get_parts
from itertools import combinations


def plot(path):
    apertures, dark, clear = {}, [], []
    source=path.read_text().splitlines()
    assert source[-1]=='M02*' and '%FSLAX46Y46*%' in source and '%MOMM*%' in source
    for s in source:
        if s in ('%LPC*%', '%LPD*%'):
            group=dark if s=='%LPD*%' else clear
        elif s.startswith('%ADD'):
            i,k,d=re.fullmatch(r'%ADD(\d+)([RC]),(.*)\*%',s).groups()
            apertures[i]=[float(x) for x in d.split('X')]
        elif s.startswith('D'):
            dim=apertures[s[1:-1]]
        elif s.startswith('X'):
            x,y,c=re.fullmatch(r'X(\d+)Y(\d+)D0([123])\*',s).groups()
            x,y=int(x)/1e6,int(y)/1e6
            if c=='3':
                if len(dim)==2:
                    w,h=dim[0]/2,dim[1]/2
                    group.append(box(x-w,y-h,x+w,y+h))
                else:group.append(Point(x,y).buffer(dim[0]/2,quad_segs=32))
            if c=='1':group.append(LineString([last,(x,y)]).buffer(dim[0]/2,quad_segs=32))
            last=(x,y)
        else:assert s.startswith(('G04','%TF.','%FS','%MO','G01','M02'))
    return unary_union(dark).difference(unary_union(clear))


def check(root):
    model=json.loads((root/'project.json').read_text())
    fab=root/'fabrication'
    pads=model['pads']
    files={p.stem:plot(p) for p in fab.glob('*.gbr')}
    assert len(files)==9 and all(a.area>0 and a.is_valid for a in files.values())
    assert files['Edge'].bounds==(-.025,-.025,140.025,50.025)
    assert files['F_Silk'].distance(files['F_Mask'])>.05
    tools={};actual=[]
    for row in (fab/'PTH.drl').read_text().splitlines():
        if row.startswith('T') and 'C' in row:tools[row[:3]]=float(row[4:])
        elif row.startswith('T'):d=tools[row]
        elif row.startswith('X'):
            nums=list(map(float,re.findall(r'[XY]([.\d]+)',row)))
            x,y=nums[:2]; x2,y2=nums[-2:]
            assert x==x2
            actual.append((x,round((y+y2)/2,4),d,round(y2-y,4)))
    assert sorted(actual)==sorted((p['x'],p['y'],p['d'],round(p['slot'],4)) for p in pads.values() if p['d'])
    groups=[]; minimum=999
    for layer in ('F_Cu','In1_GND','In2_3V3','B_Cu'):
        geoms=list(get_parts(files[layer]))
        owners=[]
        for poly in geoms:
            keys={k for k,p in pads.items() if (layer=='F_Cu' or p['d']) and poly.covers(Point(p['x'],p['y']))}
            nets={pads[k]['net'] for k in keys}
            assert len(nets)==1,(layer,nets,poly.bounds)
            owners.append(nets.pop())
            groups.append(keys)
        for i,j in combinations(range(len(owners)),2):
            if owners[i]!=owners[j]:minimum=min(minimum,geoms[i].distance(geoms[j]))
    assert minimum>.1499,minimum
    while groups:
        a=groups.pop()
        while any(g&a for g in groups):
            a|=groups.pop(next(i for i,g in enumerate(groups) if g&a))
        n=pads[next(iter(a))]['net']
        assert a=={k for k,p in pads.items() if p['net']==n},n
    for k,p in pads.items():
        point=Point(p['x'],p['y'])
        assert files['F_Cu'].covers(point)
        assert files['F_Paste'].covers(point)==(not p['d'])
        assert files['F_Mask'].covers(point)==(not k.startswith('@'))
        assert files['B_Mask'].covers(point)==bool(p['d'] and not k.startswith('@'))
    return dict(plots=len(files),holes=len(actual),slots=sum(x[3]>0 for x in actual),nets=len(set(p['net'] for p in pads.values())),clearance=round(minimum,4))


if __name__=='__main__':print(check(Path(sys.argv[1])))
