// Views of the validated carrier. Coordinates use the board origin, except SVG text.
const metals=["#45e4c3","#53a9ed","#b785ed","#ffae68"];
function holes(d) {
  return [...d.board.pads,...d.mounts].map(p=>`<circle cx="${p.x}" cy="${p.y}" r="${p.drill/2}" fill="#081c29" stroke="#a6b8ae" stroke-width=".06"/>`).join("");
}
function pads(d){
  return d.board.pads.map(p=>`<circle cx="${p.x}" cy="${p.y}" r="${p.diameter/2}" fill="#f9cf85"><title>${p.name} / ${p.net}</title></circle>`).join("");
}
exports.plane=(d,c)=>{
  const info=d.manufacturing.planes.find(q=>c.fileFunction.startsWith("Copper,L"+q.layer+","));
  return `<svg xmlns="http://www.w3.org/2000/svg" width="1250" height="880" viewBox="0 0 1250 880">
  <rect width="1250" height="880" fill="#f7f6f1"/>
  <g font-family="Arial" fill="#143744"><text x="65" y="54" font-size="32" font-weight="bold">P4   /   L${info.layer}   ·   ${info.net} plane</text>
  <text x="1185" y="52" text-anchor="end" font-size="22">${info.areaMm2.toFixed(2)} mm²     /     ${info.thermals} thermal reliefs</text>
  <text x="65" y="847" font-size="20">Gerber X2 readback     /     Top view     /     ${info.regions} copper regions</text></g>
  <g transform="translate(65 804) scale(20 -20)"><rect width="56" height="36" fill="#102936"/>
  <path fill="${metals[info.layer-1]}" d="${c.regions.map(poly=>"M"+poly.map(p=>p.join(" ")).join("L")+"Z").join("")}"/>
  ${pads(d)}${holes(d)}</g></svg>`;
};
exports.sheet=d=>{
  const {board,power}=d;
  const texts=[
    ["J1",4.9,24],["USB-C",4.9,17.8],["5V",17,31],["3V3",27,31],["GND",37,31],
    ["U1",23.46,14],["C1",18.85,25.35],["C2",28.4,25.35],["R1",36,8],
    ["D1",37,15.77],["J2",49,22.35],["+",52,19.27],["−",52,16.73]
  ];
  const r=d.parts.find(p=>p.ref==="R1").ohms;
  return `<svg xmlns="http://www.w3.org/2000/svg" width="1560" height="950" viewBox="0 0 1560 950">
  <rect width="1560" height="950" fill="#f8f7f1"/>
  <g font-family="Arial, sans-serif" fill="#103540">
  <g font-weight="bold">
  <text x="60" y="53" fill="#137767" font-size="19" letter-spacing="3">OPENSCAD    /    EDA STUDIO</text>
  <text x="60" y="122" font-size="54">USB-C power board</text>
  <text x="1500" y="55" text-anchor="end" font-size="19" letter-spacing="3">P4    /    REV A</text>
  <text x="1500" y="115" text-anchor="end" font-size="34">${power.inputV} V  →  3.3 V</text></g>
  <path d="M60 149H1500 M60 875H1500 M1071 182V835" stroke="#9cb1ac" stroke-width="2"/>
  <g transform="translate(60 795) scale(17 -17)">
    <rect width="56" height="36" fill="#0c4846" stroke="#0a3737" stroke-width=".25"/>
    <rect x=".65" y=".65" width="54.7" height="34.7" fill="none" stroke="#27706c" stroke-width=".09"/>
    ${d.mounts.map(p=>`<circle cx="${p.x}" cy="${p.y}" r="3.5" fill="none" stroke="#87ad9f" stroke-width=".08" stroke-dasharray=".32 .24"/>`).join("")}
    ${board.traces.map(t=>`<polyline points="${t.points.map(p=>p.join(",")).join(" ")}" fill="none" stroke="${metals[t.layer-1]}" stroke-width="${t.width}" stroke-linejoin="round" stroke-linecap="round"/>`).join("")}
    ${d.parts.filter(p=>!p.ref.startsWith("TP")).map(({box:[x,y,w,h],ref})=>`<rect x="${x-w/2}" y="${y-h/2}" width="${w}" height="${h}" rx="${ref==="D1"?2:.12}" fill="none" stroke="#c6dcd0" stroke-width=".1"/>`).join("")}
    <path d="M20.2 15.4H26.7 M39.5 18.15H42.5 M0 14H2V22H0" fill="none" stroke="#e5ead6" stroke-width=".14"/>
    ${pads(d)}${holes(d)}
  </g>
  <g text-anchor="middle" font-size="21" fill="#f4f1d9" font-weight="bold">
    ${texts.map(([t,x,y])=>`<text x="${60+17*x}" y="${795-17*y+7}">${t}</text>`).join("")}
  </g>
  <g font-size="20">
   ${["L1   Power / LED","L2   GND plane","L3   3V3 plane","L4   Return"].map((t,i)=>`<rect x="${60+i*244}" y="830" width="30" height="9" fill="${["#139783","#3889c8","#965eca","#de802f"][i]}"/><text x="${101+i*244}" y="842">${t}</text>`).join("")}
  </g>
  <g fill="#12766a" font-size="18" font-weight="bold" letter-spacing="2">
    <text x="1110" y="202">POWER PATH</text><text x="1110" y="499">DC OPERATING POINT</text>
    <text x="1110" y="732">PROBE POINTS</text>
  </g>
  <g fill="none" stroke="#103540" stroke-width="3">
   <path d="M1118 282H1224 M1364 282H1486 M1294 317V407 M1118 407H1486 M1170 282V332 M1155 332H1185 M1155 341H1185 M1170 341V407 M1393 282V332 M1378 332H1408 M1378 341H1408 M1393 341V407 M1455 282V306 M1455 338V360 M1455 376V407 M1441 376H1469"/>
   <rect x="1224" y="248" width="140" height="69"/>
   <rect x="1447" y="306" width="16" height="32"/><path d="M1444 360H1466L1455 376Z" fill="#dc5540"/>
   <path d="M1437 362l-12 -8m0 7v-7h7 M1437 375l-12 -8m0 7v-7h7" stroke-width="2"/>
   <path d="M1294 407V422 M1277 422H1311 M1283 429H1305 M1289 436H1299"/>
   ${[1118,1170,1393,1455,1486].map(x=>`<circle cx="${x}" cy="282" r="4" fill="#103540"/>`).join("")}
  </g>
  <g font-size="18"><text x="1110" y="260">VBUS</text><text x="1448" y="260">3V3</text>
  <text x="1294" y="278" text-anchor="middle" font-weight="bold">U1</text><text x="1294" y="302" text-anchor="middle">MCP1700</text>
  <text x="1122" y="337">C1</text><text x="1345" y="337">C2</text><text x="1471" y="327">R1</text><text x="1471" y="376">D1</text>
  <text x="1110" y="462">C1, C2   2.2 µF      /      R1   ${r} Ω</text></g>
  ${[["External load",power.loadMa+" mA"],["Output",power.outputV.toFixed(4)+" V"],["LED current",power.ledMa.toFixed(3)+" mA"],["LDO loss",power.ldoLossMw.toFixed(2)+" mW"]].map(([k,v],i)=>`<text x="1110" y="${542+i*42}" font-size="22">${k}</text><text x="1500" y="${542+i*42}" font-weight="bold" font-size="23" text-anchor="end">${v}</text>`).join("")}
  <path d="M1110 697H1500" stroke="#9cb1ac"/>
  <g font-size="21"><text x="1110" y="779">TP1   5V</text><text x="1245" y="779">TP2   3V3</text><text x="1386" y="779">TP3   GND</text>
  <text x="1110" y="830">J2.1   3V3      /      J2.2   GND</text>
  <text x="60" y="918">56 × 36 × 1.6 mm     /     24 plated holes     /     4 × M3</text>
  <text x="1500" y="918" text-anchor="end">Top view    ·    Nominal DC model</text></g>
  </g></svg>`;
};
exports.scad=(d,ink)=>{
  const {board:b}=d;
  const rows=b.pads.map(p=>[p.x,p.y,p.diameter,p.drill,p.name.split(".")[0]]);
  const traces=b.traces.map(t=>[t.layer,t.width,t.points]);
  const parts=d.parts.map(p=>[p.ref,...p.box]);
  return `// P4 assembly preview. Set showCase, showLid or bare in OpenSCAD.
showCase=false;
showLid=false;
bare=false;
$fn=40;
board=[${b.width},${b.height},${b.thickness}];
pads=${JSON.stringify(rows)};
mounts=${JSON.stringify(d.mounts.map(p=>[p.x,p.y,p.drill]))};
traces=${JSON.stringify(traces)};
ink=${JSON.stringify(ink.map(t=>[1,t.width,t.points]))};
walls=${JSON.stringify(d.caseFit.walls)};
parts=${JSON.stringify(parts)};
t=board.z;
module holes(){
 for(p=pads)translate([p[0],p[1],-.2])cylinder(d=p[3],h=t+.4);
 for(m=mounts)translate([m[0],m[1],-.2])cylinder(d=m[2],h=t+.4);
}
module strokes(paths,z,thickness){
 for(p=paths)for(i=[1:len(p[2])-1])hull()for(j=[i-1,i])
   translate([p[2][j][0],p[2][j][1],p[0]==1?z:-thickness])cylinder(d=p[1],h=thickness);
}
color("#0D6156")difference(){cube(board);holes();}
color("#288879")difference(){strokes(traces,t,.025);holes();}
color("#F6BC60")difference(){
 union()for(p=pads)translate([p[0],p[1],-.038])cylinder(d=p[2],h=t+.076);
 holes();
}
color("#F4F1D9")strokes(ink,t+.039,.015);
module pin(x,y,len){
 color("#E6B65C")translate([x-.32,y-.32,-2])cube([.64,.64,len]);
}
module port(width,height,depth){
 hull() for(y=[-1,1])translate([0,y*(width-height)/2,0])
 rotate([0,90,0])cylinder(d=height,h=depth);
}
if(!bare){
 for(p=pads) {
  if(p[4]=="J1" || p[4]=="J2")pin(p[0],p[1],p[4]=="J1"?8:13.5);
  else if(p[4]!="TP1" && p[4]!="TP2" && p[4]!="TP3")
    color("#B5C1CC")translate([p[0],p[1],-1.3])cylinder(d=.48,h=4.9);
 }
 // Breakout board front edge faces -X. Two CC resistors are on the module.
 color("#171F29")translate([9.23,7.84,t+.04])cube([2.54,20.32,2.5]);
 color("#254780")difference(){
  translate([-1.1,7.8,t+2.54])cube([14.2,20.4,1.6]);
  for(y=[10.38,25.62])translate([1.6,y,t+2])cylinder(d=2.5,h=3);
 }
 for(p=pads)if(p[4]=="J1")color("#E4BB79")translate([p[0],p[1],t+4.14])cylinder(d=1.88,h=.18);
 translate([-1.1,18,t+5.82]){
  color("#B5C3CE")difference(){port(9,3.35,7.6);translate([-.05,0,0])port(8.4,2.75,7.15);}
  color("#213342")translate([.7,-3.2,-.31])cube([6.8,6.4,.62]);
 }
 for(y=[9.1,10.3])color("#CBD0CE")translate([6.1,y,t+4.14])cube([1.6,.75,.55]);
 for(p=parts)translate([p[1],p[2],t]){
  if(p[0]=="U1")color("#26303C")translate([0,0,1.7])intersection(){
   cylinder(d=5.1,h=5);translate([-3,-1.72,0])cube([6,3.92,5]);}
  if(p[0]=="C1" || p[0]=="C2")color("#E0A348")translate([0,0,3.1])cube([4.4,2.4,5.1],center=true);
  if(p[0]=="J2")color("#1F2733")translate([0,0,1.3])cube([2.54,5.08,2.5],center=true);
  if(p[0]=="R1"){
   color("#BBC8D3")translate([-5,0,1.5])rotate([0,90,0])cylinder(d=.48,h=10);
   color("#90CFDC")translate([-3.15,0,1.5])rotate([0,90,0])cylinder(d=2.45,h=6.3);
  }
  if(p[0]=="D1") {
   color("#8F2923")translate([0,0,.35])cylinder(d=3.75,h=.65);
   color("#E83829")translate([0,0,1])union(){cylinder(d=3,h=3);translate([0,0,3])sphere(d=3);}
  }
 }
}
if(showCase)for(i=[0:len(walls)-1])if(i!=1 || showLid)
 let(p=walls[i])color([.30,.42,.54,.4])translate([p[0],p[1],p[2]])cube([p[3],p[4],p[5]]);
`;
};
