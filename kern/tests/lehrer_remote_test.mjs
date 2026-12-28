// Test the existing Trainer's transport selection without opening a viewport.
import strict from "node:assert/strict";
import fs from "node:fs";
// The panel catches what a run or a request throws (start(), reconnectRemote() and others end the run
// and show the error as the panel's status). An assertion that fails inside a stand-in for
// remotePractice or remoteRequest would so be shown there, not fail this test: every failed assertion
// is kept as it is thrown, and `passed()` - after the call that ran the stand-in, and at the end of
// the file - throws the first of them here.
const failedAssertions=[];
const kept=fn=>(...args)=>{
  const keep=error=>{failedAssertions.push(error);throw error;};
  try{const result=fn(...args);return result instanceof Promise?result.catch(keep):result;}catch(error){keep(error);}
};
const assert=Object.assign(kept(strict),Object.fromEntries(Object.entries(strict).map(([name,value])=>[name,typeof value==="function"&&name!=="AssertionError"?kept(value):value])));
const passed=()=>{if(failedAssertions.length)throw failedAssertions[0];};
globalThis.location = {pathname: "/editor/", search:""};
globalThis.window = {KERN_TRAINER_BUILD:"b".repeat(40)};
if (!globalThis.navigator) globalThis.navigator = {hardwareConcurrency: 8};
globalThis.localStorage = {getItem:()=>null,setItem:()=>{}};
const src=fs.readFileSync(new URL("../web/studio/trainer.mjs",import.meta.url),"utf8")
  .replace(/^import \{.*\} from .*;\n/m,'const tr=x=>x, escHtml=x=>x, toBase64=x=>Buffer.from(x).toString("base64");\n');
const {Trainer,encodeCheckpoint,decodeCheckpoint,frameCheckpoint,unframeCheckpoint,validLocalRecord,trainerOffer,TRAINER_RECIPES}=await import(
  "data:text/javascript;base64,"+Buffer.from(src+"\nexport {encodeCheckpoint,decodeCheckpoint,frameCheckpoint,unframeCheckpoint,validLocalRecord,trainerOffer,TRAINER_RECIPES};").toString("base64"));
const p=Trainer.prototype;
/** An error as remoteRequest throws it when mag does not answer: marked `remote` (trainer.mjs trainerRemoteFailure). */
const unreachable=message=>Object.assign(Error(message),{remote:true});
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
passed();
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
    throw Object.assign(unreachable(message),{http});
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
  passed();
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
    assert.fail("unexpected request "+path);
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
    assert.deepEqual(order.onnx.preview,{kind:"velocity"});   // (a walking network: it walks on the stage, and is to download)
    order.end(run);
  };
  await order.reconnectRemote({automatic:true});
  passed();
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
  assert.fail("unexpected request "+path);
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
passed();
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
  passed();
}
// A real timeout must not be interpreted as idle; local mode remains usable
// when there is no known remote job.
store.clear();
const offline=trainer("local");
offline.remoteRequest=async()=>{throw unreachable("timeout");};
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
  lost.remoteRequest=async (_,path)=>{if(path.endsWith("/checkpoint"))return ckpt;throw unreachable("Failed to fetch");};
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
    assert.fail("unexpected "+path);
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

// A training for one's own robot, and Pollen's recipes, on mag: the panel offers what mag's /v1/info
// names and posts a job the service takes (kern/tools/lehrer_remote.py validate(); the same job is
// lehrer_remote_test.py's test_a_training_for_ones_own_robot_that_ends_by_its_checks).
{
  const info={build:"b".repeat(40),workers:56,gpuRequired:true,tasks:["jump","stand","velocity","standup"],checkedTasks:["velocity","standup"],
    checkEvery:500,servos:["xl330","hd1910","hd1910-b"],ownServos:["hd1910-chris"],envsMax:73};
  const offer=trainerOffer("https://mag.test:8443",info);
  assert.deepEqual(offer,{url:"https://mag.test:8443",tasks:info.tasks,checkedTasks:info.checkedTasks,checkEvery:500,servos:info.servos,ownServos:info.ownServos,workers:56,envsMax:73,balance:false,head:false,headPlace:false});
  // (a mag of before these fields, and one that answers nonsense: nothing is offered beyond the motion)
  assert.deepEqual(trainerOffer("u",{build:"b".repeat(40),workers:56,gpuRequired:true}),{url:"u",tasks:[],checkedTasks:[],checkEvery:0,servos:[],ownServos:[],workers:56,envsMax:0,balance:false,head:false,headPlace:false});
  assert.deepEqual(trainerOffer("u",{tasks:["velocity","<b>",7],checkedTasks:["velocity","jump"],servos:"hd1910",ownServos:["../x","ok-1"],workers:-1,envsMax:1.5,checkEvery:"500"}),
    {url:"u",tasks:["velocity"],checkedTasks:["velocity"],checkEvery:0,servos:[],ownServos:["ok-1"],workers:0,envsMax:0,balance:false,head:false,headPlace:false});
  // (the upper bounds are Pollen's: docs/lehrer-mag.md "Stufen", docs/lehrer.md sections 10 and 11)
  assert.deepEqual(Object.fromEntries(Object.entries(TRAINER_RECIPES).map(([task,r])=>[task,r.iterations])),{velocity:50000,standup:15000,velstand:10000});
  const docs=fs.readFileSync(new URL("../docs/lehrer-mag.md",import.meta.url),"utf8");
  assert.match(docs,/`max_iterations`: 50 000 beim Laufen, 15 000 beim\s+Aufstehen/);

  const jobs={jobs:[{id:"c".repeat(8)+"-cccc-cccc-cccc-"+"c".repeat(12),taskKind:"velocity",iteration:19500},
    {id:"d".repeat(8)+"-dddd-dddd-dddd-"+"d".repeat(12),taskKind:"velocity",iteration:0},   // (never learned: nothing to go on from)
    {id:"e".repeat(8)+"-eeee-eeee-eeee-"+"e".repeat(12),taskKind:"standup",iteration:900},{id:"not a job",taskKind:"velocity",iteration:5}]};
  function robotTrainer(fields){
    const t=trainer("mag");
    t.remoteInfo=offer;
    t.engine={command:()=>{throw Error("a recipe has no keyframes to ask the engine for")}};
    Object.assign(t.el,{trWhat:field("velocity"),trServo:field("hd1910"),trMass:field("0,82"),trEndByChecks:{checked:true},trPasses:field(3),trGoOn:{checked:true},
      trIterations:field(50000),trEnvs:field(73),...fields});
    t.asked=[];
    t.remoteRequest=async (_,path)=>{t.asked.push(path);if(path==="/v1/jobs")return jobs;assert.fail("unexpected request "+path);};
    t.spawn=t.runLocal=()=>{throw Error("mag's training must not run here")};
    return t;
  }
  const started=async t=>{let body=null,run=null;t.remotePractice=async r=>{run=r;body=r.remote.body;t.end(r);};await t.start();return {body,run};};
  // Walking for the HD-1910 duck, weighed, ending by mag's checks, going on from the earlier walking run.
  {
    const t=robotTrainer({});
    const {body,run}=await started(t);
    assert.deepEqual(t.asked,["/v1/jobs"]);
    const {id,...job}=body;
    assert.match(id,/^[a-f0-9-]{36}$/);
    assert.deepEqual(job,{build:"b".repeat(40),task:"velocity",iterations:50000,envs:73,seed:7,servo:"hd1910",robotMass:0.82,endAfterPasses:3,goOnFrom:[jobs.jobs[0].id]});
    assert.equal(run.task,"velocity");assert.equal(run.name,"velocity");assert.equal(run.label,"velocity");assert.equal(run.move,null);
    assert.deepEqual(run.robot,{servo:"hd1910",mass:0.82,toes:null,head:null,headForward:null,headUp:null,passes:3,asked:true});
  }
  // The network the duck runs on, for the duck as it was weighed: whole and at the toes. Its checks count once the recipe's curricula are through.
  {
    const t=robotTrainer({trWhat:field("velstand"),trToes:field("0,2675"),trHead:field("0,372"),trMass:field("0,782"),trGoOn:{checked:false},trIterations:field(10000)});
    t.remoteInfo={...offer,tasks:[...offer.tasks,"velstand"],checkedTasks:[...offer.checkedTasks,"velstand"],balance:true,head:true};
    const {body}=await started(t);
    const {id,...job}=body;
    assert.deepEqual(job,{build:"b".repeat(40),task:"velstand",iterations:10000,envs:73,seed:7,initStd:0.2,servo:"hd1910",robotMass:0.782,robotToes:0.2675,robotHead:0.372,endAfterPasses:3,endNotBefore:1400});
    // (what cannot be is said, and nothing is asked of mag: more than the whole, no weight, a mag that does not know it yet)
    for(const [fields,info,why] of [[{trToes:field("0,9")},{},/less than the whole/],[{trMass:field(""),trToes:field("0,3")},{},/enter the weight too/],[{trToes:field("0,3")},{balance:false},/measured balance yet/],[{trHead:field("0,9")},{},/less than the whole robot/],[{trToes:field("0,3"),trHead:field("0,37")},{head:false},/head's weight yet/]]){
      const u=robotTrainer(fields);
      u.remoteInfo={...offer,balance:true,...info};
      assert.throws(()=>u.chosenRobot("velocity"),why);
    }
  }
  // Getting up for one's own measured servos, not weighed, to its last iteration, from nothing: only what is set is sent.
  {
    const t=robotTrainer({trWhat:field("standup"),trServo:field("hd1910-chris"),trMass:field(""),trEndByChecks:{checked:false},trGoOn:{checked:false},trIterations:field(15000)});
    const {body}=await started(t);
    assert.deepEqual(t.asked,[]);
    const {id,...job}=body;
    assert.deepEqual(job,{build:"b".repeat(40),task:"standup",iterations:15000,envs:73,seed:7,servo:"hd1910-chris"});
  }
  // Pollen's servos are nobody's to name, and more ducks than mag gives a worker are not asked for.
  {
    const t=robotTrainer({trServo:field("xl330"),trMass:field(""),trGoOn:{checked:false},trEnvs:field(4096),trPasses:field(500)});
    const {body}=await started(t);
    assert.equal("servo" in body,false);assert.equal("robotMass" in body,false);
    assert.equal(body.envs,73);assert.equal(body.endAfterPasses,100);
  }
  // The level's motion on mag is for the robot too - and ends as ever (mag checks no motion).
  {
    const t=robotTrainer({trWhat:field("motion")});
    t.engine={command:c=>{assert.equal(c.cmd,"trainerTask");return {ok:true,task:motionTask,name:"wave"};}};
    const {body,run}=await started(t);
    assert.deepEqual(t.asked,[]);
    assert.equal(body.task,motionTask);assert.equal(body.servo,"hd1910");assert.equal(body.robotMass,0.82);
    assert.equal("endAfterPasses" in body,false);assert.equal("goOnFrom" in body,false);
    assert.equal(run.move,"wave");
  }
  // Nothing starts that mag would refuse or that is not what the panel says.
  for(const [fields,change,said] of [
    [{trMass:field("3")},null,/between 0\.3 and 2 kg/],[{trMass:field("heavy")},null,/between 0\.3 and 2 kg/],
    [{trServo:field("hd1910-anna")},null,/does not train for these servos/],
    [{},t=>{t.remoteInfo=trainerOffer("u",{workers:56});},/choose mag under Where/],     // (a mag that names no recipes)
    [{},t=>{t.el.trCompute.value="local";},/choose mag under Where/],                     // (a recipe is mag's, never this device's)
    [{},t=>{t.remoteRequest=async()=>{throw unreachable("MAG did not respond")};},/MAG did not respond/],   // (asked to go on, and mag does not say from what)
  ]){
    const t=robotTrainer(fields);
    change?.(t);
    const {body}=await started(t);
    assert.equal(body,null);assert.equal(t.run,null);assert.equal(!!t.localBusy,false);
    assert.match(t.message,said);
  }
  // What mag answers is what the panel says: the training it goes on from, or that there is none.
  for(const [origin,said] of [[jobs.jobs[0].id,"Goes on from mag's training cccccccc."],[undefined,/it begins from nothing/]]){
    const t=robotTrainer({});
    const id="f".repeat(8)+"-ffff-ffff-ffff-"+"f".repeat(12);
    const run=t.run={task:"velocity",robot:{asked:true},remote:{id:null,body:{id,goOnFrom:[jobs.jobs[0].id]}},history:[],iteration:0,total:50000};
    t.stats=t.goal=()=>{};
    t.remoteRequest=async (_,path)=>{
      assert.equal(path,"/v1/jobs");
      // (ended by mag's check, not from this Studio: mag-bericht.sh asked the service to stop it)
      return {id,state:"stopped",message:"Stopped; latest network and checkpoint kept",workers:56,gpus:2,interrupted:false,total:50000,
        stats:{iteration:21000,collectSeconds:1,learnSeconds:1},network:null,config:{task:"velocity",endAfterPasses:3,...(origin?{goOnFrom:origin}:{})}};
    };
    t.restoreRemoteHistory=async()=>{};
    await p.remotePractice.call(t,run);
    if(typeof said==="string")assert.equal(t.note,said);else assert.match(t.note,said);
    assert.match(t.message,/^Stopped on mag, not from this Studio: by its checks \(its last 3 checked networks passed\) or by someone else\./);
    assert.deepEqual(t.remoteDone,{id,state:"stopped",iteration:21000,total:50000,name:undefined});
  }
  // Stopped from here, or interrupted by mag's service, it says what mag says.
  for(const [stopping,interrupted,message] of [[true,false,"Stopped; latest network and checkpoint kept"],[false,true,"Saved as MAG's service ended; it continues when the service starts again"]]){
    const t=robotTrainer({});
    const id="f".repeat(8)+"-ffff-ffff-ffff-"+"f".repeat(12);
    const run=t.run={task:"velocity",remote:{id,stopping},history:[],iteration:0,total:50000};
    t.stats=t.goal=()=>{};
    t.restoreRemoteHistory=async()=>{};
    t.remoteRequest=async()=>({id,state:"stopped",message,workers:56,interrupted,stats:null,network:null,config:{task:"velocity",endAfterPasses:3}});
    await p.remotePractice.call(t,run);
    assert.equal(t.message,message);
  }
  // A stand-up training found on mag (the standing order's, or one started elsewhere) is shown with its robot.
  {
    const found=trainer("local");
    const cfg={task:"standup",iterations:15000,envs:73,seed:1,servo:"hd1910",robotMass:0.82,endAfterPasses:3};
    found.remoteRequest=async (_,path)=>{
      if(path==="/v1/current")return {...active,taskKind:"standup",envs:73,total:15000,config:cfg};
      if(path.endsWith("/history"))return {history:[]};
      assert.fail("unexpected request "+path);
    };
    let shown=null;
    found.remotePractice=async run=>{shown={task:run.task,robot:run.robot,total:run.total};found.end(run);};
    await found.reconnectRemote({automatic:true});
    assert.deepEqual(shown,{task:"standup",robot:{servo:"hd1910",mass:0.82,toes:null,head:null,headForward:null,headUp:null,passes:3},total:15000});
    // (its check on the tile: from how many of its five starts the duck is up)
    const tile={};
    found.host={querySelector:sel=>sel==='[data-stat="up"] b'?tile:{}};
    found.text=(node,value)=>{node.textContent=String(value);};
    found.goal({task:"standup"},{front:{up:true},back:{up:true},sitting:{up:true},standing:{up:true},side:{up:false},up:4});
    assert.equal(tile.textContent,"4 / 5");
  }
  console.log("A training for one's own robot and Pollen's recipes on MAG passed");
}

// A lost connection and a fault of the Studio's own are told apart - by what remoteRequest marks, not
// by a message: mag not answering is "reconnecting" and tried again; anything else thrown while a run
// on mag is followed (a programming error) is the panel's status with its message, goes to the
// console, and nothing is tried again as if mag were away.
{
  const jid="a".repeat(8)+"-aaaa-aaaa-aaaa-"+"a".repeat(12);
  const said=[];
  const quiet=async fn=>{const real=console.error;console.error=(...args)=>said.push(args);try{return await fn();}finally{console.error=real;}};
  // remoteRequest itself: whatever fails on the way to mag is marked, an HTTP status keeps its number.
  {
    const t=trainer("mag"),realFetch=globalThis.fetch;
    try{
      for(const [answer,http,message] of [
        [()=>Promise.reject(new TypeError("Failed to fetch")),undefined,"Failed to fetch"],
        [async()=>({ok:false,status:503,json:async()=>({error:"MAG job storage unavailable"})}),503,"MAG job storage unavailable"],
        [async()=>({ok:false,status:404,json:async()=>{throw SyntaxError("no JSON")}}),404,"MAG HTTP 404"],
        [async()=>({ok:true,json:async()=>{throw SyntaxError("Unexpected token <")}}),undefined,"Unexpected token <"],
      ]){
        globalThis.fetch=answer;
        const error=await p.remoteRequest.call(t,{remote:{url:"https://mag.test:8443"}},"/v1/current").then(()=>null,e=>e);
        assert.equal(error?.message,message);assert.equal(error.remote,true);assert.equal(error.http,http);
      }
      // (no answer in time)
      globalThis.fetch=(_,options)=>new Promise((_,reject)=>options.signal.addEventListener("abort",()=>reject(Error("aborted"))));
      const late=await p.remoteRequest.call(t,{remote:{url:"https://mag.test:8443"}},"/v1/current",undefined,false,20).then(()=>null,e=>e);
      assert.match(late.message,/interrupted|did not respond/);assert.equal(late.remote,true);
    }finally{globalThis.fetch=realFetch;}
  }
  // Reconnecting to a job this device knows of (the workspace is open: it probes again by itself).
  const known=()=>{
    store.clear();
    store.set("kern-lehrer.remote-job",JSON.stringify({url:"https://mag.test:8443",id:jid,stopping:false}));
    const t=trainer("mag");
    t.s={};t.remoteProbeTimer=null;
    t.status=(message,error=false)=>{t.message=message;t.statusError=error;};
    return t;
  };
  const job={id:jid,taskKind:"motion",state:"running",total:1500,envs:8,workers:56,gpus:1,stats:null,network:null,config:{task:"motion:{}",iterations:1500,envs:8,seed:1}};
  // mag does not answer: the reconnecting status, and a next try in five seconds - as before.
  for(const error of [unreachable("Failed to fetch"),Object.assign(Error("MAG HTTP 502"),{http:502})]){
    const t=known();
    t.remoteRequest=async()=>{throw error;};
    await quiet(()=>t.reconnectRemote({automatic:true}));
    assert.equal(t.message,"MAG connection interrupted — job may still be running. Reconnecting ...");
    assert.equal(t.statusError,true);assert.equal(t.run,null);
    assert.notEqual(t.remoteProbeTimer,null,"a lost connection is tried again");
    clearTimeout(t.remoteProbeTimer);
  }
  assert.deepEqual(said,[]);
  // The Studio's own fault, wherever it is thrown while the found run is taken up: said as what it is, once.
  for(const [where,arrange] of [
    ["recoveredConfig",t=>{t.recoveredConfig=()=>{throw TypeError("cfg is not iterable");};}],
    ["restoreRemoteHistory",t=>{t.goal=()=>{throw TypeError("cfg is not iterable");};t.remoteRequest=async (_,path)=>path.endsWith("/history")?{history:[{it:1,ret:1,len:1,report:{}}]}:job;}],
    ["remotePractice",t=>{t.remotePractice=async()=>{throw TypeError("cfg is not iterable");};}],
  ]){
    const t=known();
    let requests=0;
    t.remoteRequest=async (_,path)=>{requests++;return path.endsWith("/history")?{history:[]}:job;};
    arrange(t);
    said.length=0;
    await quiet(()=>t.reconnectRemote({automatic:true}));
    assert.equal(t.message,"Studio error: cfg is not iterable",where);
    assert.equal(t.statusError,true,where);assert.equal(t.run,null,where);
    assert.equal(t.remoteProbeTimer,null,where+": not tried again as if mag were away");
    assert.equal(said.length,1,where);assert.ok(said[0][0] instanceof TypeError,where);
  }
  // The same while a run is followed (remotePractice's own loop): a fault ends it at once, with one request;
  // a lost connection says so and asks again until mag answers.
  {
    const t=known();
    const run=t.run={task:"motion",remote:{id:jid,url:"https://mag.test:8443"},history:[],iteration:0,total:1500};
    let requests=0;
    t.remoteRequest=async()=>{requests++;return {...job,stats:{iteration:5,collectSeconds:1,learnSeconds:1}};};
    t.stats=()=>{throw RangeError("Invalid array length");};
    said.length=0;
    await quiet(()=>p.remotePractice.call(t,run));
    assert.equal(requests,1);assert.equal(t.run,null);
    assert.equal(t.message,"Studio error: Invalid array length");assert.equal(t.statusError,true);
    assert.equal(said.length,1);assert.ok(said[0][0] instanceof RangeError);
  }
  {
    const t=known(),seen=[];
    const run=t.run={task:"motion",remote:{id:jid,url:"https://mag.test:8443"},history:[],iteration:0,total:1500};
    let requests=0;
    t.status=(message,error=false)=>{seen.push([message,error]);t.message=message;};
    t.stats=t.goal=()=>{};t.restoreRemoteHistory=async()=>{};
    t.remoteRequest=async()=>{if(++requests===1)throw unreachable("Failed to fetch");return {...job,state:"done",message:"Training complete"};};
    said.length=0;
    await quiet(()=>p.remotePractice.call(t,run));
    assert.equal(requests,2,"a lost connection is asked again");
    assert.deepEqual(seen.find(([m])=>m.startsWith("MAG connection interrupted")),["MAG connection interrupted: Failed to fetch — job may still be running. Reconnecting ...",true]);
    assert.equal(t.message,"Training complete");assert.deepEqual(said,[]);
  }
  // The run's history: mag not giving it is a note, as before; a fault in showing it is not hidden as one.
  {
    const t=known();
    const run=t.run={task:"motion",remote:{id:jid},history:[],iteration:0,total:1500};
    t.remoteRequest=async()=>{throw unreachable("Failed to fetch");};
    await p.restoreRemoteHistory.call(t,run);
    assert.equal(t.note,"Progress history temporarily unavailable.");
    t.remoteRequest=async()=>({history:[{it:1,ret:1,len:1,report:{}}]});
    t.goal=()=>{throw TypeError("cfg is not iterable");};
    await assert.rejects(p.restoreRemoteHistory.call(t,run),/cfg is not iterable/);
    t.run=null;
  }
  store.clear();
  console.log("A lost connection and a fault of the Studio's own are told apart");
}
// (no assertion failed where the panel caught it)
passed();
