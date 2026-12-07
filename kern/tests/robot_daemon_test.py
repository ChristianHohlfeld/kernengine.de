#!/usr/bin/env python3
"""kern_robotd on the virtual duck (docs/roboter.md): Kern Studio served, the WebSocket answering, and
every operation of the Studio's servo page doing on the replica's HD-1910 simulator what it does on the
real bus - new ids, torque on aligned with the main program's gains, goals, moves, the zero calibration
and its undo, the calibration file, the emergency stop.

    python3 kern/tests/robot_daemon_test.py [path/to/kern_robotd]   (builds it when no path is given)
"""
import base64
import json
import os
import socket
import struct
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
KERN = os.path.dirname(HERE)
FAILS = []


def check(cond, what):
    print(("ok   " if cond else "FAIL ") + what)
    if not cond:
        FAILS.append(what)


class Ws:
    def __init__(self, port):
        self.s = socket.create_connection(("127.0.0.1", port), timeout=10)
        key = base64.b64encode(os.urandom(16)).decode()
        self.s.sendall(("GET /robot/ws HTTP/1.1\r\nHost: x\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                        f"Sec-WebSocket-Key: {key}\r\nSec-WebSocket-Version: 13\r\n\r\n").encode())
        head = b""
        while b"\r\n\r\n" not in head:
            head += self.s.recv(1)
        import hashlib
        want = base64.b64encode(hashlib.sha1((key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").encode()).digest()).decode()
        check(b"101" in head.split(b"\r\n")[0] and want.encode() in head, "the WebSocket handshake (Sec-WebSocket-Accept)")
        self.buf, self.seq = b"", 0

    def send(self, obj):
        data = json.dumps(obj).encode()
        mask = os.urandom(4)
        n = len(data)
        head = bytes([0x81]) + (bytes([0x80 | n]) if n < 126 else bytes([0x80 | 126]) + struct.pack(">H", n))
        self.s.sendall(head + mask + bytes(b ^ mask[i % 4] for i, b in enumerate(data)))

    def frame(self):
        while True:
            if len(self.buf) >= 2:
                n, at = self.buf[1] & 0x7F, 2
                if n == 126 and len(self.buf) >= 4:
                    n, at = struct.unpack(">H", self.buf[2:4])[0], 4
                elif n == 127 and len(self.buf) >= 10:
                    n, at = struct.unpack(">Q", self.buf[2:10])[0], 10
                if n < 126 or at > 2:
                    if len(self.buf) >= at + n:
                        data, self.buf = self.buf[at:at + n], self.buf[at + n:]
                        return json.loads(data)
            chunk = self.s.recv(65536)
            if not chunk:
                raise EOFError
            self.buf += chunk

    def op(self, op, **kw):
        self.seq += 1
        self.send({"seq": self.seq, "op": op, **kw})
        while True:
            m = self.frame()
            if m.get("seq") == self.seq:
                return m


def main():
    if len(sys.argv) > 1:
        exe = sys.argv[1]
    else:
        exe = os.path.join(tempfile.mkdtemp(prefix="robotd-"), "kern_robotd")
        subprocess.run([os.path.join(KERN, "tools", "build_robotd.sh"), exe], check=True, stdout=subprocess.DEVNULL)
    state = tempfile.mkdtemp(prefix="robotd-state-")
    p = subprocess.Popen([exe, "--virtual", "--http", "0", "--web", os.path.join(KERN, "web"), "--state", state,
                          "--policy", os.path.join(KERN, "third_party", "microduck", "velstand.onnx")],
                         stdout=subprocess.PIPE, text=True)
    try:
        line = p.stdout.readline()
        port = int(line.split("0.0.0.0:")[1].split("/")[0])
        # Kern Studio from the duck itself (same origin as the WebSocket: no mixed content)
        s = socket.create_connection(("127.0.0.1", port), timeout=5)
        s.sendall(b"GET /studio/robot.mjs HTTP/1.1\r\nHost: x\r\n\r\n")
        resp = b""
        while b"\r\n\r\n" not in resp or len(resp.split(b"\r\n\r\n", 1)[1]) < int(
                resp.split(b"Content-Length: ")[1].split(b"\r\n")[0]):
            chunk = s.recv(65536)
            if not chunk:
                break
            resp += chunk
        check(resp.startswith(b"HTTP/1.1 200") and b"text/javascript" in resp, "the Studio's robot panel is served (GET /studio/robot.mjs)")
        s.close()

        ws = Ws(port)
        h = ws.op("hello")
        check(h["ok"] and h["virtual"] and h["ids"] == [20, 21, 22, 23, 24, 30, 31, 32, 33, 34, 10, 11, 12, 13, 14], "hello: the virtual duck, Pollen's 15 ids")
        check(h["gains"] == {"kp": 5, "kd": 0, "limit": 1000}, "the main program's gains: P5 D0 limit 1000")
        f = ws.op("find")
        ids = [r["id"] for r in f["found"]]
        check(ids == [10, 11, 12, 13, 14, 20, 21, 22, 23, 24, 30, 31, 32, 33, 34, 200], f"find 0-253: 15 servos and the IMU board ({ids})")
        check(all(r["firmware"] == "3.46" for r in f["found"] if r["kind"] == "servo"), "every servo: firmware 3.46 (HD-1910)")
        check(ws.op("set_id", old=200, new=5)["ok"] is False, "the IMU board's id is not changed")
        check(ws.op("set_id", old=32, new=33)["ok"] is False, "a taken id is refused")
        check(ws.op("set_id", old=31, new=35)["ok"] and ws.op("set_id", old=35, new=31)["ok"], "a servo gets a new id and its old one back")
        st = ws.op("state")
        check(len(st["rows"]) == 15 and all(r["at"] and r["torque"] == 0 for r in st["rows"]), "state: 15 servos at, torque off")
        check("imu" in st and abs(st["imu"]["gravity"][2] + 1) < 1e-6, "state: the IMU board read and decoded (upright: gravity 0 0 -1)")
        t = ws.op("torque", ids=[20, 21, 22], on=1)
        check(t["on"] == [20, 21, 22] and not t["bad"], "torque on, aligned, with the main program's gains")
        d = ws.op("dump", id=21)["raw"]
        check(d[48] | d[49] << 8 == 1000 and d[50] == 5 and d[51] == 0 and d[40] == 1, "registers 48-51 and 40 read back: limit 1000, P5, D0, torque 1")
        ws.op("goal", id=22, pos=2300)
        st = ws.op("state")
        row = next(r for r in st["rows"] if r["id"] == 22)
        check(row["pos"] == 2300 and row["goal"] == 2300, "a goal: the servo stands there")
        m = ws.op("official", key="stand", seconds=0.3, mode="stream")
        check(m["ok"] and m["goals"]["22"] == 2347 and m["goals"]["12"] == 1749, "the official stand pose as goals (2048 + rad * dir)")
        time.sleep(1.0)
        ws.op("torque", on=1)
        st = ws.op("state")
        check(next(r for r in st["rows"] if r["id"] == 22)["pos"] == 2347, "the move arrives (streamed at 20 Hz, then read back)")
        j = ws.op("joints", rad=[0, 0, 0.1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0], seconds=0)
        time.sleep(0.3)
        st = ws.op("state")
        r22 = next(r for r in st["rows"] if r["id"] == 22)
        check(j["ok"] and abs(r22["rad"] - 0.1) < 0.002, "goals in model radians (the Lehrer's puppet): left hip pitch 0.1 rad")
        cal = ws.op("calibration")
        check(cal["text"].startswith("motion_enabled = false\n") and cal["text"].count("[[joints]]") == 15, "the calibration file, as the replica's Studio writes it")
        text = cal["text"].replace("motion_enabled = false", "motion_enabled = true")
        check(ws.op("save_calibration", text=text)["ok"], "a calibration file accepted")
        check(ws.op("save_calibration", text=text.replace('name = "mouth"', 'name = "beak"'))["ok"] is False, "a file with a wrong joint refused")
        ws.op("torque", on=0)
        ws.op("goal", id=23, pos=2100)
        c = ws.op("calibrate", ids=[23, 24])
        check(c["ok"] and c["calibrated"] == [23, 24] and c["hold"] == [23, 24] and c["backup"], f"the zero calibration: 23 and 24 calibrated, held, backed up ({c})")
        st = ws.op("state")
        check(all(abs(r["pos"] - 2048) <= 2 for r in st["rows"] if r["id"] in (23, 24)), "after it both read 2048 where they stand")
        u = ws.op("undo")
        check(u["ok"] and u["undone"] == [23, 24], "undo writes the old offsets back")
        ws.op("telemetry", on=1)
        n, t0 = 0, time.time()
        while time.time() - t0 < 1.0:
            m = ws.frame()
            n += m.get("t") == "state"
        check(n >= 12, f"telemetry streams (state frames in one second: {n})")
        ws.op("telemetry", on=0)
        e = ws.op("estop")
        st = ws.op("state")
        check(e["ok"] and st["halted"] and all(r["torque"] == 0 for r in st["rows"]), "the emergency stop: every torque off, latched")
        check(ws.op("goal", id=22, pos=2000)["ok"] is False, "latched: no goal is taken")
        check(ws.op("torque", ids=[22], on=1)["on"] == [22], "holding by hand ends the latch (the Studio's rule)")
        tm = ws.op("timing", n=50)
        check(tm["ok"] and tm["fails"] == 0, "timing: 50 sync reads of 15 servos without a miss")
        # walking on Kern's network: only with a calibration that allows motion (the replica runtime's gates)
        ws.op("save_calibration", text=cal["text"])
        w = ws.op("walk", on=1)
        check(w["ok"] is False and "motion_enabled" in w["error"], "no walking before the calibration allows motion")
        allowed = cal["text"].replace("motion_enabled = false", "motion_enabled = true").replace("imu_mount_verified = false", "imu_mount_verified = true")
        check(ws.op("save_calibration", text=allowed)["ok"], "calibration with motion allowed")
        w = ws.op("walk", on=1, twist=[0, 0, 0])
        check(w["ok"] and w["walking"], f"the duck walks on velstand ({w})")
        time.sleep(2.0)
        st = ws.op("state")
        ticks = st.get("walk_ticks", 0)
        check(st["walking"] and 80 <= ticks <= 110, f"the control loop runs at 50 Hz (ticks in 2 s: {ticks})")
        check(all(r["torque"] == 1 for r in st["rows"]), "every servo armed while walking")
        stand = {22: -0.4579, 12: 0.4579, 24: 0.453, 14: -0.453}
        near = all(abs(next(r for r in st["rows"] if r["id"] == i)["rad"] - v) < 0.35 for i, v in stand.items())
        check(near, "standing on the network: hips and ankles near the trained default pose")
        check(ws.op("goal", id=22, pos=2000)["ok"] is False, "while walking nothing else drives the servos")
        w = ws.op("walk", on=0)
        check(w["ok"] and not w["walking"], "walking stops")
    finally:
        p.terminate()
        p.wait()
    print(f"{len(FAILS)} failures")
    return 1 if FAILS else 0


if __name__ == "__main__":
    sys.exit(main())
