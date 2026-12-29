#!/usr/bin/env python3
"""kern/tools/mag_netz.py: mag's check of its trainings' networks, on a repository, a service and a checker of its own.

    python3 kern/tests/mag_netz_test.py
"""
import json
import os
import struct
import subprocess
import sys
import tempfile
import threading
import unittest
from http.server import BaseHTTPRequestHandler, HTTPServer
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent.parent
TOOL = ROOT / "kern" / "tools" / "mag_netz.py"
JOB, LATER = "0123abcd-0000-4000-8000-00000000abcd", "89abcdef-0000-4000-8000-00000000abcd"


def checkpoint(round_, net):
    parts = [b"KERNPPO3 learner of round %d" % round_, b"ducks", b"", net, b"{}"]
    return struct.pack("<Ii", 0x4B4C4E33, round_) + b"".join(struct.pack("<Q", len(p)) + p for p in parts)


class Checks(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.root = Path(self.temp.name)
        self.addCleanup(self.temp.cleanup)
        self.origin, self.co, self.jobs = self.root / "origin.git", self.root / "co", self.root / "jobs"
        subprocess.run(["git", "init", "-q", "--bare", str(self.origin)], check=True)
        subprocess.run(["git", "init", "-q", str(self.co)], check=True)
        self.git("remote", "add", "origin", str(self.origin))
        self.out = self.co / "build-hip"
        self.out.mkdir()
        (self.out / "BUILD").write_text("a" * 40 + "\n")
        self.checker = self.root / "checker"
        self.verdict("PASS (a test)")
        self.current, self.stopped = {"id": JOB, "state": "running"}, []
        test = self

        class Service(BaseHTTPRequestHandler):
            def log_message(self, *a):
                pass

            def answer(self, value):
                body = json.dumps(value).encode()
                self.send_response(200)
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)

            def do_GET(self):
                self.answer(test.current)

            def do_POST(self):
                test.stopped.append(self.path)
                test.current["state"] = "stopping"
                self.answer({})

        self.service = HTTPServer(("127.0.0.1", 0), Service)
        threading.Thread(target=self.service.serve_forever, daemon=True).start()
        self.addCleanup(self.service.server_close)
        self.addCleanup(self.service.shutdown)

    def git(self, *args, where=None):
        return subprocess.run(["git", "-C", str(where or self.co), *args], check=True, capture_output=True).stdout

    def verdict(self, text, teacher="FAIL (not up from back)"):
        """The checker: its arguments into a file; `text` as the verdict (None: it ends without one)."""
        say = f'echo "verdict: {text}"' if text else "exit 1"
        self.checker.write_text(f'#!/bin/sh\necho "$* | $(cat n.onnx)" >> {self.root}/args\n'
                                f'case " $* " in *" --als-lehrer "*) echo "verdict: {teacher}";; *) {say};; esac\n')
        self.checker.chmod(0o755)

    def keep(self, round_, job=JOB, created=1, inside=None, **config):
        folder = self.jobs / job
        folder.mkdir(parents=True, exist_ok=True)
        (folder / "job.json").write_text(json.dumps({"config": {"task": "velocity", "iterations": 50000, **config}, "public": {"created": created}}))
        (folder / ("network_it%05d.ckpt" % round_)).write_bytes(checkpoint(round_ if inside is None else inside, b"onnx of round %d" % round_))
        return folder

    def run_tool(self, **env):
        run = subprocess.run([sys.executable, "-I", str(TOOL), str(self.co)], capture_output=True, text=True, timeout=120, env={
            **os.environ, "KERN_LEHRER_URL": f"http://127.0.0.1:{self.service.server_port}", "KERN_LEHRER_JOBS": str(self.jobs),
            "KERN_NETZ_PRUEFER": str(self.checker), **env})
        self.assertEqual(run.returncode, 0, run.stderr)
        return run

    def branch(self, name, file="n.onnx"):
        shown = subprocess.run(["git", "-C", str(self.origin), "show", f"{name}:{file}"], capture_output=True)
        return shown.stdout.decode() if shown.returncode == 0 else None

    def log(self):
        path = self.out / "netz-pruefung.log"
        return path.read_text() if path.exists() else ""

    def args(self):
        return (self.root / "args").read_text().splitlines()

    def test_a_round_is_checked_once_and_sent_with_where_it_came_from(self):
        self.verdict("FAIL (falls 20 of 32 varied episodes)")
        self.keep(500)
        self.run_tool()
        self.run_tool()
        name = "netz/velocity-0123abcd-500"
        self.assertEqual(self.branch(name), "onnx of round 500")
        self.assertIn("kern_lehrer --eval n.onnx --task velocity --profil xl330", self.branch(name, "pruefung.txt"))
        origin = json.loads(self.branch(name, "herkunft.json"))
        self.assertEqual((origin["job"], origin["runde"], origin["trainer"], origin["urteil"]), (JOB, 500, "a" * 40, "FAIL (falls 20 of 32 varied episodes)"))
        self.assertEqual(set(origin["sha256"]), {"n.onnx", "checkpoint"})
        self.assertEqual(len(self.args()), 1)
        self.assertEqual(self.log().count(name + " verdict: "), 1)
        self.assertIsNone(self.branch("netz/velocity-xl330-bestanden"))
        self.assertFalse((self.out / "bestanden").exists())

    def test_the_robot_of_the_check_is_the_jobs(self):
        folder = self.keep(500, servo="hd1910-chris", robotHead=0.36, robotHeadForward=-0.005, robotMass=0.8)
        (folder / "robot.json").write_text('{"name": "the robot as the job began"}')
        self.run_tool()
        self.assertIn(f"--task velocity --profil {folder}/robot.json --masse 0.8 --kopf 0.36 --kopf-vor -5.0 ", self.args()[0])
        self.assertEqual(self.branch("netz/velocity-hd1910-chris-bestanden"), "onnx of round 500")
        self.assertNotIn(str(self.root), self.branch("netz/velocity-0123abcd-500", "pruefung.txt"))   # (nothing of mag's files)
        self.assertIn("robot.json", json.loads(self.branch("netz/velocity-0123abcd-500", "herkunft.json"))["sha256"])

    def test_a_passed_network_is_kept_with_the_learner_of_its_round(self):
        for round_ in (500, 1000):
            self.keep(round_)
            self.run_tool()
            kept = self.out / "bestanden" / "velocity-xl330"
            self.assertEqual((kept / "n.onnx").read_text(), f"onnx of round {round_}")
            self.assertEqual((kept / "learner.ckpt").read_bytes(), checkpoint(round_, b"onnx of round %d" % round_))
            self.assertEqual((kept / "stand.txt").read_text(), f"{JOB} {round_} verdict: PASS (a test)\n")
            self.assertEqual(self.branch("netz/velocity-xl330-bestanden"), f"onnx of round {round_}")
        self.assertEqual(self.stopped, [])   # (no endAfterPasses)

    def test_the_run_ends_after_so_many_rounds_in_a_row_from_the_first_that_counts(self):
        ends = {"endAfterPasses": 3, "endNotBefore": 2000}
        for round_ in (1000, 1500, 2000, 2500):
            self.keep(round_, **ends)
            self.run_tool()
            self.assertEqual(self.stopped, [], round_)
        self.assertEqual((self.out / "bestanden" / "velocity-xl330" / "n.onnx").read_text(), "onnx of round 2500")
        self.keep(3000, **ends)
        self.run_tool()
        self.assertEqual(self.stopped, [f"/v1/jobs/{JOB}/stop"])
        self.assertIn("netz/velocity-0123abcd-3000 ended: the last 3 networks passed\n", self.log())

    def test_what_passed_before_the_rounds_that_count_takes_no_place(self):
        self.keep(1500, endAfterPasses=3, endNotBefore=2000)
        self.run_tool()
        self.assertEqual(self.branch("netz/velocity-0123abcd-1500"), "onnx of round 1500")
        self.assertIsNone(self.branch("netz/velocity-xl330-bestanden"))
        self.assertFalse((self.out / "bestanden").exists())

    def test_a_failed_a_missing_and_a_doubled_round_do_not_count(self):
        ends = {"endAfterPasses": 3}
        for round_, verdict in ((500, "PASS"), (1000, "FAIL (forward 0.1 m/s)"), (1500, "PASS"), (2000, "PASS")):
            self.verdict(verdict)
            self.keep(round_, **ends)
            self.run_tool()
        self.assertEqual(self.stopped, [])
        # round 2500 is missing: 1500, 2000 and 3000 are three passes, not three in a row
        self.keep(3000, **ends)
        self.run_tool()
        self.assertEqual(self.stopped, [])
        with open(self.out / "netz-pruefung.log", "a") as f:   # (the same line twice is one round)
            f.write("2026-12-29 01:00 netz/velocity-0123abcd-3000 verdict: PASS\n")
        self.keep(3500, **ends)
        self.run_tool()
        self.assertEqual(self.stopped, [])
        # the missing one comes after all: 1500, 2000 and 2500 are a row
        self.keep(2500, **ends)
        self.run_tool()
        self.assertEqual(self.stopped, [f"/v1/jobs/{JOB}/stop"])

    def test_a_check_that_did_not_end_is_made_again(self):
        self.verdict(None)
        self.keep(500, endAfterPasses=1)
        self.run_tool()
        self.assertIn("netz/velocity-0123abcd-500 verdict: none (the check did not end)", self.log())
        self.verdict("PASS (a test)")
        self.run_tool()
        self.assertEqual(json.loads(self.branch("netz/velocity-0123abcd-500", "herkunft.json"))["urteil"], "PASS (a test)")
        self.assertEqual(self.stopped, [f"/v1/jobs/{JOB}/stop"])
        self.verdict(None)
        self.keep(1000)
        for _ in range(5):
            self.run_tool()
        self.assertEqual(self.log().count("netz/velocity-0123abcd-1000 verdict: none"), 3)

    def test_the_last_round_of_an_ended_training_is_checked_and_no_other_training_is_stopped(self):
        self.keep(500, endAfterPasses=1)
        self.keep(500, job=LATER, created=2)
        self.current = {"id": LATER, "state": "running"}
        self.run_tool()
        self.assertEqual(self.branch("netz/velocity-0123abcd-500"), "onnx of round 500")
        self.assertEqual(self.branch("netz/velocity-89abcdef-500"), "onnx of round 500")
        self.assertEqual(self.stopped, [])

    def test_a_file_that_is_not_what_its_name_says_is_not_sent(self):
        self.keep(1000, inside=975)
        self.keep(1500)
        path = self.jobs / JOB / "network_it01500.ckpt"
        path.write_bytes(path.read_bytes()[:-3])
        run = self.run_tool()
        self.assertIn("holds round 975", run.stderr)
        self.assertEqual(self.git("for-each-ref", "refs/heads/netz", where=self.origin), b"")
        self.assertEqual(self.log(), "")

    def test_a_stand_up_network_is_checked_as_velstands_teacher_too(self):
        self.keep(500, task="standup")
        self.run_tool()
        self.assertIn("--eval n.onnx --task velstand --als-lehrer --profil xl330", self.args()[1])
        stood = self.out / "bestanden" / "standup-xl330"
        self.assertEqual((stood / "als-lehrer.txt").read_text(), f"{JOB} 500 verdict: FAIL (not up from back)\n")
        self.assertIn("netz/standup-0123abcd-500 as velstand's stand teacher: FAIL (not up from back)", self.log())
        self.assertEqual(self.log().count("netz/standup-0123abcd-500 verdict: "), 1)

    def test_a_task_without_a_check_is_only_sent(self):
        self.keep(500, task="motion:{}")
        self.run_tool()
        self.run_tool()
        self.assertEqual(self.branch("netz/motion-0123abcd-500"), "onnx of round 500")
        self.assertIsNone(self.branch("netz/motion-0123abcd-500", "pruefung.txt"))
        self.assertFalse((self.root / "args").exists())

    def test_before_the_first_training_there_is_nothing_to_say(self):
        run = self.run_tool()
        self.assertEqual((run.returncode, run.stdout, run.stderr), (0, "", ""))


if __name__ == "__main__":
    unittest.main()
