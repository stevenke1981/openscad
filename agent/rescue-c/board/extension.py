"""Rev C extension, pre-routed snapshot or deterministic regeneration."""
from pathlib import Path
import json
import os
import subprocess


def extend(model):
    pads,parts,traces=[model[k] for k in ('pads','parts','traces')]
    pad,part,chip,header,sw,via=[model[k] for k in ('pad','part','chip','header','sw','via')]
    g,v='GND','3V3'
    for pin,net in {39:'ADC_EXT',38:'ADC_MEM',35:'ARM',34:'SAVE',33:'SCL',32:'SDA',
                    31:'MISO',30:'MOSI',29:'SCK',28:'CS',24:'PWR',25:'OE',
                    19:'SD_MOSI',20:'SD_CLK',21:'SD_MISO',22:'SD_CS'}.items():
        pads[f'U1.{pin}']['net']=net
    parts['J2']['value']='JTAG / SWD'
    start=set(pads)
    def ic(r,val,fp,x,y,nets,pitch=.95,span=2.5,size=(1.1,.6)):
        part(r,val,fp,x,y,span+size[0],2*pitch+size[1] if len(nets)<=6 else 6*pitch+size[1])
        side=(len(nets)+1)//2
        for i,n in enumerate(nets):
            j=2 if len(nets)==5 and i==3 else i if i<side else len(nets)-1-i
            pad(f'{r}.{i+1}',n,x+(-1 if i<side else 1)*span/2,y+(side//2-j)*pitch,*size)
    ic('U3','TXU0304PWR','TSSOP14',73,34,[v,'CS','SCK','MOSI','MISO',None,g,'OE',None,'DO_B','DI_B','CK_B','CS_B','MEM'],.65,5.8,(1.55,.4))
    chip('C6','100nF',69.5,38,g,v)
    chip('C7','100nF',76.5,38,'MEM',g)
    chip('R15','47k',76,30,'OE',g)
    # 1:1 SOIC8 ZIF carrier on the board, DIP8 lead pattern.
    part('X1','SOIC8 150mil clamshell','DIP8 P2.54 7.62 row gap',96,35,24,26)
    for i,n in enumerate(['CS_B','DO_B','WP',g,'DI_B','CK_B','HOLD','MEM']):
        pad(f'X1.{i+1}',n,92.19 if i<4 else 99.81,38.81-(i if i<4 else 7-i)*2.54,1.8,d=1.05)
    for i,n in enumerate(['WP','HOLD','CS_B']):
        chip('R'+str(16+i),'10k',81,40-2*i,'MEM',n)
    chip('C8','100nF',101,49,'MEM',g)
    chip('C9','1uF',96,49,'MEM',g)
    # Off by default. Only one supply voltage may be linked.
    ic('U4','TPS2553DBVR','SOT23-6',66,7,['VIN',g,'PWR','FAULT','ILIM','LIMIT'])
    chip('C10','1uF',62,9,'VIN',g)
    chip('C11','1uF',70,10,'LIMIT',g)
    chip('R19','210k',70,6,'ILIM',g)
    chip('R20','47k',63,4,'PWR',g)
    chip('R21','10k',68,3,'FAULT',v)
    header('TP5','FAULT',72,3,['FAULT'])
    for idx,(x,rail) in enumerate([(77,'1V8'),(86,'V33')]):
        ic('U'+str(5+idx),'TLV757'+('18' if idx==0 else '33')+'PDBVR','SOT23-5',x,9,['LIMIT',g,'LIMIT',None,rail])
        chip('C'+str(12+2*idx),'2.2uF',x-1.6,12,'LIMIT',g)
        chip('C'+str(13+2*idx),'2.2uF',x+1.6,12,rail,g)
    part('JP4','1V8 / OUT / 3V3','1x3 P2.54',82,17,7.62,2.54)
    for i,n in enumerate(['1V8','SET','V33']):pad('JP4.'+str(i+1),n,79.46+2.54*i,17,1.8,d=1.05)
    ic('U7','LM66100DCKR','SC70-6',91,16,['SET',g,'MEM',None,g,'MEM'],.65,1.9,(.85,.4))
    chip('C16','1uF',94.3,16,'MEM',g)
    chip('R22','10k',92,12,'MEM',g)
    header('JP5','POWER ARM',65,21,['ARM',g])
    sw('SW5','SD SAVE',104,11,'SAVE')
    for i,(a,b,x) in enumerate([('VT','ADC_EXT',62),('MEM','ADC_MEM',68)]):
        chip('R'+str(23+i*2),'47k',x,47,a,b)
        chip('R'+str(24+i*2),'47k',x,45,b,g)
        chip('C'+str(17+i),'100nF',x,43,b,g)
    def module(r,name,x,y,w,h,yp,nets):
        part(r,name,'P2.54 keyed by pinout',x,y,w,h)
        for i,n in enumerate(nets):
            pad(f'{r}.{i+1}',n,x+(i-(len(nets)-1)/2)*2.54,yp,1.8,d=1.05)
    module('DS1','SSD1306 128x64 0x3C',124,34.5,28,27,46.5,[g,v,'SCL','SDA'])
    module('SD1','microSD 3V3 SPI',124,10,26,18,17,[g,v,'SD_MISO','SD_MOSI','SD_CLK','SD_CS'])
    chip('R27','4.7k',113,49,v,'SCL')
    chip('R28','4.7k',117,49,v,'SDA')
    chip('C19','100nF',123,49,v,g)
    chip('C20','10uF',113,20,v,g,big=True)
    chip('R29','10k',137,20,v,'SD_CS')
    chip('R30','10k',118,20,v,'SD_MISO')
    chip('R31','10k',122,20,v,'SD_MOSI')
    for r in ('U4','U5','U6'):
        assert pads[r+'.1']['net'] in ('VIN','LIMIT')
    for r in ('U2','U5','U6'):
        assert pads[r+'.4']['y']==pads[r+'.3']['y'] and pads[r+'.5']['y']==pads[r+'.1']['y']
    commands=[]
    for p in pads.values():
        x,y,w,h=p['x'],p['y'],p['w']/2,p['h']/2
        commands.append(f"pad {p['net']} {x-w} {y-h} {x+w} {y+h} {3 if p['d'] else 1} 0")
    for t in traces:
        for a,b in zip(t['pts'],t['pts'][1:]):
            commands.append(f"seg {t['net']} {a[0]} {a[1]} {b[0]} {b[1]} {1 if t['layer']==1 else 2} {t['width']/2}")
    def link(p,q=None):
        n=p['net']
        x,y,l=(q['x'],q['y'],3 if q['d'] else 1) if q else (0,0,0)
        width=.35 if n in [v,g,'VIN','LIMIT','MEM','SET','1V8','V33'] else .18
        commands.append(f"link {n} {p['x']} {p['y']} {x} {y} {3 if p['d'] else 1} {width} {l}")
    for k,p in pads.items():
        if k not in start and p['net'] in (g,v) and not p['d']:link(p)
    nets={}
    for k,p in pads.items():
        n=p['net']
        if k in start and not k.startswith('U1.') and k not in ('F1.2','TP1.1'):continue
        if n in (g,v) or n.startswith('NC_'):continue
        nets.setdefault(n,[]).append(p)
    pairs=[]
    for n,ps in nets.items():
        if len(ps)<2:continue
        tree=[ps.pop(0)]
        while ps:
            d,i,j=min(((a['x']-b['x'])**2+(a['y']-b['y'])**2,i,j) for i,a in enumerate(tree) for j,b in enumerate(ps))
            pairs.append((d,tree[i],ps[j]))
            tree.append(ps.pop(j))
    for d,a,b in sorted(pairs,key=lambda p:p[0]):link(a,b)
    import hashlib
    source=('\n'.join(commands)+'\n').encode()
    key=hashlib.sha256(source).hexdigest()
    target=Path(__file__).with_name('paths.json')
    if os.getenv('RESCUE_ROUTER'):
        raw=subprocess.run([os.environ['RESCUE_ROUTER']],input=source,capture_output=True)
        if raw.returncode:raise RuntimeError(raw.stderr.decode())
        paths=raw.stdout.decode().splitlines()
        target.write_text(json.dumps(dict(key=key,paths=paths),indent=2)+'\n')
    data=json.loads(target.read_text())
    assert key==data['key'],'rebuild paths with RESCUE_ROUTER'
    for i,line in enumerate(data['paths']):
        n,w,*a=line.split()
        pts=[];last=None
        for j in range(0,len(a),3):
            x,y,z=map(float,a[j:j+3])
            if last is not None and z!=last:
                via(f'C{i}_{j}',n,x,y)
                if len(pts)>1:traces.append(dict(net=n,width=float(w),layer=1 if not last else 4,pts=pts))
                pts=[]
            pts.append((x,y));last=z
        if n in (g,v):via(f'P{i}',n,x,y)
        if len(pts)>1:traces.append(dict(net=n,width=float(w),layer=1 if not last else 4,pts=pts))
