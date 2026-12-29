#!/usr/bin/env python3
"""Private, one-job remote Lehrer. HTTP never runs a shell or accepts a command/path."""
import argparse
import contextlib
import fcntl
import hashlib
import struct
import json
import math
import os
from pathlib import Path
import re
import shutil
import signal
import subprocess
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

TERMINAL = {"done", "stopped", "error"}
MAX_BODY = 65536
MAX_CHECKPOINT = 512*1024*1024
ARCHIVE_MAGIC = b"KERNCP1\n"

def native_checkpoint_iteration(data):
    if len(data)<8 or len(data)>MAX_CHECKPOINT:raise ValueError("invalid native checkpoint size")
    magic,it=struct.unpack_from("<Ii",data)
    if magic!=0x4b4c4e33 or not 0<=it<=100000:raise ValueError("unsupported native checkpoint")
    offset=8
    for index in range(5):
        if offset+8>len(data):raise ValueError("truncated native checkpoint")
        size=struct.unpack_from("<Q",data,offset)[0];offset+=8
        if size>len(data)-offset or (index in (0,1,3) and not size):
            raise ValueError("invalid native checkpoint section")
        # (KERNPPO3: a learner that distils from teachers, its own Adam at the end - lehrer/ppo.cpp)
        if index==0 and data[offset:offset+8] not in (b"KERNPPO2",b"KERNPPO3"):raise ValueError("invalid learner checkpoint")
        if index==3 and size>32*1024*1024:raise ValueError("invalid ONNX section")
        if index==4 and size>65536:raise ValueError("invalid progress section")
        offset+=size
    if offset!=len(data):raise ValueError("unexpected native checkpoint bytes")
    return it

def native_checkpoint_network(data):
    native_checkpoint_iteration(data)
    offset=8
    for _ in range(3):
        size=struct.unpack_from("<Q",data,offset)[0]
        offset+=8+size
    size=struct.unpack_from("<Q",data,offset)[0]
    if not 0<size<=32*1024*1024:raise ValueError("invalid ONNX section")
    return data[offset+8:offset+8+size]

def native_checkpoint_progress(data):
    it=native_checkpoint_iteration(data)
    offset=8
    for _ in range(4):
        size=struct.unpack_from("<Q",data,offset)[0];offset+=8+size
    size=struct.unpack_from("<Q",data,offset)[0]
    if not size:
        if it:raise ValueError("missing checkpoint progress")
        return None
    row=json.loads(data[offset+8:offset+8+size])
    if not isinstance(row,dict) or row.get("iteration")!=it:raise ValueError("checkpoint progress mismatch")
    return row

def atomic_bytes(path,data):
    tmp=path.with_name(path.name+".tmp")
    with tmp.open("wb") as f:
        f.write(data);f.flush();os.fsync(f.fileno())
    os.replace(tmp,path)
    fd=os.open(path.parent,os.O_RDONLY|os.O_DIRECTORY)
    try:os.fsync(fd)
    finally:os.close(fd)

def encode_archive(meta,payload):
    meta=dict(meta,sha256=hashlib.sha256(payload).hexdigest())
    header=json.dumps(meta,allow_nan=False,separators=(",",":")).encode()
    if len(header)>8*1024*1024:raise ValueError("checkpoint header too large")
    body=ARCHIVE_MAGIC+struct.pack("<I",len(header))+header+payload
    return body+hashlib.sha256(body).digest()

def decode_archive(data):
    if len(data)<44 or data[:8]!=ARCHIVE_MAGIC:raise ValueError("Expected a complete .kernckpt archive, not ONNX")
    if hashlib.sha256(data[:-32]).digest()!=data[-32:]:raise ValueError("checkpoint archive checksum mismatch")
    size=struct.unpack_from("<I",data,8)[0]
    if not 0<size<=8*1024*1024 or 12+size>=len(data)-32:raise ValueError("invalid checkpoint header")
    meta=json.loads(data[12:12+size])
    if not isinstance(meta,dict):raise ValueError("invalid checkpoint metadata")
    payload=data[12+size:-32]
    if meta.get("sha256")!=hashlib.sha256(payload).hexdigest():raise ValueError("checkpoint checksum mismatch")
    return meta,payload

def training_rows(job,limit):
    rows={}
    try:
        with (job.dir/"training.log").open(encoding="utf-8") as f:
            for line in f:
                if not line.startswith("KERN_PROGRESS ") or not line.endswith("\n"):continue
                try:
                    row=json.loads(line[len("KERN_PROGRESS "):])
                    it=row.get("iteration")
                    if type(it) is int and 0<it<=limit:rows[it]=row
                except (ValueError,TypeError):continue
    except FileNotFoundError:pass
    return [rows[i] for i in sorted(rows)]

class StoredJob:
    """A job as its folder keeps it (job.json): an earlier training, or the current one read from disk."""
    def __init__(self, root, jid):
        self.id, self.dir = jid, root / jid
        meta = json.loads((self.dir/"job.json").read_text(encoding="utf-8"))
        pub = meta["public"]
        if not isinstance(pub, dict) or pub.get("id") != jid or not isinstance(meta.get("config"), dict):
            raise ValueError("invalid stored job")
        self.config, self.public_record = meta["config"], pub
        self.build, self.workers = pub.get("build",""), pub.get("workers",0)

def stored_job(server, jid):
    """The job `jid` (the running one, else its folder), or None."""
    if not isinstance(jid,str) or not JOB_ID.fullmatch(jid):return None
    with server.job_lock:
        job = server.job
    if job and job.id == jid:return job
    try:return StoredJob(server.root, jid)
    except (OSError,ValueError,KeyError,TypeError):return None

def job_summary(server, jid, current):
    """One line of GET /v1/jobs: what the Lehrer lists of an earlier training."""
    job = stored_job(server, jid)
    if job is None:return None
    pub = job.public() if isinstance(job, Job) else job.public_record
    task = job.config.get("task") if isinstance(job.config.get("task"),str) else ""
    name, duration = task.split(":",1)[0], None
    if task.startswith(("motion:","scenario:")):
        try:
            spec = json.loads(task.split(":",1)[1])
            if isinstance(spec,dict) and isinstance(spec.get("name"),str):name = spec["name"][:80]
            if isinstance(spec,dict) and isinstance(spec.get("duration"),(int,float)) and math.isfinite(spec["duration"]):
                duration = spec["duration"]
        except ValueError:pass
    stats = pub.get("stats") if isinstance(pub.get("stats"),dict) else {}
    times = []
    for f in ("job.json","training.log","network.onnx"):
        with contextlib.suppress(OSError):times.append((job.dir/f).stat().st_mtime)
    started = pub.get("created") if isinstance(pub.get("created"),(int,float)) else None
    if started is None:
        # (a job of before "created": its folder's oldest file)
        with contextlib.suppress(OSError,ValueError):started = min(p.stat().st_mtime for p in job.dir.iterdir())
    network = job.dir/"network.onnx"
    return dict(id=jid, state=pub.get("state"), taskKind=task.split(":",1)[0], name=name,
                total=job.config.get("iterations"), envs=job.config.get("envs"), seed=job.config.get("seed"),
                iteration=stats.get("iteration",0) if isinstance(stats.get("iteration"),int) else 0,
                meanReturn=stats.get("meanReturn"), meanLength=stats.get("meanLength"), meanStd=stats.get("meanStd"),
                steps=stats.get("steps"), report=pub.get("report"), duration=duration,
                network=network.is_file() and network.stat().st_size>0, current=current,
                started=started, updated=max(times) if times else None, build=job.build)

def history_points(job):
    """A training's curve: per iteration the mean return and episode length (s); where the
    trainer evaluated the network (every saved snapshot), its report too."""
    points=[]
    for row in training_rows(job,job.config["iterations"]):
        try:
            ret,length=float(row["meanReturn"]),float(row["meanLength"])*.02
            if row.get("episodes") and math.isfinite(ret) and math.isfinite(length):
                point={"it":row["iteration"],"ret":ret,"len":length}
                if isinstance(row.get("report"),dict):point["report"]=row["report"]
                points.append(point)
        except (ValueError,TypeError,KeyError):continue
    return points

STOP_GRACE = 90
TAKE_AFTER = 5  # seconds a training waits for MAG's GPU before it takes it
RETRY_AFTER = 60  # seconds until a training MAG did not hand the GPU to tries again

class HandOver(Exception):
    """MAG did not hand its GPU to the training (the hook's take or enter, the GPU check): MAG's
    state, not the training's - the job tries again (Server.retry), it does not fail."""
GIB = 1 << 30
def fit(workers, envs_each, visible="", proc="/proc", sys_="/sys", sample=0.5):
    """How many of the service's workers a training may start with on the machine as it is right
    now (docs/lehrer-mag.md, "Schutz"): all of them on a mag that is free - and fewer when its RAM,
    the VRAM of the training's GPUs or its CPUs are taken by something else. Each worker has its
    own ducks (envs_each), so fewer workers are fewer ducks too. Returns (workers, why): why is
    "" when all of them fit; 0 workers when nothing fits (the training waits and tries again).
      RAM   what is available (MemAvailable) less 16 GiB that stay the system's, and what the
            service's own cgroup still allows (memory.high/memory.max of its slice); a training
            needs 2 GiB and 8 MiB a duck (measured on mag: 2.8 MiB a duck at 4088).
      VRAM  1 GiB free on each of its GPUs (measured: 0.33 GiB); less, and it shrinks with it.
      CPU   the cores that idle right now; up to four busy ones do not count (noise).
    A machine it cannot read (no /proc, no such GPU file) does not shrink a training."""
    limits = []
    try:
        mem = dict(line.split(":",1) for line in Path(proc,"meminfo").read_text().splitlines())
        free = int(mem["MemAvailable"].split()[0])*1024 - 16*GIB
        with contextlib.suppress(OSError, ValueError, IndexError):
            group = Path(sys_,"fs/cgroup",Path(proc,"self/cgroup").read_text().split("::",1)[1].strip().lstrip("/"))
            root = Path(sys_,"fs/cgroup")
            while group != root and root in group.parents:
                with contextlib.suppress(OSError, ValueError):
                    # (what it holds and cannot give back: its processes' memory, not the file cache)
                    used = int((group/"memory.current").read_text())
                    with contextlib.suppress(OSError, ValueError, StopIteration):
                        used = next(int(line.split()[1]) for line in (group/"memory.stat").read_text().splitlines() if line.startswith("anon "))
                    for name in ("memory.high","memory.max"):
                        cap = (group/name).read_text().strip()
                        if cap != "max": free = min(free, int(cap) - used)
                group = group.parent
        limits.append((int((free - 2*GIB) // (envs_each*8*(1<<20) + 64*(1<<20))), "RAM (%.1f GiB free for it)" % (free/GIB)))
    except (OSError, KeyError, ValueError, IndexError):
        pass
    try:
        cards = sorted((p.resolve().name, p) for p in Path(sys_,"class/drm").glob("card*/device") if (p/"mem_info_vram_total").is_file())
        wanted = [int(i) for i in visible.split(",") if i.strip().isdigit()] or list(range(len(cards)))
        free = min(int((cards[i][1]/"mem_info_vram_total").read_text()) - int((cards[i][1]/"mem_info_vram_used").read_text())
                   for i in wanted if i < len(cards))
        if free < GIB: limits.append((int(workers*free//GIB), "VRAM (%.2f GiB free on its fullest GPU)" % (free/GIB)))
    except (OSError, ValueError):
        pass
    try:
        def ticks():
            v = [int(x) for x in Path(proc,"stat").read_text().splitlines()[0].split()[1:9]]
            return sum(v), v[3]+v[4]
        t0,i0 = ticks(); time.sleep(sample); t1,i1 = ticks()
        cpus = os.cpu_count() or workers
        busy = cpus*(1 - (i1-i0)/(t1-t0)) if t1 > t0 else 0
        if busy > 4: limits.append((int(cpus - busy), "CPU (%.0f of %d cores busy)" % (busy,cpus)))
    except (OSError, ValueError, IndexError):
        pass
    fits, why = min(limits, default=(workers,""))
    if fits >= workers: return workers, ""
    return max(0,fits), why
JOB_ID = re.compile(r"[a-f0-9]{8}(?:-[a-f0-9]{4}){3}-[a-f0-9]{12}")

def atomic_json(path, data):
    tmp = path.with_suffix(".tmp")
    with tmp.open("w", encoding="utf-8") as f:
        json.dump(data, f, allow_nan=False)
        f.flush()
        os.fsync(f.fileno())
    os.replace(tmp, path)
    fd = os.open(path.parent, os.O_RDONLY | os.O_DIRECTORY)
    try: os.fsync(fd)
    finally: os.close(fd)

# The servos the trainer has by name (kern/src/game/walker.cpp kProfileNames; lehrer_remote_test.py holds
# the two lists against each other), and where one's own are: the checkout this service runs from.
SERVOS = ("xl330","hd1910","hd1910-b")
SERVO_DIR = Path(__file__).resolve().parent.parent/"servos"

def servo_file(name):
    """The profile file of one's own servo `name` (kern/servos/<name>.json), or None: no such servo."""
    if not re.fullmatch(r"[a-z0-9-]{1,32}",name) or name in SERVOS:
        return None
    path = SERVO_DIR/(name+".json")
    return path if path.is_file() else None

# The networks that passed mag's check, with the learner of their round (kern/tools/mag-bericht.sh):
# build-hip/bestanden/<task>-<servo>/ of the checkout this service runs from.
PASSED_DIR = Path(__file__).resolve().parent.parent.parent/"build-hip"/"bestanden"

# Pollen's stand-up network (alpha_stand, from which Pollen's own velstand learns to get up) and the servos on which it
# passes mag's stand-up check (kern_lehrer --eval --task standup; the CI holds it: pollen-referenz.yml). On these it is
# the one network's stand-up teacher unless a stand-up network trained for them passed and gets up as velstand's teacher
# (docs/lehrer.md section 12).
POLLENS_STAND = Path(__file__).resolve().parent.parent/"third_party"/"microduck"/"alpha_stand.onnx"
# (the servos on which it passes mag's stand-up check and the one as velstand's teacher, --als-lehrer:
# pollen-referenz.yml holds both)
POLLENS_STAND_PASSES = ("xl330","hd1910")
# The walking networks the robot runs (kern_robotd, game::walker_policy_of: kern/policies/velocity_<servo>.onnx), each one
# that passed mag's check. Where mag keeps no passed walking network of the servos with its learner, the one network
# begins as this one and learns from it (docs/lehrer.md section 12).
ROBOT_WALKERS = Path(__file__).resolve().parent.parent/"policies"

def teaches(kept):
    """Did the stand-up network kept in this folder get up as velstand's teacher (als-lehrer.txt: "<run> <round> verdict: PASS ...")?"""
    try:
        return (kept/"als-lehrer.txt").read_text().split()[2:4] == ["verdict:","PASS"]
    except OSError:
        return False

def start_network(name, task):
    """The network a training of `task` may begin as (its startFrom), or None: Pollen's stand-up network, or a network that
    passed mag's check and is the robot's own (kern/policies), for another robot of the same servos - a duck whose head
    weighs more, say - to go on from under the recipe."""
    if name == "alpha_stand" and task == "standup":
        return POLLENS_STAND
    if name in ("velocity_hd1910","standup_hd1910") and name.split("_")[0] == task:
        return ROBOT_WALKERS/(name+".onnx")
    return None

def teachers(servo):
    """What the one network (velstand, docs/lehrer.md section 12) of these servos learns from and begins as: the walking
    network that passed mag's check and its learner as the start - or, where mag keeps none with its learner, the walking
    network the robot runs (ROBOT_WALKERS), which is then the start too (its critic begins fresh: kern_lehrer --warmstart-von
    with a network); as the stand teacher a stand-up network that gets up as velstand shows it the duck (kern_lehrer
    --als-lehrer: past 75 degrees without its joints): the one that passed mag's check where its verdict as the teacher,
    als-lehrer.txt beside it (mag-bericht.sh), passed too, else Pollen's alpha_stand where that passes it
    (POLLENS_STAND_PASSES) - {"walk", "stand", "start"} paths, or a sentence saying what is missing.
    (Measured 18.12.2026: the HD-1910's passed stand-up network, run c921d396 round 5000, gets up as the teacher from its
    back in 10 of 28 episodes - and velstand learnt just that: run 56b2f8ad, never up from its back.)"""
    name = servo or "xl330"
    walk, stand = PASSED_DIR/("velocity-"+name), PASSED_DIR/("standup-"+name)
    own = stand/"n.onnx"
    standing = own if own.is_file() and teaches(stand) or name not in POLLENS_STAND_PASSES else POLLENS_STAND
    if (walk/"n.onnx").is_file() and (walk/"learner.ckpt").is_file():
        walking, start = walk/"n.onnx", walk/"learner.ckpt"
    else:
        walking = start = ROBOT_WALKERS/("velocity_"+name+".onnx")
    missing = [str(p) for p in dict.fromkeys((walking, standing)) if not p.is_file()]
    if missing:
        return "the one network learns from the walking and the stand-up network of servo %s that passed mag's check (the stand-up one also as velstand's teacher, kern_lehrer --als-lehrer); mag has no %s" % (name, ", ".join(missing))
    return {"walk": walking, "stand": standing, "start": start}

def own_servos():
    """One's own servos this checkout has a profile of, by name (GET /v1/info: what a training may name)."""
    with contextlib.suppress(OSError):
        return sorted(p.stem for p in SERVO_DIR.glob("*.json") if servo_file(p.stem))
    return []

# The tasks a training may name (kern_lehrer --task), beside a motion's or a scenario's own
# ("motion:{...}", "scenario:{...}").
TASKS = ("jump","stand","velocity","standup","velstand")
# Of them, the ones whose networks mag checks while it trains, and every how many rounds
# (kern/tools/mag-bericht.sh: kern_lehrer --eval, KERN_NETZ_EVERY): only a training of one of these
# ends by its checks (endAfterPasses). lehrer_remote_test.py holds both against the script.
CHECKED_TASKS = ("velocity","standup","velstand")
CHECK_EVERY = 500
# The ducks a training may have in all, over the service's workers (Pollen's recipes train with 4096).
DUCKS = 4096

def validate(data, build, workers):
    if not isinstance(data, dict) or set(data) - {"id","build","task","iterations","envs","envsTotal","seed","initStd","learningRate","servo","robotMass","robotToes","robotHead","robotHeadForward","robotHeadUp","goOnFrom","startFrom","curriculumFrom","cleanShare","endAfterPasses","endNotBefore"}:
        raise ValueError("invalid job fields")
    if data.get("build") != build:
        raise ValueError("Studio and MAG have different trainers (what they compute differs). MAG follows the Studio by itself within minutes of a release (after a running training); try again shortly.")
    if not isinstance(data.get("id"),str) or not JOB_ID.fullmatch(data["id"]):
        raise ValueError("invalid job id")
    task = data.get("task")
    if not isinstance(task,str) or len(task.encode()) > 16384:
        raise ValueError("invalid task")
    if task not in TASKS:
        kind,sep,spec = task.partition(":")
        if not sep or kind not in ("motion","scenario") or not isinstance(json.loads(spec),dict):
            raise ValueError("invalid task")
    def integer(key, lo, hi):
        value = data.get(key)
        if type(value) is not int or not lo <= value <= hi:
            raise ValueError("invalid "+key)
        return value
    cfg = {"task":task,"iterations":integer("iterations",1,100000),
           "envs":integer("envs",1,max(1,DUCKS//workers)),"seed":integer("seed",1,4294967295)}
    # The ducks in all, exactly (Pollen's 4096), however many workers there are and have room: kern_lehrer spreads them,
    # and what it learns does not depend on how. Without it: `envs` ducks for each worker that has room.
    if data.get("envsTotal") is not None:
        cfg["envsTotal"] = integer("envsTotal",1,DUCKS)
    # (cleanShare: the share of episodes on the clean robot, kern_lehrer --sauber-anteil)
    for key in ("initStd","learningRate","cleanShare"):
        val = data.get(key)
        if val is not None:
            if type(val) not in (int,float) or not math.isfinite(val) or not 0 < val <= 1:
                raise ValueError("invalid "+key)
            cfg[key] = val
    # The robot's servos (kern_lehrer --profil): a servo Kern knows by name, or one's own - the servo
    # profile kern/servos/<name>.json of this checkout (kern/tools/servo_fit.sh makes it from the
    # measurement drives; docs/kalibrierung.md). None: Pollen's XL330.
    servo = data.get("servo")
    if servo is not None:
        if not isinstance(servo,str) or (servo not in SERVOS and servo_file(servo) is None):
            raise ValueError("invalid servo")
        # (a level's motion is for the built duck unless another robot is named - Pollen's too: recipe_for)
        if servo != "xl330" or task.startswith(("motion:","scenario:")):
            cfg["servo"] = servo
    # A training that ends by its checks: after this many networks in a row that passed mag's check
    # (kern/tools/mag-bericht.sh asks it to end then); its iterations stay the most it may take.
    passes = data.get("endAfterPasses")
    if passes is not None:
        if type(passes) is not int or not 1 <= passes <= 100:
            raise ValueError("invalid endAfterPasses")
        cfg["endAfterPasses"] = passes
    # ... and not before this round: a recipe's curricula count rounds (Pollen's stand-up recipe brings in
    # its last stage at round 4000), and a network that passes before them has not met what they add.
    # Only the checks from this round on count.
    not_before = data.get("endNotBefore")
    if not_before is not None:
        if type(not_before) is not int or not 1 <= not_before <= 1000000:
            raise ValueError("invalid endNotBefore")
        cfg["endNotBefore"] = not_before
    # The one network learns from the passed walking and stand-up networks of its servos: they must be there.
    if task == "velstand" and isinstance(teachers(cfg.get("servo")), str):
        raise ValueError(teachers(cfg.get("servo")))
    # The built robot's weight, weighed (kg; kern_lehrer --masse); none: what the servo's profile says
    # the robot may weigh.
    mass = data.get("robotMass")
    if mass is not None:
        if type(mass) not in (int,float) or not math.isfinite(mass) or not 0.3 <= mass <= 2:
            raise ValueError("invalid robotMass")
        cfg["robotMass"] = mass
    # ... and what of it a scale shows under the front ends of its soles (kg; kern_lehrer --zehen): where its
    # centre of mass is. The trainer refuses one that is no Micro Duck's.
    toes = data.get("robotToes")
    if toes is not None:
        if mass is None or type(toes) not in (int,float) or not math.isfinite(toes) or not 0 < toes < mass:
            raise ValueError("invalid robotToes")
        cfg["robotToes"] = toes
    # ... and what of it the head is, with neck and beak (kg; kern_lehrer --kopf).
    head = data.get("robotHead")
    if head is not None:
        if mass is None or type(head) not in (int,float) or not math.isfinite(head) or not 0 < head < mass:
            raise ValueError("invalid robotHead")
        cfg["robotHead"] = head
    # ... and where the head's centre of mass sits against the model's, forward and up (m; kern_lehrer --kopf-vor,
    # --kopf-hoch take mm): the editor's duck as it is set (Details > Weight and centre of mass).
    for key in ("robotHeadForward","robotHeadUp"):
        place = data.get(key)
        if place is not None:
            if type(place) not in (int,float) or not math.isfinite(place) or not abs(place) <= 0.06:
                raise ValueError("invalid "+key)
            cfg[key] = place
    # Another training whose learner goes on in this one (kern_lehrer --weiter-von): the job it is
    # (as a job that goes on from one keeps it), or the jobs it may be (as it is asked for:
    # POST /v1/jobs picks among them, carry_from).
    origin = data.get("goOnFrom")
    if origin is not None:
        many = origin if isinstance(origin,list) else [origin]
        if not isinstance(origin,(str,list)) or len(many) > 32 or not all(isinstance(j,str) and JOB_ID.fullmatch(j) for j in many):
            raise ValueError("invalid goOnFrom")
        cfg["goOnFrom"] = origin
    # A training that begins as a network (start_network): a stand-up training as Pollen's alpha_stand (kern_lehrer --warmstart-von: its network and
    # normaliser, a fresh critic the actor waits for, its count from 0) and goes on under the recipe on this
    # robot: the training from nothing does not find getting up from lying (docs/lehrer.md, "Aufstehen:
    # von null und vom Vorbild"). Not with goOnFrom: it begins from the one network or goes on from a learner.
    start = data.get("startFrom")
    if start is not None:
        if type(start) is not str or start_network(start,task) is None or origin is not None:
            raise ValueError("invalid startFrom")
        cfg["startFrom"] = start
    # Where its curricula stand as it begins (iterations; kern_lehrer --lehrplan-ab): a network that has been through them
    # forgets among their first, easy stages.
    if data.get("curriculumFrom") is not None:
        if start is None:
            raise ValueError("invalid curriculumFrom")
        cfg["curriculumFrom"] = integer("curriculumFrom",1,100000)
    return cfg

def carry_from(server, candidates, cfg):
    """The job whose learner the training `cfg` goes on from: of `candidates` (job ids) the one of
    the same task and the same servos that has got furthest (its checkpoint's iteration) and has not
    yet reached this training's end; None when there is none. A training on a robot whose numbers
    changed - its weight, its battery, what training varies - so does not begin from nothing
    (docs/lehrer-mag.md, "Weiter statt von null"). Whether the learner fits this trainer's networks
    is the trainer's to say (it trains from scratch when it does not)."""
    best = None
    for jid in candidates:
        job = stored_job(server, jid)
        if job is None or job.config.get("task") != cfg["task"] or job.config.get("servo") != cfg.get("servo"):continue
        try:
            with open(job.dir/"learner.ckpt","rb") as f:
                magic,it = struct.unpack("<Ii",f.read(8))
        except (OSError,struct.error):continue
        if magic != 0x4b4c4e33 or not 0 < it < cfg["iterations"]:continue
        if best is None or it > best[0]:best = (it,jid)
    return best[1] if best else None

class Job:
    def __init__(self, server, job_id, config, recovered=None):
        self.server, self.id, self.config = server, job_id, config
        self.dir = server.root / job_id
        if recovered is None:
            self.dir.mkdir(mode=0o700,exist_ok=False)
        self.state, self.message = "waiting", "Waiting for MAG's GPU lease"
        self.proc = None
        self.stop = threading.Event()
        self.finished = threading.Event()
        self.lock = threading.RLock()
        self.stats, self.report = None,None
        self.gpus = 0
        self.workers = server.workers
        self.build = server.build
        self.resume_digest = None
        self.network = None
        self.network_iteration = 0
        self.created = time.time()  # when the training was asked for (the Lehrer's "Earlier runs")
        # Ended by the service, not by the user (its stop as it ends, or a crash): with the same trainer
        # it continues from its last checkpoint when the service starts again (continues()).
        self.interrupted = False
        self.thread = threading.Thread(target=self.run, name="lehrer-"+job_id, daemon=False)
        if recovered is not None:
            self.state = recovered["state"]
            self.message = recovered["message"]
            self.stats = recovered.get("stats")
            self.report = recovered.get("report")
            self.gpus = recovered.get("gpus",0)
            self.workers = recovered.get("workers",server.workers)
            self.build = recovered.get("build",server.build)
            self.resume_digest = recovered.get("resumeDigest")
            self.network = recovered.get("network")
            self.network_iteration = recovered.get("networkIteration",0)
            self.created = recovered.get("created")
            self.interrupted = recovered.get("interrupted",False)
            if self.state in TERMINAL and self.interrupted and self.build != server.build:
                self.message = "Saved as MAG's service ended; MAG's trainer now computes differently, so it does not go on. Last saved network and checkpoint retained."
            # Never claim an interrupted native process is still alive, nor restart it from a
            # checkpoint with different physics: with this trainer it continues (continues()).
            if self.state not in TERMINAL:
                if self.build == server.build:
                    self.state, self.interrupted = "stopped", True
                    self.message = "MAG service restarted; training continues from its last checkpoint"
                else:
                    self.state, self.interrupted = "error", False
                    self.message = "MAG service restarted; training interrupted. Last saved network and checkpoint retained."
            self.finished.set()
            path = self.dir/"network.onnx"
            if not path.is_file() or not path.stat().st_size:
                self.network = None
                self.network_iteration = 0
            elif self.network != str(path.stat().st_mtime_ns):
                # Native output is atomically replaced, so a crash between
                # writing it and recording the revision cannot strand a
                # download at a permanent 409. Unknown iteration stays 0.
                self.network = str(path.stat().st_mtime_ns)
                self.network_iteration = 0

    def continues(self):
        """Does this job go on when the service starts again? Ended by the service (not stopped or
        paused by the user), and this trainer computes as the one it learned with."""
        return self.interrupted and self.state in TERMINAL and self.build == self.server.build

    def restart(self):
        """From its last checkpoint (learner.ckpt; an uploaded one, resume.ckpt, if it has none yet)."""
        ckpt = self.dir/"learner.ckpt"
        if ckpt.is_file() and ckpt.stat().st_size:
            atomic_bytes(self.dir/"resume.ckpt", ckpt.read_bytes())
        self.state, self.message = "waiting", "Continuing after MAG's service started again"
        self.interrupted = False
        self.proc = None
        self.stop, self.finished = threading.Event(), threading.Event()
        self.thread = threading.Thread(target=self.run, name="lehrer-"+self.id, daemon=False)

    def persist(self):
        # Caller holds the job lock, or is initializing before publication.
        atomic_json(self.dir/"job.json", {"config":self.config, "public":self.public()})

    def public(self):
        with self.lock:
            return dict(id=self.id,state=self.state,message=self.message,stats=self.stats,
                        report=self.report,network=self.network,networkIteration=self.network_iteration,workers=self.workers,
                        gpus=self.gpus,total=self.config["iterations"],envs=self.config["envs"],
                        taskKind=self.config["task"].split(":",1)[0],config=dict(self.config),
                        build=self.build,resumeDigest=self.resume_digest,interrupted=self.interrupted,
                        created=self.created)
    def change(self,state,message):
        with self.lock:
            self.state,self.message = state,message
            self.persist()
    def control(self, action, by_service=False):
        with self.lock:
            if self.state in TERMINAL:
                return
            if action == "stop":
                if self.stop.is_set(): return
                # (a training the user paused stays his: it is not continued after a restart)
                self.interrupted = by_service and self.state != "paused"
                self.stop.set()
                if self.proc and self.proc.poll() is None:
                    # Continue a stopped process before asking it to checkpoint and finish.
                    with contextlib.suppress(ProcessLookupError):
                        os.killpg(self.proc.pid,signal.SIGCONT)
                        os.killpg(self.proc.pid,signal.SIGTERM)
                if self.proc and self.proc.poll() is None:
                    threading.Thread(target=self.stop_watchdog,args=(self.proc,),daemon=True).start()
                self.change("stopping","Saving the last training iteration")
            elif action in ("pause","resume") and self.state in ("running","paused") and self.proc and self.proc.poll() is None:
                with contextlib.suppress(ProcessLookupError):
                    os.killpg(self.proc.pid,signal.SIGSTOP if action=="pause" else signal.SIGCONT)
                self.change("paused" if action=="pause" else "running", "Paused on MAG" if action=="pause" else "Learning on MAG")
            else:
                raise ValueError("training is not ready to pause or resume")
    def stop_watchdog(self, proc):
        if self.finished.wait(STOP_GRACE): return
        with self.lock:
            if proc.poll() is None:
                # A stuck HIP call must not hold MAG forever. Report the
                # forced stop as an error, never a successful checkpoint.
                with contextlib.suppress(ProcessLookupError):
                    os.killpg(proc.pid,signal.SIGKILL)

    def acquire(self, stack, filename, seconds=None):
        """The lock on filename, or None when stopped or after `seconds` (None: no limit)."""
        file = stack.enter_context(open(filename,"rb"))
        deadline = None if seconds is None else time.monotonic()+seconds
        while not self.stop.is_set():
            try:
                fcntl.flock(file,fcntl.LOCK_EX|fcntl.LOCK_NB)
                return file
            except BlockingIOError:
                if deadline is not None and time.monotonic() >= deadline:
                    return None
                self.stop.wait(0.25)
        return None
    def take(self):
        """A training comes first on MAG: Idol and 3D work give up the GPU (the hook stops their units
        and journals it; leave starts them again). Returns why it failed, or None."""
        with self.lock:
            self.change("waiting","Taking MAG's GPU: Idol and 3D work pause until the training ends")
        try:
            subprocess.run(self.server.hook+["take"],check=True,timeout=180,capture_output=True,text=True)
            return None
        except (subprocess.CalledProcessError,subprocess.TimeoutExpired,OSError) as exc:
            reason = (getattr(exc,"stderr","") or "").strip() or repr(exc)
            print("MAG take failed:",reason,flush=True)
            return reason
    def snapshot(self):
        path = self.dir/"network.onnx"
        if path.is_file() and path.stat().st_size:
            with self.lock:
                revision = str(path.stat().st_mtime_ns)
                if self.network != revision:
                    self.network = revision
                    self.network_iteration = self.stats["iteration"] if self.stats else 0
                self.persist()
    def run(self):
        server = self.server
        entered = False
        state,message = "error","Training failed"
        try:
            # Only on a mag that is well (the gate, mag-gesund.sh: some minutes after its boot, the
            # kernel unhurt, its network answering, ssh reachable, RAM free, no other load) - asked
            # before anything of MAG's is paused or taken. Not well: it tries again (HandOver).
            if server.gate and not self.stop.is_set():
                try:
                    subprocess.run(server.gate+["start"],check=True,timeout=120,capture_output=True,text=True)
                except (subprocess.CalledProcessError,subprocess.TimeoutExpired,OSError) as exc:
                    said = getattr(exc,"stdout","") or ""
                    raise HandOver("mag is not well enough to train: "+((said if isinstance(said,str) else "").strip() or repr(exc))[-300:]) from exc
            with contextlib.ExitStack() as stack:
                # The existing MAG GPU guard yields when .idol is locked; active
                # Idol work holds it shared. A training comes first: when the
                # locks do not come within TAKE_AFTER seconds, the hook stops
                # Idol and 3D work (take) and leave starts them again.
                lease_fds = ()
                taken = False
                def restore():
                    if taken:
                        subprocess.run(server.hook+["leave"],check=True,timeout=120)
                if server.gpu_lock:
                    grace = TAKE_AFTER if server.hook else None
                    priority = self.acquire(stack,server.gpu_lock+".idol",grace)
                    gpu = self.acquire(stack,server.gpu_lock,grace) if priority else None
                    if (not priority or not gpu) and server.hook and not self.stop.is_set():
                        taken = True  # leave restores even when take partially failed
                        failed = self.take()
                        if failed:
                            restore()
                            raise HandOver("its GPU could not be taken: "+failed[-300:])
                        if not priority:
                            priority = self.acquire(stack,server.gpu_lock+".idol")
                        if priority and not gpu:
                            gpu = self.acquire(stack,server.gpu_lock)
                    if not priority or not gpu:
                        restore()
                        state,message = "stopped","Stopped before GPU allocation"
                        return
                    # The child retains both leases even if the Python
                    # service is killed before systemd reaps the trainer.
                    lease_fds = (priority.fileno(),gpu.fileno())
                if self.stop.is_set():
                    restore()
                    state,message = "stopped","Stopped before training"
                    return
                entered = taken
                try:
                    if server.hook:
                        entered = True  # restore even when enter partially failed
                        try:
                            subprocess.run(server.hook+["enter"],check=True,timeout=120,capture_output=True,text=True)
                        except (subprocess.CalledProcessError,subprocess.TimeoutExpired) as exc:
                            raise HandOver("its services could not be paused: "+((exc.stderr or "") if isinstance(exc.stderr,str) else "").strip()[-300:]) from exc
                    if self.stop.is_set():
                        state,message = "stopped","Stopped before training"
                    else:
                        with self.lock:
                            if self.stop.is_set():
                                state,message = "stopped","Stopped before training"
                                return
                            self.change("checking","Checking native HIP on every visible GPU")
                        try:
                            check = subprocess.run([server.binary,"--hip-check"],capture_output=True,text=True,timeout=90,check=True,pass_fds=lease_fds)
                        except (subprocess.CalledProcessError,subprocess.TimeoutExpired) as exc:
                            raise HandOver("its GPUs did not pass the check: "+((exc.stdout or "")+(exc.stderr or "") if isinstance(exc.stdout,str) else "").strip()[-300:]) from exc
                        match = re.search(r"HIP devices: ([1-9][0-9]*)",check.stdout)
                        if not match:
                            raise HandOver("its GPUs did not pass the check: no GPU verified")
                        with self.lock:
                            self.gpus = int(match.group(1))
                        if self.stop.is_set():
                            state,message = "stopped","Stopped before training"
                        else:
                            cfg = self.config
                            # With as many workers as fit mag right now (fit, above).
                            each = max(cfg["envs"],-(-cfg.get("envsTotal",0)//server.workers))
                            threads,why = fit(server.workers,each,os.environ.get("ROCR_VISIBLE_DEVICES","")) if server.fit else (server.workers,"")
                            if threads < 1:
                                raise HandOver("mag has no room for a training: "+why)
                            if why:
                                print("MAG has room for %d of %d workers (%d ducks): %s" % (threads,server.workers,cfg.get("envsTotal",threads*cfg["envs"]),why),flush=True)
                            cmd = [server.binary,"--progress-json","--full-checkpoint","--task",cfg["task"],
                                   "--threads",str(threads),"--envs",str(cfg.get("envsTotal",threads*cfg["envs"])),
                                   "--iterations",str(cfg["iterations"]),"--seed",str(cfg["seed"]),
                                   "--save-every","25","--eval-every","25","--keep-every",str(CHECK_EVERY),"--out",str(self.dir/"network.onnx"),
                                   "--checkpoint",str(self.dir/"learner.ckpt")]
                            for field,flag in (("initStd","--init-std"),("learningRate","--lr"),("servo","--profil"),("robotMass","--masse"),("robotToes","--zehen"),("robotHead","--kopf"),("curriculumFrom","--lehrplan-ab"),("cleanShare","--sauber-anteil")):
                                if field in cfg:
                                    cmd += [flag,str(cfg[field])]
                            for field,flag in (("robotHeadForward","--kopf-vor"),("robotHeadUp","--kopf-hoch")):
                                if field in cfg:
                                    cmd += [flag,repr(cfg[field]*1000)]   # (mm)
                            # One's own servo is its profile file (validate: the name is one of this checkout's), copied into the
                            # job at its first start: a training keeps the robot it began with. Its checkpoint holds the ducks of
                            # that robot - with the checkout's profile changed under it, it could not go on (27.12.2026).
                            if "servo" in cfg and cfg["servo"] not in SERVOS:
                                robot = self.dir/"robot.json"
                                if not robot.is_file():
                                    own = servo_file(cfg["servo"])
                                    if own is None:
                                        raise RuntimeError("the servo profile kern/servos/%s.json is gone" % cfg["servo"])
                                    shutil.copyfile(own,robot.with_suffix(".new"))
                                    os.replace(robot.with_suffix(".new"),robot)
                                cmd[cmd.index("--profil")+1] = str(robot)
                            resume = self.dir/"resume.ckpt"
                            # A checkpoint holds its ducks: it only continues with as many workers as
                            # it was saved with (workers.json; all of them when it does not say). With
                            # another number its learner goes on, with fresh ducks (--weiter-von).
                            shape = self.dir/"workers.json"
                            saved = server.workers
                            with contextlib.suppress(OSError,ValueError,TypeError):
                                saved = int(json.loads(shape.read_text())["workers"])
                            if resume.is_file() and saved == threads:cmd += ["--resume",str(resume)]
                            elif resume.is_file():cmd += ["--weiter-von",str(resume)]
                            elif isinstance(cfg.get("goOnFrom"),str):
                                # (its first start: the other training's learner; later its own checkpoint)
                                origin = server.root/cfg["goOnFrom"]/"learner.ckpt"
                                if origin.is_file():cmd += ["--weiter-von",str(origin)]
                            if cfg.get("startFrom"):
                                # (copied into the job at its first start, given on every start: kern_lehrer
                                # begins from it once and lets the actor wait for the critic, also after a resume)
                                kept = self.dir/"warmstart.onnx"
                                if not kept.is_file():
                                    begins = start_network(cfg["startFrom"],cfg["task"])
                                    if begins is None or not begins.is_file():
                                        raise RuntimeError("the network the training begins as is missing: "+str(begins))
                                    shutil.copyfile(begins,kept.with_suffix(".new"))
                                    os.replace(kept.with_suffix(".new"),kept)
                                cmd += ["--warmstart-von",str(kept)]
                            if cfg["task"] == "velstand":
                                # Its teachers and its start, copied into the job at its first start: a network
                                # that passes later does not change a training under way (kern_lehrer
                                # --lehrer-stand, --lehrer-lauf, --warmstart-von; docs/lehrer.md section 12).
                                # The start is a learner (warmstart.ckpt) or a network (warmstart.onnx); it is given on
                                # every start too: kern_lehrer begins from it once, and a network's fresh critic is
                                # waited for also after a resume.
                                kept = {"stand":self.dir/"lehrer_stand.onnx","walk":self.dir/"lehrer_lauf.onnx"}
                                starts = [p for p in (self.dir/"warmstart.ckpt",self.dir/"warmstart.onnx") if p.is_file()]
                                if not all(p.is_file() for p in kept.values()) or not starts:
                                    found = teachers(cfg.get("servo"))
                                    if isinstance(found,str):
                                        raise RuntimeError(found)
                                    kept["start"] = self.dir/("warmstart.onnx" if found["start"].suffix == ".onnx" else "warmstart.ckpt")
                                    for k,p in kept.items():
                                        shutil.copyfile(found[k],p.with_suffix(".new"))
                                        os.replace(p.with_suffix(".new"),p)
                                else:
                                    kept["start"] = starts[0]
                                cmd += ["--lehrer-stand",str(kept["stand"]),"--lehrer-lauf",str(kept["walk"]),"--warmstart-von",str(kept["start"])]
                            with open(self.dir/"training.log","a" if resume.is_file() else "w",encoding="utf-8") as log:
                                while True:
                                    refused = False
                                    with self.lock:
                                        if self.stop.is_set():
                                            state,message = "stopped","Stopped before training"
                                        else:
                                            atomic_json(shape,{"workers":threads})
                                            self.proc = subprocess.Popen(cmd,stdout=subprocess.PIPE,stderr=subprocess.STDOUT,
                                                text=True,bufsize=1,start_new_session=True,pass_fds=lease_fds)
                                            self.change("running","Learning on MAG")
                                    if self.proc:
                                        for line in self.proc.stdout:
                                            log.write(line); log.flush()
                                            refused = refused or line.startswith("cannot resume from ")
                                            if line.startswith(("imitating the demonstration:", "  round ")):
                                                with self.lock:
                                                    if self.state == "running":
                                                        self.message = line.strip()[:300]
                                                        self.persist()
                                            if line.startswith("KERN_PROGRESS "):
                                                stats = json.loads(line[len("KERN_PROGRESS "):])
                                                with self.lock:
                                                    self.report = stats.get("report",self.report)
                                                    self.stats = stats
                                                    if self.state == "running": self.message = "Learning on MAG"
                                                if stats.get("snapshot"):
                                                    self.snapshot()
                                                else:
                                                    with self.lock: self.persist()
                                        code = self.proc.wait()
                                        if code != 0 and refused and "--resume" in cmd and not self.stop.is_set():
                                            # Its ducks do not fit any more, what it has learned does: the learner goes on, with fresh ducks.
                                            cmd[cmd.index("--resume")] = "--weiter-von"
                                            log.write("its learner goes on with fresh ducks\n"); log.flush()
                                            self.proc.stdout.close()
                                            self.proc = None
                                            continue
                                        self.snapshot()
                                        if code != 0:
                                            state,message = "error","Native training exited with code "+str(code)
                                        elif self.stop.is_set() and self.interrupted:
                                            state,message = "stopped","Saved as MAG's service ended; it continues when the service starts again"
                                        elif self.stop.is_set():
                                            state,message = "stopped","Stopped; latest network and checkpoint kept"
                                        elif self.network:
                                            state,message = "done","Training complete"
                                        else:
                                            state,message = "error","Trainer completed without an ONNX network"
                                    break
                finally:
                    if self.proc and self.proc.poll() is None:
                        with contextlib.suppress(ProcessLookupError):
                            os.killpg(self.proc.pid,signal.SIGCONT)
                            os.killpg(self.proc.pid,signal.SIGTERM)
                        try:
                            self.proc.wait(timeout=STOP_GRACE)
                        except subprocess.TimeoutExpired:
                            with contextlib.suppress(ProcessLookupError):
                                os.killpg(self.proc.pid,signal.SIGKILL)
                            # An uninterruptible driver/kernel call is not
                            # safe to release. Keep the lease until exit.
                            self.proc.wait()
                    if entered:
                        # Keep GPU locks until restoration is requested. The GPU guard
                        # resumes only when the locks are released.
                        subprocess.run(server.hook+["leave"],check=True,timeout=120)
        except HandOver as exc:
            print("MAG did not hand over the GPU:",exc,flush=True)
            with self.lock:
                if self.stop.is_set():
                    state,message = "stopped","Stopped before training"
                else:
                    self.interrupted = True
                    state,message = "stopped",("MAG did not hand over the GPU yet ("+str(exc)+"); tries again in a minute")[:600]
        except Exception as exc:
            state,message = "error","Training or MAG restoration failed; see server logs"
            print("MAG training error:",repr(exc),flush=True)
            with contextlib.suppress(OSError):
                with open(self.dir/"error.log","a",encoding="utf-8") as f:
                    f.write(repr(exc)+"\n")
        finally:
            with self.lock:
                try:
                    if self.state not in TERMINAL:
                        self.change(state,message)
                except OSError as exc:
                    self.state,self.message = "error","MAG job state could not be saved; see server logs"
                    print("MAG job storage error:",repr(exc),flush=True)
                finally:
                    self.finished.set()

class Server(ThreadingHTTPServer):
    daemon_threads = True
    def __init__(self, args):
        self.root = Path(args.jobs).resolve()
        self.root.mkdir(mode=0o700,parents=True,exist_ok=True)
        self.binary = str(Path(args.binary).resolve())
        # The trainer's id (trainer_id.sh: what the build here computes, not which commit it is of).
        self.build = args.build
        # This file as Git names it: mag's update asks whether the service that runs is the checkout's.
        script = Path(__file__).read_bytes()
        self.service = hashlib.sha1(b"blob %d\0" % len(script) + script).hexdigest()
        # The trainer's binary as Git names it: a rebuild that computes the same (the same trainer's id)
        # but faster is a new binary - mag's update starts the service again with it.
        program = Path(self.binary).read_bytes()
        self.program = hashlib.sha1(b"blob %d\0" % len(program) + program).hexdigest()
        if not args.tailnet_only:
            raise ValueError("Explicit --tailnet-only required; restrict access using Tailscale ACLs")
        if not re.fullmatch(r"[a-f0-9]{40}",self.build):
            raise ValueError("the trainer's id (40 hex digits, kern/tools/trainer_id.sh) required")
        self.origins = set(args.origin)
        self.workers = len(os.sched_getaffinity(0))
        self.gpu_lock = args.gpu_lock
        self.hook = ["/usr/bin/sudo","-n",args.hook] if args.hook else []
        # mag's protection (docs/lehrer-mag.md, "Schutz"): a training starts only when the gate says
        # mag is well, and with as many workers as fit the machine at that moment.
        self.gate = [getattr(args,"gate","")] if getattr(args,"gate","") else []
        self.fit = bool(getattr(args,"fit",False))
        self.job,self.job_lock = None,threading.RLock()
        self.closing = False
        self.current_file = self.root/"current.json"
        if self.current_file.exists():
            record = json.loads(self.current_file.read_text())
            jid = record["id"]
            if not isinstance(jid,str) or not JOB_ID.fullmatch(jid):
                raise ValueError("invalid persisted job id")
            meta = json.loads((self.root/jid/"job.json").read_text())
            if meta["public"]["id"] != jid: raise ValueError("persisted job id mismatch")
            self.job = Job(self,jid,meta["config"],recovered=meta["public"])
            self.job.persist()
        super().__init__(("127.0.0.1",args.port),Handler)
        # A training the service ended (a restart, an update that keeps the trainer, a reboot, a
        # crash) goes on from its last checkpoint.
        self.retry()
        threading.Thread(target=self.retrying,name="lehrer-retry",daemon=True).start()

    def retry(self):
        """A training the service ended, or MAG did not hand the GPU to, goes on (Job.continues)."""
        with self.job_lock:
            if not self.closing and self.job and self.job.continues():
                self.job.restart()
                self.publish(self.job)

    def retrying(self):
        while not self.closing:
            time.sleep(RETRY_AFTER)
            try: self.retry()
            except Exception as exc: print("MAG retry error:",repr(exc),flush=True)

    def same_trainer(self, build):
        """Does `build` (the trainer's id a job or checkpoint names) compute as this trainer does?
        An id of another kind, or of before the behaviour probe, is another trainer."""
        return build == self.build

    def publish(self, job):
        job.persist()
        atomic_json(self.current_file, {"id":job.id})
        self.job = job
        job.thread.start()

class Handler(BaseHTTPRequestHandler):
    def log_message(self, fmt,*args):
        # Never log arbitrary paths, headers, query strings or request bodies.
        pass
    def log_request(self, code="-", size="-"):
        method = self.command if self.command in ("GET","POST","OPTIONS") else "OTHER"
        path = self.path
        route = path if path in ("/v1/info","/v1/current","/v1/jobs") else "job"
        if re.fullmatch(r"/v1/jobs/[a-f0-9-]{36}/(pause|resume|stop)",path):
            route = "job/" + path.rsplit("/",1)[1]
        # Avoid flooding the journal with successful progress polls.
        if method != "GET" or route == "/v1/info" or int(code) >= 400:
            print(f"HTTP {method} {route} -> {code}",flush=True)
    def allowed_origin(self):
        origin = self.headers.get("Origin")
        return not origin or origin in self.server.origins
    def cors(self):
        origin = self.headers.get("Origin")
        if origin in self.server.origins:
            self.send_header("Access-Control-Allow-Origin",origin)
            self.send_header("Vary","Origin")
            self.send_header("Access-Control-Allow-Private-Network","true")
    def reply(self,status,data,ctype="application/json"):
        if ctype=="application/json":
            data = json.dumps(data,allow_nan=False).encode()
        self.send_response(status); self.cors()
        self.send_header("Content-Type",ctype)
        self.send_header("Cache-Control","no-store")
        self.send_header("Content-Length",str(len(data)))
        self.end_headers()
        with contextlib.suppress(BrokenPipeError,ConnectionResetError):
            self.wfile.write(data)
    def authorized(self):
        if not self.allowed_origin() or self.headers.get("X-Kern-Lehrer") != "1":
            self.reply(403,{"error":"forbidden"})
            return False
        return True
    def do_OPTIONS(self):
        if not self.allowed_origin():
            self.reply(403,{"error":"forbidden"});return
        self.send_response(204);self.cors()
        self.send_header("Access-Control-Allow-Methods","GET, POST, OPTIONS")
        self.send_header("Access-Control-Allow-Headers","X-Kern-Lehrer, Content-Type")
        self.send_header("Content-Length","0");self.end_headers()
    def do_GET(self):
        if not self.authorized():return
        server=self.server
        if self.path=="/v1/info":
            # What this mag trains, for the Studio to offer exactly that: the named tasks, which of
            # them it checks and how often, the robots (the servos by name, one's own by their profiles here), and
            # the ducks a worker may have.
            self.reply(200,dict(build=server.build,service=server.service,program=server.program,workers=server.workers,gpuRequired=True,
                                balance=True,head=True,headPlace=True,tasks=list(TASKS),checkedTasks=list(CHECKED_TASKS),checkEvery=CHECK_EVERY,servos=list(SERVOS),ownServos=own_servos(),
                                envsMax=max(1,DUCKS//server.workers)));return
        with server.job_lock:
            job=server.job
        if self.path=="/v1/current":
            self.reply(200,job.public()) if job else self.reply(404,{"error":"no MAG training job"});return
        if self.path=="/v1/jobs":
            # The trainings MAG keeps (each in its folder), newest first: the Lehrer's "Earlier runs".
            jobs=[]
            with contextlib.suppress(OSError):
                for d in server.root.iterdir():
                    if d.is_dir() and JOB_ID.fullmatch(d.name):
                        line=job_summary(server,d.name,bool(job and job.id==d.name))
                        if line:jobs.append(line)
            jobs.sort(key=lambda j:j.get("started") or 0,reverse=True)
            self.reply(200,{"jobs":jobs[:200]});return
        m=re.fullmatch(r"/v1/jobs/([a-f0-9-]{36})(/.*)?",self.path)
        if m and not (job and job.id==m.group(1)):
            # An earlier training: its curve, its last network, its checkpoint (read only).
            past=stored_job(server,m.group(1))
            if past is None:
                self.reply(404,{"error":"job not found"});return
            if m.group(2)=="/history":
                self.reply(200,{"history":history_points(past)});return
            if m.group(2)=="/network":
                try:
                    with (past.dir/"network.onnx").open("rb") as f:data=f.read(32*1024*1024+1)
                    if not data or len(data)>32*1024*1024:raise ValueError("network unavailable")
                    self.reply(200,data,"application/octet-stream");return
                except (OSError,ValueError):
                    self.reply(404,{"error":"network unavailable"});return
            if m.group(2)=="/checkpoint":
                self.send_checkpoint(past);return
            self.reply(404,{"error":"not found"});return
        if not job or not self.path.startswith("/v1/jobs/"+job.id):
            self.reply(404,{"error":"job not found"});return
        suffix=self.path[len("/v1/jobs/"+job.id):]
        if suffix=="":
            self.reply(200,job.public());return
        if suffix=="/history":
            self.reply(200,{"history":history_points(job)});return
        if suffix=="/checkpoint":
            self.send_checkpoint(job);return
        if suffix=="/network":
            # (the running job's network is fetched by revision, below)
            self.reply(404,{"error":"not found"});return
        if suffix.startswith("/network/"):
            rev=suffix.split("/")[-1];path=job.dir/"network.onnx"
            try:
                with path.open("rb") as f:
                    if str(os.fstat(f.fileno()).st_mtime_ns)!=rev:
                        self.reply(409,{"error":"newer snapshot available"});return
                    data=f.read(32*1024*1024+1)
                if len(data)>32*1024*1024:raise ValueError("network too large")
                self.reply(200,data,"application/octet-stream");return
            except (OSError,ValueError):
                self.reply(404,{"error":"network unavailable"});return
        self.reply(404,{"error":"not found"})
    def send_checkpoint(self,job):
        try:
            with (job.dir/"learner.ckpt").open("rb") as f:
                data=f.read(MAX_CHECKPOINT+1)
            it=native_checkpoint_iteration(data)
            rows={row["iteration"]:row for row in training_rows(job,it)}
            progress=native_checkpoint_progress(data)
            if progress:rows[it]=progress
            meta=dict(schema=1,backend="mag",build=job.build,workers=job.workers,
                      config=job.config,iteration=it,rows=[rows[i] for i in sorted(rows)])
            archive=encode_archive(meta,data)
            if len(archive)>MAX_CHECKPOINT:raise ValueError("archive too large")
            self.reply(200,archive,"application/octet-stream")
        except FileNotFoundError:
            self.reply(409,{"error":"No complete checkpoint saved yet"})
        except (OSError,ValueError):
            self.reply(409,{"error":"No compatible complete checkpoint available"})
    def do_POST(self):
        if not self.authorized():return
        server=self.server
        try:
            length=int(self.headers.get("Content-Length","0"))
            resume_match=re.fullmatch(r"/v1/checkpoints/([a-f0-9-]{36})",self.path)
            if resume_match:
                jid=resume_match.group(1)
                if not JOB_ID.fullmatch(jid) or not 0<length<=MAX_CHECKPOINT:raise ValueError("invalid checkpoint upload")
                self.connection.settimeout(120)
                raw=self.rfile.read(length)
                if len(raw)!=length:raise ValueError("incomplete checkpoint upload")
                meta,payload=decode_archive(raw)
                if meta.get("schema")!=1 or meta.get("backend")!="mag":raise ValueError("Not a MAG checkpoint")
                if not server.same_trainer(meta.get("build")):
                    raise ValueError("This training was made with another trainer: what training computes has changed since (the physics, a task, its rewards or randomisation, or the learner). It cannot be continued; its motion can be taught anew.")
                if meta.get("workers")!=server.workers:raise ValueError("Checkpoint requires the original worker count")
                cfg=validate({**meta["config"],"id":jid,"build":server.build},server.build,server.workers)
                it=native_checkpoint_iteration(payload)
                if meta.get("iteration")!=it or it>cfg["iterations"]:raise ValueError("Checkpoint is inconsistent")
                digest=hashlib.sha256(raw).hexdigest()
                progress=native_checkpoint_progress(payload)
                rows=meta.get("rows",[])
                if not isinstance(rows,list) or len(rows)>it:raise ValueError("invalid progress history")
                last=0
                for row in rows:
                    if not isinstance(row,dict) or type(row.get("iteration")) is not int or not last<row["iteration"]<=it:
                        raise ValueError("invalid progress row")
                    for key in ("steps","episodes","meanReturn","meanLength","meanStd","collectSeconds","learnSeconds","sps"):
                        val=row.get(key)
                        if type(val) not in (int,float) or not math.isfinite(val):
                            raise ValueError("invalid progress value")
                    json.dumps(row,allow_nan=False)
                    last=row["iteration"]
                if progress and (not rows or rows[-1]!=progress):raise ValueError("checkpoint metrics mismatch")
                with server.job_lock:
                    if server.closing:
                        self.reply(503,{"error":"MAG service is shutting down"});return
                    job=server.job
                    if job and job.id==jid:
                        if job.resume_digest!=digest: self.reply(409,{"error":"Job ID already exists"});return
                    else:
                        if job and job.state not in TERMINAL:
                            self.reply(409,{"error":"MAG already has an active training job"});return
                        job=Job(server,jid,cfg)
                        job.resume_digest=digest
                        atomic_bytes(job.dir/"resume.ckpt",payload)
                        atomic_bytes(job.dir/"learner.ckpt",payload)
                        atomic_bytes(job.dir/"network.onnx",native_checkpoint_network(payload))
                        job.network=str((job.dir/"network.onnx").stat().st_mtime_ns)
                        job.network_iteration=it
                        with (job.dir/"training.log").open("x",encoding="utf-8") as f:
                            for row in rows:
                                f.write("KERN_PROGRESS "+json.dumps(row,allow_nan=False)+"\n")
                        if rows:
                            job.stats=rows[-1]
                            job.report=rows[-1].get("report")
                        server.publish(job)
                self.reply(200,job.public());return
            if not 0<=length<=MAX_BODY:raise ValueError("request too large")
            data=json.loads(self.rfile.read(length) or b"{}")
            if self.path=="/v1/jobs":
                cfg=validate(data,server.build,server.workers)
                # (which training it goes on from is settled once, as the job is made)
                origin=cfg.pop("goOnFrom",None)
                origin=carry_from(server,origin if isinstance(origin,list) else [origin] if origin else [],cfg)
                asked=dict(cfg)
                if origin:cfg["goOnFrom"]=origin
                with server.job_lock:
                    if server.closing:
                        self.reply(503,{"error":"MAG service is shutting down"});return
                    job=server.job
                    if job and (job.id==data["id"] or job.state not in TERMINAL):
                        if job.id!=data["id"] or {k:v for k,v in job.config.items() if k!="goOnFrom"}!=asked:
                            self.reply(409,{"error":"MAG already has a different training job"});return
                    else:
                        job=Job(server,data["id"],cfg)
                        server.publish(job)
                self.reply(200,job.public());return
            with server.job_lock:
                job=server.job
            if job:
                prefix="/v1/jobs/"+job.id+"/"
                if self.path.startswith(prefix) and self.path[len(prefix):] in ("pause","resume","stop"):
                    job.control(self.path[len(prefix):]);self.reply(200,job.public());return
            self.reply(404,{"error":"not found"})
        except FileExistsError:
            self.reply(409,{"error":"Job ID already exists; reconnect instead of starting again"})
        except (ValueError,TypeError,KeyError) as exc:
            self.reply(400,{"error":str(exc)})
        except OSError as exc:
            print("MAG job storage error:",repr(exc),flush=True)
            self.reply(503,{"error":"MAG job storage unavailable"})

def main():
    p=argparse.ArgumentParser()
    p.add_argument("--binary",required=True)
    p.add_argument("--build",default="",help="The trainer's id (kern/tools/trainer_id.sh)")
    p.add_argument("--build-file",default="",help="A file holding the trainer's id (the build on this machine writes it)")
    p.add_argument("--jobs",required=True)
    p.add_argument("--port",type=int,default=8799)
    p.add_argument("--origin",action="append",default=["https://kernengine.de","https://www.kernengine.de"])
    p.add_argument("--gpu-lock",default="/var/lib/mag-idol/gpu.lock")
    p.add_argument("--hook",default="")
    p.add_argument("--gate",default="",help="A program asked (with \"start\") before a training starts: only when it exits 0")
    p.add_argument("--fit",action="store_true",help="Start a training with as many workers as the machine's free RAM, VRAM and CPUs allow")
    p.add_argument("--tailnet-only",action="store_true",help="Trust the private Tailscale access policy; no application token")
    args=p.parse_args()
    if bool(args.build)==bool(args.build_file):p.error("exactly one of --build and --build-file")
    if args.build_file:args.build=Path(args.build_file).read_text(encoding="utf-8").strip()
    server=Server(args)
    def shutdown(_sig,_frame):
        threading.Thread(target=server.shutdown,daemon=True).start()
    signal.signal(signal.SIGTERM,shutdown);signal.signal(signal.SIGINT,shutdown)
    try:server.serve_forever()
    finally:
        with server.job_lock:
            server.closing = True
            job = server.job
        if job and job.state not in TERMINAL:
            try: job.control("stop",by_service=True)
            finally: job.thread.join()
        server.server_close()
if __name__=="__main__":main()
