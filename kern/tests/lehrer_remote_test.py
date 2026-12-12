#!/usr/bin/env python3
"""Exercise real HTTP and subprocess control without GPUs or systemd."""
import importlib.util
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from unittest.mock import patch
import urllib.error
import urllib.request
from types import SimpleNamespace
import uuid

TOOLS=Path(__file__).resolve().parents[1]/"tools"
def load(name,path):
    spec=importlib.util.spec_from_file_location(name,path)
    mod=importlib.util.module_from_spec(spec);spec.loader.exec_module(mod);return mod
remote=load("remote",TOOLS/"lehrer_remote.py")
exclusive=load("exclusive",TOOLS/"mag-exclusive.py")
BUILD="b"*40
ORIGIN="https://kernengine.de"
FAKE=r'''#!/usr/bin/env python3
import json,os,signal,sys,time,struct
from pathlib import Path
if "--hip-check" in sys.argv:
    print("HIP devices: 2",flush=True);sys.exit(0)
stop=False
def halt(*args):
    global stop
    stop=True
signal.signal(signal.SIGTERM,halt)
args=sys.argv
out=Path(args[args.index("--out")+1])
ckpt=Path(args[args.index("--checkpoint")+1])
total=int(args[args.index("--iterations")+1])
first=1
if "--resume" in args:
    first=struct.unpack_from("<Ii",Path(args[args.index("--resume")+1]).read_bytes())[1]+1
elif "--weiter-von" in args:   # (another training's learner goes on: from its iteration)
    first=struct.unpack_from("<Ii",Path(args[args.index("--weiter-von")+1]).read_bytes())[1]+1
    print("going on from "+args[args.index("--weiter-von")+1],flush=True)
for it in range(first,total+1):
    time.sleep(.04)
    tmp=out.with_suffix(".tmp");tmp.write_bytes(b"onnx");os.replace(tmp,out)
    row=json.dumps(dict(iteration=it,steps=it*20,episodes=1,meanReturn=.1,meanLength=20,meanStd=.1,collectSeconds=.02,learnSeconds=.02,sps=500,snapshot=True,report={"meanErrorDeg":2}))
    payload=struct.pack("<Ii",0x4b4c4e33,it)
    for part in (b"KERNPPO2fake",b"collectors",b"",b"onnx",row.encode()):
        payload+=struct.pack("<Q",len(part))+part
    tmp=ckpt.with_suffix(".tmp");tmp.write_bytes(payload);os.replace(tmp,ckpt)
    print("KERN_PROGRESS "+row,flush=True)
    if stop:break
'''
class RemoteTest(unittest.TestCase):
    def setUp(self):
        self.tmp=tempfile.TemporaryDirectory()
        self.root=Path(self.tmp.name)
        binary=self.root/"fake";binary.write_text(FAKE);binary.chmod(0o700)
        lock=self.root/"gpu.lock";lock.touch();Path(str(lock)+".idol").touch()
        self.server=remote.Server(SimpleNamespace(jobs=str(self.root/"jobs"),binary=str(binary),build=BUILD,
            origin=[ORIGIN],gpu_lock=str(lock),hook="",port=0,tailnet_only=True))
        self.base="http://127.0.0.1:"+str(self.server.server_address[1])
        self.thread=threading.Thread(target=self.server.serve_forever);self.thread.start()
        self.id=str(uuid.uuid4())
        self.body=dict(id=self.id,build=BUILD,task="stand",iterations=300,envs=1,seed=1)
    def tearDown(self):
        job=self.server.job
        self.server.closing=True  # (its retry thread too)
        if job and job.state not in remote.TERMINAL:
            job.control("stop");job.thread.join(10)
        self.server.shutdown();self.thread.join(5);self.server.server_close()
        self.tmp.cleanup()
    def request(self,path,body=None,marker="1",origin=ORIGIN,method=None):
        data=None if body is None else body if isinstance(body,bytes) else json.dumps(body).encode()
        req=urllib.request.Request(self.base+path,data=data,headers={"X-Kern-Lehrer":marker,
            "Origin":origin,"Content-Type":"application/octet-stream" if isinstance(body,bytes) else "application/json"},method=method)
        try:
            with urllib.request.urlopen(req,timeout=3) as r:
                content=r.read()
                return r.status,r.headers, json.loads(content) if r.headers.get_content_type()=="application/json" else content
        except urllib.error.HTTPError as e:
            return e.code,e.headers,json.loads(e.read())
    def job(self):
        code,_,data=self.request("/v1/jobs/"+self.id)
        self.assertEqual(code,200);return data
    def wait(self,predicate):
        end=time.monotonic()+10
        while time.monotonic()<end:
            data=self.job()
            if predicate(data):return data
            time.sleep(.05)
        self.fail("job state did not arrive: "+repr(data))
    def test_auth_validation_and_control(self):
        self.assertEqual(self.request("/v1/info",marker="bad")[0],403)
        self.assertEqual(self.request("/v1/info")[0],200)
        self.assertEqual(self.request("/v1/jobs",self.body,marker="")[0],403)
        self.assertEqual(self.request("/v1/info",origin="https://bad.example",method="OPTIONS")[0],403)
        self.assertEqual(self.request("/v1/info",method="OPTIONS")[0],204)
        self.assertEqual(self.request("/v1/info",origin="https://bad.example")[0],403)
        self.assertEqual(self.request("/v1/jobs",{**self.body,"build":"0"*40})[0],400)
        self.assertEqual(self.request("/v1/jobs",{**self.body,"task":"--out /tmp/evil"})[0],400)
        self.assertEqual(self.request("/v1/jobs",{**self.body,"task":"walk"})[0],400)
        # (the trainer's named tasks, Pollen's velocity recipe among them)
        for task in ("jump","stand","velocity"):
            self.assertEqual(remote.validate({**self.body,"task":task},BUILD,4)["task"],task)
        # (the robot's servos: Pollen's XL330 by default, the HD-1910 by name, nothing else)
        self.assertNotIn("servo",remote.validate({**self.body,"servo":"xl330"},BUILD,4))
        self.assertEqual(remote.validate({**self.body,"servo":"hd1910"},BUILD,4)["servo"],"hd1910")
        self.assertEqual(self.request("/v1/jobs",{**self.body,"servo":"--out /tmp/evil"})[0],400)
        # (the built robot's weight, weighed: kilograms, nothing else)
        self.assertNotIn("robotMass",remote.validate(self.body,BUILD,4))
        self.assertEqual(remote.validate({**self.body,"servo":"hd1910","robotMass":0.812},BUILD,4)["robotMass"],0.812)
        self.assertEqual(self.request("/v1/jobs",{**self.body,"robotMass":812})[0],400)
        self.assertEqual(self.request("/v1/jobs",{**self.body,"robotMass":"0.8"})[0],400)
        self.assertEqual(self.request("/v1/jobs",{**self.body,"envs":0})[0],400)
        self.assertEqual(self.request("/v1/jobs",self.body)[0],200)
        self.assertEqual(self.request("/v1/jobs",self.body)[2]["id"],self.id)
        self.assertEqual(self.request("/v1/jobs",{**self.body,"id":str(uuid.uuid4())})[0],409)
        data=self.wait(lambda d:d["state"]=="running" and d["network"])
        self.assertEqual(data["gpus"],2)
        self.assertEqual(data["workers"],len(os.sched_getaffinity(0)))
        self.assertEqual(self.request("/v1/current")[2]["id"],self.id)
        self.assertEqual(self.request("/v1/jobs/"+self.id+"/pause",{})[2]["state"],"paused")
        # A buffered in-flight iteration can arrive just after the pause acknowledgment.
        time.sleep(.12);before=self.job()["stats"]["iteration"]
        time.sleep(.15);self.assertEqual(self.job()["stats"]["iteration"],before)
        self.assertEqual(self.request("/v1/jobs/"+self.id+"/resume",{})[2]["state"],"running")
        self.wait(lambda d:d["stats"]["iteration"]>before)
        self.assertEqual(self.request("/v1/jobs/"+self.id+"/stop",{})[0],200)
        data=self.wait(lambda d:d["state"] in remote.TERMINAL)
        self.assertEqual(data["state"],"stopped")
        self.assertEqual(self.request("/v1/jobs/"+self.id+"/network/"+data["network"])[2],b"onnx")
        self.assertTrue((self.root/"jobs"/self.id/"learner.ckpt").exists())
        # Both lock files must be available after the job ends.
        import fcntl
        for filename in ("gpu.lock","gpu.lock.idol"):
            with (self.root/filename).open("rb") as f:fcntl.flock(f,fcntl.LOCK_EX|fcntl.LOCK_NB)
    def test_cancel_waiting(self):
        import fcntl
        with (self.root/"gpu.lock.idol").open("rb") as f:
            fcntl.flock(f,fcntl.LOCK_SH)
            self.assertEqual(self.request("/v1/jobs",self.body)[0],200)
            self.assertEqual(self.request("/v1/jobs/"+self.id+"/stop",{})[0],200)
            data=self.wait(lambda d:d["state"] in remote.TERMINAL)
            self.assertEqual(data["state"],"stopped")
            self.assertIsNone(self.server.job.proc)
    def test_finish(self):
        self.assertEqual(self.request("/v1/jobs",{**self.body,"iterations":2})[0],200)
        data=self.wait(lambda d:d["state"] in remote.TERMINAL)
        self.assertEqual(data["state"],"done")
        self.assertEqual(data["stats"]["iteration"],2)
        self.assertEqual(data["config"]["task"],"stand")
        self.assertEqual(data["config"]["seed"],1)
        history=self.request("/v1/jobs/"+self.id+"/history")[2]["history"]
        self.assertEqual([p["it"] for p in history],[1,2])
        self.assertAlmostEqual(history[-1]["len"],.4)

    def test_earlier_runs(self):
        # The trainings MAG keeps are listed newest first; an earlier one's curve (with its evaluations),
        # its last network and its checkpoint stay readable after the next has started.
        first=self.id
        self.assertEqual(self.request("/v1/jobs",{**self.body,"iterations":2})[0],200)
        self.wait(lambda d:d["state"] in remote.TERMINAL)
        self.id=str(uuid.uuid4())
        self.assertEqual(self.request("/v1/jobs",{**self.body,"id":self.id,"task":"velocity","iterations":300})[0],200)
        self.wait(lambda d:d["state"]=="running" and d["network"])
        code,_,data=self.request("/v1/jobs")
        self.assertEqual(code,200)
        jobs=data["jobs"]
        self.assertEqual([j["id"] for j in jobs],[self.id,first])
        self.assertEqual([j["current"] for j in jobs],[True,False])
        self.assertEqual([j["taskKind"] for j in jobs],["velocity","stand"])
        self.assertEqual((jobs[1]["state"],jobs[1]["iteration"],jobs[1]["total"],jobs[1]["network"]),("done",2,2,True))
        self.assertGreaterEqual(jobs[0]["started"],jobs[1]["started"])
        history=self.request("/v1/jobs/"+first+"/history")[2]["history"]
        self.assertEqual([p["it"] for p in history],[1,2])
        self.assertEqual(history[-1]["report"],{"meanErrorDeg":2})
        self.assertEqual(self.request("/v1/jobs/"+first+"/network")[2],b"onnx")
        code,_,archive=self.request("/v1/jobs/"+first+"/checkpoint")
        self.assertEqual(code,200)
        meta,payload=remote.decode_archive(archive)
        self.assertEqual((meta["config"]["task"],meta["iteration"]),("stand",2))
        # (no control of an earlier run, and nothing of an unknown one)
        self.assertEqual(self.request("/v1/jobs/"+first+"/stop",{})[0],404)
        self.assertEqual(self.request("/v1/jobs/"+str(uuid.uuid4())+"/history")[0],404)
        self.assertEqual(self.request("/v1/jobs/"+first+"/../current")[0],404)
        # A job of before "created" (an older service wrote it): ordered by its folder's oldest file.
        record=json.loads((self.root/"jobs"/first/"job.json").read_text())
        del record["public"]["created"]
        (self.root/"jobs"/first/"job.json").write_text(json.dumps(record))
        jobs=self.request("/v1/jobs")[2]["jobs"]
        self.assertEqual([j["id"] for j in jobs],[self.id,first])
        self.assertIsInstance(jobs[1]["started"],float)

    def test_a_training_goes_on_from_the_furthest_earlier_one(self):
        # Three earlier trainings: stand to 3, velocity (the HD-1910) to 2 and to 5, velocity on other
        # servos to 6. A new velocity training for the HD-1910 that may go on from any of them takes the
        # one of its task and servos that got furthest - not from nothing.
        earlier=[]
        for task,servo,rounds in (("stand","hd1910",3),("velocity","hd1910",2),("velocity","hd1910",5),("velocity",None,6)):
            self.id=str(uuid.uuid4());earlier.append(self.id)
            body={**self.body,"id":self.id,"task":task,"iterations":rounds}
            if servo:body["servo"]=servo
            self.assertEqual(self.request("/v1/jobs",body)[0],200)
            self.wait(lambda d:d["state"]=="done")
        self.id=str(uuid.uuid4())
        body={**self.body,"id":self.id,"task":"velocity","servo":"hd1910","robotMass":0.8,"iterations":9,"goOnFrom":earlier+[str(uuid.uuid4())]}
        code,_,job=self.request("/v1/jobs",body)
        self.assertEqual(code,200)
        self.assertEqual(job["config"]["goOnFrom"],earlier[2])
        # (asked again - the updater's next run -: the same job, whatever the candidates are by then)
        self.assertEqual(self.request("/v1/jobs",{**body,"goOnFrom":earlier[:1]})[2]["id"],self.id)
        self.assertEqual(self.request("/v1/jobs",{**body,"iterations":10})[0],409)
        done=self.wait(lambda d:d["state"]=="done")
        self.assertEqual(done["stats"]["iteration"],9)
        log=(self.root/"jobs"/self.id/"training.log").read_text()
        self.assertIn("going on from "+str(self.root/"jobs"/earlier[2]/"learner.ckpt"),log)
        self.assertEqual([p["it"] for p in self.request("/v1/jobs/"+self.id+"/history")[2]["history"]],[6,7,8,9])
        # None that fits (another task; one that already reached this one's end): from nothing, and it says nothing of it.
        self.id=str(uuid.uuid4())
        code,_,job=self.request("/v1/jobs",{**self.body,"id":self.id,"task":"jump","iterations":2,"goOnFrom":earlier})
        self.assertEqual(code,200);self.assertNotIn("goOnFrom",job["config"])
        self.wait(lambda d:d["state"]=="done")
        self.id=str(uuid.uuid4())
        code,_,job=self.request("/v1/jobs",{**self.body,"id":self.id,"task":"stand","servo":"hd1910","iterations":3,"goOnFrom":earlier[0]})
        self.assertEqual(code,200);self.assertNotIn("goOnFrom",job["config"])
        self.wait(lambda d:d["state"]=="done")
        for bad in ("x",["x"],7,[earlier[0]]*33,{"id":earlier[0]}):
            self.assertEqual(self.request("/v1/jobs",{**self.body,"id":str(uuid.uuid4()),"goOnFrom":bad})[0],400)

    def test_checkpoint_roundtrip(self):
        self.assertEqual(self.request("/v1/jobs",self.body)[0],200)
        self.wait(lambda d:d["stats"] and d["stats"]["iteration"]>=2)
        self.assertEqual(self.request("/v1/jobs/"+self.id+"/pause",{})[0],200)
        code,_,archive=self.request("/v1/jobs/"+self.id+"/checkpoint")
        self.assertEqual(code,200)
        meta,payload=remote.decode_archive(archive)
        self.assertEqual(meta["backend"],"mag")
        self.assertEqual(meta["config"]["task"],"stand")
        self.assertEqual(meta["iteration"],remote.native_checkpoint_iteration(payload))
        self.assertEqual(remote.native_checkpoint_network(payload),b"onnx")
        target="/v1/checkpoints/"+str(uuid.uuid4())
        self.assertEqual(self.request(target,archive)[0],409)
        self.assertEqual(self.request("/v1/jobs/"+self.id+"/stop",{})[0],200)
        self.wait(lambda d:d["state"] in remote.TERMINAL)
        self.assertEqual(self.request(target,archive[:-1]+bytes([archive[-1]^1]))[0],400)
        bad=remote.encode_archive({**meta,"build":"0"*40},payload)
        self.assertEqual(self.request(target,bad)[0],400)
        self.assertEqual(self.request(target,b"onnx")[0],400)
        code,_,resumed=self.request(target,archive)
        self.assertEqual(code,200)
        self.id=resumed["id"]
        self.assertEqual(self.request(target,archive)[0],200)
        self.assertEqual((self.root/"jobs"/self.id/"resume.ckpt").read_bytes(),payload)
        self.wait(lambda d:d["stats"] and d["stats"]["iteration"]>meta["iteration"])
        history=self.request("/v1/jobs/"+self.id+"/history")[2]["history"]
        self.assertEqual(history[0]["it"],1)

    def test_checkpoint_follows_the_trainer_not_the_commit(self):
        # The trainer's id says what a build computes (trainer_id.sh, kern_lehrer --kennung). A
        # service of another commit but the same id continues a paused training's checkpoint; one of
        # another id refuses it and says why - also a checkpoint of before the id (it names a commit).
        repo=TOOLS.parents[1]
        head=subprocess.run(["git","-C",str(repo),"rev-parse","HEAD"],capture_output=True,text=True,check=True).stdout.strip()
        self.assertEqual(self.request("/v1/jobs",self.body)[0],200)
        self.wait(lambda d:d["stats"] and d["stats"]["iteration"]>=2)
        self.assertEqual(self.request("/v1/jobs/"+self.id+"/stop",{})[0],200)
        self.wait(lambda d:d["state"] in remote.TERMINAL)
        self.server.job.thread.join(5)
        meta,payload=remote.decode_archive(self.request("/v1/jobs/"+self.id+"/checkpoint")[2])
        self.assertEqual(meta["build"],BUILD)
        # (an update to another commit that computes the same: the same id)
        self.reopen(BUILD)
        info=self.request("/v1/info")[2]
        self.assertEqual(info["build"],BUILD)
        blob=subprocess.run(["git","-C",str(repo),"hash-object",str(TOOLS/"lehrer_remote.py")],capture_output=True,text=True,check=True).stdout.strip()
        self.assertEqual(info["service"],blob)
        target="/v1/checkpoints/"+str(uuid.uuid4())
        for other in ("c"*40,head):
            code,_,refused=self.request(target,remote.encode_archive({**meta,"build":other},payload))
            self.assertEqual(code,400)
            self.assertIn("another trainer",refused["error"])
            self.assertIn("what training computes has changed",refused["error"])
        code,_,resumed=self.request(target,remote.encode_archive(meta,payload))
        self.assertEqual(code,200)
        self.assertEqual(resumed["build"],BUILD)
        self.id=resumed["id"]
        self.wait(lambda d:d["stats"] and d["stats"]["iteration"]>meta["iteration"])
        # A service of another trainer refuses it.
        self.assertEqual(self.request("/v1/jobs/"+self.id+"/stop",{})[0],200)
        self.wait(lambda d:d["state"] in remote.TERMINAL)
        self.server.job.thread.join(5)
        self.reopen("d"*40)
        code,_,refused=self.request("/v1/checkpoints/"+str(uuid.uuid4()),remote.encode_archive(meta,payload))
        self.assertEqual(code,400)
        self.assertIn("another trainer",refused["error"])
        # And a Studio of another trainer gets no job, with the reason.
        code,_,refused=self.request("/v1/jobs",{**self.body,"id":str(uuid.uuid4())})
        self.assertEqual(code,400)
        self.assertIn("different trainers",refused["error"])

    def reopen(self,build=BUILD):
        old=self.server
        old.closing=True
        old.shutdown();self.thread.join(5);old.server_close()
        self.server=remote.Server(SimpleNamespace(jobs=str(self.root/"jobs"),binary=str(self.root/"fake"),build=build,
            origin=[ORIGIN],gpu_lock=str(self.root/"gpu.lock"),hook="",port=0,tailnet_only=True))
        self.base="http://127.0.0.1:"+str(self.server.server_address[1])
        self.thread=threading.Thread(target=self.server.serve_forever);self.thread.start()

    def test_completed_job_survives_restart(self):
        body={**self.body,"iterations":2}
        self.assertEqual(self.request("/v1/jobs",body)[0],200)
        prior=self.wait(lambda d:d["state"] in remote.TERMINAL)
        self.server.job.thread.join(5)
        self.reopen()
        self.assertEqual(self.request("/v1/current")[2],prior)
        self.assertEqual(self.request("/v1/jobs",body)[2],prior)
        self.assertEqual(self.request("/v1/jobs/"+self.id+"/network/"+prior["network"])[2],b"onnx")
        self.assertIsNone(self.server.job.proc)

    def crash(self, iterations):
        """A job whose service died while it ran: its record says running, its checkpoint is kept."""
        self.assertEqual(self.request("/v1/jobs",{**self.body,"iterations":iterations})[0],200)
        self.wait(lambda d:d["state"]=="running" and (d.get("stats") or {}).get("iteration",0)>=3)
        job=self.server.job
        job.control("stop");job.thread.join(10)
        path=self.root/"jobs"/self.id/"job.json"
        meta=json.loads(path.read_text())
        meta["public"]["state"]="running"
        meta["public"]["message"]="Learning on MAG"
        remote.atomic_json(path,meta)
        return meta["public"]["stats"]["iteration"]

    def test_interrupted_job_with_another_trainer_is_not_restarted(self):
        self.crash(300)
        self.reopen(build="c"*40)
        recovered=self.request("/v1/current")[2]
        self.assertEqual(recovered["state"],"error")
        self.assertIn("interrupted",recovered["message"])
        self.assertEqual(recovered["id"],self.id)
        self.assertIsNone(self.server.job.proc)

    def test_interrupted_job_continues_from_its_checkpoint(self):
        saved=self.crash(12)
        self.reopen()
        done=self.wait(lambda d:d["state"] in remote.TERMINAL)
        self.assertEqual(done["state"],"done")
        self.assertEqual(done["stats"]["iteration"],12)
        rows=[json.loads(l[len("KERN_PROGRESS "):])["iteration"] for l in (self.root/"jobs"/self.id/"training.log").read_text().splitlines() if l.startswith("KERN_PROGRESS ")]
        self.assertEqual(rows,sorted(rows))
        self.assertIn(saved+1,rows)
        self.assertEqual(rows.count(saved+1),1)   # (from the checkpoint on, not from the start)

    def test_a_training_the_service_ends_continues_when_it_starts_again(self):
        self.assertEqual(self.request("/v1/jobs",{**self.body,"iterations":12})[0],200)
        self.wait(lambda d:d["state"]=="running" and (d.get("stats") or {}).get("iteration",0)>=3)
        job=self.server.job
        job.control("stop",by_service=True);job.thread.join(10)
        ended=self.job()
        self.assertEqual(ended["state"],"stopped")
        self.assertTrue(ended["interrupted"])
        self.reopen()
        done=self.wait(lambda d:d["state"] in remote.TERMINAL)
        self.assertEqual((done["state"],done["stats"]["iteration"]),("done",12))

    def meminfo(self,available):
        path=self.root/"meminfo"
        path.write_text("MemTotal:       1000000 kB\nMemFree:          1000 kB\nMemAvailable:   %d kB\n"%available)
        return str(path)

    def test_memory_percent_is_read_from_meminfo(self):
        self.assertAlmostEqual(remote.memory_available_percent(self.meminfo(250000)),25.0)
        self.assertIsNone(remote.memory_available_percent(str(self.root/"nothing")))
        (self.root/"bad").write_text("MemTotal: x kB\n")
        self.assertIsNone(remote.memory_available_percent(str(self.root/"bad")))

    def test_the_memory_guard_saves_and_stops_a_training_when_mag_runs_out(self):
        self.server.meminfo=self.meminfo(20000);self.server.mem_interval=0.05   # 2 % available, floor 5 %
        self.assertEqual(self.request("/v1/jobs",{**self.body,"iterations":100000})[0],200)
        ended=self.wait(lambda d:d["state"] in remote.TERMINAL)
        self.assertEqual(ended["state"],"stopped")
        self.assertIn("memory guard",ended["message"])
        self.assertTrue(ended["interrupted"])   # it continues when the service starts again
        self.assertGreaterEqual(ended["stats"]["iteration"],1)

    def test_the_memory_guard_leaves_a_healthy_training_alone(self):
        self.server.meminfo=self.meminfo(500000);self.server.mem_interval=0.05
        self.assertEqual(self.request("/v1/jobs",{**self.body,"iterations":40})[0],200)
        done=self.wait(lambda d:d["state"] in remote.TERMINAL)
        self.assertEqual(done["state"],"done")

    def test_a_dip_below_the_floor_shorter_than_the_samples_does_not_stop_it(self):
        self.server.meminfo=self.meminfo(20000);self.server.mem_interval=3600   # never samples in this test
        self.assertEqual(self.request("/v1/jobs",{**self.body,"iterations":30})[0],200)
        self.assertEqual(self.wait(lambda d:d["state"] in remote.TERMINAL)["state"],"done")

    def test_a_training_the_service_ends_does_not_go_on_with_another_trainer(self):
        self.assertEqual(self.request("/v1/jobs",{**self.body,"iterations":300})[0],200)
        self.wait(lambda d:d["state"]=="running" and (d.get("stats") or {}).get("iteration",0)>=3)
        job=self.server.job
        job.control("stop",by_service=True);job.thread.join(10)
        self.reopen(build="c"*40)
        current=self.request("/v1/current")[2]
        self.assertEqual(current["state"],"stopped")
        self.assertIn("does not go on",current["message"])
        self.assertIsNone(self.server.job.proc)

    def test_a_training_the_user_stops_or_pauses_is_not_continued(self):
        self.assertEqual(self.request("/v1/jobs",self.body)[0],200)
        self.wait(lambda d:d["state"]=="running" and (d.get("stats") or {}).get("iteration",0)>=2)
        self.assertEqual(self.request("/v1/jobs/"+self.id+"/stop",{})[0],200)
        self.wait(lambda d:d["state"] in remote.TERMINAL)
        self.server.job.thread.join(10)
        self.reopen()
        current=self.request("/v1/current")[2]
        self.assertEqual(current["state"],"stopped",current["message"])
        self.assertIsNone(self.server.job.proc)
        self.id=str(uuid.uuid4());self.body["id"]=self.id
        self.assertEqual(self.request("/v1/jobs",self.body)[0],200)
        self.wait(lambda d:d["state"]=="running" and (d.get("stats") or {}).get("iteration",0)>=2)
        self.assertEqual(self.request("/v1/jobs/"+self.id+"/pause",{})[0],200)
        job=self.server.job
        job.control("stop",by_service=True);job.thread.join(10)
        ended=self.job()
        self.assertFalse(ended["interrupted"])
        self.reopen()
        current=self.request("/v1/current")[2]
        self.assertEqual(current["state"],"stopped",current["message"])
        self.assertIsNone(self.server.job.proc)

    def test_training_takes_a_gpu_that_idol_work_holds(self):
        # Idol work holds the priority lock (shared, as MAG's Idol does) and would not let go; the
        # training waits TAKE_AFTER, asks the hook to take the GPU (it stops that work), trains, and
        # leaves (MAG's units start again).
        holder=subprocess.Popen([sys.executable,"-c","import fcntl,sys,time\nf=open(sys.argv[1],'rb');fcntl.flock(f,fcntl.LOCK_SH);print('held',flush=True);time.sleep(60)",
                                 str(self.root/"gpu.lock")+".idol"],stdout=subprocess.PIPE,text=True)
        self.assertEqual(holder.stdout.readline().strip(),"held")
        log=self.root/"hook.log"
        hook=self.root/"hook";hook.write_text("import os,signal,sys\nopen(sys.argv[1],'a').write(sys.argv[3]+'\\n')\n"
                                               "if sys.argv[3]=='take':os.kill(int(sys.argv[2]),signal.SIGTERM)\n")
        self.server.hook=[sys.executable,str(hook),str(log),str(holder.pid)]
        try:
            with patch.object(remote,"TAKE_AFTER",0.5):
                self.assertEqual(self.request("/v1/jobs",{**self.body,"iterations":2})[0],200)
                data=self.wait(lambda d:d["state"] in remote.TERMINAL)
            self.server.job.thread.join(5)
            self.assertEqual(data["state"],"done")
            self.assertEqual(log.read_text().split(),["take","enter","leave"])
        finally:
            holder.kill();holder.wait();holder.stdout.close()
    def test_a_training_that_cannot_take_the_gpu_ends_with_the_reason(self):
        # No waiting in its place: the job ends as an error that says why, and whatever take did is
        # restored (leave).
        holder=subprocess.Popen([sys.executable,"-c","import fcntl,sys,time\nf=open(sys.argv[1],'rb');fcntl.flock(f,fcntl.LOCK_SH);print('held',flush=True);time.sleep(60)",
                                 str(self.root/"gpu.lock")+".idol"],stdout=subprocess.PIPE,text=True)
        self.assertEqual(holder.stdout.readline().strip(),"held")
        log=self.root/"hook.log"
        hook=self.root/"hook";hook.write_text("import sys\nopen(sys.argv[1],'a').write(sys.argv[2]+'\\n')\n"
                                               "if sys.argv[2]=='take':sys.exit('sudo: a password is required')\n")
        self.server.hook=[sys.executable,str(hook),str(log)]
        try:
            with patch.object(remote,"TAKE_AFTER",0.5):
                self.assertEqual(self.request("/v1/jobs",{**self.body,"iterations":2})[0],200)
                data=self.wait(lambda d:d["state"] in remote.TERMINAL)
            self.server.job.thread.join(5)
            # (MAG's state, not the training's: it tries again in a minute - Server.retry)
            self.assertEqual(data["state"],"stopped")
            self.assertTrue(data["interrupted"])
            self.assertIn("a password is required",data["message"])
            self.assertEqual(log.read_text().split(),["take","leave"])
        finally:
            holder.kill();holder.wait();holder.stdout.close()
    def test_a_training_mag_does_not_hand_the_gpu_to_tries_again(self):
        # 6.12.2026 on mag, right after a boot: systemctl freeze mag-modeld.service failed, the hook's
        # enter with it - and the training had ended in error, for good.
        log=self.root/"hook.log"
        hook=self.root/"hook";hook.write_text("import sys\nopen(sys.argv[1],'a').write(sys.argv[2]+'\\n')\n"
            "if sys.argv[2]=='enter' and open(sys.argv[1]).read().count('enter')==1:sys.exit('mag-modeld.service: Failed to freeze unit')\n")
        self.server.hook=[sys.executable,str(hook),str(log)]
        self.assertEqual(self.request("/v1/jobs",{**self.body,"iterations":2})[0],200)
        data=self.wait(lambda d:d["state"] in remote.TERMINAL)
        self.server.job.thread.join(5)
        self.assertEqual(data["state"],"stopped")
        self.assertTrue(data["interrupted"])
        self.assertIn("Failed to freeze unit",data["message"])
        self.server.retry()
        data=self.wait(lambda d:d["state"] in remote.TERMINAL)
        self.server.job.thread.join(5)
        self.assertEqual(data["state"],"done")
        self.assertEqual(log.read_text().split(),["enter","leave","enter","leave"])
        self.server.retry()   # (a finished one is not started again)
        self.assertEqual(self.job()["state"],"done")
    def test_a_free_gpu_is_not_taken(self):
        log=self.root/"hook.log"
        hook=self.root/"hook";hook.write_text("import sys\nopen(sys.argv[1],'a').write(sys.argv[2]+'\\n')\n")
        self.server.hook=[sys.executable,str(hook),str(log)]
        self.assertEqual(self.request("/v1/jobs",{**self.body,"iterations":2})[0],200)
        self.assertEqual(self.wait(lambda d:d["state"] in remote.TERMINAL)["state"],"done")
        self.server.job.thread.join(5)
        self.assertEqual(log.read_text().split(),["enter","leave"])

    def test_shutdown_rejects_new_jobs(self):
        self.server.closing=True
        self.assertEqual(self.request("/v1/jobs",self.body)[0],503)
        self.assertIsNone(self.server.job)

class FakeSystemd:
    def __init__(self):
        self.active={unit:"active" for unit in (*exclusive.FREEZE,*exclusive.STOP)}
        self.frozen={unit:"running" for unit in exclusive.FREEZE}
        self.actions=[]
        self.fail=None
    def ctl(self,*args):
        op,unit=args[:2]
        if op=="show":
            return self.active[unit] if args[3]=="ActiveState" else self.frozen[unit]
        self.actions.append((op,unit))
        if self.fail==(op,unit):
            raise subprocess.CalledProcessError(1,args,stderr="test")
        if op=="freeze":self.frozen[unit]="frozen"
        elif op=="thaw":self.frozen[unit]="running"
        elif op=="stop":self.active[unit]="inactive"
        elif op=="start":self.active[unit]="active"
        else:raise AssertionError(args)
        return ""

class LeaseTest(unittest.TestCase):
    def test_restore_only_originally_running_units_in_reverse_order(self):
        with tempfile.TemporaryDirectory() as tmp:
            state=Path(tmp)/"lease.json";system=FakeSystemd()
            system.active["mag-model@noah.service"]="inactive"
            system.frozen["mag-model@lena.service"]="frozen"
            before=(system.active.copy(),system.frozen.copy())
            with patch.object(exclusive,"STATE",state),patch.object(exclusive,"ctl",system.ctl):
                exclusive.enter()
                actions=system.actions.copy()
                self.assertNotIn(("freeze","mag-model@lena.service"),actions)
                self.assertNotIn(("freeze","mag-model@noah.service"),actions)
                self.assertEqual(actions[0],("freeze","mag-modeld.service"))
                self.assertEqual(system.active["mag-h3d.service"],"inactive")
                self.assertTrue(all(system.frozen[u]=="frozen" for u in exclusive.FREEZE if system.active[u]=="active"))
                exclusive.leave()
                self.assertFalse(state.exists())
                self.assertEqual(system.actions[len(actions):],[("thaw" if op=="freeze" else "start",unit) for op,unit in reversed(actions)])
                self.assertEqual((system.active,system.frozen),before)
                exclusive.leave()  # idempotent
    def test_partial_enter_failure_restores(self):
        with tempfile.TemporaryDirectory() as tmp:
            state=Path(tmp)/"lease.json";system=FakeSystemd()
            system.fail=("freeze","mag-model@noah.service")
            before=(system.active.copy(),system.frozen.copy())
            with patch.object(exclusive,"STATE",state),patch.object(exclusive,"ctl",system.ctl):
                with self.assertRaises(subprocess.CalledProcessError):exclusive.enter()
                self.assertIn(("thaw","mag-modeld.service"),system.actions)
                self.assertFalse(state.exists())
                self.assertEqual((system.active,system.frozen),before)
    def test_take_stops_idol_and_3d_and_the_lease_starts_them_again(self):
        with tempfile.TemporaryDirectory() as tmp:
            state=Path(tmp)/"lease.json";system=FakeSystemd()
            before=(system.active.copy(),system.frozen.copy())
            with patch.object(exclusive,"STATE",state),patch.object(exclusive,"ctl",system.ctl):
                exclusive.take()
                self.assertEqual(system.actions,[("stop","mag-idol.service"),("stop","mag-h3d.service")])
                exclusive.take()  # again: nothing more to stop
                self.assertEqual(len(system.actions),2)
                exclusive.enter()
                self.assertNotIn(("freeze","mag-idol.service"),system.actions)
                self.assertTrue(all(system.frozen[u]=="frozen" for u in exclusive.FREEZE if system.active[u]=="active"))
                exclusive.leave()
                self.assertFalse(state.exists())
                self.assertEqual(system.actions[-2:],[("start","mag-h3d.service"),("start","mag-idol.service")])
                self.assertEqual((system.active,system.frozen),before)
    def test_take_refuses_an_unrestored_lease(self):
        with tempfile.TemporaryDirectory() as tmp:
            state=Path(tmp)/"lease.json";system=FakeSystemd()
            state.write_text(json.dumps([["mag-modeld.service","freeze"]]))
            with patch.object(exclusive,"STATE",state),patch.object(exclusive,"ctl",system.ctl):
                with self.assertRaisesRegex(RuntimeError,"previous lease"):exclusive.take()
                with self.assertRaisesRegex(RuntimeError,"previous lease"):exclusive.enter()
                self.assertEqual(system.actions,[])
    def test_failed_restore_is_reported_and_retryable(self):
        with tempfile.TemporaryDirectory() as tmp:
            state=Path(tmp)/"lease.json";system=FakeSystemd()
            unit="mag-model@qwen.service"
            with patch.object(exclusive,"STATE",state),patch.object(exclusive,"ctl",system.ctl):
                exclusive.enter()
                system.fail=("thaw",unit)
                with self.assertRaisesRegex(RuntimeError,"restoration incomplete"):exclusive.leave()
                self.assertEqual(json.loads(state.read_text()),[[unit,"freeze"]])
                with self.assertRaisesRegex(RuntimeError,"previous lease"):exclusive.enter()
                system.fail=None
                exclusive.leave()
                self.assertFalse(state.exists())
                self.assertTrue(all(v=="running" for v in system.frozen.values()))
                self.assertTrue(all(v=="active" for v in system.active.values()))

if __name__=="__main__":unittest.main()
