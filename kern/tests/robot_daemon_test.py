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
    def __init__(self, port, tls=False):
        self.s = socket.create_connection(("127.0.0.1", port), timeout=10)
        if tls:
            import ssl
            ctx = ssl.create_default_context()
            ctx.check_hostname, ctx.verify_mode = False, ssl.CERT_NONE   # the duck's own certificate
            self.s = ctx.wrap_socket(self.s, server_hostname="localhost")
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
        head = bytes([0x81]) + (bytes([0x80 | n]) if n < 126 else bytes([0x80 | 126]) + struct.pack(">H", n) if n < 65536 else bytes([0x80 | 127]) + struct.pack(">Q", n))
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
    p = subprocess.Popen([exe, "--virtual", "--http", "0", "--https", "0", "--policies", os.path.join(KERN, "third_party", "microduck"), "--web", os.path.join(KERN, "web"), "--state", state],
                         stdout=subprocess.PIPE, text=True)
    try:
        line = p.stdout.readline()
        check("networks of the policy set" in line and int(line.split(": ")[1].split()[0]) >= 10, line.strip())
        line = p.stdout.readline()
        port = int(line.split("0.0.0.0:")[1].split("/")[0])
        tline = p.stdout.readline()
        tport = int(tline.split("0.0.0.0:")[1].split("/")[0]) if "https://" in tline else 0
        check(tport > 0, "the https port is open (" + tline.strip() + ")")
        if tport:
            # Kern Studio on https (kernengine.de) speaks to the duck over wss
            t = Ws(tport, tls=True)
            th = t.op("hello")
            check(th["ok"] and th["virtual"], "wss: hello over TLS")
            import ssl
            ctx = ssl.create_default_context()
            ctx.check_hostname, ctx.verify_mode = False, ssl.CERT_NONE
            ts = ctx.wrap_socket(socket.create_connection(("127.0.0.1", tport), timeout=5), server_hostname="localhost")
            ts.sendall(b"GET /robot/trust HTTP/1.1\r\nHost: x\r\n\r\n")
            body = b""
            while b"</script>" not in body:
                body += ts.recv(65536)
            check(b"200 OK" in body and b"kern-robot-trusted" in body, "the trust page over https")
            cert = ssl.get_server_certificate(("127.0.0.1", tport))
            check("BEGIN CERTIFICATE" in cert, "the duck made its own certificate")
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
        st = ws.op("state")
        check(st.get("driving") in ("walk", "stand"), f"Kern's controller drives ({st.get('driving')})")
        # the robot log for the digital twin
        ws.op("log", on=True)
        time.sleep(1.0)
        lg = ws.op("log", on=False, csv=True)
        rows = [l for l in lg["csv"].splitlines() if l and not l.startswith("#")]
        check(lg["ok"] and lg["ticks"] >= 40 and len(rows[-1].split(",")) == 75, f"the robot log: {lg['ticks']} ticks of 61 observations and 14 actions")
        # a move of the robot's own on the controller: sitting
        sk = ws.op("skill", name="sit")
        time.sleep(1.5)
        st = ws.op("state")
        check(sk["ok"] and st.get("driving") in ("sit", "rise"), f"sit: the controller sits it down ({st.get('driving')})")
        ws.op("skill", name="sit")
        # a Lehrer network sent to the duck, played as its move
        onnx = open(os.path.join(KERN, "third_party", "microduck", "ball_kick_left.onnx"), "rb").read()
        mo = ws.op("motion", name="wave", duration=1.0, onnx=base64.b64encode(onnx).decode())
        check(mo["ok"] and any(m["name"] == "wave" for m in mo["motions"]), "a network from the Lehrer is on the duck")
        time.sleep(1.2)   # (it rose again with the new motion)
        pl = ws.op("skill", name="wave")
        time.sleep(0.3)
        st = ws.op("state")
        check(pl["ok"] and st.get("driving", "").startswith("wave"), f"... and plays as its move ({st.get('driving')})")
        time.sleep(1.5)
        # the gamepad
        pd = ws.op("pad", x=0, y=1, buttons=0)
        check(pd["ok"], "the gamepad drives it")
        # a fall: the trunk tilted 80 degrees - the controller goes limp and the P drops
        ws.op("walk", on=1, twist=[0.1, 0, 0])
        time.sleep(0.6)
        for k in range(1, 9):   # tipping over forward, 10 degrees a tick or so, the gyro saying so
            ws.op("virtual_tilt", deg=10 * k, axis="pitch", gyro=4.0)
            time.sleep(0.03)
        ws.op("virtual_tilt", deg=80, axis="pitch", gyro=0.0)
        time.sleep(0.4)
        st = ws.op("state")
        check(st.get("driving") in ("limp_fall", "limp_pose", "held"), f"a fall: the controller answers it ({st.get('driving')})")
        ws.op("virtual_tilt", deg=0, axis="pitch")
        w = ws.op("walk", on=0)
        check(w["ok"] and not w["walking"], "walking stops")
        d = ws.op("dump", id=22)["raw"]
        check(d[50] == 5, f"the running P is the main program's again after a fall ({d[50]})")
        # the Studio's saved poses, the Lebendigkeit, directions, the register table
        sp = ws.op("save_pose", name="test pose")
        check(sp["ok"] and any(p["name"] == "test pose" for p in sp["poses"]), "a pose saved")
        check(ws.op("go_pose", file=sp["file"], seconds=0.2)["ok"], "... and gone to")
        time.sleep(0.8)
        check(ws.op("delete_pose", file=sp["file"])["ok"] and not ws.op("poses")["poses"], "... and deleted (into the bin)")
        ws.op("torque", on=1)
        il = ws.op("idle", on=True)
        time.sleep(2.0)
        st = ws.op("state")
        check(il["ok"] and st["idle"], "the Lebendigkeit moves the head")
        ws.op("idle", on=False)
        sd = ws.op("set_dir", id=23, dir=1)
        check(sd["ok"] and "id = 23\nzero_raw = 2048\ndirection = 1" in sd["text"], "a direction flipped in the calibration file")
        ws.op("set_dir", id=23, dir=-1)
        inf = ws.op("info")
        check(inf["ok"] and len(inf["registers"]) == 62 and "19" in inf["danger"], "the register table and its dangers")
        # the IMU mounting, recorded on the duck and solved as the Studio solves it
        ws.op("torque", on=0)
        for step, deg_, axis in (("still", 0, "pitch"), ("fwd", 15, "pitch"), ("back", -15, "pitch"), ("left", -15, "roll"), ("right", 15, "roll")):
            ws.op("virtual_tilt", deg=0, axis="pitch")
            ws.op("telemetry", on=1)
            ws.op("imu_record", step=step, on=True)
            time.sleep(0.6)
            ws.op("virtual_tilt", deg=deg_, axis=axis)
            time.sleep(1.4 if step != "still" else 1.2)
            ws.op("imu_record", step=step, on=False)
        ws.op("telemetry", on=0)
        sol = ws.op("imu_solve", mode="full")
        check(sol["ok"] and sol["quality"]["grade"] == "good", f"the IMU mounting solved: {sol.get('reason') or sol['quality']}")
        if sol["ok"]:
            ap = ws.op("imu_apply", mount=sol["mount"], verified=True)
            check(ap["ok"] and "imu_mount_verified = true" in ap["text"], "the mount written into the calibration file")
    finally:
        p.terminate()
        p.wait()
    print(f"{len(FAILS)} failures")
    return 1 if FAILS else 0


if __name__ == "__main__":
    sys.exit(main())
