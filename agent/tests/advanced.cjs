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
  assert.ok([rc].flat().includes(result.status),name+" exit "+result.status+" "+result.stderr+result.stdout.slice(0,140));
  return JSON.parse(rc===1?result.stderr:result.stdout);
}

// Debye relaxation frequency, relative permittivity 3 - j.
const sample=call("maxwell",{...example("maxwell"),mode:"tem",aMm:20,bMm:1,
  erInf:2,deltaEr:2,tauPs:100,conductivitySm:0,frequenciesHz:[1e10/(2*Math.PI)]}).samples[0];
assert.ok(Math.abs(sample.epsilonComplex.real-3)<1e-12);
assert.ok(Math.abs(sample.epsilonComplex.imag+1)<1e-12);
assert.ok(sample.s11.magnitude**2+sample.s21.magnitude**2<1);
const z=sample.impedanceOhm;
assert.ok(Math.abs(Math.hypot(z.real,z.imag)-376.730313668/20/Math.sqrt(Math.sqrt(10)))<1e-7);
const {card,...select}=example("pdk");
fs.writeFileSync(path.join(root,"demo.lib"),card);
const currents=["tt","ss","tt"].map(corner=>{
  const selected=call("pdk",{...select,corner,path:"demo.lib"});
  assert.ok(selected.model.nativeCompatible);
  const check=call("bsim",{action:"inspect",model:{card:selected.normalizedCard}});
  assert.equal(check.model.parameters.vth0,selected.model.parameters.vth0);
  const circuit=example("compact");
  circuit.components.at(-1).model=selected.model;
  const dc=call("compact",circuit);
  assert.ok(dc.residuals.maxKcl<1e-8 && dc.residuals.maxKvl<1e-8);
  if(corner==="ss"){
    const state=call("scope",{action:"publish",expectedRevision:0,signal:"I(m1)",result:dc});
    const moved=call("scope",{action:"select",index:10,expectedRevision:state.revision,signal:"I(m1)"});
    assert.equal(moved.cursor.sweep,1);
    assert.equal(moved.cursor.value,dc.samples[10].currents.m1);
  }
  return dc.samples[10].currents.m1;
});
assert.equal(currents[0],currents[2]);
assert.ok(currents[0]>currents[1] && currents[1]>0);
const extra=call("pdk",{...select,card:card.replace("phi=0.7","rdsw=80")});
assert.deepEqual(extra.unsupportedNativeParameters,["rdsw"]);
const incompatible=example("compact");
incompatible.components.at(-1).model=extra.model;
assert.ok(call("compact",incompatible,1).error);
console.log("PASS dispersion, PDK and MNA", currents);


// Report model discrepancy separately from the Newton residual.
// ngspice includes default physics outside this reduced channel model.
if(process.env.NGSPICE_BIN){
  const card=".model NTEST NMOS LEVEL=49 VERSION=3.3.0 TOX=3.5n VTH0=0.5 U0=600 VSAT=1e5 UA=1e-9 UB=1e-18";
  const {model,normalizedCard}=call("pdk",{action:"select",model:"NTEST",card});
  const meas=example("bsim");
  const reference=call("bsim",{...meas,model:{card:normalizedCard}});
  const dc=example("compact");
  dc.components.splice(2,1);
  dc.components[0].value=meas.vds;
  dc.components.at(-1).d="vdd";
  dc.components.at(-1).model=model;
  const native=call("compact",dc);
  assert.equal(native.samples.length,reference.samples.length);
  const error=reference.samples.map(({id,sweep},i)=>{
    assert.ok(Math.abs(native.samples[i].sweep-sweep)<1e-8);
    return Math.abs(id-native.samples[i].currents.m1);
  });
  assert.ok(reference.samples.at(-1).id>0 && native.samples.at(-1).currents.m1>0);
  assert.ok(Math.max(...error)<0.00032,"Regression beyond the measured reduced-model envelope");
  console.log("BSIM3 transfer comparison",error.length,"max abs error (A)",Math.max(...error),
    "peak reference",reference.samples.at(-1).id,"peak native",native.samples.at(-1).currents.m1);
}

// Independent area readback for emitted positive region contours.
function area(gerber){
  assert.ok(gerber.startsWith("%FSLAX46Y46*%") && gerber.endsWith("M02*\n"));
  let sum=0;
  for(const [,body] of gerber.matchAll(/G36\*([\s\S]+?)G37\*/g)){
    const pts=[...body.matchAll(/X(-?\d+)Y(-?\d+)D0[12]\*/g)].map(m=>[+m[1]/1e6,+m[2]/1e6]);
    assert.ok(pts.length>=4);
    assert.deepEqual(pts[0],pts.at(-1));
    let twice=0;
    for(let i=1;i<pts.length;i++)twice+=pts[i-1][0]*pts[i][1]-pts[i-1][1]*pts[i][0];
    sum+=Math.abs(twice)/2;
  }
  return sum;
}
const slot={board:{width:10,height:10,layers:2},net:"GND",layer:1,
  points:[[0,0],[10,0],[10,10],[0,10]],keepouts:[[[0,4.9],[10,4.9],[10,5.1],[0,5.1]]]};
assert.equal(area(call("zones",slot).gerber),98);
const zone=call("zones",{...example("zones"),output:"top.gbr"});
assert.ok(zone.thermalCount && zone.removedCount);
assert.ok(Math.abs(area(fs.readFileSync(path.join(root,"top.gbr"),"utf8"))-zone.areaMm2)<1e-7);
console.log("PASS Gerber regions",zone.areaMm2);

const route=example("hdi");
const {width,height,layers,clearance}=route.project.origin.board;
const dogbone=call("escape",{...example("escape"),board:{width,height,layers,clearance},via:{diameter:0.6,drill:0.3,layer:2},
  traceWidth:0.3,escapeLength:2,bga:{name:"U1",origin:[5,12],rows:1,cols:1,pitch:3,
  padDiameter:0.8,nets:[{row:0,col:0,net:"signal",side:"south"}]}});
route.escape={traces:dogbone.traces,vias:dogbone.vias};
const preview=call("hdi",route);
assert.deepEqual(preview.project,route.project);
assert.ok(preview.vias.some(v=>v.kind==="buried" && v.fromLayer===2 && v.toLayer===3));
assert.ok(preview.vias.some(v=>v.kind==="blind" && v.toLayer===3));
const applied=call("hdi",{...route,action:"apply"});
assert.equal(applied.revision,1);
assert.deepEqual(applied.design,preview.design);
assert.match(call("hdi",{...route,project:applied.project},1).error,/stale/i);
const restored=call("eda",{action:"undo",project:applied.project,expectedRevision:1},3);
assert.deepEqual(restored.design,route.project.origin);
console.log("PASS escape, HDI preview, apply, stale, undo");

const stack=example("stackup");
const inspected=call("stackup",stack,[0,3]);
if(inspected.available){
  assert.ok(inspected.valid && inspected.checksPerformed);
  const plated=call("stackup",{...stack,action:"step",output:"assembly.step"});
  for(const layer of plated.layers.filter(l=>l.kind==="copper"))
    assert.ok(layer.solidVolumeMm3>0 && layer.solidVolumeMm3<40*30*layer.thicknessMm);
  const test={...stack,housingPath:"assembly.step"};
  assert.ok(call("stackup",test,3).interferences.some(hit=>hit.type==="housing_board_interference"));
  assert.ok(call("stackup",{...test,housingTransform:{x:100,rotationZ:15}}).valid);
  console.log("PASS STEP foil, layer and housing checks");
}else{
  assert.ok(!inspected.valid && !inspected.checksPerformed && !process.env.REQUIRE_STEP);
}

// Validate cache lifetime against a same-size external revision between frames.
async function fresh(){
  const child=require("node:child_process").spawn(cli,["--root",root,"stream"],{windowsHide:true,timeout:30000});
  const done=require("node:events").once(child,"close");
  const lines=require("node:readline").createInterface({input:child.stdout})[Symbol.asyncIterator]();
  const request={name:"eda",arguments:{action:"inspect",path:"design.json"}};
  async function frame(requests){
    child.stdin.write(JSON.stringify({requests})+"\n");
    return JSON.parse((await lines.next()).value);
  }
  try{
    for(const id of ["first","other"]){
      const project={...route.project,id};
      fs.writeFileSync(path.join(root,"design.json"),JSON.stringify(project));
      const {results}= (await frame([request,request,{name:"eda",arguments:{action:"inspect",project}}])).result;
      assert.deepEqual(results[0],results[1]);
      assert.deepEqual(results[1],results[2]);
      assert.equal(results[1].project.id,id);
      assert.ok((await frame([{name:"zones",arguments:{...slot,output:"bad.gbr"}}])).error);
    }
    assert.ok(!fs.existsSync(path.join(root,"bad.gbr")));
  }finally{
    child.stdin.end();
    assert.equal((await done)[0],0);
  }
  console.log("PASS stream invalidation and write rejection");
}
fresh().catch(error=>{console.error(error);process.exitCode=1;});
