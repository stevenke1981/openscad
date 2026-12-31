// Nominal component envelopes. Run in the Rescue C output directory.
const fs=require("fs"),{parts,pads}=JSON.parse(fs.readFileSync("project.json"));
const code=['// Rescue C, mm. Nominal envelopes only.','mode="uart"; // [uart,jtag,nor,open]','$fn=28;',
 'module b(x,y,z,w,l,h,c){color(c)translate([x-w/2,y-l/2,z])cube([w,l,h]);}',
 'module p(x,y,z,d,h,c){color(c)translate([x,y,z])cylinder(d=d,h=h);}',
 'module m(x,y,z,s,t){color("white")translate([x,y,z])linear_extrude(.03)text(t,size=s,halign="center");}',
 'difference(){b(70,25,0,140,50,1.6,"#075751");'];
const add=s=>code.push(s);
for(const q of Object.values(pads))if(q.d){
 add('hull(){');
 for(const sign of [-1,1])add('p('+[q.x,q.y+sign*q.slot/2,-.1,q.d,2] +',"silver");');
 add('}');
}
add('}');
for(const [k,q] of Object.entries(pads)){
 if(k.startsWith('@'))continue;
 if(!q.d)add('b('+[q.x,q.y,1.6,q.w,q.h,.12]+',"silver");');
 else if(!k.startsWith("J3.")){
   add('p('+[q.x,q.y,1.6,q.w,.12]+',"gold");');
   add('b('+[q.x,q.y,-.6,.64,.64,k.startsWith("SW")?2.6:10]+',"gold");');
 }
}
for(const {ref:r,x,y,w,h} of Object.values(parts)){
 if(["U1","J3","X1","SD1","DS1"].includes(r))continue;
 if(r.startsWith("SW")){
   add('b('+[x,y,1.7,6,6,3.5]+',"silver");p('+[x,y,5.2,3.2,1.7]+',"#182433");');
   add('m('+[x,y-5.0,1.62,1.0]+',"'+parts[r].value+'");');
 }else{
   const c=r[0]==="C"?"#cb9561":r==="F1"?"#99cd64":"#192635";
   add('b('+[x,y,1.72,w*.88,h*.86,r.startsWith("J")||r.startsWith("TP")?2.5:.95]+',"'+c+'");');
 }
}
add(`
b(43,43.25,1.72,18,25.5,.85,"#122833");
b(43,40.3,2.57,16,18.5,2.3,"#a7b6c3");
m(43,41,4.87,1.85,"ESP32-S3");
m(43,37.5,4.87,1.35,"WROOM-1");
for(i=[0:7]){
 b(35.6+i*1.8,53,2.58,.26,4,.08,"gold");
 b(36.5+i*1.8,i%2?51:55,2.58,2,.26,.08,"gold");
}
b(30,2.1,1.6,9.5,9.2,3.45,"silver");
b(30,-2.56,2.1,8.5,.15,2.45,"#192932");
b(30,-2.67,3.1,6.5,.2,.55,"#667781");
m(45,20,1.62,2.1,"RESCUE   C");
m(45,16,1.62,1.35,"UART   JTAG   SWD");
m(22.4,45.6,1.62,1.25,"JP1");
m(20,29.7,1.62,1.25,"JP2");
m(21.27,6.7,1.62,1.25,"M  W");
b(96,35,1.7,23.7,25.7,11,"#20343d");
b(96,35,12.7,18,22,2,"#111f2d");
b(96,35,14.7,11,12,.5,"#3a5259");
m(96,34.4,15.22,1.5,"SOIC8");
p(89,43,14.7,.6,.2,"gold");
for(i=[0:3])for(x=[89,103])b(x,38.81-2.54*i,14.71,1.8,1.1,.45,"gold");
b(124,34.5,8,27.5,26.5,1.4,"#163858");
b(124,33,9.4,25,17,1.6,"#071626");
m(124,33.3,11,2.25,"RESCUE  C");
m(124,29.6,11,1.4,"USB   /   SPI");
b(124,10,8,25.6,17.6,1.4,"#163858");
b(124,8,9.4,15,13,1.8,"silver");
b(124,2,10,11,3,.9,"#222a36");
m(124,8,11.2,1.4,"microSD");
m(75,17,1.62,1.2,"1V8");m(87,17,1.62,1.2,"3V3");
m(72,27,1.62,1.3,"TXU0304");
if(mode!="open")for(j=[0:3])
 b(15.07,(mode=="uart"?42.86:27)-j*2.54,4.2,5,2.4,5.6,"#df9038");
if(mode=="nor")b(20,10.73,4.2,2.4,5,5.6,"#df9038");
`);
fs.writeFileSync("assembly.scad",code.join("\n"),{flag:"wx"});
