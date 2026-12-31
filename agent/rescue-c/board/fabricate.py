"""Gerber X2 and plated drills for Rescue C."""
from pathlib import Path
import csv, sys, json, re
from single import W,H,G,V,pads,parts,traces,shape,drc,LineString,box,unary_union

labels=[(2,47.5,'J1'),(12,45,'JP1'),(18,45,'UART'),(1,26.4,'J2'),(12,29,'JP2'),
        (18,29,'DBG'),(18.7,14.1,'JP3'),(19.6,7,'M'),(22.1,7,'W'),
        (4.7,11.25,'TEN'),(11.5,11.25,'TBOOT'),(56,31,'RST'),(56.3,18.75,'BOOT'),
        (38,19.3,'RESCUE'),(47,19.3,'C'),(38,16.5,'ESP32S3'),(37,12,'USB'),
        (54,9.1,'3V3'),(58,9.1,'G'),(53.5,47.8,'U1'),(45,2.3,'U2'),(39,3,'F1'),
        (26,12.3,'D1'),(7,29,'G'),(7,16.3,'G'),(1,28.9,'1'),(1,44.7,'1'),(1,32,'VT')]
for y,s in zip([45.4,42.86,40.32,37.78,35.24,27,24.46,21.92,19.38],['G','BOOT','RX','TX','EN','MS','DI','DO','CK']):
    labels.append((6.75,y-.64,s))
labels += [(63,23,'JP5'),(69,29,'U3'),(76,20,'JP4'),(78,14,'18'),(84,14,'33'),
           (87,36,'1'),(90,23,'SOIC8'),(101,17,'SAVE'),(118,24,'OLED'),
           (114,13,'SD'),(117,14,'1'),(118,44,'1'),(75,5,'U5'),(85,5,'U6'),
           (64,1,'U4'),(90,18,'U7'),(75,24,'PWR')]
font=dict(re.findall(r'([A-Z0-9]):"([0-9A-E ]+)"',Path(__file__).with_name('silk.cjs').read_text().split('function label')[0]))
def silk():
    lines=[]
    for x,y,label in labels:
        for i,c in enumerate(label):
            for s in font[c].split():
                line=[(x+i*1.28+.41*(k%3),y+.32*(k//3)) for k in (int(a,16) for a in s)]
                lines.append(line)
    for x,y in [(28.30,7.7),(43.95,7.82),(32.95,49.45)]:
        lines.append([(x-.14,y),(x+.14,y)])
    for r in ['U3','U4','U5','U6','U7']:
        p=pads[r+'.1']
        x=p['x']-p['w']/2-.42
        lines.append([(x-.1,p['y']),(x+.1,p['y'])])
    clear=unary_union([shape(p,.13) for name,p in pads.items() if not name.startswith('@')])
    assert not (bad:=[line for line in lines if LineString(line).distance(clear)<=.08]),bad
    return lines
def pos(x,y):
    return f'X{round(x*1e6)}Y{round(y*1e6)}'
def gerber(func,layer=0):
    apertures={}; stream=[]
    def ap(w,h=None):
        key=f'R,{w:.5f}X{h:.5f}' if h else f'C,{w:.5f}'
        code=apertures.setdefault(key,len(apertures)+10)
        stream.append(f'D{code}*')
    def stroke(points,w):
        ap(w)
        for i,p in enumerate(points):stream.append(pos(*p)+('D01*' if i else 'D02*'))
    def flash(p,extra=0):
        x,y=p['x'],p['y']
        if p['slot']:
            d=p['slot']/2
            stroke([(x,y-d),(x,y+d)],p['w']+2*extra)
        else:
            ap(p['w']+2*extra,None if p['d'] else p['h']+2*extra)
            stream.append(pos(x,y)+'D03*')
    if layer in (2,3):
        n=G if layer==2 else V
        ap(W-.7,H-.7)
        stream.extend([pos(W/2,H/2)+'D03*','%LPC*%'])
        for p in pads.values():
            if p['d'] and p['net']!=n:flash(p,.16)
        stream.append('%LPD*%')
    elif layer in (1,4):
        for p in pads.values():
            if layer==1 or p['d']:flash(p)
        for z in traces:
            if z['layer']==layer:stroke(z['pts'],z['width'])
    elif 'Soldermask' in func:
        for key,p in pads.items():
            if not key.startswith('@') and ('Top' in func or p['d']):flash(p,.04)
    elif 'Paste' in func:
        for p in pads.values():
            if not p['d']:flash(p,-.04)
    elif 'Legend' in func:
        for line in silk():stroke(line,.16)
    else:stroke([(0,0),(W,0),(W,H),(0,H),(0,0)],.05)
    sign='Negative' if 'Soldermask' in func else 'Positive'
    meta=['G04 Rescue C*','%TF.FileFunction,'+func+'*%','%TF.FilePolarity,'+sign+'*%','%FSLAX46Y46*%','%MOMM*%','%LPD*%']
    return '\n'.join(meta+[f'%ADD{i}{s}*%' for s,i in apertures.items()]+['G01*']+stream+['M02*',''])
def drill():
    tools=sorted({p['d'] for p in pads.values() if p['d']})
    lines=['M48','; #@! TF.FileFunction,Plated,1,4,PTH','METRIC,TZ']
    lines.extend(f'T{i:02d}C{d:.4f}' for i,d in enumerate(tools,1))
    lines+=['%','G90','G05']
    for i,d in enumerate(tools,1):
        lines.append(f'T{i:02d}')
        for p in pads.values():
            if p['d']!=d:continue
            x,y,h=p['x'],p['y'],p['slot']/2
            lines.append(f'X{x:.4f}Y{y-h:.4f}'+(f'G85X{x:.4f}Y{y+h:.4f}' if h else ''))
    return '\n'.join(lines+['M30',''])
def build(root):
    report=drc()
    files={}
    for i,name in enumerate(['F_Cu','In1_GND','In2_3V3','B_Cu'],1):
        files[name+'.gbr']=gerber(f'Copper,L{i},'+['Top','Inr','Inr','Bot'][i-1],i)
    for n,f in [('F_Mask','Soldermask,Top'),('B_Mask','Soldermask,Bot'),('F_Silk','Legend,Top'),('Edge','Profile,NP'),('F_Paste','Paste,Top')]:
        files[n+'.gbr']=gerber(f)
    files['PTH.drl']=drill()
    fab=root/'fabrication'
    root.mkdir()
    fab.mkdir()
    for name,data in files.items():(fab/name).write_text(data,encoding='ascii',newline='\n')
    (root/'project.json').write_text(json.dumps(dict(width=W,height=H,parts=parts,pads=pads,traces=traces,labels=labels,report=report),indent=2),encoding='utf8')
    for name,rows in [('bom',parts),('pads',pads)]:
        with (root/(name+'.csv')).open('w',encoding='utf-8-sig',newline='') as f:
            w=csv.DictWriter(f,fieldnames=list(next(iter(rows.values()))))
            w.writeheader();w.writerows(rows.values())
    print(report)
if __name__=='__main__':build(Path(sys.argv[1]))
