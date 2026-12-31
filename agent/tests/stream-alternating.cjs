// Compare the same ordered requests through two long-lived CLI workers.
const assert = require("node:assert/strict");
const {spawn} = require("node:child_process");
const {createInterface} = require("node:readline");
const {performance} = require("node:perf_hooks");
const [, , previous, current, root] = process.argv;
assert.ok(root, "supply previous CLI, current CLI and existing workspace");
const frames = Array.from({length:33}, (_,i) => {
  const args = structuredClone(require("../examples/compact.json"));
  args.components[2].value += 100*i;
  return JSON.stringify({requests:[{name:"compact",arguments:args}]});
});
function client(exe) {
  const child = spawn(exe,["--root",root,"stream"],{windowsHide:true,timeout:90000});
  const done = new Promise((resolve,reject) => {
    child.on("error",reject);
    child.on("close",resolve);
  });
  const lines = createInterface({input:child.stdout})[Symbol.asyncIterator]();
  let seq = 0;
  return {
    async run(line) {
      child.stdin.write(line+"\n");
      const result = await lines.next();
      assert.ok(!result.done);
      const frame = JSON.parse(result.value);
      assert.equal(frame.sequence,++seq);
      assert.equal(frame.result.results[0].samples.length,16);
      return frame.result;
    },
    async close() { child.stdin.end(); assert.equal(await done,0); }
  };
}
async function main() {
  const workers = [previous,current].map(client);
  try {
    for (const count of [1,4,9,33]) {
      const times = [[],[]];
      for (let i=0;i<=20;i++) {
        const results = [[],[]];
        for (const n of [i%2,1-i%2]) {
          const start = performance.now();
          for(let j=0;j<36;j++) results[n].push(await workers[n].run(frames[j%count]));
          if(i) times[n].push(performance.now()-start);
        }
        assert.deepEqual(...results);
      }
      console.log(JSON.stringify({count,frames:36,samples:20,ms:times.map(t=>{
        t.sort((a,b)=>a-b);
        return {p50:(t[9]+t[10])/2,p95:t[18]};
      })}));
    }
  } finally { await Promise.all(workers.map(w=>w.close())); }
}
main().catch(err=>{console.error(err);process.exitCode=1;});
