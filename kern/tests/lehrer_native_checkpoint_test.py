#!/usr/bin/env python3
"""Compare uninterrupted training and a new process restored from a complete checkpoint."""
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

binary=str(Path(sys.argv[1]).resolve())
def sections(path):
    data=path.read_bytes()
    magic,iteration=struct.unpack_from("<Ii",data)
    assert magic==0x4b4c4e33
    at=8
    result=[]
    for _ in range(5):
        n=struct.unpack_from("<Q",data,at)[0];at+=8
        assert n<=len(data)-at
        result.append(data[at:at+n]);at+=n
    assert at==len(data)
    return iteration,result

with tempfile.TemporaryDirectory() as directory:
    root=Path(directory)
    def run(name,iterations,resume=None):
        checkpoint=root/(name+".ckpt")
        cmd=[binary,"--full-checkpoint","--progress-json","--task","stand","--threads","2","--envs","4",
             "--steps","4","--epochs","1","--minibatches","1","--actor","16,16","--critic","16,16",
             "--warm-start","none","--seed","17","--iterations",str(iterations),"--save-every","25",
             "--out",str(root/(name+".onnx")),"--checkpoint",str(checkpoint)]
        if resume:cmd+=["--resume",str(resume)]
        subprocess.run(cmd,check=True)
        return checkpoint
    baseline=run("baseline",4)
    partial=run("partial",2)
    resumed=run("resumed",4,partial)
    i,a=sections(baseline);j,b=sections(resumed)
    assert i==j==4
    for index,name in enumerate(("PPO","collectors","imitation","ONNX")):
        assert a[index]==b[index],name+" differs after resume"
    assert (root/"baseline.onnx").read_bytes()==(root/"resumed.onnx").read_bytes()
    print("Native exact checkpoint continuation passed")

    # --weiter-von: another training's learner goes on, on another robot, with fresh ducks.
    def go_on(name,iterations,source,extra=(),resume=None,check=True):
        checkpoint=root/(name+".ckpt")
        cmd=[binary,"--full-checkpoint","--progress-json","--task","stand","--threads","2","--envs","4",
             "--steps","4","--epochs","1","--minibatches","1","--critic","16,16",
             "--warm-start","none","--seed","17","--iterations",str(iterations),"--save-every","25",
             "--out",str(root/(name+".onnx")),"--checkpoint",str(checkpoint),"--weiter-von",str(source)]
        if not any(x=="--actor" for x in extra):cmd+=["--actor","16,16"]
        cmd+=list(extra)
        if resume:cmd+=["--resume",str(resume)]
        done=subprocess.run(cmd,stdout=subprocess.PIPE,stderr=subprocess.STDOUT,text=True)
        if check:assert done.returncode==0,done.stdout
        return checkpoint,done
    robot=("--profil","hd1910","--masse","0.8")
    carried,done=go_on("carried",4,partial,robot)
    assert "going on from" in done.stdout and "at iteration 2" in done.stdout,done.stdout
    rounds=[line for line in done.stdout.splitlines() if line.startswith("it ")]
    assert len(rounds)==2 and rounds[0].split()[1]=="3",rounds     # iterations 3 and 4, not 1 to 4
    i,a=sections(carried)
    assert i==4 and a[0][:8]==b"KERNPPO2" and a[3]
    assert a[0]!=sections(resumed)[1][0]     # (it learned on another robot)
    # stopped early and resumed: the carried run's own checkpoint, exactly
    half,_=go_on("half",3,partial,robot)
    assert sections(half)[0]==3
    whole,done=go_on("whole",4,partial,robot,resume=half)
    assert "resumed at iteration 3" in done.stdout,done.stdout
    for index,name in enumerate(("PPO","collectors","imitation","ONNX")):
        assert sections(whole)[1][index]==a[index],name+" differs after resuming a carried training"
    # a plain checkpoint (the learner alone) carries too
    plain=root/"plain.ckpt";plain.write_bytes(sections(partial)[1][0])
    assert sections(go_on("from_plain",4,plain,robot)[0])[1][0]==a[0]
    # other networks: it says so and trains from scratch
    scratch,done=go_on("scratch",2,partial,("--actor","8,8"))
    assert "training from scratch" in done.stdout and "going on from" not in done.stdout,done.stdout
    assert len([line for line in done.stdout.splitlines() if line.startswith("it ")])==2
    missing,done=go_on("missing",2,root/"none.ckpt")
    assert "training from scratch" in done.stdout,done.stdout
    # nothing left to train: an error, not a training that ends at once
    _,done=go_on("late",2,partial,check=False)
    assert done.returncode==1 and "nothing is left to train" in done.stdout,done.stdout
    print("Going on from another training passed")

    # --warmstart-von a network (lehrer_remote.py startFrom: Pollen's alpha_stand): its critic begins fresh,
    # and the actor waits for it (Recipe::critic_warmup, 30 iterations) - also after a resume, to which the
    # service gives the network again; resumed, the training is exactly the one that ran through.
    def warm(name,iterations,resume=None):
        checkpoint=root/(name+".ckpt")
        cmd=[binary,"--full-checkpoint","--progress-json","--task","stand","--threads","2","--envs","4",
             "--steps","4","--epochs","1","--minibatches","1","--actor","16,16","--critic","16,16",
             "--warm-start","none","--seed","17","--iterations",str(iterations),"--save-every","25",
             "--out",str(root/(name+".onnx")),"--checkpoint",str(checkpoint),"--warmstart-von",str(root/"baseline.onnx")]
        if resume:cmd+=["--resume",str(resume)]
        done=subprocess.run(cmd,stdout=subprocess.PIPE,stderr=subprocess.STDOUT,text=True)
        assert done.returncode==0,done.stdout
        return checkpoint,done
    first,done=warm("warm1",1)
    assert "its network and normaliser" in done.stdout and "the actor waits 30 iterations" in done.stdout,done.stdout
    later,_=warm("warm3",3)
    assert sections(later)[1][3]==sections(first)[1][3]     # (the network unchanged: the critic learns first)
    assert sections(later)[1][0]!=sections(first)[1][0]
    half,_=warm("warm2",2)
    again,done=warm("warm3r",3,resume=half)
    assert "resumed at iteration 2" in done.stdout,done.stdout
    for index,name in enumerate(("PPO","collectors","imitation","ONNX")):
        assert sections(again)[1][index]==sections(later)[1][index],name+" differs after resuming a warm-started training"
    print("Warm start from a network passed")
