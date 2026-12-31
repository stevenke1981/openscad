// Independent time integration of the Rev B behavioural circuit in ngspice.
const fs=require("node:fs");
const path=require("node:path");
const {spawnSync}=require("node:child_process");
const assert=require("node:assert/strict");
module.exports=(d,root,simulator,save)=>{
  const r=d.parts.find(p=>p.ref==="R1").ohms;
  save("load-step.cir",`P4 Rev B input ramp and load step, behavioural model
Vs bus 0 PWL(0 0 100u ${d.power.inputV})
Bfeed 0 vin I=max(0,(v(bus)-0.30-v(vin))/1.5-100u)
Bbias vin 0 I=1.6u*min(1,max(0,100*v(vin)))
C1 vin 0 2.2u
Bservo command 0 V=min(0.25,max(0,(min(3.3,v(vin)-0.18)-v(out))/0.15))
Rloop command gate 1k
Cloop gate 0 3n
Bpass vin out I=v(gate)
C2 out 0 2.2u
Bled out 0 I=max(0,(v(out)-1.9)/${r})
Iload out 0 PWL(0 0 999.999u 0 1m ${d.power.loadMa}m)
.options reltol=1e-6
.control
set wr_singlescale
tran 100n 1.5m 0 50n uic
wrdata load.dat v(out)
quit
.endc
.end
`);
  if(!simulator)return null;
  const p=spawnSync(simulator,["-n","-b","load-step.cir"],{cwd:root,encoding:"utf8",timeout:30000,windowsHide:true});
  if(p.error)throw p.error;
  assert.equal(p.status,0,p.stderr+p.stdout);
  const file=path.join(root,"load.dat");
  const rows=fs.readFileSync(file,"utf8").trim().split(/\r?\n/).map(s=>s.trim().split(/\s+/).map(Number));
  const [end,finalV]=rows.at(-1);
  assert(Math.abs(end-.0015)<1e-9&&rows.length>1000);
  let peakV=0,stepMinimumV=Infinity;
  for(const [t,v] of rows){peakV=Math.max(peakV,v);if(t>=.001)stepMinimumV=Math.min(stepMinimumV,v);}
  const errors=[peakV-d.transient.peakV,stepMinimumV-d.transient.stepMinimumV,finalV-d.transient.finalV].map(Math.abs);
  assert(errors.every(e=>e<.002),"Transient peak, minimum or final error "+errors);
  fs.unlinkSync(file);
  return {peakV,stepMinimumV,finalV,points:rows.length,maxMetricErrorV:Math.max(...errors)};
};
