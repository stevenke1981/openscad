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

const layout=example("x2");
const copper=call("x2",layout);
call("x2",{...layout,output:"top.gbr"});
const text=fs.readFileSync(path.join(root,"top.gbr"),"utf8");
assert.equal(text,copper.gerber);
const flashes=[...text.matchAll(/^X(-?\d+)Y(-?\d+)D03\*$/gm)].map(m=>[+m[1]/1e6,+m[2]/1e6]);
for(const p of layout.board.pads.filter(p=>!p.layer||p.layer===1)){
  assert.ok(flashes.some(([x,y])=>x===p.x&&y===p.y));
}
const bad={...layout,rules:{minTrackMm:1}};
assert.equal(call("dfm",{board:bad.board,rules:bad.rules},3).valid,false);
assert.equal(call("x2",bad,3).valid,false);
call("x2",{...bad,output:"bad.gbr"},1);
assert.ok(!fs.existsSync(path.join(root,"bad.gbr")));
const p=example("foundry");
const {model}=call("foundry",p);
assert.deepEqual(model,call("foundry",p).model);
const dims={w:p.w,l:p.l,model};
const dc=call("bsimdc",{...example("bsimdc"),...dims});
assert.ok(dc.samples.length>2);
for(const row of dc.samples){
  assert.ok(Math.abs(Object.values(row.charges).reduce((s,x)=>s+x,0))<1e-22);
}
const circuit=example("compact");
Object.assign(circuit.components.find(c=>c.type==="M"),dims,{modelEngine:"bsimdc"});
const solution=call("compact",circuit);
assert.ok(solution.residuals.maxKcl<1e-7);
assert.ok(solution.samples[0].voltages.drain>solution.samples.at(-1).voltages.drain);

const b=example("boardem");
const cpu=call("boardem",{...b,method:"gpufdtd",simulation:{...b.simulation,backend:"cpu"}});
assert.deepEqual(cpu.samples,call("boardem",b).samples);
call("boardem",{...b,method:"gpufdtd",simulation:{...b.simulation,action:"devices"}},1);
const simulation={mesh:[3,3,4],frequenciesHz:[5e9],source:{x:1,y:1,z:1.2,axis:"x",amplitude:1},slice:{z:1.2,nx:5,ny:5}};
const sparse=call("boardem",{...b,method:"sparsefem",simulation});
assert.ok(sparse.samples[0].residual<=1e-7);
assert.ok(sparse.voxelization.metalCells>0);
call("sparsefem",{...example("sparsefem"),maxIterations:1},1);
assert.equal(call("globalroute",example("globalroute")).valid,true);
console.log("X2 readback and export refusal, foundry to terminal sweep and MNA, PCB fields and global routing passed");
