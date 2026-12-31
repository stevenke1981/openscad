// Rebuild the USB-C carrier in a fresh directory. Never consume file names from a bundle.
const fs = require("node:fs");
const path = require("node:path");
const os = require("node:os");
const {spawnSync} = require("node:child_process");
const assert = require("node:assert/strict");

const [, , cli, target, source, simulator] = process.argv;
assert(cli && target, "node build-power.cjs <agent> <new directory> [powerboard.json] [ngspice]");
const testing = target === "--test";
const root = testing ? fs.mkdtempSync(path.join(os.tmpdir(), "power-")) : path.resolve(target);
if (!testing) fs.mkdirSync(root);
function save(name, data) {
  fs.writeFileSync(path.join(root, name), typeof data==="string" ? data : JSON.stringify(data,null,2)+"\n", {flag:"wx"});
}
function call(tool, args, code=0) {
  const p=spawnSync(cli,["--root",root,tool,"--input","-"],{
    windowsHide:true,timeout:60000,maxBuffer:16*1024*1024,encoding:"utf8",input:JSON.stringify(args)
  });
  if(p.error)throw p.error;
  assert.equal(p.status,code,tool+" "+p.stderr+" "+p.stdout.slice(0,180));
  return JSON.parse(p.stdout);
}
function drill(data, expected) {
  const tools=new Map(), hits=[];
  let tool;
  const lines=data.trim().split(/\r?\n/);
  assert(lines.includes("METRIC,TZ") && lines.at(-1)==="M30");
  for(const line of lines) {
    let m=line.match(/^T(\d+)C([\d.]+)$/);
    if(m)tools.set(m[1],Number(m[2]));
    m=line.match(/^T(\d+)$/);
    if(m)tool=tools.get(m[1]);
    m=line.match(/^X([\d.]+)Y([\d.]+)G85X([\d.]+)Y([\d.]+)$/);
    if(m){
      const [x,y,u,v]=m.slice(1).map(Number);
      const h=expected[hits.length];
      assert.deepEqual([Math.abs(x-u)+tool,Math.abs(y-v)+tool].map(n=>+n.toFixed(6)),h.slot);
      hits.push([+((x+u)/2).toFixed(6),+((y+v)/2).toFixed(6),tool].join(","));
    }
    m=line.match(/^X([\d.]+)Y([\d.]+)$/);
    if(m)hits.push([Number(m[1]),Number(m[2]),tool].join(","));
  }
  assert.deepEqual(hits.sort(),expected.map(p=>[p.x,p.y,p.drill].join(",")).sort());
}
// Inspect the actual CAM contours. Positive clearance from every foreign pad,
// copper contact for each spoke pad, and a separate no-copper area for M3.
function distance(x,y,poly) {
  let inside=false,min=Infinity;
  for(let j=0;j<poly.length;j++){
    const [a,b]=poly[j],[c,d]=poly[(j+1)%poly.length];
    const u=c-a,v=d-b;
    if((b>y)!==(d>y) && x<a+u*(y-b)/v) inside=!inside;
    const t=Math.max(0,Math.min(1,((x-a)*u+(y-b)*v)/(u*u+v*v||1)));
    min=Math.min(min,Math.hypot(x-a-u*t,y-b-v*t));
  }
  return inside ? 0 : min;
}
function verifyPlane(d,cam,layer) {
  const net=layer===2?"GND":"V33";
  const {pads,clearance}=d.board;
  assert(cam.regions.length>0 && cam.attributes.slice(pads.length).every(a=>a.net===net&&a.polarity==="dark"));
  for(const p of [...pads,...d.mounts]){
    let gap=Infinity;
    for(const poly of cam.regions)gap=Math.min(gap,distance(p.x,p.y,poly));
    if(!p.net)assert(gap>=p.keepoutRadius);
    else if(p.net!==net)assert(gap>=p.diameter/2+clearance-2e-6,"foreign pad "+p.name);
    else if(!p.slot)assert(gap<p.diameter/2-1e-6,"missing thermal "+p.name);
  }
}
function checkSpice(power){
  if(!simulator)return null;
  const p=spawnSync(simulator,["-n","-b","-r","op.raw","power.cir"],{
    cwd:root,env:{...process.env,SPICE_ASCIIRAWFILE:"1"},encoding:"utf8",timeout:30000,windowsHide:true
  });
  if(p.error)throw p.error;
  assert.equal(p.status,0,p.stderr+p.stdout);
  const raw=path.join(root,"op.raw"),txt=fs.readFileSync(raw,"utf8");
  const [head,body]=txt.split(/Values:\s*/);
  assert.match(head,/0\s+v\(vbus\)[\s\S]+1\s+v\(v33\)[\s\S]+2\s+i\(vbusin\)[\s\S]+3\s+i\(vled\)/i);
  const [index,inputV,outputV,amps,led]=body.trim().split(/\s+/).map(Number);
  assert.equal(index,0);
  const delta=Math.max(Math.abs(inputV-power.inputV),Math.abs(outputV-power.outputV));
  const currentError=Math.max(Math.abs(amps+power.inputMa/1000),Math.abs(led-power.ledMa/1000));
  assert(delta<1e-8 && currentError<1e-9);
  fs.unlinkSync(raw);
  return {inputV,outputV,inputMa:-1000*amps,ledMa:1000*led,maxErrorV:delta,maxErrorA:currentError};
}
function build(){
  const options=JSON.parse(fs.readFileSync(source||path.join(__dirname,"powerboard.json"),"utf8"));
  const request={...options,fabrication:true,requireOcct:!testing};
  const revB=options.revision==="B";
  if(revB&&!testing)request.step=true;
  const d=call("powerboard",request);
  assert(d.valid && d.routing.drc && d.routing.unrouted===0);
  if(!testing)assert(d.caseFit.checksPerformed && d.caseFit.valid);
  if(revB) {
    assert(d.manufacturing.independentCam.valid);
    if(!testing){
      assert(d.caseFit.roundtrip.imported);
      save("assembly.step",d.caseFit.step);
      delete d.caseFit.step;
    }
    for(const id of ["transient","thermal"]){
      const series=d[id];
      save(id+".csv",[series.columns,...series.samples].map(row=>row.join(",")).join("\n")+"\n");
    }
  }
  save("request.json",request);
  save("design.json",d);
  const {board,parts,manufacturing,power}=d;
  const files=manufacturing.files;
  fs.mkdirSync(path.join(root,"fabrication"));
  const layers={"F_Cu":"Copper,L1,Top","In1_GND":"Copper,L2,Inr","In2_3V3":"Copper,L3,Inr",
    "B_Cu":"Copper,L4,Bot","F_Mask":"Soldermask,Top","B_Mask":"Soldermask,Bot","Edge":"Profile,NP","F_Silk":"Legend,Top"};
  const readback={}, cam={};
  const mm=x=>Math.round(x*1e6)/1e6;
  for(const [id,fileFunction] of Object.entries(layers)){
    const name=id+".gbr";
    save("fabrication/"+name,files[name]);
    const gerber=fs.readFileSync(path.join(root,"fabrication",name),"utf8");
    const c=call("cam",{gerber,fileFunction});
    assert(c.valid && c.attributes.every(a=>a.polarity==="dark"));
    const layer=Number(fileFunction.match(/Copper,L(\d)/)?.[1]);
    if(layer){
      assert.deepEqual(c.artwork.flashes.map((p,i)=>[p.x,p.y,p.width,p.height,c.attributes[i].net]),
        board.pads.map(p=>[mm(p.x),mm(p.y),mm(p.diameter),mm(p.landHeight??p.diameter),p.net]));
      if(layer===2||layer===3)verifyPlane(d,c,layer);
      else {
        const tracks=board.traces.filter(t=>t.layer===layer);
        assert.deepEqual(c.artwork.strokes.map((t,i)=>[t.points,t.width,c.attributes[board.pads.length+i].net]),
          tracks.map(t=>[t.points.map(p=>p.map(mm)),t.width,t.net]));
      }
    } else if(id.includes("Mask")){
      assert.equal(c.filePolarity,"Negative");
      assert.deepEqual(c.artwork.flashes.map(p=>[p.x,p.y,p.width,p.height]),board.pads.map(p=>[p.x,p.y,mm(p.diameter+.1),mm((p.landHeight??p.diameter)+.1)]));
    } else if(id==="Edge"){
      assert.deepEqual(c.artwork.strokes[0].points,[[0,0],[board.width,0],[board.width,board.height],[0,board.height],[0,0]]);
    }
    cam[id]=c;
    readback[name]={fileFunction,objects:c.objectCount,regions:c.regions.length};
  }
  for(const name of ["PTH.drl","NPTH.drl"]){
    save("fabrication/"+name,files[name]);
    drill(fs.readFileSync(path.join(root,"fabrication",name),"utf8"),name==="PTH.drl"?board.pads:d.mounts);
  }
  if(revB){
    const auditFiles=Object.fromEntries(Object.keys(files).map(n=>[n,fs.readFileSync(path.join(root,"fabrication",n),"utf8")]));
    const audit=call("powerboard",{...request,step:false,fabrication:false,auditFiles});
    assert(audit.valid&&audit.manufacturing.independentCam.valid);
    assert(!audit.manufacturing.files);
    save("cam-audit.json",audit.manufacturing.independentCam);
  }
  save("power.cir",power.netlist);
  const ngspice=checkSpice(power);
  const transient=revB?require("./revb-spice.cjs")(d,root,simulator,save):undefined;
  save("verification.json",{readback,transient,checks:manufacturing.dfmChecks,planes:manufacturing.planes,
    pth:board.pads.length,npth:d.mounts.length,ngspice,caseFit:d.caseFit});
  save("bom.csv","Ref,Value,Footprint,Qty\n"+parts.filter(p=>!p.ref.startsWith("TP")).map(p=>[p.ref,p.value,p.footprint,1].join(",")+"\n").join(""));
  save("placement.csv","Ref,X_mm,Y_mm,Angle_deg,Side\n"+parts.filter(p=>!p.ref.startsWith("TP")).map(p=>[p.ref,p.x,p.y,p.rotation,"Top"].join(",")+"\n").join(""));
  const extra=revB?",SlotX_mm,SlotY_mm":"";
  save("pins.csv","Pin,Net,X_mm,Y_mm,Drill_mm"+extra+"\n"+board.pads.map(p=>[p.name,p.net,p.x,p.y,p.drill,...(revB?p.slot??["",""]:[])].join(",")+"\n").join(""));
  const view=revB?require("./revb-views.cjs"):require("./power-views.cjs");
  save("assembly.svg",view.sheet(d));
  save("assembly.scad",view.scad(d,cam.F_Silk.artwork.strokes));
  for(const id of ["In1_GND","In2_3V3"])save(id+".svg",view.plane(d,cam[id]));
  console.log(JSON.stringify({rail:power.outputV,ngspice,files:Object.keys(files).length,occt:d.caseFit.checksPerformed}));
}
try {build();} finally {if(testing)fs.rmSync(root,{recursive:true,force:true});}
