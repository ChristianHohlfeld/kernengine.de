// Test the existing Trainer's transport selection without opening a viewport.
import assert from "node:assert/strict";
import fs from "node:fs";
globalThis.location = {pathname: "/editor/", search:""};
globalThis.window = {KERN_TRAINER_BUILD:"b".repeat(40)};
if (!globalThis.navigator) globalThis.navigator = {hardwareConcurrency: 8};
globalThis.localStorage = {getItem:()=>null,setItem:()=>{}};
const src=fs.readFileSync(new URL("../web/studio/trainer.mjs",import.meta.url),"utf8")
  .replace(/^import \{.*\} from .*;\n/m,'const tr=x=>x, escHtml=x=>x, toBase64=x=>Buffer.from(x).toString("base64");\n');
const {Trainer,encodeCheckpoint,decodeCheckpoint,frameCheckpoint,unframeCheckpoint,validLocalRecord}=await import(
  "data:text/javascript;base64,"+Buffer.from(src+"\nexport {encodeCheckpoint,decodeCheckpoint,frameCheckpoint,unframeCheckpoint,validLocalRecord};").toString("base64"));
const p=Trainer.prototype;
const field=value=>({value:String(value)});
// The panel teaches one task: the motion as the engine hands it out (trainerTask).
const motionTask="motion:"+JSON.stringify({name:"wave",duration:1.5,frames:[]});
function trainer(backend){
  const t=Object.create(p);
  Object.assign(t,{run:null,module:{},engine:{command:c=>{assert.equal(c.cmd,"trainerTask");return {ok:true,task:motionTask,name:"wave"};}},el:{
    trCompute:field(backend),trRemoteUrl:field("https://mag.test:8443"),
    trWorkers:field(8),trEnvs:field(4),trIterations:field(2),trSeed:field(7),trInitStd:field(""),trLr:field("")
  },host:{querySelectorAll:()=>[]},draw(){},sync(){},status(s){this.message=s},end(run){assert.equal(this.run,run);this.run=null;}});
  return t;
}
const local=trainer("local");
local.remotePractice=()=>{throw Error("local must never contact MAG")};
local.runLocal=()=>{throw Error("local worker path")};
await local.start();
assert.equal(local.message,"local worker path");
const mag=trainer("mag");
mag.spawn=()=>{throw Error("MAG must never spawn a local worker")};
mag.remotePractice=async run=>{
  assert.equal(run.remote.body.build,"b".repeat(40));
  assert.equal(run.remote.body.envs,4);
  assert.equal(run.remote.body.seed,7);
  assert.equal(run.remote.url,"https://mag.test:8443");
  assert.equal("token" in run.remote,false);
  assert.equal(run.remote.body.task,motionTask);
  assert.equal(run.task,"motion");
  assert.equal(run.move,"wave");
  assert.equal(run.label,"wave");
  mag.end(run);
};
await mag.start();
assert.equal(mag.run,null);
// A motion the engine does not hand out (no keyframes yet) starts nothing, here or on MAG.
for(const backend of ["local","mag"]){
  const refused=trainer(backend);
  refused.engine={command:()=>({ok:false,error:"A motion needs keyframes"})};
  refused.runLocal=refused.remotePractice=()=>{throw Error("a refused motion must not start")};
  await refused.start();
  assert.equal(refused.message,"A motion needs keyframes");
  assert.equal(refused.run,null);
}
// Existing progress and network delivery are used for remote results.
const t=trainer("mag"),id="a".repeat(8)+"-aaaa-aaaa-aaaa-"+"a".repeat(12);
const run=t.run={remote:{id:null,body:{id}},history:[],iteration:0,total:2};
let imported=0, stats=0, requests=[];
t.stats=(_,s)=>{stats=s.iteration};
t.goal=()=>{};
t.acceptNetwork=(_,bytes,iteration)=>{assert.deepEqual([...bytes],[1,2]);imported=iteration;};
t.remoteRequest=async (_,path)=>{
  requests.push(path);
  if(path.includes("/network/"))return new Uint8Array([1,2]);
  return {id,state:"done",message:"Training complete",workers:56,gpus:2,stats:{iteration:2,collectSeconds:1,learnSeconds:1},network:"1",networkIteration:2};
};
await p.remotePractice.call(t,run);
assert.equal(stats,2);assert.equal(imported,2);assert.equal(t.run,null);
assert.deepEqual(requests,["/v1/jobs","/v1/jobs/"+id+"/network/1"]);
// Only the documented idle response is a successful connection.
for (const [http,message,expected,isError] of [
  [404,"no MAG training job","Connected to MAG. Ready to start training.",false],
  [404,"not found","not found",true],
  [403,"forbidden","forbidden",true],
  [undefined,"Failed to fetch","Failed to fetch",true],
]) {
  const t=trainer("mag");
  t.status=(message,error=false)=>{t.message=message;t.statusError=error;};
  t.remoteRequest=async (_,path)=>{
    assert.equal(path,"/v1/current");
    throw Object.assign(Error(message),{http});
  };
  await t.reconnectRemote();
  assert.equal(t.run,null);
  assert.equal(t.message,expected);
  assert.equal(t.statusError,isError);
}
// A fresh page with the saved address queries the current job, never starts one.
const store = new Map();
globalThis.localStorage = {getItem:k=>store.get(k)??null,setItem:(k,v)=>store.set(k,v),removeItem:k=>store.delete(k)};
const active = {id,taskKind:"motion",state:"running",total:1500,envs:8,workers:56,gpus:1,
  stats:{iteration:34,collectSeconds:1,learnSeconds:1},network:null};
for (const state of ["running","paused","waiting","checking","stopping"]) {
  const recovered=trainer("local"), paths=[];
  recovered.remoteRequest=async (_,path)=>{paths.push(path);return {...active,state};};
  recovered.remotePractice=async run=>{
    assert.equal(run.remote.id,id);
    assert.equal(run.remote.body,undefined);
    assert.equal(run.remote.state,state);
    assert.equal(run.count,56);
    assert.equal(run.paused,state==="paused");
    assert.equal(run.move,null); // no automatic import into another level
    assert.equal(recovered.el.trCompute.value,"mag");
    recovered.end(run);
  };
  await recovered.reconnectRemote({automatic:true});
  assert.deepEqual(paths,["/v1/current"]);
}
// mag's standing order (kern/tools/mag-auftrag.json: Pollen's velocity recipe, 73 ducks per worker)
// is a job the Studio did not start: it shows it, its progress and its network, to stop or download.
{
  const order=trainer("local");
  const cfg={task:"velocity",iterations:50000,envs:73,seed:1};
  order.remoteRequest=async (_,path)=>{
    if(path==="/v1/current")return {...active,taskKind:"velocity",envs:73,total:50000,config:cfg};
    if(path.endsWith("/history"))return {history:[{it:1,ret:.1,len:22},{it:34,ret:4,len:90}]};
    throw Error("unexpected request "+path);
  };
  let shown=false;
  order.remotePractice=async run=>{
    shown=true;
    assert.equal(run.task,"velocity");
    assert.equal(run.label,"velocity");
    assert.equal(run.envs,73);
    assert.equal(run.total,50000);
    assert.equal(order.el.trEnvs.value,"73");
    order.acceptNetwork(run,new Uint8Array([1,2]),25);
    assert.equal(order.onnx.task,"velocity");
    assert.equal(order.onnx.preview,null);   // (no keyframe motion to play: the network is to download)
    order.end(run);
  };
  await order.reconnectRemote({automatic:true});
  assert.ok(shown,"the Studio does not show mag's velocity job");
}
// Recover the actual configuration, full graph, and a playable snapshot
// without writing anything into the current level.
const resumed=trainer("local");
const spec="motion:"+JSON.stringify({name:"nod",duration:1.2,frames:[]});
const cfg={task:spec,iterations:1500,envs:8,seed:42,initStd:.12,learningRate:.0002};
let commands=[];
resumed.engine={command:c=>{commands.push(c);return {ok:true};}};
resumed.remoteRequest=async (_,path)=>{
  if(path==="/v1/current")return {...active,config:cfg};
  if(path.endsWith("/history"))return {history:[{it:1,ret:3,len:1.2},{it:34,ret:14,len:1.2}]};
  throw Error("unexpected request "+path);
};
resumed.remotePractice=async run=>{
  assert.equal(run.task,"motion");
  assert.equal(resumed.el.trSeed.value,"42");
  assert.equal(resumed.el.trIterations.value,"1500");
  assert.equal(resumed.el.trWorkers.value,"56");
  assert.equal(run.label,"nod");
  assert.equal(run.name,spec);
  assert.equal(run.move,null);
  assert.deepEqual(run.history.map(p=>p.it),[1,34]);
  resumed.acceptNetwork(run,new Uint8Array([1,2]),25);
  assert.equal(resumed.onnx.iteration,25);
  assert.deepEqual(commands,[]);
  resumed.previewNetwork();
  assert.deepEqual(commands,[{cmd:"trainerPreview",kind:"motion",duration:1.2,onnx:"AQI="}]);
  resumed.end(run);
};
await resumed.reconnectRemote();
// A walking network (velocity task) is tried on the duck too: it walks on the stage, driven by the keys.
const walker=trainer("local");
const walkCommands=[];
walker.engine={command:c=>{walkCommands.push(c);return {ok:true};}};
const walkRun={task:"velocity",label:"velocity",name:"velocity",move:null,token:"w1"};
walker.run=walkRun;
walker.s=null;  // the Lehrer's workspace is closed: nothing goes on a stage by itself
walker.acceptNetwork(walkRun,new Uint8Array([1,2]),7);
assert.deepEqual(walker.onnx.preview,{kind:"velocity"});
assert.deepEqual(walkCommands,[]);
walker.previewNetwork();
assert.deepEqual(walkCommands,[{cmd:"trainerPreview",kind:"velocity",onnx:"AQI="}]);
// Open: each checkpoint of the run goes onto the duck at once (live)
walker.s={stage:"test",testing:"lehrer_walk"};
walker.acceptNetwork(walkRun,new Uint8Array([3,4]),8);
assert.deepEqual(walkCommands.at(-1),{cmd:"trainerPreview",kind:"velocity",onnx:"AwQ="});
walker.run=null;
const idle=trainer("local");
store.clear();
idle.remoteRequest=async ()=>({...active,state:"done"});
idle.remotePractice=()=>{throw Error("do not adopt unrelated finished job on opening");};
await idle.reconnectRemote({automatic:true});
assert.equal(idle.el.trCompute.value,"local");
assert.equal(idle.message,"Connected to MAG. Ready to start training.");
// Recover a completed job belonging to this browser, and a pending stop
// only if the server still reports the exact same job.
const url="https://mag.test:8443";
for (const [serverId,state,stopping] of [[id,"running",true],[id,"done",false],["b".repeat(8)+"-bbbb-bbbb-bbbb-"+"b".repeat(12),"running",false]]) {
  store.set("kern-lehrer.remote-job",JSON.stringify({url,id,stopping:true}));
  const recovered=trainer("local");
  recovered.remoteRequest=async (_,path)=>{assert.equal(path,"/v1/current");return {...active,id:serverId,state};};
  recovered.remotePractice=async run=>{assert.equal(run.remote.id,serverId);assert.equal(run.remote.stopping,stopping);recovered.end(run);};
  await recovered.reconnectRemote({automatic:true});
}
// A real timeout must not be interpreted as idle; local mode remains usable
// when there is no known remote job.
store.clear();
const offline=trainer("local");
offline.remoteRequest=async()=>{throw Error("timeout");};
await offline.reconnectRemote({automatic:true});
assert.equal(offline.el.trCompute.value,"local");
assert.equal(offline.run,null);
assert.equal(offline.message,"Local training ready. MAG unavailable.");
const opening=trainer("local");
opening.s={};
let discovered=0;
opening.reconnectRemote=options=>{assert.equal(options.automatic,true);discovered++;};
opening.discoverRemote();
assert.equal(discovered,1);
opening.el.trRemoteUrl.value="";
opening.discoverRemote();
assert.equal(discovered,1);
const stopLocal=trainer("local");
const stopping=stopLocal.run={iteration:7,paused:true,workers:[]};
stopLocal.stop();
assert.equal(stopLocal.run,stopping);
assert.equal(stopping.localStopping,true);
assert.equal(stopping.paused,false);
assert.match(stopLocal.message,/checkpoint/);
console.log("Lehrer local/MAG selection and remote result passed");

const record={schema:1,token:"run-test",task:"stand",name:"stand",label:"stand",count:2,envs:4,total:12,seed:1,config:{},
  iteration:3,history:[{it:1,ret:5,len:2},{it:3,ret:6,len:2}]};
assert.equal(validLocalRecord(record),true);
assert.equal(validLocalRecord({...record,count:999}),false);
assert.equal(validLocalRecord({...record,config:{learningRate:NaN}}),false);
const sections=[new Uint8Array([1,2]),new Uint8Array([3]),new Uint8Array([4]),new Uint8Array([5,6])];
const payload=frameCheckpoint(sections);
const archive=await encodeCheckpoint({schema:1,backend:"local",record},payload);
const decoded=await decodeCheckpoint(archive);
assert.deepEqual(decoded.meta.record,record);
assert.deepEqual(unframeCheckpoint(decoded.payload,4).map(x=>[...new Uint8Array(x)]),sections.map(x=>[...x]));
await assert.rejects(decodeCheckpoint(new Uint8Array([1,2,3])),/complete/);
const corrupt=archive.slice();corrupt[15]^=1;
await assert.rejects(decodeCheckpoint(corrupt),/checksum/);
const badPayload=payload.slice();badPayload[0]=255;
assert.throws(()=>unframeCheckpoint(badPayload,4),/section/);
console.log("Checkpoint archive integrity and section framing passed");

// A training that was stopped or interrupted on MAG goes on there: its checkpoint is fetched from
// the job and given back as a new job. The Studio does not judge the checkpoint's build - MAG
// knows whether its trainer is the checkpoint's - and what MAG says is what the panel says.
{
  store.clear();
  const nod={name:"nod",duration:1.2,frames:[{time:0,joints:Array(14).fill(0)},{time:1.2,joints:Array(14).fill(0.1),lift:0.05,pitch:0}]};
  const task="motion:"+JSON.stringify(nod);
  const config={task,iterations:300,envs:8,seed:3};
  const ckpt=await encodeCheckpoint({schema:1,backend:"mag",build:"c".repeat(40),workers:56,config,iteration:50,rows:[]},new Uint8Array([9,9,9]));
  const again=trainer("mag");
  again.remoteDone={id,state:"stopped",iteration:50,total:300,name:task};
  let calls=[],reconnected=0;
  again.remoteRequest=async (_,path,body)=>{
    calls.push(path.replace(/[a-f0-9-]{36}$/,"<id>"));
    if(path==="/v1/jobs/"+id+"/checkpoint")return ckpt;
    assert.match(path,/^\/v1\/checkpoints\/[a-f0-9-]{36}$/);
    assert.notEqual(path.slice(-36),id);  // a job of its own, not the old one again
    assert.deepEqual([...body],[...ckpt]);
    return {};
  };
  again.reconnectRemote=async ()=>{reconnected++;};
  await again.continueRemote();
  assert.deepEqual(calls,["/v1/jobs/<id>","/v1/checkpoints/<id>"].map((c,i)=>i?c:"/v1/jobs/"+id+"/checkpoint"));
  assert.equal(reconnected,1);
  assert.equal(JSON.parse(store.get("kern-lehrer.remote-job")).url,"https://mag.test:8443");
  assert.equal(store.has("kern-lehrer.pending-upload"),false);

  // MAG refuses (another trainer): said as MAG says it, nothing reconnected, the earlier job's record kept.
  store.clear();
  store.set("kern-lehrer.remote-job",JSON.stringify({url:"https://mag.test:8443",id}));
  const refused=trainer("mag");
  refused.remoteDone={id,state:"error",iteration:50,total:300,name:task};
  refused.remoteRequest=async (_,path)=>{
    if(path.endsWith("/checkpoint"))return ckpt;
    throw Object.assign(Error("This training was made with another trainer"),{http:400});
  };
  refused.reconnectRemote=async ()=>{throw Error("a refused checkpoint is no job to reconnect to");};
  await refused.continueRemote();
  assert.equal(refused.message,"This training was made with another trainer");
  assert.equal(JSON.parse(store.get("kern-lehrer.remote-job")).id,id);
  // The answer was lost on the way: the job may exist, so the panel looks.
  const lost=trainer("mag");
  lost.remoteDone={id,state:"stopped",iteration:50,total:300,name:task};
  lost.remoteRequest=async (_,path)=>{if(path.endsWith("/checkpoint"))return ckpt;throw Error("Failed to fetch");};
  let looked=0;
  lost.reconnectRemote=async ()=>{looked++;};
  await lost.continueRemote();
  assert.equal(looked,1);

  // The training's motion against the level's: the same only with the same name, length and keyframes, in the level.
  const t=trainer("mag");
  t.s={motion:{name:"nod",duration:1.2,keys:nod.frames,saved:true}};
  assert.equal(t.sameMotion(task),true);
  for(const other of [{...t.s.motion,saved:false},{...t.s.motion,name:"wave"},{...t.s.motion,duration:1.5},{...t.s.motion,keys:nod.frames.slice(0,1)}]){
    t.s={motion:other};
    assert.equal(t.sameMotion(task),false);
  }
  assert.equal(t.sameMotion("motion:{broken"),false);
  // A found run of that very motion is its run again: its networks go into the level.
  t.s={motion:{name:"nod",duration:1.2,keys:nod.frames,saved:true}};
  const same={};
  t.recoveredConfig(same,{taskKind:"motion",config},null);
  assert.equal(same.move,"nod");
  // Another level (or the motion edited since): the run changes nothing until its motion is taken over -
  // then the level gets the keyframes, the newest network, and what the run learns from there on.
  t.s={motion:{name:"nod_2",duration:1.2,keys:[],saved:false}};
  const found={};
  t.recoveredConfig(found,{taskKind:"motion",config},null);
  assert.equal(found.move,undefined);
  t.run=found;found.token="mag-"+id;
  assert.equal(t.foundTask(),task);
  let cmds=[];
  t.engine={command:c=>{cmds.push(c);return c.cmd==="trainerAdopt"?{ok:true,name:"nod"}:{ok:true};}};
  t.onnx={bytes:new Uint8Array([1,2]),name:"nod",task:"motion",move:null,iteration:50,token:found.token};
  t.adoptMotion();
  assert.deepEqual(cmds,[{cmd:"trainerAdopt",task},{cmd:"trainerLearned",name:"nod",onnx:"AQI=",run:"mag-"+id}]);
  assert.equal(found.move,"nod");
  assert.equal(t.onnx.move,"nod");
  // The engine refuses (the level is playing, the task is none it reads): said, nothing else happens.
  cmds=[];found.move=undefined;t.onnx.move=null;
  t.engine={command:c=>{cmds.push(c);return {ok:false,error:"Stop playing to edit the level"};}};
  t.adoptMotion();
  assert.equal(t.message,"Stop playing to edit the level");
  assert.equal(cmds.length,1);
  assert.equal(found.move,undefined);
  // A training that is not a motion from keyframes has none to take over.
  t.run={recovered:true,name:"stand"};
  assert.equal(t.foundTask(),null);
  console.log("Continuing on MAG and taking a training's motion into the level passed");
}
{
  // "Earlier runs": the list mag keeps, a run's curve and checks in "Progress", its network on the duck.
  const t=trainer("mag");
  const tiles={},texts=[];
  const tile=id=>tiles[id]||(tiles[id]={textContent:"-"});
  Object.assign(t,{runs:[],viewing:null,texts:new WeakMap(),icon:()=>"",onnx:null,handover:null,
    host:{querySelector:q=>{const m=/data-stat="(\w+)"/.exec(q);return m?tile(m[1]):null;},querySelectorAll:()=>[]},
    draw(){},sync(){}});
  t.el={...t.el,trRunsStatus:{classList:{toggle(){}},textContent:""},trRuns:{innerHTML:""}};
  const walk={stand:{speed:0,rate:0,touchdowns:0,fell:false},forward:{speed:.21,rate:.01,touchdowns:3.4,fell:false},
    turn:{speed:0,rate:.55,touchdowns:2.9,fell:false},falls:0};
  const jobs=[{id:"a".repeat(8)+"-aaaa-aaaa-aaaa-"+"a".repeat(12),state:"running",taskKind:"velocity",name:"velocity",iteration:750,total:3000,
               meanReturn:110.4,meanLength:921,meanStd:.355,steps:73780224,report:walk,network:true,current:true,started:1765100000},
              {id:"b".repeat(8)+"-bbbb-bbbb-bbbb-"+"b".repeat(12),state:"done",taskKind:"motion",name:"nod",duration:1.5,iteration:400,total:400,
               meanReturn:20,meanLength:75,network:true,current:false,started:1765000000},
              {id:"../../etc"}];
  const asked=[];
  t.remoteRequest=async(r,path,body,binary)=>{
    assert.equal(r.remote.url,"https://mag.test:8443");asked.push(path);
    if(path==="/v1/jobs")return {jobs};
    if(path.endsWith("/history"))return {history:[{it:1,ret:5,len:2},{it:25,ret:40,len:9,report:walk},{it:"x",ret:1,len:1}]};
    if(path==="/v1/jobs/"+jobs[0].id)return {network:"123"};
    if(path.includes("/network"))return new Uint8Array([7]);
    throw Error("unexpected "+path);
  };
  await t.loadRuns();
  assert.deepEqual(t.runs.map(j=>j.name),["velocity","nod"]);
  assert.ok(t.el.trRuns.innerHTML.includes("750 / 3000"));
  assert.ok(t.el.trRuns.innerHTML.includes("0.21 m/s"));
  await t.showRun(t.runs[0]);
  assert.equal(t.viewing.id,jobs[0].id);
  assert.deepEqual(t.viewing.history.map(p=>p.it),[1,25]);
  assert.equal(tiles.fwd.textContent,"0.21 m/s");
  assert.equal(tiles.turn.textContent,"0.55 rad/s");
  assert.equal(tiles.stepping.textContent,"3.4");
  assert.equal(tiles.falls.textContent,"0 / 3");
  assert.equal(tiles.len.textContent,"18.42");
  await t.showRun(t.runs[0]);
  assert.equal(t.viewing,null);
  // Its network on the duck: the running job's by its revision, an earlier one's at once.
  let previewed=0;t.previewNetwork=()=>{previewed++;};
  await t.tryRun(t.runs[0]);
  assert.deepEqual(asked.slice(-2),["/v1/jobs/"+jobs[0].id,"/v1/jobs/"+jobs[0].id+"/network/123"]);
  assert.deepEqual(t.onnx.preview,{kind:"velocity"});
  await t.tryRun(t.runs[1]);
  assert.equal(asked.at(-1),"/v1/jobs/"+jobs[1].id+"/network");
  assert.deepEqual(t.onnx.preview,{kind:"motion",duration:1.5});
  assert.equal(previewed,2);
  // Not while a training runs here.
  t.run={};const before=asked.length;await t.tryRun(t.runs[1]);assert.equal(asked.length,before);t.run=null;
  // An older mag without the list says so.
  t.remoteRequest=async()=>{const e=Error("not found");e.http=404;throw e;};
  await t.loadRuns();
  assert.deepEqual(t.runs,[]);
  assert.ok(t.el.trRunsStatus.textContent.includes("does not list earlier runs"));
  console.log("Earlier runs on MAG passed");
}
