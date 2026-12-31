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

const p=example("process");
const {card,...selector}=p;
fs.writeFileSync(path.join(root,"corner.lib"),card);
const drain=[];
for(const corner of ["tt","ss"]){
  const dims={w:p.w,l:p.l};
  const selected=call("process",{...selector,corner,path:"corner.lib"});
  assert.equal(selected.model.nativeCompatible,true);
  assert.deepEqual(selected,call("process",{...p,corner}));
  const model=selected.model;
  assert.equal(model.level,corner==="tt"?54:49);
  const samples=call("mos",{...example("mos"),...dims,model}).samples;
  assert.ok(samples.length>1);
  for(const row of samples){
    assert.ok(Math.abs(Object.values(row.charges).reduce((a,b)=>a+b,0))<1e-24);
  }
  const circuit=example("compact");
  Object.assign(circuit.components.find(c=>c.type==="M"),dims,{model,modelEngine:"mos"});
  const dc=call("compact",circuit);
  assert.ok(dc.residuals.maxKcl<1e-7);
  drain.push(dc.samples.at(-1).voltages.drain);
}
assert.ok(drain.every(Number.isFinite)&&Math.abs(drain[0]-drain[1])>1e-4);
call("process",{...p,l:2e-6},1);
call("process",{...p,path:"corner.lib"},1);
const fileJob={name:"process",arguments:{...selector,path:"corner.lib"}};
const runFile=()=>call("batch",{requests:[fileJob,fileJob]}).results[0].model.parameters.vth0;
assert.equal(runFile(),0.42);
fs.writeFileSync(path.join(root,"corner.lib"),card.replace("vtho=0.42","vtho=0.52"));
assert.equal(runFile(),0.52);
const a=example("planes");
const items=[a,a,{...a,layer:2},a];
const results=call("batch",{requests:items.map(args=>({name:"planes",arguments:args}))}).results;
assert.deepEqual(results,items.map(args=>call("planes",args)));
assert.notEqual(results[0].gerber,results[2].gerber);
assert.ok(results[0].removedCount>=1);
call("planes",{...a,layer:3,output:"empty.gbr"},1);
assert.ok(!fs.existsSync(path.join(root,"empty.gbr")));
const jobs=["fem","fdtd","boardem","mos","fanout"].map(name=>({name,arguments:example(name)}));
const data=call("batch",{requests:jobs}).results;
for(const analysis of data.slice(0,3))assert.ok(analysis.fieldSlice.flat().some(x=>Number.isFinite(x)&&x>0));
assert.equal(data.at(-1).vias.length,128);
call("batch",{requests:[jobs[0],{name:"fdtd",arguments:{...jobs[1].arguments,cflSafety:2}}]},1);
console.log("PASS corner to device and MNA, batch invalidation, fields, fanout and island rejection");
