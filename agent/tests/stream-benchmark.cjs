// Compare equivalent persistent read-only requests, including IPC and JSON validation.
const assert = require("node:assert/strict");
const {spawn, spawnSync} = require("node:child_process");
const {createInterface} = require("node:readline");
const {performance} = require("node:perf_hooks");
const [, , previous, current, root, file] = process.argv;
assert.ok(file, "supply two binaries, workspace and divider JSON basename");
const inline = file === "--compact";
const job = inline ? {name:"compact",arguments:require("../examples/compact.json")} : {name:"eda", arguments:{action:"solve",path:file}};
const line = JSON.stringify({requests:Array.from({length:10},()=>job)});
const values = [[],[],[]];
function batch(exe) {
  const result=spawnSync(exe,["--root",root,"batch","--input","-"],{
    windowsHide:true,encoding:"utf8",input:line,timeout:30000,
  });
  assert.equal(result.status,0,result.stderr);
  return JSON.parse(result.stdout);
}
async function measure(){
  const expected=batch(previous);
  assert.equal(expected.results.length,10);
  if(inline)assert.equal(expected.results[0].samples.length,16);
  else assert.equal(expected.results[0].samples[0].voltages.mid,2.5);
  const child=spawn(current,["--root",root,"stream"],{windowsHide:true,timeout:90000});
  const done=new Promise((resolve,reject)=>{
    child.on("error",reject);
    child.on("close",resolve);
  });
  const frames=createInterface({input:child.stdout})[Symbol.asyncIterator]();
  async function send(text){
    child.stdin.write(text+"\n");
    const frame=await frames.next();
    assert.ok(!frame.done);
    return JSON.parse(frame.value);
  }
  try{
    assert.ok((await send("{")).error);
    for(let i=0;i<=20;i++){
      for(let k=0;k<3;k++){
        const n=(i+k)%3, start=performance.now();
        const result=n===2?(await send(line)).result:batch(n?current:previous);
        const ms=performance.now()-start;
        assert.deepEqual(result,expected);
        if(i)values[n].push(ms);
      }
    }
  }finally{
    child.stdin.end();
    assert.equal(await done,0);
  }
  console.log(JSON.stringify(values.map((samples,n)=>{
    const timings=[...samples].sort((a,b)=>a-b);
    return {name:["previousBatch","currentBatch","warmStream"][n],count:20,requestsPerSample:10,
      p50:(timings[9]+timings[10])/2,p95:timings[18],samples};
  })));
}
measure().catch((err)=>{ console.error(err);process.exitCode=1;});
