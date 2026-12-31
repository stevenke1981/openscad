// Cross-module check. Build a fresh four-layer project and propagate measured
// outer-layer delay through the actual pair and the revisioned undo history.
const assert=require("node:assert/strict");
const fs=require("node:fs");
const path=require("node:path");
const {spawnSync}=require("node:child_process");
const [, , cli, out]=process.argv;
fs.mkdirSync(out,{recursive:true});
const root=fs.mkdtempSync(path.join(out,"span-"));
const example=name=>JSON.parse(fs.readFileSync(path.join(__dirname,"../examples",name+".json"),"utf8"));
function call(name,args,rc=0){
  const result=spawnSync(cli,["--root",root,name,"--input","-"],{
    input:JSON.stringify(args),encoding:"utf8",windowsHide:true,maxBuffer:8*1024*1024,timeout:60000,
  });
  assert.equal(result.status,rc,name+" "+result.stderr+result.stdout.slice(0,140));
  return JSON.parse(rc===1?result.stderr:result.stdout);
}
const via=example("vias");
const one=call("field",{geometry:"microstrip",mode:"oddDifferential",widthMm:via.width,
  gapMm:via.gap,substrateHeightMm:0.28,airHeightMm:1.12,substrateEr:4.2,
  grid:{nx:81,ny:41},maxIterations:2200,tolerance:1e-6});
assert.ok(one.convergence.converged && one.delayPsPerMm>3.33 && one.delayPsPerMm<6.85);
// An unrouted board is readable but fails connectivity until the pair is applied.
const init=call("live",{action:"init",project:via.project},3);
assert.equal(init.valid,false);
const plan=call("pairroute",via);
assert.deepEqual(call("live",{action:"read"},3).project,init.project);
assert.equal(plan.metrics.vias,6);
const applied=call("live",{action:"apply",expectedRevision:init.revision,changes:plan.changes});
assert.match(call("dense",{action:"preview",project:applied.project,expectedRevision:0},1).error,/stale/i);
const board=applied.design.board;
assert.deepEqual(board.vias.map(v=>[v.kind,v.fromLayer,v.toLayer].join("/")).sort(),
  ["blind/1/2","blind/1/2","blind/3/4","blind/3/4","buried/2/3","buried/2/3"]);
const manufacture={action:"manufacture",project:applied.project};
const bundle=call("eda",manufacture).artifacts;
assert.equal(bundle.drillLayers.length,3);
const disk=call("eda",{...manufacture,output:"stack"});
for(const {fromLayer,toLayer,data} of bundle.drillLayers){
  const name="stack.L"+fromLayer+"-L"+toLayer+".drl";
  assert.ok(disk.files.includes(name));
  assert.equal(fs.readFileSync(path.join(root,name),"utf8"),data);
  assert.equal(data.split("\n").filter(line=>line.startsWith("X")).length,2);
}
bundle.drillLayers.pop();
assert.equal(call("eda",{action:"verify",project:applied.project,artifacts:bundle},3).valid,false);
const velocities=[one.delayPsPerMm,6.7,6.7,one.delayPsPerMm];
const tune={action:"preview",project:applied.project,expectedRevision:applied.revision,
  positive:{...via.positive,packageDelayPs:1.5},negative:via.negative,
  layerPropagation:velocities.map((psPerMm,i)=>({layer:i+1,psPerMm})),viaDelayPs:0.75,
  tolerancePs:0.01,pitch:2,maxAmplitude:3};
const adjusted=call("delay",tune);
assert.equal(adjusted.changes.length,1);
assert.ok(Math.abs(adjusted.delay.skewAfterPs)<0.01);
for(const side of ["positive","negative"]){
  const branch=adjusted.delay[side];
  const independent=5*velocities.reduce((s,x)=>s+x,0)+3*0.75+1.5;
  assert.ok(Math.abs(independent-branch.totalDelayPs)<0.01);
}
const publish={action:"apply",expectedRevision:applied.revision,changes:adjusted.changes};
// Enforce the larger transaction budget only for pure routing operations.
for(const [count,collection,message] of [[129,"parts",/128/],[1025,"traces",/1024/]]){
  const changes=Array.from({length:count},(_,i)=>({id:"item"+i,collection,after:null}));
  assert.match(call("live",{...publish,changes},1).error,message);
  assert.deepEqual(call("live",{action:"read"}).project,applied.project);
}
const tuned=call("live",publish);
assert.equal(tuned.valid,true);
assert.match(call("live",publish,1).error,/stale/i);
assert.deepEqual(call("live",{action:"read"}).project,tuned.project);
const undone=call("live",{action:"undo",expectedRevision:tuned.revision});
assert.deepEqual(undone.design,applied.design);
const redone=call("live",{action:"redo",expectedRevision:undone.revision});
assert.deepEqual(redone.design,tuned.design);
console.log("PASS field → spans → delay → live conflict/undo/redo",one.impedanceOhm,one.delayPsPerMm,adjusted.delay.skewAfterPs);

// A compactly generated 16 by 16 resistor chain exercises 512 pads without
// replacing the separate 400-pad congested fixture used for timing.
const large=example("dense");
const placements=[], parts=[], wires=[], junctions=[];
const sheet="main";
for(let i=0;i<256;++i){
  const id="r"+i, row=Math.floor(i/16), col=i%16;
  parts.push({name:"R"+(i+1),id,value:1000,sheet,type:"R"});
  placements.push({id:"p"+i,part:id,footprint:"CHIP_0805",x:5+4*(row%2?15-col:col),y:5+4*row});
  junctions.push({id:"n"+i,name:"N"+i,sheet});
  wires.push({id:"wa"+i,from:"pin:"+id+".1",to:"junction:n"+i,sheet},
             {id:"wb"+i,from:"pin:"+id+".2",to:"junction:"+(i===255?"gnd":"n"+(i+1)),sheet});
}
junctions.push({id:"gnd",name:"0",sheet});
large.project.origin={parts,wires,junctions,sheets:[{id:sheet}],
  board:{width:70,height:70,layers:4,thickness:1.6,clearance:0.4,placements}};
const chain=call("dense",large);
assert.equal(chain.valid,true);
assert.equal(chain.metadata.nets.length,257);
assert.equal(chain.traces.length,255);
assert.equal(chain.changes.length,chain.traces.length+chain.vias.length);
assert.deepEqual(chain.project,large.project);
console.log("PASS dense chain 512 pads",chain.metadata.expanded,"expanded");
