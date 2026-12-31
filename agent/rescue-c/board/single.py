"""Rescue C single board. Units mm, origin lower left, component view."""
import sys, json, csv, itertools
from pathlib import Path
from math import hypot
from shapely.geometry import box, Point, LineString
from shapely.ops import unary_union
from shapely import STRtree

W,H=140,50
pads={}; parts={}; traces=[]; labels=[]
G,V='GND','3V3'
def part(r,val,fp,x,y,w,h):
    parts[r]=dict(ref=r,value=val,footprint=fp,x=round(x,4),y=round(y,4),w=w,h=h)
def pad(name,n,x,y,w,h=None,d=0,slot=0):
    assert name not in pads
    pads[name]=dict(name=name,net=n or 'NC_'+name,x=round(x,4),y=round(y,4),w=w,h=h or w,d=d,slot=slot)
def via(name,n,x,y):
    pad('@'+name,n,x,y,.62,d=.3)
    return '@'+name
def xy(a):
    return (pads[a]['x'],pads[a]['y']) if isinstance(a,str) else a
def t(a,*b,l=1,w=.24):
    n=pads[a]['net']
    assert all(pads[p]['net']==n for p in b if isinstance(p,str)),(a,b)
    traces.append(dict(net=n,layer=l,width=w,pts=[xy(p) for p in (a,*b)]))
def ground(a,x,y):
    t(a,via(a,G,x,y),w=.36)
def chip(r,value,x,y,a,b,vertical=False,big=False):
    dx,dy=(0,1) if vertical else (1,0)
    k=1 if big else .8
    p,q=(1.05,1.35) if big else (.85,.95)
    if vertical:p,q=q,p
    part(r,value,'0805' if big else '0603',x,y,p+2*k*dx,q+2*k*dy)
    pad(r+'.1',a,x-k*dx,y-k*dy,p,q)
    pad(r+'.2',b,x+k*dx,y+k*dy,p,q)
def header(r,value,x,y,nets,cols=1):
    rows=len(nets)//cols
    part(r,value,f'{cols}x{rows} P2.54',x+1.27*(cols-1),y-1.27*(rows-1),cols*2.54,rows*2.54)
    for i,n in enumerate(nets):pad(f'{r}.{i+1}',n,x+2.54*(i%cols),y-2.54*(i//cols),1.8,d=1.05)
def sw(r,value,x,y,n):
    part(r,value,'NO 6x6 P6.5 two leads',x,y,6,6)
    pad(r+'.1',n,x,y+3.25,1.8,d=1.05)
    pad(r+'.2',G,x,y-3.25,1.8,d=1.05)

# Espressif ESP32-S3-WROOM-1 v1.8 fig 11-1. Antenna entirely beyond y=50.
part('U1','ESP32-S3-WROOM-1-N8','WROOM-1 41',43,43.25,18,25.5)
for i,n in enumerate([G,V,'EN','IO4','IO5','IO6','IO7','IO15','IO16',None,None,'IO8','DM0','DP0']):
    pad(f'U1.{i+1}',n,34.25,48.51-i*1.27,1.5,.9)
    pad(f'U1.{40-i}',G if i==0 else 'IO0' if i==13 else None,51.75,48.51-i*1.27,1.5,.9)
for i,n in enumerate(['IO3',None,'IO9','IO10']+[None]*8):
    pad(f'U1.{15+i}',n,36.015+i*1.27,30.75,.9,1.5)
for i in range(3):
    for j in range(3):pad(f'U1.41_{i}{j}',G,40.1+1.4*i,39.39+1.4*j,.9)
for i in range(2):
    for j in range(2):via(f'EP{i}{j}',G,40.8+i*1.4,40.09+1.4*j)
# Small filled ground island joins the 9 exposed pads on F.Cu, paste remains split.
for i in range(3):
    t(f'U1.41_{i}0',f'U1.41_{i}2',w=.86)
    t(f'U1.41_0{i}',f'U1.41_2{i}',w=.86)
for i in range(2):
    for j in range(2): t(f'U1.41_{i}{j}',f'@EP{i}{j}',w=.55)
ground('U1.1',32.7,48.51);ground('U1.40',53.3,48.51)
chip('C1','100nF',31.9,47.24,G,V)
chip('C2','10uF',28.8,47.24,G,V,big=True)
t('U1.2','C1.2',via('V1',V,32,47.24),w=.5)
ground('C1.1',31.1,48.45);ground('C2.1',26.7,47.24)
t('C2.2',via('V2',V,29.8,48.55),w=.55)
chip('R9','10k',58,45,V,'EN')
chip('C3','1uF',58,42,G,'EN')
t('U1.3',via('EN','EN',32.5,45.97))
t('@EN',(35,45.97),(36.5,44.47),(55,44.47),via('EN2','EN',59.9,44.47),l=4)
t('@EN2','R9.2','C3.2',(58.8,40))
t('R9.1',via('VU',V,56.1,45.5))
ground('C3.1',56.1,42)
sw('SW3','RESET',58.8,36.75,'EN')
sw('SW4','BOOT',58.8,25,'IO0')
chip('R10','10k',55.5,29.8,V,'IO0')
t('R10.1',via('VB',V,53.7,29.8))
t('U1.27',(53.9,32),'R10.2',(57.85,28.25),'SW4.1')
header('J1','UART',4.5,45.4,[G,'BOOT','RX','TX','RST','VT'])
header('J2','JTAG / SPI',4.5,29.54,[G,'MS','DI','DO','CK',G])
header('TP1','VT',7.5,32,['VT']);header('TP2','GND',11,32,[G])
t('J1.6','TP1.1')
sw('SW1','T-BOOT',14.5,6,'BOOT');sw('SW2','T-EN',6.8,6,'RST')
t('J1.2',(8.9,40.7),(8.9,14.85),'SW1.1',l=4)
t('J1.5',(6.2,35.24),(6.2,9.85),'SW2.1',l=4)
for k,group in enumerate([['BOOT','RX','TX','RST'],['MS','DI','DO','CK']]):
    jp=f'JP{k+1}'
    header(jp,['UART','DBG'][k],13.8,42.86-15.86*k,[v for n in group for v in [n,'L'+n]],2)
    for j,n in enumerate(group):
        i=4*k+j
        r=f'R{i+1}'
        y=round(42.86-15.86*k-j*2.54,2)
        io=[4,5,6,7,8,3,9,10][i]
        chip(r,['470','220','220','470'][j] if not k else '100',19.7,y,'L'+n,'IO'+str(io))
        t(f'J{k+1}.{j+2}',f'{jp}.{2*j+1}')
        t(f'{jp}.{2*j+2}',r+'.1')
        if not k:
            t(r+'.2',(23.4-j*.42,y),(25.24+j*.85,44.7-j*1.27),f'U1.{4+j}')
        else:
            t(r+'.2',via(r,'IO'+str(io),21.7,y))
t('U1.12',via('8','IO8',32.4,34.54))
t('@8',(29.24,34.54),'@R5',l=4)
for j,p in enumerate([15,17,18]):
    u=f'U1.{p}'
    x=xy(u)[0];y=24.46-2.54*j
    t(u,via(str(p),pads[u]['net'],x,29.25))
    t('@'+str(p),(x,28.8-j*1.25),(x-4.34-1.29*j,y),f'@R{6+j}',l=4)
header('JP3','MODE / WRITE',20,12,['IO15','IO16',G,G],2)
t('U1.8',(29,39.62),(23.4,34.02),(23.4,15.4),'JP3.1')
t('U1.9',(29.6,38.35),(24.5,33.25),(24.5,13.96),'JP3.2')
# USB4085, GCT drawing B, page 2. A row is farther from card edge.
part('J3','USB4085-GF-A','USB4085',30,2.1,9.5,9.2)
for row,y,nn,nums in [('A',6.1,[G,'VBUS','CC1','DP','DM',None,'VBUS',G],[1,4,5,6,7,8,9,12]),
                      ('B',4.75,[G,'VBUS',None,'DM','DP','CC2','VBUS',G],[12,9,8,7,6,5,4,1])]:
    for i,n in enumerate(nn):pad('J3.'+row+str(nums[i]),n,27.025+.85*i,y,.65,d=.4)
for i,x in enumerate([25.675,34.325]):
    for j,(y,length) in enumerate([(5.12,2.1),(1.74,1.4)]):
        pad(f'J3.S{i}{j}',G,x,y,.9,length+.3,.6,length-.6)
t('J3.A6','J3.B6',w=.18);t('J3.A7','J3.B7',l=4,w=.18)
t('J3.A4','J3.B9',(27.875,3.45),(32.125,3.45),'J3.B4','J3.A9',w=.30)
chip('R11','5.1k',26.6,8.7,G,'CC1')
chip('R12','5.1k',33.6,8.7,'CC2',G)
t('J3.A5',(28.725,7.375),'R11.2',w=.19)
t('J3.B5',(31.275,3.8),(31.75,3.325),(35.5,3.325),(36,3.825),(36,7.1),via('CC','CC2',33.4,7.1),l=4,w=.18)
t('@CC',(32.8,7.7),'R12.1')
ground('R11.1',24.7,8.7);ground('R12.2',35.5,8.7)
part('D1','USBLC6-2SC6','SOT-23-6',30,10,3,3.6)
for i,n in enumerate(['DP',G,'DM','DM','VBUS','DP']):
    pad(f'D1.{i+1}',n,29.05+.95*(i if i<3 else 5-i),8.75 if i<3 else 11.25,.6,1.1)
ground('D1.2',30,9.8)
t('D1.5',via('TVS','VBUS',30,12.21))
t('@TVS',(32.125,10.325),'J3.A9',l=4,w=.23)
for i,(s,d,sgn) in enumerate([('6',1,-1),('7',3,1)]):
    x=30+sgn*.425
    t('J3.A'+s,(x,7.15),(30+sgn*.95,7.675),f'D1.{d}',w=.19)
    t(f'D1.{d}',f'D1.{7-d}',w=.19)
# DP passes through center gap under horizontal DM resistor.
chip('R13','22',30,31,'DM0','DM',big=True)
chip('R14','22',30,28.3,'DP','DP0',vertical=True)
t('U1.13',(29.8,33.27),(29,32.47),'R13.1',w=.19)
t('U1.14',(30,32),'R14.2',w=.19)
t('R13.2',(31,27),(30.19,26.19),(30.19,13),(30.95,12.24),'D1.4',w=.19)
t('R14.1',(29.81,27.31),(29.81,26),(29.31,25.5),(27.695,25.5),(27.195,25),(27.195,24.5),(27.695,24),(29.31,24),(29.81,23.5),(29.81,13),(29.05,12.24),'D1.6',w=.19)
# Series PTC and LDO
chip('F1','0.5A PTC',40,6,'VBUS','VIN',big=True)
t('J3.B4',(32.125,3.5),(33.38,2.245),(33.38,1.1),(33.98,.5),(36.5,.5),(39,3),'F1.1',w=.36)
part('U2','TLV75733PDBVR','SOT-23-5',46,6,3.6,3)
for i,n in enumerate(['VIN',G,'VIN',None,V]):
    pad(f'U2.{i+1}',n,44.75 if i<3 else 47.25,6.95-.95*(2 if i==3 else i if i<3 else 0),1.1,.6)
chip('C4','4.7uF',42.6,9,G,'VIN',big=True)
chip('C5','10uF',50,7,V,G,big=True)
t('F1.2',(42.9,6),(43.6,6.7),'C4.2',w=.54)
t('U2.1',(43.6,6.95),(43.6,5.05),'U2.3',w=.42)
ground('U2.2',45.9,6);ground('C4.1',40.5,9)
t('U2.5','C5.1',via('LDO',V,49,8.4),w=.55)
ground('C5.2',52.3,7)
header('TP3','3V3',55,7,[V]);header('TP4','GND',58,7,[G])
from extension import extend
extend(globals())
# Full geometry check, including inner plane annuli and mechanical slots.
def shape(p,extra=0):
    x,y=p['x'],p['y']
    if p['d']:
        s=p['slot']/2
        return (LineString([(x,y-s),(x,y+s)]) if s else Point(x,y)).buffer(p['w']/2+extra,quad_segs=32)
    w=p['w']/2+extra; h=p['h']/2+extra
    return box(x-w,y-h,x+w,y+h)
def drc():
    for a,b in itertools.combinations(parts.values(),2):
        def body(q):
            x,y=q['x'],q['y']
            w,h=q['w']/2,q['h']/2
            return box(x-w,y-h,x+w,y+h)
        assert body(a).distance(body(b))>=.14,(a['ref'],b['ref'])
    problems=[]; areas={}; holes=[]; minimum=999
    for p in pads.values():
        if p['d']:
            assert p['w']-p['d']>=.249
            holes.append(shape(p,(p['d']-p['w'])/2))
    for a,b in itertools.combinations(holes,2):assert a.distance(b)>.249,(a.bounds,b.bounds)
    for l in [1,4]:
        entries=[(name,p['net'],shape(p)) for name,p in pads.items() if l==1 or p['d']]
        for i,z in enumerate(traces):
            if z['layer']==l:entries.append((f't{i}',z['net'],LineString(z['pts']).buffer(z['width']/2,quad_segs=32)))
        for key,n,a in entries:
            if not box(.25,.25,W-.25,H-.25).covers(a):problems.append(('edge',key))
            areas.setdefault((l,n),[]).append(a)
        for (k,n,a),(j,m,b) in itertools.combinations(entries,2):
            if n==m:continue
            gap=a.distance(b)
            minimum=min(minimum,gap)
            if gap<.14999:problems.append((l,k,n,j,m,round(gap,3)))
    # Each connected island on each surface must be joined through a shared barrel.
    for n in set(p['net'] for p in pads.values()):
        groups=[]
        for l in [1,4]:
            g=unary_union(areas.get((l,n),[]))
            for poly in getattr(g,'geoms',[g]):
                group={key for key,p in pads.items() if p['net']==n and (p['d'] or l==1) and poly.intersects(shape(p))}
                if not group:problems.append(('orphan',l,n))
                groups.append(group)
        if n in (G,V):groups.append({key for key,p in pads.items() if p['net']==n and p['d']})
        while len(groups)>1:
            if not any(groups[0]&s for s in groups[1:]):problems.append(('open',n,groups));break
            j=next(i for i in range(1,len(groups)) if groups[0]&groups[i])
            groups[0]|=groups.pop(j)
    for layer,n in [(2,G),(3,V)]:
        plane=box(.35,.35,W-.35,H-.35).difference(unary_union([shape(p,.16) for p in pads.values() if p['d'] and p['net']!=n]))
        assert plane.geom_type=='Polygon'
        for p in pads.values():
            if p['d'] and p['net']==n:assert plane.covers(shape(p))
    if problems:
        for issue in problems[:12]:print(issue)
        raise SystemExit(1)
    return dict(min_gap=round(minimum,4),pads=len(pads),traces=len(traces),holes=len(holes),parts=len(parts))
if __name__=='__main__':
    report=drc()
    print(report)
