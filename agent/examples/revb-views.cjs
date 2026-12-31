// P4 Rev B assembly drawing and CAM layers, in millimetres from the board origin.
const ink="#103942", teal="#087967";
function land(x,y,w,h,fill){
  return `<rect x="${x-w/2}" y="${y-h/2}" width="${w}" height="${h}" rx="${Math.min(w,h)/2}" fill="${fill}"/>`;
}
function pads(d){
  return d.board.pads.map(p=>land(p.x,p.y,p.diameter,p.landHeight??p.diameter,"#ffd28b")+
    land(p.x,p.y,...(p.slot??[p.drill,p.drill]),"#102432")).join("")+
    d.mounts.map(p=>land(p.x,p.y,p.drill,p.drill,"#102432")).join("");
}
const text=(x,y,s,size=20,color=ink,anchor="start",weight=400)=>
  `<text x="${x}" y="${y}" font-size="${size}" text-anchor="${anchor}" fill="${color}" font-weight="${weight}">${s}</text>`;
const start=h=>`<svg xmlns="http://www.w3.org/2000/svg" width="1560" height="${h}" viewBox="0 0 1560 ${h}" font-family="Arial,sans-serif">
<rect width="1560" height="${h}" fill="#faf9f3"/>`;
exports.plane=(d,c)=>{
  const info=d.manufacturing.planes.find(q=>c.fileFunction.startsWith("Copper,L"+q.layer+","));
  return start(840)+text(60,64,"P4 REV B    /    L"+info.layer+"   ·   "+info.net,32,ink,"start",700)+
   text(1500,62,info.areaMm2.toFixed(2)+" mm²    /    "+info.thermals+" thermal reliefs",24,ink,"end")+
   `<g transform="translate(60 750) scale(18 -18)"><rect width="80" height="36" fill="#132e40"/>
   <path fill="${info.layer===2?"#50b8d8":"#b38feb"}" d="${c.regions.map(poly=>"M"+poly.map(p=>p.join(" ")).join("L")+"Z").join("")}"/>`+
   pads(d)+"</g>"+text(60,802,"X2 readback    /    "+info.regions+" regions    /    Top view")+"</svg>";
};
function chart(rows,x,y,w,h,col,lo,hi,color){
  const points=rows.map(r=>[x+r[0]/rows.at(-1)[0]*w,y+h-h*(r[col]-lo)/(hi-lo)].join(",")).join(" ");
  return `<path d="M${x} ${y}v${h}h${w}" stroke="#95acaf" stroke-width="2" fill="none"/>
      <polyline points="${points}" stroke="${color}" stroke-width="4" fill="none"/>`+
      text(x-10,y+6,hi.toFixed(1),18,ink,"end")+text(x-10,y+h,lo.toFixed(1),18,ink,"end");
}
exports.sheet=d=>{
  const {board,power:p,thermal:h,transient:t}=d;
  const labels=[["J1  USB-C",11,23],["5V",19,30],["3V3",51,31],["GND",61,31],
   ["R2",4.5,10],["R3",17,8],["F1",22.5,12.5],["D2",34,12.5],["D3",31,26.5],
   ["C1",42.5,26],["C2",49.5,26],["U1",47.46,14],["R1",60,8],
   ["D1",61,15.77],["A",67.7,14.5],["K",68.5,18.05],["J2",73,22.5],["+",76,19.27],["−",76,16.73]];
  return start(1230)+text(60,51,"OPENSCAD   /   EDA STUDIO",21,teal,"start",700)+
    text(60,116,"USB-C power board",54,ink,"start",700)+text(1500,52,"P4    /    REV B",22,teal,"end",700)+
    text(1500,111,p.inputV+" V    →    3.3 V",36,ink,"end",700)+
    `<g transform="translate(60 796) scale(18 -18)">
    <rect width="80" height="36" fill="#104945" stroke="#083533" stroke-width=".25"/>
    ${d.mounts.map(q=>`<circle cx="${q.x}" cy="${q.y}" r="3.5" stroke-dasharray=".4 .25" stroke-width=".08" stroke="#86bfb4" fill="none"/>`).join("")}
    ${board.traces.map(q=>`<polyline points="${q.points.map(pt=>pt.join(",")).join(" ")}" stroke="${q.layer===1?"#34e3c3":"#ffae6c"}" fill="none" stroke-width="${q.width}" stroke-linecap="round" stroke-linejoin="round"/>`).join("")}
    ${d.parts.filter(q=>!q.ref.startsWith("TP")).map(({box:[x,y,w,v],ref})=>`<rect x="${x-w/2}" y="${y-v/2}" width="${w}" height="${v}" rx="${ref==="D1"?2:.2}" fill="none" stroke="#d2ebdd" stroke-width=".11"/>`).join("")}
    <path d="M36 14.6v2.8 M28.4 21.2v3.6 M44.1 15.4H50.8 M63.5 18.15h3" stroke="#fff7cd" stroke-width=".29"/>
    ${pads(d)}</g>`+
    labels.map(([s,x,y])=>text(60+18*x,803-18*y,s,22,"#f4f1d9","middle",700)).join("")+
    text(60,844,"L1   VBUS / VIN / 3V3",22,teal,"start",700)+text(355,844,"L2   GND",22,"#34789a","start",700)+
    text(550,844,"L3   3V3",22,"#8957a7","start",700)+text(735,844,"L4   Return",22,"#b65415","start",700)+
    text(1500,844,`80 × 36 × ${board.thickness} mm    /    4 × M3    /    8 plated slots`,21,ink,"end")+
    '<path d="M60 876H1500 M60 1160H1500 M540 904V1135 M1030 904V1135" stroke="#99b4b1" stroke-width="2"/>'+
    text(60,931,"INPUT PROTECTION",21,teal,"start",700)+
    ["J1     Vertical USB-C   /   CC1, CC2  5.1 kΩ","F1     MF-R025   /   250 mA hold at 23 °C",
      "D2    1N5817   /   reverse feed isolation","D3    P6KE6.8A   /   fused rail to GND"].map((s,i)=>text(60,977+i*42,s,21)).join("")+
    text(585,931,"OUTPUT   /   V",21,teal,"start",700)+text(980,931,p.outputV.toFixed(4)+" V",23,ink,"end",700)+
    chart(t.samples,628,965,350,108,2,0,3.6,"#087967")+text(586,1123,"0–1500 µs   /   "+p.loadMa+" mA step at 1 ms",20)+
    text(1074,931,"JUNCTION   /   °C",21,teal,"start",700)+text(1500,931,h.steadyJunctionC.toFixed(2)+" °C",23,ink,"end",700)+
    chart(h.samples,1138,965,360,108,1,h.ambientC,h.ambientC+Math.ceil(h.riseC),"#ad571a")+
    text(1074,1123,"0–180 s   /   "+p.ldoLossMw.toFixed(2)+" mW   /   92 °C/W",20)+
    text(60,1204,"J2.1  3V3    •    J2.2  GND    /    Top view    /    Diode bars mark cathodes",20)+
    text(1500,1204,"Behavioural model    /    Prototype",20,ink,"end")+"</svg>";
};
exports.scad=(d,ink)=>{
  const b=d.board;
  return `// P4 Rev B preview. Use the OCCT STEP file for solid exchange.
showCase=false;
showLid=false;
bare=false;
$fn=32;
t=${b.thickness};
pads=${JSON.stringify(b.pads.map(p=>[p.x,p.y,p.diameter,p.landHeight??p.diameter,...(p.slot??[p.drill,p.drill]),p.name.split(".")[0]]))};
mounts=${JSON.stringify(d.mounts.map(p=>[p.x,p.y,p.drill]))};
parts=${JSON.stringify(d.parts.map(p=>[p.ref,...p.box]))};
walls=${JSON.stringify(d.caseFit.walls)};
ink=${JSON.stringify(ink.map(p=>[p.width,p.points]))};
tracks=${JSON.stringify(b.traces.filter(t=>t.layer===1).map(p=>[p.width,p.points]))};
module capsule(w,h,z){
  hull()for(k=[-1,1])translate([k*max(0,w-h)/2,k*max(0,h-w)/2,0])cylinder(d=min(w,h),h=z);
}
module cuts(){
  for(m=mounts)translate([m[0],m[1],-.2]) cylinder(d=m[2],h=t+.4);
  for(p=pads)translate([p[0],p[1],-.2])capsule(p[4],p[5],t+.4);
}
module paths(data){
  for(q=data)for(i=[1:len(q[1])-1])hull()for(j=[i-1,i])
    translate([q[1][j].x,q[1][j].y,0])cylinder(d=q[0],h=.02,$fn=12);
}
color("#0d6358")difference(){cube([80,36,t]);cuts();}
color("#26847a")difference(){translate([0,0,t])paths(tracks);cuts();}
color("#f5c474")difference(){
 union()for(p=pads)translate([p[0],p[1],-.04])capsule(p[2],p[3],t+.08);
 cuts();
}
color("#fff5d3")translate([0,0,t+.05])paths(ink);
module horizontal(d,l,start){
 translate([start,0,0])rotate([0,90,0])cylinder(d=d,h=l);
}
if(!bare) {
 for(p=pads)if(p[6]!="J1" && p[6]!="TP1" && p[6]!="TP2" && p[6]!="TP3")
   translate([p[0],p[1],-1.5])
   if(p[6]=="J2")color("#e1b46b")translate([-.32,-.32,0])cube([.64,.64,t+11.5]);
   else color("#b6c5cf")cylinder(d=.5,h=t+(p[6]=="F1"?7:3.5));
 for(p=parts)translate([p[1],p[2],t]){
  if(p[0]=="J1"){
   color("#222b36")translate([0,0,.75])cube([11.4,5.6,1.5],center=true);
   color("#283442")translate([0,0,1.5])capsule(10.55,5.05,3.3);
   color("#b5c1cf")translate([0,0,4.8])difference(){
     capsule(8.94,3.16,2.05);translate([0,0,-.1])capsule(8.5,2.7,2.3);}
   color("#151a22")translate([-3.2,-.30,4.8])cube([6.4,.6,1.8]);
  }
  if(p[0]=="J2")color("#24303c")translate([-1.27,-2.54,.08])cube([2.54,5.08,2.54]);
  if(p[0]=="F1")color("#e7a328")translate([0,1.55,9])rotate([90,0,0])cylinder(d=7.4,h=3.1);
  if(p[0]=="U1")color("#242d37")translate([0,0,2])intersection(){
   cylinder(d=5.1,h=5);translate([-3,-1.7,0])cube([6,5,5]);}
  if(p[0]=="D1")color("#ec4232")translate([0,0,.5])union(){
   cylinder(d=3.8,h=.6);cylinder(d=3,h=4);translate([0,0,4])sphere(d=3);}
  if(p[0]=="C1" || p[0]=="C2")color("#d48327")translate([0,0,3.25])cube([4.5,2.6,5.5],center=true);
  if(p[0][0]=="R")rotate([0,0,p[0]=="R1"?0:90])translate([0,0,1.7]){
   color("#adbdc9")horizontal(.5,10,-5);
   color("#9cced4")horizontal(2.6,6.5,-3.25);
  }
  if(p[0]=="D2" || p[0]=="D3")let(k=p[0]=="D2",w=k?10:12)translate([0,0,p[5]-p[4]/2]){
   color("#b4c6d0")horizontal(.8,w,-w/2);
   color("#262c33")horizontal(p[4],p[3],-p[3]/2);
   color("#bcc5c4")horizontal(p[4]+.06,.6,k?1.5:-3);
  }
 }
}
if(showCase) for(i=[0:len(walls)-1])if(i!=1 || showLid)
 let(a=walls[i])color([.34,.47,.57,.42])difference(){
 translate([a[0],a[1],a[2]])cube([a[3],a[4],a[5]]);
 if(i==1)translate([3,13,a[2]-.2])cube([16,10,2.4]);
 }
`;
};
