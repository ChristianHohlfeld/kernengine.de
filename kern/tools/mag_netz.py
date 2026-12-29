#!/usr/bin/env python3
"""mag checks its trainings' networks and sends them to the repository (mag-bericht.sh calls this;
docs/lehrer-mag.md, "Netz-Prüfung").

    python3 -I kern/tools/mag_netz.py CHECKOUT

A training keeps its whole checkpoint of every KERN_NETZ_EVERY-th round (500; kern_lehrer --keep-every:
network_it02500.ckpt in the job's folder). That one file is what is checked: the round, the network and the
learner in it are of one moment, and it stays as it is while the training goes on. The robot it is checked on
is the one the job trains (its robot.json and its configuration), not what the checkout says by now. A round
is checked once, in order; one whose check did not end is checked again (three times at most); the rounds of a
training that has ended are checked too, its last one with them.

Each network goes to a branch of its own, netz/<task>-<run>-<round>, the run's first 8 characters: n.onnx,
pruefung.txt (what the check said) and herkunft.json (job, round, trainer, configuration, and the SHA-256 of
network, checkpoint and robot). Its verdict is a line in build-hip/netz-pruefung.log. One that passes is also
netz/<task>-<servo>-bestanden, and on mag build-hip/bestanden/<task>-<servo>/ (n.onnx, learner.ckpt, stand.txt,
herkunft.json) - of a run that ends by its checks ("endAfterPasses") only from "endNotBefore" on. When so many
rounds in a row, none of them missing, have passed, the training is asked to end, saved, as a person would.

It never fails its caller. The repository is public: nothing here says a thing of mag beyond the Lehrer's own.
"""
import hashlib
import json
import os
import re
import struct
import subprocess
import sys
import tempfile
import time
import urllib.request

CHECKED = ("velocity", "standup", "velstand")   # the tasks kern_lehrer --eval has a verdict for
TRIES = 3
MAGIC = 0x4b4c4e33
WHO = {"GIT_AUTHOR_NAME": "mag", "GIT_AUTHOR_EMAIL": "mag@kernengine.de", "GIT_COMMITTER_NAME": "mag", "GIT_COMMITTER_EMAIL": "mag@kernengine.de"}


def warn(text):
    print("Kern Lehrer on mag: " + text, file=sys.stderr)


def sha(data):
    return hashlib.sha256(data).hexdigest()


def sections(data):
    """A full checkpoint (lehrer_train.cpp save_checkpoint): its round and its network."""
    magic, round_ = struct.unpack_from("<Ii", data, 0)
    if magic != MAGIC or round_ < 0:
        raise ValueError("not a full checkpoint")
    at, parts = 8, []
    for _ in range(5):   # learner, collectors, imitation, network, progress
        size = struct.unpack_from("<Q", data, at)[0]
        at += 8 + size
        if at > len(data):
            raise ValueError("a checkpoint cut short")
        parts.append((at - size, size))
    if at != len(data) or not parts[3][1]:
        raise ValueError("not a full checkpoint")
    return round_, data[parts[3][0]:parts[3][0] + parts[3][1]]


class Mag:
    def __init__(self, checkout):
        env = os.environ.get
        self.here = checkout
        self.out = os.path.join(checkout, "build-hip")
        self.every = int(env("KERN_NETZ_EVERY", "500"))
        self.url = env("KERN_LEHRER_URL", "http://127.0.0.1:8799")
        self.jobs = env("KERN_LEHRER_JOBS", "/var/lib/kern-lehrer/jobs")
        self.checker = env("KERN_NETZ_PRUEFER") or os.path.join(self.out, "kern_lehrer")
        self.checking = env("KERN_NETZ_PRUEFEN", "1") == "1"
        self.seconds = float(env("KERN_NETZ_PRUEFEN_SECONDS", "2400"))
        self.log = os.path.join(self.out, "netz-pruefung.log")

    def git(self, *args, data=None, env=None, timeout=120):
        return subprocess.run(["git", "-C", self.here, *args], input=data, env={**os.environ, **(env or {})}, capture_output=True, timeout=timeout)

    def note(self, text):
        with open(self.log, "a", encoding="utf-8") as f:
            f.write(time.strftime("%Y-%m-%d %H:%M ", time.gmtime()) + text + "\n")

    def lines(self):
        try:
            with open(self.log, encoding="utf-8", errors="replace") as f:
                return f.read().splitlines()
        except OSError:
            return []

    def verdicts(self, branch):
        """What the checks of this network said, in order (the line of a teacher's check is none of them)."""
        return [m.group(1) for m in (re.fullmatch(r"\S+ \S+ " + re.escape(branch) + r" verdict: (.*)", line) for line in self.lines()) if m]

    def snapshots(self):
        """(created, round, file, job's folder, its configuration) of every kept round, oldest training first."""
        out = []
        for name in os.listdir(self.jobs) if os.path.isdir(self.jobs) else ():   # (no folder: the service has had no job yet)
            folder = os.path.join(self.jobs, name)
            if not re.fullmatch(r"[0-9a-f-]{36}", name) or not os.path.isdir(folder):
                continue
            kept = sorted(f for f in os.listdir(folder) if re.fullmatch(r"network_it\d{5,}\.ckpt", f))
            if not kept:
                continue
            try:
                with open(os.path.join(folder, "job.json"), encoding="utf-8") as f:
                    job = json.load(f)
                config, created = job["config"], float(job["public"].get("created") or 0)
            except (OSError, ValueError, KeyError, TypeError, AttributeError):
                continue
            out += [(created, int(f[10:-5]), os.path.join(folder, f), folder, config) for f in kept]
        return sorted(out, key=lambda s: (s[0], s[1]))

    def robot(self, folder, config):
        """The arguments that make the check's robot the job's, and the profile's own bytes."""
        servo = config.get("servo") or "xl330"
        frozen, profile = os.path.join(folder, "robot.json"), b""
        if os.path.isfile(frozen):
            with open(frozen, "rb") as f:
                profile = f.read()
            args = ["--profil", frozen]
        else:
            args = ["--profil", servo]
        for key, flag, unit in (("robotMass", "--masse", 1), ("robotToes", "--zehen", 1), ("robotHead", "--kopf", 1),
                                ("robotHeadForward", "--kopf-vor", 1000), ("robotHeadUp", "--kopf-hoch", 1000)):   # (these two in mm)
            if config.get(key) is not None:
                args += [flag, repr(config[key] * unit) if unit != 1 else str(config[key])]
        return servo, args, profile

    def check(self, folder, net, args, *more):
        """kern_lehrer's own words on the network, and its verdict ("PASS ..."; "none ...": it did not end)."""
        with tempfile.TemporaryDirectory() as work:
            with open(os.path.join(work, "n.onnx"), "wb") as f:
                f.write(net)
            try:
                run = subprocess.run(["nice", "-n", "19", self.checker, "--eval", "n.onnx", *more, *args], cwd=work, stdout=subprocess.PIPE,
                                     stderr=subprocess.STDOUT, timeout=self.seconds)
                said = run.stdout.decode("utf-8", "replace")
            except (OSError, subprocess.TimeoutExpired) as e:
                said = f"(the check did not end: {type(e).__name__})\n"
        found = re.search(r"^verdict: (.*)$", said, re.M)
        return said.replace(folder + "/", ""), found.group(1) if found else "none (the check did not end)"

    def commit(self, files, message):
        tree = ""
        for name, data in files.items():
            blob = self.git("hash-object", "-w", "--stdin", data=data).stdout.decode().strip()
            tree += f"100644 blob {blob}\t{name}\n"
        tree = self.git("mktree", data=tree.encode()).stdout.decode().strip()
        return self.git("commit-tree", tree, "-m", message, env=WHO).stdout.decode().strip()

    def send(self, commit, branch, force=False):
        done = self.git("push", "--quiet", *(["--force"] if force else []), "origin", f"{commit}:refs/heads/{branch}")
        if done.returncode:
            warn(f"the network could not be sent to {branch}")
        return done.returncode == 0

    def one(self, round_, path, folder, config, sent):
        job = os.path.basename(folder)
        kind = str(config.get("task", "")).split(":", 1)[0]
        if not re.fullmatch(r"[a-z_]{1,40}", kind):
            return
        branch = f"netz/{kind}-{job[:8]}-{round_}"
        said = self.verdicts(branch)
        checked = kind in CHECKED and self.checking and os.access(self.checker, os.X_OK)
        if branch in sent and (not checked or (said and (not said[-1].startswith("none") or len(said) >= TRIES))):
            return
        with open(path, "rb") as f:
            data = f.read()
        inside, net = sections(data)
        if inside != round_:
            raise ValueError(f"{os.path.basename(path)} holds round {inside}")
        servo, args, profile = self.robot(folder, config)
        if not re.fullmatch(r"[a-z0-9-]{1,32}", servo):
            return
        try:
            with open(os.path.join(self.out, "BUILD"), encoding="utf-8") as f:
                build = f.read().strip()
        except OSError:
            build = ""
        origin = {"job": job, "runde": round_, "aufgabe": kind, "trainer": build, "konfiguration": {k: v for k, v in config.items() if k != "onnx"},
                  "sha256": {"n.onnx": sha(net), "checkpoint": sha(data), **({"robot.json": sha(profile)} if profile else {})}}
        files, verdict = {"n.onnx": net}, ""
        if checked:
            text, verdict = self.check(folder, net, args, "--task", kind)
            shown = " ".join(a.replace(folder + "/", "") for a in args)
            files["pruefung.txt"] = (f"Netz {kind}, Runde {round_} (Lauf {job}), geprüft auf mag {time.strftime('%Y-%m-%d %H:%M UTC', time.gmtime())}\n"
                                     f"Trainer {build}: kern_lehrer --eval n.onnx --task {kind} {shown}\n\n{text}").encode()
            origin["urteil"] = verdict
            self.note(f"{branch} verdict: {verdict}")
        files["herkunft.json"] = (json.dumps(origin, ensure_ascii=False, indent=1) + "\n").encode()
        commit = self.commit(files, f"Netz {kind}, Runde {round_} (Lauf {job})" + (f": verdict: {verdict}" if verdict else ""))
        self.send(commit, branch, force=branch in sent)   # (again only where an earlier check of it did not end)
        passes, first = int(config.get("endAfterPasses") or 0), int(config.get("endNotBefore") or 0)
        if verdict.startswith("PASS") and (not passes or round_ >= first):
            self.keep(kind, servo, job, round_, verdict, commit, net, data, files["herkunft.json"], folder, args, branch)
        if passes and verdict:
            self.end(kind, job, round_, passes, first, branch)

    def keep(self, kind, servo, job, round_, verdict, commit, net, data, origin, folder, args, branch):
        self.send(commit, f"netz/{kind}-{servo}-bestanden", force=True)
        kept = os.path.join(self.out, "bestanden", f"{kind}-{servo}")
        os.makedirs(kept, exist_ok=True)
        for name, content in (("n.onnx", net), ("learner.ckpt", data), ("herkunft.json", origin), ("stand.txt", f"{job} {round_} verdict: {verdict}\n".encode())):
            with open(os.path.join(kept, name + ".new"), "wb") as f:
                f.write(content)
        for name in ("n.onnx", "learner.ckpt", "herkunft.json", "stand.txt"):
            os.replace(os.path.join(kept, name + ".new"), os.path.join(kept, name))
        # A stand-up network is velstand's stand teacher only if it gets up as velstand shows it the duck
        # (kern_lehrer --als-lehrer: past 75 degrees without its joints; docs/lehrer.md section 12) - the
        # verdict beside it, als-lehrer.txt, for lehrer_remote.py's teachers().
        if kind == "standup":
            verdicts = os.path.join(kept, "als-lehrer.txt")
            if os.path.exists(verdicts):
                os.remove(verdicts)
            _, teacher = self.check(folder, net, args, "--task", "velstand", "--als-lehrer")
            self.note(f"{branch} as velstand's stand teacher: {teacher}")
            with open(verdicts, "w", encoding="utf-8") as f:
                f.write(f"{job} {round_} verdict: {teacher}\n")

    def end(self, kind, job, round_, passes, first, branch):
        """The training ends when its last `passes` rounds, each of them checked, have passed."""
        rounds = [round_ - k * self.every for k in range(passes)]
        if rounds[-1] < max(first, 1):
            return
        for r in rounds:
            said = self.verdicts(f"netz/{kind}-{job[:8]}-{r}")
            if not said or not said[-1].startswith("PASS"):
                return
        try:
            with urllib.request.urlopen(urllib.request.Request(self.url + "/v1/current", headers={"X-Kern-Lehrer": "1"}), timeout=10) as answer:
                current = json.load(answer)
            if current.get("id") != job or current.get("state") not in ("running", "paused", "waiting", "checking"):
                return
            urllib.request.urlopen(urllib.request.Request(f"{self.url}/v1/jobs/{job}/stop", data=b"{}", method="POST",
                                                          headers={"X-Kern-Lehrer": "1", "Content-Type": "application/json"}), timeout=30).close()
        except (OSError, ValueError, AttributeError):
            warn(f"the run {job} could not be asked to end after {passes} passed networks")
            return
        print(f"Kern Lehrer on mag: the last {passes} networks of the run {job} passed - its training is ended at round {round_} (endAfterPasses)")
        self.note(f"{branch} ended: the last {passes} networks passed")

    def run(self):
        kept = self.snapshots()
        if not kept:
            return
        listed = self.git("ls-remote", "--heads", "origin", "refs/heads/netz/*")
        if listed.returncode:
            return   # (no way to the repository: next time)
        sent = {line.split("\t")[1][11:] for line in listed.stdout.decode().splitlines() if "\t" in line}
        for _, round_, path, folder, config in kept:
            try:
                self.one(round_, path, folder, config, sent)
            except FileNotFoundError:
                pass   # (the training took the file away meanwhile: it keeps the last few)
            except (OSError, ValueError, struct.error, subprocess.SubprocessError) as e:
                warn(f"{os.path.basename(folder)[:8]} round {round_}: {e}")


if __name__ == "__main__":
    try:
        Mag(os.path.abspath(sys.argv[1])).run()
    except (IndexError, OSError) as error:
        warn(f"the networks could not be checked: {error}")
