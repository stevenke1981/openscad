// Build a self-contained RC filter project using a local agent binary.
const fs = require("node:fs");
const path = require("node:path");
const os = require("node:os");
const assert = require("node:assert/strict");
const {spawnSync} = require("node:child_process");
const [, , exe, target, input, ngspice] = process.argv;
assert.ok(exe && target, "node build-filter.cjs <openscad-agent> <new directory> [filterboard.json] [ngspice]");
const test = target === "--test";
const root = test ? fs.mkdtempSync(path.join(os.tmpdir(),"rc-board-")) : path.resolve(target);
if (!test) fs.mkdirSync(root);
function run(tool, args, rc = 0) {
  const proc = spawnSync(exe, ["--root",root,tool,"--input","-"], {
    encoding:"utf8",input:JSON.stringify(args),maxBuffer:8*1024*1024,timeout:60000,windowsHide:true
  });
  if (proc.error) throw proc.error;
  assert.equal(proc.status,rc,tool+" "+proc.stderr+" "+proc.stdout.slice(0,350));
  return JSON.parse(proc.stdout);
}
function save(name, source) {
  assert.equal(name,path.basename(name));
  fs.writeFileSync(path.join(root,name),source,{flag:"wx"});
}
function json(name, value) { save(name,JSON.stringify(value,null,2)+"\n"); }
function drillCheck(data,pads) {
  const tools = new Map(), hits = [];
  let size;
  for (const row of data.split(/\r?\n/)) {
    const tool = /^T(\d+)(?:C([\d.]+))?$/.exec(row);
    if (tool) {
      if(tool[2]) tools.set(tool[1],Number(tool[2]));
      else size=tools.get(tool[1]);
    }
    const hit = /^X([\d.]+)Y([\d.]+)$/.exec(row);
    if(hit) hits.push([+hit[1],+hit[2],size].join("/"));
  }
  assert.deepEqual(hits.sort(),pads.map(p=>[p.x,p.y,p.drill].join("/")).sort());
}
function preview(board, ink) {
  const pads=board.pads.map(p=>[p.x,p.y,p.diameter,p.drill]);
  const tracks=board.traces.map(t=>[t.layer,t.width,t.points]);
  return `// Dimensions in millimetres. Component bodies are assembly envelopes.
$fn=48;
board=[${board.width},${board.height},${board.thickness}];
pads=${JSON.stringify(pads)};
tracks=${JSON.stringify(tracks)};
ink=${JSON.stringify(ink)};
module drills(){
  for(p=pads) translate([p[0],p[1],-1]) cylinder(d=p[3],h=board.z+2);
}
color("#155D51") difference(){cube(board);drills();}
color("#DCA354") difference(){
 union(){
  for(p=pads) translate([p[0],p[1],-0.035]) cylinder(d=p[2],h=board.z+0.07);
  for(t=tracks) for(i=[1:len(t[2])-1]) hull()
   for(j=[i-1,i]) translate([t[2][j][0],t[2][j][1],t[0]==1?board.z:-0.035]) cylinder(d=t[1],h=0.035);
 }
 drills();
}
color("#F3F4E6") for(t=ink) for(i=[1:len(t[2])-1]) hull()
 for(j=[i-1,i]) translate([t[2][j][0],t[2][j][1],board.z+0.036]) cylinder(d=t[1],h=0.017);
if(is_undef(bare) || !bare) {
 for(x=[3,29]){
  color("#202636") translate([x-1.27,6.19,board.z+0.04]) cube([2.54,5.08,2.5]);
  for(y=[10,7.46])color("#E3B75E") translate([x-0.32,y-0.32,-2]) cube([0.64,0.64,12]);
 }
 color("#B8CAD8") for(x=[8,18]) translate([x,10,-1]) cylinder(d=0.5,h=4.3);
 color("#B8CAD8") translate([8,10,3.3]) rotate([0,90,0]) cylinder(d=0.5,h=10);
 color("#75C8D5") translate([9.9,10,3.3]) rotate([0,90,0]) cylinder(d=2.5,h=6.2);
 for(y=[5,10])color("#B8CAD8")translate([22.5,y,-1])cylinder(d=0.5,h=4);
 color("#E99B33") translate([20.9,4.3,2.0]) cube([3.2,6.4,6.3]);
}
`;
}
function sweep(cutoffHz, voltageAtCutoff) {
  // The circuit is generated from numeric values only. Ignore user startup files.
  const proc=spawnSync(ngspice,["-n","-b","-r","ac.raw","filter.cir"], {
    cwd:root,env:{...process.env,SPICE_ASCIIRAWFILE:"1"},encoding:"utf8",windowsHide:true,timeout:30000
  });
  if(proc.error)throw proc.error;
  assert.equal(proc.status,0,proc.stderr+proc.stdout);
  const raw=path.join(root,"ac.raw");
  const [header,values]=fs.readFileSync(raw,"utf8").split(/Values:\s*/);
  assert.match(header,/2\s+v\(out\)\s+voltage/i);
  const lines=values.trim().split(/\r?\n/).map(x=>x.trim()).filter(Boolean);
  assert.equal(lines.length,81*4);
  const csv=["frequency_Hz,real,imaginary,gain_dB,phase_deg"];
  let maxError=0;
  for(let i=0;i<81;i++){
    const [index,freq]=lines[4*i].split(/\s+/);
    const hz=Number(freq.split(",")[0]), x=hz/cutoffHz;
    assert.equal(Number(index),i);
    assert.ok(Math.abs(Math.log10(x)-(i-40)/20)<1e-9);
    const [a,b]=lines[4*i+2].split(",").map(Number);
    const error=Math.hypot(a-1/(1+x*x),b+x/(1+x*x));
    assert.ok(error<1e-9,"AC mismatch at "+hz+" Hz");
    maxError=Math.max(maxError,error);
    if(i===40)assert.ok(Math.hypot(a-voltageAtCutoff.real,b-voltageAtCutoff.imag)<1e-9);
    csv.push([hz,a,b,20*Math.log10(Math.hypot(a,b)),Math.atan2(b,a)*180/Math.PI].join(","));
  }
  save("ac.csv",csv.join("\n")+"\n");
  fs.unlinkSync(raw);
  return {points:81,maxComplexError:maxError};
}
function build() {
  const request=JSON.parse(fs.readFileSync(input || path.join(__dirname,"filterboard.json"),"utf8"));
  const result=run("filterboard",request);
  assert.equal(result.valid,true);
  const {board,files,components,cutoffHz,voltageAtCutoff}=result;
  const [source,r,c]=components;
  assert.ok(Math.abs(2*Math.PI*r.value*c.value*cutoffHz-1)<1e-10);
  assert.ok(Math.abs(voltageAtCutoff.phase+45)<1e-6);
  const fab=path.join(root,"fabrication");
  fs.mkdirSync(fab);
  const reports={};
  const functions={"F_Cu.gbr":"Copper,L1,Top","B_Cu.gbr":"Copper,L2,Bot","F_Mask.gbr":"Soldermask,Top",
    "B_Mask.gbr":"Soldermask,Bot","F_Silk.gbr":"Legend,Top","Edge.gbr":"Profile,NP"};
  for(const [name,fileFunction] of Object.entries(functions)){
    fs.writeFileSync(path.join(fab,name),files[name],{flag:"wx"});
    const gerber=fs.readFileSync(path.join(fab,name),"utf8");
    const report=run("cam",{gerber,reference:files[name],fileFunction});
    assert.ok(report.valid && report.compared);
    if (name.endsWith("_Cu.gbr")) {
      assert.ok(report.artwork.flashes.every(p=>p.shape==="C" && p.polarity==="dark" && p.hole===0));
      // Gerber 4.6 represents lengths in integer nanometres.
      const mm=x=>Math.round(x*1e6)/1e6;
      assert.deepEqual(report.artwork.flashes.map(({x,y,diameter})=>({x,y,diameter})),board.pads.map(({x,y,diameter})=>({x:mm(x),y:mm(y),diameter:mm(diameter)})));
      const layer=name==="F_Cu.gbr"?1:2;
      assert.ok(report.artwork.strokes.every(t=>t.aperture.shape==="C" && t.polarity==="dark"));
      assert.deepEqual(report.artwork.strokes.map(({points,width})=>({points,width})),board.traces.filter(t=>t.layer===layer).map(({points,width})=>({points:points.map(p=>p.map(mm)),width:mm(width)})));
    }
    reports[name]={fileFunction,objects:report.objectCount,matched:true};
  }
  const drill=path.join(fab,"PTH.drl");
  fs.writeFileSync(drill,files["PTH.drl"],{flag:"wx"});
  drillCheck(fs.readFileSync(drill,"utf8"),board.pads);
  for(const file of ["bom.csv","placement.csv","filter.cir"])save(file,files[file]);
  const manufacturing=run("dfm",{board});
  assert.ok(manufacturing.valid && manufacturing.holeCount===8);
  json("request.json",request);
  json("board.json",board);
  json("netlist.json",{components});
  json("verification.json",{cutoffHz,voltageAtCutoff,inputV:source.value,checks:manufacturing.checks,
    ngspice:ngspice ? sweep(cutoffHz, voltageAtCutoff) : null,
    drillHits:8,cam:reports,assumptions:["Ideal voltage source","No load","Nominal components"]});
  const reroute={board,ripup:["track_IN"],locked:["track_OUT","track_GND"],grid:0.5,width:board.traces[0].width,
    diameter:0.7,drill:0.3,maxRipupPasses:2};
  const rerouted=run("wholeboard",reroute);
  assert.ok(rerouted.valid && !rerouted.report.rolledBack);
  for(const id of reroute.locked)assert.deepEqual(rerouted.board.traces.find(t=>t.id===id),board.traces.find(t=>t.id===id));
  json("reroute.json",reroute);
  json("rerouted-preview.json",rerouted);
  const ink=run("cam",{gerber:files["F_Silk.gbr"]}).artwork.strokes.map(s=>[1,s.width,s.points]);
  save("filter.scad",preview(board,ink));
  save("assembly.svg",require("./filter-sheet.cjs")(result));
  if(test) {
    const broken=files["F_Cu.gbr"].replace("M02*","");
    assert.equal(run("cam",{gerber:broken},3).valid,false);
    assert.equal(run("filterboard",request).files["PTH.drl"],files["PTH.drl"]);
  }
  console.log(JSON.stringify({cutoffHz,camLayers:Object.keys(reports).length,drillHits:8,valid:true}));
}
try { build(); } finally { if(test) fs.rmSync(root,{recursive:true,force:true}); }
