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
import re
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import time

# The ducks of this test read no gamepad of the computer they run on (KERN_ROBOT_PAD, pad_on_the_board below): what a
# computer reports as a joystick would drive them.
os.environ["KERN_ROBOT_PAD"] = "none"

HERE = os.path.dirname(os.path.abspath(__file__))
KERN = os.path.dirname(HERE)
FAILS = []


def check(cond, what):
    print(("ok   " if cond else "FAIL ") + what)
    if not cond:
        FAILS.append(what)


def urllib_get(port, path):
    s = socket.create_connection(("127.0.0.1", port), timeout=10)
    s.sendall(f"GET {path} HTTP/1.1\r\nHost: x\r\n\r\n".encode())
    data = b""
    while b"\r\n\r\n" not in data or len(data.split(b"\r\n\r\n", 1)[1]) < int(data.split(b"Content-Length: ")[1].split(b"\r\n")[0]):
        chunk = s.recv(65536)
        if not chunk:
            break
        data += chunk
    s.close()
    return data.split(b"\r\n\r\n", 1)[1]


class Ws:
    def __init__(self, port, tls=False, host="127.0.0.1"):
        self.port = port
        self.s = socket.create_connection((host, port), timeout=10)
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
        self.buf, self.seq, self.logs, self.twins = b"", 0, [], []

    def send(self, obj):
        """One message, masked as a client must - a large one (a network) in pieces with a ping between them, as a browser sends it."""
        data = json.dumps(obj).encode()
        def frame(first, part):
            mask, n = os.urandom(4), len(part)
            head = bytes([first]) + (bytes([0x80 | n]) if n < 126 else bytes([0x80 | 126]) + struct.pack(">H", n) if n < 65536 else bytes([0x80 | 127]) + struct.pack(">Q", n))
            self.s.sendall(head + mask + bytes(b ^ mask[i % 4] for i, b in enumerate(part)))
        parts = [data[i:i + 131072] for i in range(0, len(data), 131072)]
        for k, part in enumerate(parts):
            frame((0x80 if k == len(parts) - 1 else 0) | (1 if k == 0 else 0), part)
            if k == 0 and len(parts) > 1:
                frame(0x89, b"still there?")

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
                        opcode, data, self.buf = self.buf[0] & 0x0F, self.buf[at:at + n], self.buf[at + n:]
                        if opcode == 10:   # (the answer to a ping)
                            continue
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
            if m.get("t") == "log":
                self.logs.append(m)   # (what the duck says on the way, for the checks that read it)
            if m.get("t") == "twin":
                self.twins.append(m)  # (the control ticks, as they happen: op "twin")
            if m.get("seq") == self.seq:
                return m



FAKES = {
    "nmcli": """#!/bin/sh
case "$*" in
  *"device wifi list"*) printf '*:Home\\\\:Net:80:WPA2\\n:Cafe:42:\\n' ;;
  *"-f DEVICE,TYPE,STATE,CONNECTION device"*) printf 'wlan0:wifi:connected:Home\\\\:Net\\nlo:loopback:unmanaged:\\n' ;;
  *"wifi connect"*) [ "$4" = "Home:Net" ] && echo "Device 'wlan0' successfully activated" && exit 0; echo "Error: secrets were required ($6)"; exit 4 ;;
  *"hotspot"*) echo "Hotspot 'Kern-Hotspot' is active"; exit 0 ;;
  *) exit 0 ;;
esac
""",
    "aplay": """#!/bin/sh
case "$*" in *-l*) echo "card 0: Speaker"; exit 0 ;; esac
cat > "$FAKE_OUT/played.wav"; exit 0
""",
    "arecord": """#!/bin/sh
case "$*" in *-l*) echo "card 1: Mic"; exit 0 ;; esac
python3 -c "import sys,math,struct; sys.stdout.buffer.write(b''.join(struct.pack('<h', int(3276*math.sin(i/5))) for i in range(16000)))"
""",
    "espeak-ng": """#!/bin/sh
printf 'RIFF\\x24\\x00\\x00\\x00WAVEfmt '; exit 0
""",
    "ffmpeg": """#!/bin/sh
printf '\\377\\330\\377\\340JFIFfake\\377\\331'; exit 0
""",
    "curl": """#!/bin/sh
for a in "$@"; do last="$a"; done
case "$last" in
  *build.json) echo '{"sha":"cafe123"}' ;;
  *chat/completions) cat > "$FAKE_OUT/request.json"; echo '{"choices":[{"message":{"content":"Quak! Ich laufe.","tool_calls":[{"id":"1","type":"function","function":{"name":"walk","arguments":"{\\\\"forward\\\\":0.1,\\\\"turn\\\\":0,\\\\"seconds\\\\":1}"}}]}}]}' ;;
  *) exit 7 ;;
esac
""",
    "systemd-run": "#!/bin/sh\nexit 0\n",
    "bluetoothctl": """#!/bin/sh
case "$*" in
  *devices*) echo "Device E4:17:D8:12:34:56 8BitDo Ultimate 2C"; echo "Device 11:22:33:44:55:66 Phone" ;;
  *pair*|*trust*|*connect*) echo "ok $*" ;;
esac
exit 0
""",
    "chown": "#!/bin/sh\nexit 0\n",
}


def fakes():
    d = tempfile.mkdtemp(prefix="robotd-fakes-")
    for name, text in FAKES.items():
        with open(os.path.join(d, name), "w") as f:
            f.write(text)
        os.chmod(os.path.join(d, name), 0o755)
    return d

# A tailscale that answers as the real one does where kern-duck asks it (kern/tools/kern-duck: access; the words of a
# refused serve stand in for Tailscale's own): logged in, the
# board's name in the tailnet, what it serves, and what it is told to serve. $FAKE_TS_SERVED: what "serve status" says.
FAKE_TAILSCALE = """#!/bin/sh
case "$*" in
  "status") echo "100.64.0.7  duck-test  linux  -"; exit 0 ;;
  "status --json") printf '{\n  "Version": "1.0",\n  "Self": {\n    "HostName": "duck-test",\n    "DNSName": "duck-test.tail0000.ts.net.",\n    "Online": true\n  },\n  "Peer": {\n    "k": {\n      "DNSName": "other.tail0000.ts.net."\n    }\n  }\n}\n'; exit 0 ;;
  "serve status") if [ -n "$FAKE_TS_SERVED" ]; then echo "$FAKE_TS_SERVED"; else echo "No serve config"; fi; exit 0 ;;
  serve*) if [ -n "$FAKE_TS_NO_HTTPS" ]; then echo "Serve is not enabled on your tailnet. To enable, visit: https://login.tailscale.com/f/serve"; sleep "$FAKE_TS_NO_HTTPS"; exit 1; fi
          echo "$*" >> "$FAKE_OUT/tailscale-serve"; exit 0 ;;
  *) echo "$*" >> "$FAKE_OUT/tailscale-other"; exit 0 ;;
esac
"""

def own_address():
    """An address of this computer that is not 127.x: a connection to it does not come "from the board itself"."""
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        s.connect(("192.0.2.1", 9))   # (nothing is sent: the route's own address)
        return s.getsockname()[0]
    except OSError:
        return ""
    finally:
        s.close()

def access(exe):
    """How the duck is reached (docs/roboter.md "Zugang"): kern-duck sets it up - the duck's key for its own network,
    Tailscale Serve for the tailnet's devices -, kern_robotd --where says the links, and the daemon lets a device of
    the network drive the duck only after it said the key."""
    tool = os.path.join(KERN, "tools", "kern-duck")
    work = tempfile.mkdtemp(prefix="robotd-access-")
    conf, out = os.path.join(work, "kern-robot.conf"), os.path.join(work, "out")
    os.mkdir(out)
    bins = os.path.join(work, "bin")
    os.mkdir(bins)
    with open(os.path.join(bins, "systemctl"), "w") as f:
        f.write("#!/bin/sh\nexit 3\n")   # (no service here: is-active says no)
    os.chmod(os.path.join(bins, "systemctl"), 0o755)
    env = dict(os.environ, KERN_ROBOT_CONF=conf, KERN_ROBOT_BIN=exe, KERN_ROBOT_STATE=os.path.join(work, "state"), FAKE_OUT=out, PATH=bins + ":/usr/bin:/bin")
    setting = lambda k: next((l.split("=", 1)[1] for l in open(conf).read().splitlines() if l.startswith(k + "=")), None)
    with open(conf, "w") as f:
        f.write("KERN_ROBOT_PORT=/dev/ttyUSB0\nKERN_ROBOT_HTTP=8080\nKERN_ROBOT_HTTPS=8443\n")
    # no Tailscale on the board: the duck is reached in its own network. No key is made behind its owner's back -
    # the first device sets it up and secures it (the panel's "Secure it"), an update from the panel locks nobody out.
    r = subprocess.run([tool, "access-set"], capture_output=True, text=True, env=env)
    import re
    check(r.returncode == 0 and setting("KERN_ROBOT_KEY") is None and setting("KERN_ROBOT_ADDRESS") == "" and
          (os.stat(conf).st_mode & 0o777) == 0o600 and setting("KERN_ROBOT_PORT") == "/dev/ttyUSB0",
          f"kern-duck access without Tailscale: in its network, no key made unasked, its settings for root only ({r.stderr.strip()[:80]})")
    r = subprocess.run([tool], capture_output=True, text=True, env=env)
    check(r.returncode == 0 and ".local:8080/\n" in r.stdout and "#key=" not in r.stdout and "anyone in it can drive the duck" in r.stdout and "Secure it in Kern Studio" in r.stdout,
          "kern-duck says of an open duck that it is open, and where to secure it")
    r = subprocess.run([tool, "key"], capture_output=True, text=True, env=env)
    key = setting("KERN_ROBOT_KEY") or ""
    check(r.returncode == 0 and re.fullmatch(r"[a-z2-7]{4}-[a-z2-7]{4}-[a-z2-7]{4}", key) and f"#key={key}" in r.stdout, "kern-duck key: the duck has a key, and the link carries it")
    # Tailscale on the board: served to the tailnet's devices under the board's name, the key stays the same
    with open(os.path.join(bins, "tailscale"), "w") as f:
        f.write(FAKE_TAILSCALE)
    os.chmod(os.path.join(bins, "tailscale"), 0o755)
    r = subprocess.run([tool, "access-set"], capture_output=True, text=True, env=env)
    served = open(os.path.join(out, "tailscale-serve")).read().strip() if os.path.exists(os.path.join(out, "tailscale-serve")) else ""
    check(r.returncode == 0 and setting("KERN_ROBOT_ADDRESS") == "duck-test.tail0000.ts.net" and served == "serve --bg --https=443 http://127.0.0.1:8080" and
          setting("KERN_ROBOT_KEY") == key, f"kern-duck access with Tailscale: Serve hands the tailnet on to the duck, under the board's name ({served!r}, {setting('KERN_ROBOT_ADDRESS')})")
    # ... again: served already, nothing is set up twice
    r = subprocess.run([tool, "access-set"], capture_output=True, text=True, env=dict(env, FAKE_TS_SERVED="https://duck-test.tail0000.ts.net (tailnet only)\n|-- / proxy http://127.0.0.1:8080"))
    check(r.returncode == 0 and setting("KERN_ROBOT_ADDRESS") == "duck-test.tail0000.ts.net" and open(os.path.join(out, "tailscale-serve")).read().count("serve") == 1,
          "... a second time it is served already: left as it is")
    # ... the board serves something else there: that is not taken away, the duck stays in its network
    r = subprocess.run([tool, "access-set"], capture_output=True, text=True, env=dict(env, FAKE_TS_SERVED="https://duck-test.tail0000.ts.net (tailnet only)\n|-- / proxy http://127.0.0.1:3000"))
    check(r.returncode == 0 and setting("KERN_ROBOT_ADDRESS") == "" and "left as it is" in r.stdout and open(os.path.join(out, "tailscale-serve")).read().count("serve") == 1,
          "... something else served under the board's name is left as it is, and said")
    # ... HTTPS certificates are off for the tailnet: Serve says so and would wait - the set-up goes on, and says what is missing
    t0 = time.time()
    r = subprocess.run([tool, "access-set"], capture_output=True, text=True, env=dict(env, FAKE_TS_NO_HTTPS="1"))
    check(r.returncode == 0 and setting("KERN_ROBOT_ADDRESS") == "" and "HTTPS certificates" in r.stdout and "login.tailscale.com" in r.stdout and time.time() - t0 < 20,
          f"... Serve refused (HTTPS off for the tailnet): said with what Tailscale said, the duck stays in its network ({r.stdout.strip().splitlines()[:1]})")
    # --lan leaves Tailscale out
    r = subprocess.run([tool, "access-set", "--lan"], capture_output=True, text=True, env=env)
    check(r.returncode == 0 and setting("KERN_ROBOT_ADDRESS") == "" and open(os.path.join(out, "tailscale-serve")).read().count("serve") == 1, "kern-duck access --lan leaves Tailscale out")
    subprocess.run([tool, "access-set"], capture_output=True, text=True, env=env)
    # where the duck is: the links, and that it does not run
    r = subprocess.run([tool], capture_output=True, text=True, env=env)
    check(r.returncode == 0 and "https://duck-test.tail0000.ts.net/" in r.stdout and f".local:8080/#key={key}" in r.stdout and "does NOT run" in r.stdout and
          "sudo systemctl start kern-robotd" in r.stdout, f"kern-duck says the links to open and that the duck does not run ({r.stdout.strip().splitlines()[:2]})")
    # a new key
    r = subprocess.run([tool, "key"], capture_output=True, text=True, env=env)
    check(r.returncode == 0 and setting("KERN_ROBOT_KEY") not in (None, "", key) and f"#key={setting('KERN_ROBOT_KEY')}" in r.stdout, "kern-duck key makes a new key and says the new link")
    key = setting("KERN_ROBOT_KEY")

    # The daemon with that key (the service gives it through its environment, not on the command line)
    state = os.path.join(work, "state")
    d = subprocess.Popen([exe, "--virtual", "--http", "0", "--https", "-1", "--web", os.path.join(KERN, "web"), "--policies", tempfile.mkdtemp(prefix="robotd-nonets-"), "--state", state],
                         stdout=subprocess.PIPE, text=True, env=dict(os.environ, KERN_ROBOT_KEY=key, KERN_ROBOT_ADDRESS="duck-test.tail0000.ts.net"))
    try:
        d.stdout.readline()
        port = int(d.stdout.readline().split("0.0.0.0:")[1].split("/")[0])
        r = subprocess.run([tool], capture_output=True, text=True, env=env)
        check(f"runs (pid {d.pid})" in r.stdout, "kern-duck says that the duck runs")
        # from the board itself (where Tailscale Serve hands the tailnet's devices on): no key
        board = Ws(port)
        h = board.op("hello")
        check(h["ok"] and h["access"] == {"key": key, "address": "duck-test.tail0000.ts.net", "through": "board"}, f"from the board itself the duck asks for no key ({h.get('access')})")
        import urllib.request
        here = json.loads(urllib.request.urlopen(f"http://127.0.0.1:{port}/robot/here", timeout=10).read())
        check(here["duck"] is True and here["virtual"] is True and here["key"] is False, f"the duck's page knows it is a duck's ({here})")
        # from the network: nothing without the key, everything with it
        mine = own_address()
        check(bool(mine) and not mine.startswith("127."), f"this computer has an address in a network to come from ({mine!r})")
        if mine and not mine.startswith("127."):
            far = Ws(port, host=mine)
            no = far.op("hello")
            check(no["ok"] is False and no.get("need_key") is True and "asks for its key" in no["error"] and no.get("address") == "duck-test.tail0000.ts.net" and set(no) <= {"seq", "ok", "need_key", "error", "address"}, f"from the network: hello without the key is refused ({no.get('error')})")
            st = far.op("state")
            tq = far.op("torque", on=True)
            check(st["ok"] is False and st.get("need_key") and tq["ok"] is False and tq.get("need_key"), "... and so is everything else: its state, its servos")
            far.op("telemetry", on=True)
            board.op("torque", on=True)   # (the duck says so in its log: to who may hear it)
            board.op("torque", on=False)
            time.sleep(0.6)
            far.seq += 1
            far.send({"seq": far.seq, "op": "hello"})
            came = []
            while True:
                m = far.frame()
                if m.get("seq") == far.seq:
                    break
                came.append(m.get("t"))
            check(not came and len(board.logs) > 0, f"... and nothing of the duck reaches it: no log line, no telemetry (came: {came}; the board heard {len(board.logs)} log lines)")
            wrong = far.op("hello", key="aaaa-bbbb-cccc")
            check(wrong["ok"] is False and "not this duck's key" in wrong["error"], "a wrong key is said to be wrong")
            yes = far.op("hello", key=key)
            check(yes["ok"] and yes["access"]["through"] == "key" and "rows" in far.op("state"), "with the key the duck is this device's")
            try:
                urllib.request.urlopen(f"http://{mine}:{port}/robot/camera.jpg", timeout=10)
                denied = False
            except urllib.error.HTTPError as e:
                denied = e.code == 403
            try:
                urllib.request.urlopen(f"http://{mine}:{port}/robot/camera.jpg?t=1&key={key}", timeout=10)
                through = True
            except urllib.error.HTTPError as e:
                through = e.code != 403   # (no camera on the virtual duck: 503 - but past the key)
            check(denied and through, "the camera's still asks for the key too")
            here = json.loads(urllib.request.urlopen(f"http://{mine}:{port}/robot/here", timeout=10).read())
            check(here["key"] is True, "the duck's page knows that this device needs the key")
    finally:
        d.terminate()
        d.wait()

    # Securing a duck from Kern Studio (the panel's "Secure it"): as installed it asks for no key - the first device
    # sets it up. One op and it makes its key, keeps it in its settings, and the device that asked has it.
    state2, conf2 = os.path.join(work, "state2"), os.path.join(work, "open.conf")
    start2 = [exe, "--virtual", "--http", "0", "--https", "-1", "--web", os.path.join(KERN, "web"), "--policies", tempfile.mkdtemp(prefix="robotd-nonets-"), "--state", state2]
    env2 = {k: v for k, v in os.environ.items() if k != "KERN_ROBOT_KEY"}
    env2["KERN_ROBOT_CONF"] = conf2
    with open(conf2, "w") as f:
        f.write("KERN_ROBOT_HTTP=8080\n")
    mine = own_address()
    d = subprocess.Popen(start2, stdout=subprocess.PIPE, text=True, env=env2)
    try:
        d.stdout.readline()
        port = int(d.stdout.readline().split("0.0.0.0:")[1].split("/")[0])
        first = Ws(port, host=mine or "127.0.0.1")
        h = first.op("hello")
        check(h["ok"] and h["access"]["key"] == "" and h["access"]["through"] == ("open" if mine else "board"), f"a duck as installed asks for no key ({h.get('access')})")
        s = first.op("secure", on=True)
        made = s.get("key", "")
        check(s["ok"] and re.fullmatch(r"[a-z2-7]{4}-[a-z2-7]{4}-[a-z2-7]{4}", made) and "rows" in first.op("state"), f"secure: the duck makes its key, and the device that asked goes on ({s})")
        check(open(conf2).read() == f"KERN_ROBOT_HTTP=8080\nKERN_ROBOT_KEY={made}\n" and (os.stat(conf2).st_mode & 0o777) == 0o600, "... and keeps it in its settings, for root only, the other settings as they were")
        check(first.op("secure", on=True).get("key") == made, "... secured again: the same key")
        if mine:
            other = Ws(port, host=mine)
            check(other.op("hello").get("need_key") is True and other.op("hello", key=made)["ok"], "another device of the network needs the key now, and has the duck with it")
            again = first.op("secure", on=True, renew=True)
            check(again["ok"] and again["key"] not in ("", made) and other.op("state").get("need_key") is True and "rows" in first.op("state"),
                  "a new key: who had the old one says the new one, the device that made it goes on")
            made = again["key"]
    finally:
        d.terminate()
        d.wait()
    # ... and it still asks after a restart (the key read from its settings, also without a service's environment)
    d = subprocess.Popen(start2, stdout=subprocess.PIPE, text=True, env=env2)
    try:
        d.stdout.readline()
        port = int(d.stdout.readline().split("0.0.0.0:")[1].split("/")[0])
        if mine:
            late = Ws(port, host=mine)
            check(late.op("hello").get("need_key") is True and late.op("hello", key=made)["ok"], "after a restart the duck still asks for its key")
            off = late.op("secure", on=False)
            check(off["ok"] and off["key"] == "" and Ws(port, host=mine).op("hello")["ok"] and f"KERN_ROBOT_KEY=\n" in open(conf2).read(), "secure off: the duck is open again")
    finally:
        d.terminate()
        d.wait()

# A board whose Tailscale is not logged in yet: "up" says the link to open and waits until its owner did
# ($FAKE_OUT/logged-in stands for that), as the real one does; then it is in the tailnet under its name.
FAKE_TAILSCALE_LOGIN = """#!/bin/sh
in_tailnet() { [ -f "$FAKE_OUT/logged-in" ]; }
case "$*" in
  "status") in_tailnet || { echo "Logged out."; exit 1; }; echo "100.64.0.7  duck-test  linux  -"; exit 0 ;;
  "up") printf '\\nTo authenticate, visit:\\n\\n\\thttps://login.tailscale.com/a/1a2b3c4d\\n\\n'
        n=0; while ! in_tailnet && [ $n -lt 300 ]; do sleep 0.1; n=$((n + 1)); done; in_tailnet || exit 1; echo "Success."; exit 0 ;;
  "status --json") printf '{\\n  "Self": {\\n    "DNSName": "duck-test.tail0000.ts.net."\\n  }\\n}\\n'; exit 0 ;;
  "serve status") echo "No serve config"; exit 0 ;;
  serve*) echo "$*" >> "$FAKE_OUT/tailscale-serve"; exit 0 ;;
esac
"""

def tailscale_from_the_panel(exe):
    """Tailscale set up from Kern Studio (docs/roboter.md "Zugang"): op "access" {tailscale} starts the set-up beside the
    daemon, hands Tailscale's login link to the panel, and the duck has its name in the tailnet when its owner logged
    the board in - no console."""
    work = tempfile.mkdtemp(prefix="robotd-tailscale-")
    out, bins, conf = os.path.join(work, "out"), os.path.join(work, "bin"), os.path.join(work, "kern-robot.conf")
    os.mkdir(out); os.mkdir(bins)
    with open(os.path.join(bins, "tailscale"), "w") as f:
        f.write(FAKE_TAILSCALE_LOGIN)
    os.chmod(os.path.join(bins, "tailscale"), 0o755)
    with open(conf, "w") as f:
        f.write("KERN_ROBOT_HTTP=8080\n")
    env = {k: v for k, v in os.environ.items() if not k.startswith("KERN_ROBOT_")}
    env.update(PATH=bins + ":" + env["PATH"], FAKE_OUT=out, KERN_ROBOT_CONF=conf, KERN_DUCK=os.path.join(KERN, "tools", "kern-duck"), KERN_ROBOT_PAD="none")
    d = subprocess.Popen([exe, "--virtual", "--http", "0", "--https", "-1", "--web", os.path.join(KERN, "web"), "--policies", tempfile.mkdtemp(prefix="robotd-nonets-"),
                          "--state", os.path.join(work, "state")], stdout=subprocess.PIPE, text=True, env=env)
    try:
        d.stdout.readline()
        port = int(d.stdout.readline().split("0.0.0.0:")[1].split("/")[0])
        ws = Ws(port)
        a = ws.op("access")
        check(a["ok"] and a["busy"] is False and a["address"] == "" and a["key"] is False, f"access: the duck says how it is reached - not through a tailnet yet ({a})")
        check(ws.op("access", tailscale=True)["ok"], "access with tailscale: the set-up starts")
        seen = {}
        for _ in range(100):
            seen = ws.op("access")
            if seen.get("login"):
                break
            time.sleep(0.1)
        check(seen.get("login") == "https://login.tailscale.com/a/1a2b3c4d" and seen["busy"] is True, f"Tailscale's login link reaches the panel while Tailscale waits ({seen.get('login')})")
        again = ws.op("access", tailscale=True)
        check(again["ok"] is False and "running already" in again["error"], "a second start while it runs is refused")
        open(os.path.join(out, "logged-in"), "w").close()   # (its owner opened the link and logged the board in)
        for _ in range(100):
            seen = ws.op("access")
            if seen.get("done"):
                break
            time.sleep(0.1)
        served = open(os.path.join(out, "tailscale-serve")).read().strip() if os.path.exists(os.path.join(out, "tailscale-serve")) else ""
        check(seen.get("done") is True and seen.get("failed") is False and seen["address"] == "duck-test.tail0000.ts.net" and seen["busy"] is False and
              served == "serve --bg --https=443 http://127.0.0.1:8080", f"logged in: Serve runs, the duck has its name in the tailnet ({seen.get('address')}, {served!r})")
        check(Ws(port).op("hello")["access"]["address"] == "duck-test.tail0000.ts.net" and "KERN_ROBOT_ADDRESS=duck-test.tail0000.ts.net" in open(conf).read(),
              "... the daemon gives the tailnet's link from now on, and it is in the duck's settings")
    finally:
        d.terminate()
        d.wait()
    # a board the set-up fails on (no Tailscale and no way to install it: the installer is not reachable): said, not hung
    os.remove(os.path.join(bins, "tailscale"))
    with open(os.path.join(bins, "curl"), "w") as f:
        f.write("#!/bin/sh\necho 'curl: (6) Could not resolve host: tailscale.com' >&2\nexit 6\n")
    os.chmod(os.path.join(bins, "curl"), 0o755)
    with open(conf, "w") as f:
        f.write("KERN_ROBOT_HTTP=8080\n")
    # (only this folder and the shell's own tools: no tailscale of the computer this runs on)
    d = subprocess.Popen([exe, "--virtual", "--http", "0", "--https", "-1", "--web", os.path.join(KERN, "web"), "--policies", tempfile.mkdtemp(prefix="robotd-nonets-"),
                          "--state", os.path.join(work, "state-b")], stdout=subprocess.PIPE, text=True, env=dict(env, PATH=bins + ":/usr/bin:/bin"))
    try:
        d.stdout.readline()
        port = int(d.stdout.readline().split("0.0.0.0:")[1].split("/")[0])
        ws = Ws(port)
        ws.op("access", tailscale=True)
        for _ in range(100):
            seen = ws.op("access")
            if seen.get("done"):
                break
            time.sleep(0.1)
        check(seen.get("done") is True and seen.get("failed") is True and seen["address"] == "" and "Could not resolve host" in seen["said"],
              f"a set-up that fails says so with what was said, and the panel can try again ({seen.get('said', '')[-60:]!r})")
    finally:
        d.terminate()
        d.wait()

def drives(exe):
    """--messfahrt on the virtual servo writes BAM's logs; --messfahrt-pruefen reads them and judges them
    (docs/roboter.md "Messfahrt"). The virtual servo stands at its goal - it is the wire's simulator, not
    the motor's model -, so its drives are not the model's: the judgement says so, with exit code 3."""
    logs = tempfile.mkdtemp(prefix="robotd-messfahrt-")
    r = subprocess.run([exe, "--messfahrt", "--virtual", "--id", "1", "--masse", "0.2", "--laenge", "0.1", "--logs", logs, "--trajektorie", "alle"],
                       capture_output=True, text=True, timeout=300)
    files = sorted(f for f in os.listdir(logs) if f.endswith(".json"))
    check(r.returncode == 0 and len(files) == 20, f"--messfahrt --virtual: 20 drives written ({len(files)}, exit {r.returncode})")
    check("virtual servo: the drives are not held against the servo's model" in r.stdout and "verdict:" not in r.stdout,
          "--messfahrt --virtual does not judge the wire's simulator")
    j = subprocess.run([exe, "--messfahrt-pruefen", logs], capture_output=True, text=True, timeout=300)
    rows = [l for l in j.stdout.splitlines() if ".json" in l]
    check(len(rows) == 20 and "drives against the servo model hd1910 (hd1910-m6)" in j.stdout and "offset " in j.stdout,
          "--messfahrt-pruefen reads the 20 logs and holds them against the HD-1910's model")
    check(j.returncode == 3 and "verdict: DIFFERS" in j.stdout, f"a servo that stands at its goal is not the model's (exit {j.returncode})")
    check("the fits Kern has of this servo" in j.stdout and "hd1910-b" in j.stdout and "nearest: " in j.stdout,
          "--messfahrt-pruefen holds the drives against every fit of the servo and names the nearest")
    b = subprocess.run([exe, "--messfahrt-pruefen", logs, "--profil", "hd1910-b"], capture_output=True, text=True, timeout=300)
    check(b.returncode in (0, 3) and "nearest: " in b.stdout, "--messfahrt-pruefen --profil hd1910-b judges against the second fit")
    e = subprocess.run([exe, "--messfahrt-pruefen", os.path.join(logs, "none")], capture_output=True, text=True, timeout=60)
    check(e.returncode == 1 and "no logs" in e.stderr, "--messfahrt-pruefen on a folder without logs says so")


def imu_board_places(exe):
    """The IMU board's place in the sync read (kern/robot ImuPlace): the daemon finds it on the bus when it starts. The
    FT6 board answers only as the first id, the replica's firmware not as the first; with either the daemon has its
    IMU, says where the board answers, and the controller takes the duck."""
    for kind, place in (("first", "first"), ("last", "last")):
        journal = os.path.join(tempfile.mkdtemp(prefix="robotd-journal-"), "stderr")
        d = subprocess.Popen([exe, "--virtual", "--http", "0", "--https", "-1", "--web", os.path.join(KERN, "web"), "--policies", tempfile.mkdtemp(prefix="robotd-nonets-"),
                              "--state", tempfile.mkdtemp(prefix="robotd-state-")], stdout=subprocess.PIPE, stderr=open(journal, "w"), text=True, env=dict(os.environ, KERN_VIRTUAL_IMU=kind))
        try:
            d.stdout.readline()
            port = int(d.stdout.readline().split("0.0.0.0:")[1].split("/")[0])
            found = next((l.strip() for l in open(journal) if "IMU board" in l), "")
            check(f"the IMU board answers {place} in the sync read (10 of 10 there, 0 of 10" in found, f"a board that answers only {place}: found there, and said ({found})")
            ws = Ws(port)
            if kind == "first":   # (the FT6 board, as its firmware's source has it: what the search shows on Chris's duck)
                board = next((f for f in ws.op("find").get("found", []) if f.get("id") == 200), {})
                check(board.get("kind") == "imu" and board.get("firmware") == "6.0" and board.get("model") == "0.242", f"the board that answers first is the FT6 one: firmware 6.0, model 0.242 ({board})")
            s = ws.op("state")
            check("imu" in s and len(s["rows"]) == 15 and all(r["at"] for r in s["rows"]) and abs(s["imu"]["gravity"][2] + 1) < 1e-3, f"... the state has the IMU and all 15 servos ({s.get('imu')})")
            check(allow_motion(ws) and ws.op("walk", on=1, twist=[0, 0, 0])["ok"], "... and the controller takes the duck")
            time.sleep(1.5)
            check(ws.op("state")["walking"], "... which stays on it")
            ws.op("walk", on=0)
        finally:
            d.kill()


def imu_data_is_checked(exe):
    """What the IMU board answers is checked before it is used (kern/robot ImuDecoder::decode_reply), with either kind
    of board - the FT6 one as its firmware's source has it ("first"), the replica's ("last"): a fault of the block - its
    status, no orientation, a sensor that stopped - is no IMU. The state says so with the reason, the controller does
    not take the duck, and one that has it lets go within a second. A page that asks often is no fault: the same
    sample at two reads a few milliseconds apart is still new."""
    for kind in ("first", "last"):
        d = subprocess.Popen([exe, "--virtual", "--http", "0", "--https", "-1", "--web", os.path.join(KERN, "web"), "--policies", tempfile.mkdtemp(prefix="robotd-nonets-"),
                              "--state", tempfile.mkdtemp(prefix="robotd-state-")], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True, env=dict(os.environ, KERN_VIRTUAL_IMU=kind))
        try:
            d.stdout.readline()
            ws = Ws(int(d.stdout.readline().split("0.0.0.0:")[1].split("/")[0]))
            check(allow_motion(ws) and "imu" in ws.op("state"), f"board {kind}: its data is good and shown")
            quick = [ws.op("state") for _ in range(20)]   # (as fast as the bus goes: closer than the board's samples come)
            check(all("imu" in q and "imu_refused" not in q for q in quick), f"board {kind}: asked 20 times in a row, its data is taken every time")
            stopped = "its sample is old" if kind == "first" else "the sensor has stopped"   # (the FT6 board says it itself, of the replica's the daemon's clock does)
            for fault, why in (({"status": 2}, "its sample is old"), ({"status": 4}, "status bit 2"), ({"zero": True}, "no orientation yet"), ({"stuck": True}, stopped)):
                ws.op("virtual_imu", **fault)
                if "stuck" in fault:   # (its last sample is still new - and 40 ms on, with no new one, it is not)
                    check("imu" in ws.op("state"), f"board {kind}: the sample the sensor left when it stopped is still taken")
                    ws.op("virtual_imu", ms=40)
                states = [ws.op("state") for _ in range(5)]
                s = states[-1]
                check("imu" not in s and why in s.get("imu_refused", ""), f"board {kind}, {fault}: the state shows no IMU data and says why ({s.get('imu_refused')})")
                no = ws.op("walk", on=1, twist=[0, 0, 0])
                check(not no["ok"] and "the IMU board" in no["error"] and why in no["error"] and not ws.op("state")["walking"], f"... the controller does not take the duck ({no.get('error')})")
                ws.op("virtual_imu", status=0, zero=False, stuck=False)
                ws.op("virtual_imu", ms=20)   # (a sensor that runs again has its next sample within 1/120 s)
                ws.op("state")   # (the replica's board hands out its old count once more before it goes on)
                check("imu" in ws.op("state") and "imu_refused" not in ws.op("state"), "... and healed, the data is shown again")
            # on its controller, then the sensor stops: released, with the reason
            check(ws.op("walk", on=1, twist=[0, 0, 0])["ok"], f"board {kind}: the controller takes the duck with good data")
            time.sleep(1.5)
            ws.op("virtual_imu", stuck=True)
            time.sleep(1.5)
            s = ws.op("state")
            check(not s["walking"] and "the IMU board's data stopped being usable" in s.get("walk_ended", "") and stopped in s.get("walk_ended", ""),
                  f"... a sensor that stops under the controller ends it within a second, and says why ({s.get('walk_ended')})")
        finally:
            d.kill()


def pad_on_the_board(exe):
    """The gamepad on the board (KERN_ROBOT_PAD): the device named is read as a joystick and its stick drives the duck;
    "none" reads none. Here the device is a pipe that speaks the joystick's events - one whose stick rests pushed
    forward, as something that is no pad may report itself: the duck on its controller is told to walk by it, and
    with "none" it stands."""
    work = tempfile.mkdtemp(prefix="robotd-pad-")
    pipe = os.path.join(work, "js")
    os.mkfifo(pipe)
    stick = os.open(pipe, os.O_RDWR | os.O_NONBLOCK)   # (kept open: the daemon reads what is written, and no end of file)
    forward = struct.pack("<IhBB", 0, -32767, 0x02 | 0x80, 1)   # js_event: time, value, type (axis, as the first report), number (axis 1: up is negative)

    def duck(pad, name):
        d = subprocess.Popen([exe, "--virtual", "--http", "0", "--https", "-1", "--web", os.path.join(KERN, "web"), "--policies", tempfile.mkdtemp(prefix="robotd-nonets-"),
                              "--state", os.path.join(work, name)], stdout=subprocess.PIPE, text=True, env=dict(os.environ, KERN_ROBOT_PAD=pad))
        d.stdout.readline()
        return d, Ws(int(d.stdout.readline().split("0.0.0.0:")[1].split("/")[0]))

    def told_to_walk(ws):
        check(allow_motion(ws), "the calibration allows motion")
        ws.op("walk", on=1, twist=[0, 0, 0])
        time.sleep(4.5)   # (the rise, and the two seconds after which the daemon looks for its pad)
        seen = [bool(ws.op("state").get("commanded")) for _ in range(5) if time.sleep(0.2) is None]
        pad = ws.op("pad_state")
        gamepad = next(c for c in ws.op("system")["checklist"] if c["key"] == "pad")["done"]
        ws.op("walk", on=0)
        return seen, pad, gamepad

    os.write(stick, forward)
    d, ws = duck(pipe, "state-read")
    try:
        seen, pad, gamepad = told_to_walk(ws)
        check(pad["connected"] and pad["axes"][1] == -1 and all(seen) and gamepad,
              f"the device named as the board's gamepad is read, and its stick drives the duck (told to walk {seen}, {pad}, the first start's gamepad {gamepad})")
    finally:
        d.kill()
    os.write(stick, forward)
    d, ws = duck("none", "state-none")
    try:
        seen, pad, gamepad = told_to_walk(ws)
        check(not pad["connected"] and not any(seen) and not gamepad, f"with none the duck reads no gamepad and stands (told to walk {seen}, {pad}, gamepad {gamepad})")
    finally:
        d.kill()
    os.close(stick)


def updates(exe):
    """The duck's software (docs/roboter.md "Updates"): the hello says the build that runs - the program's own, not the
    files' beside it -, an update starts only under a duck that is at rest, and while it is installed nothing starts.
    systemd and kernengine.de are stand-ins here: the update's unit runs as long as a file is there."""
    bin_dir, web = fakes(), tempfile.mkdtemp(prefix="robotd-web-")
    unit, asked = os.path.join(bin_dir, "unit-runs"), os.path.join(bin_dir, "asked")
    for name, text in {"systemctl": f'#!/bin/sh\n[ -f "{unit}" ]\n', "systemd-run": f'#!/bin/sh\necho "$*" >> "{asked}"\ntouch "{unit}"\n',
                       "journalctl": "#!/bin/sh\necho 'curl: (6) Could not resolve host'\n"}.items():
        with open(os.path.join(bin_dir, name), "w") as f:
            f.write(text)
        os.chmod(os.path.join(bin_dir, name), 0o755)
    os.makedirs(os.path.join(web, "editor"))
    with open(os.path.join(web, "editor", "build.json"), "w") as f:
        f.write('{"sha":"cafe123","version":12}')   # (the files are the new build's already, as while an update is under way)
    env = dict(os.environ, PATH=bin_dir + ":" + os.environ["PATH"], KERN_VIRTUAL_UPDATE="1", KERN_VIRTUAL_BUILD="beef456 11 2026-12-24")
    d = subprocess.Popen([exe, "--virtual", "--http", "0", "--https", "-1", "--web", web, "--policies", tempfile.mkdtemp(prefix="robotd-nonets-"),
                          "--state", tempfile.mkdtemp(prefix="robotd-state-")], stdout=subprocess.PIPE, text=True, env=env)
    try:
        d.stdout.readline()
        port = int(d.stdout.readline().split("0.0.0.0:")[1].split("/")[0])
        ws = Ws(port)
        hello = ws.op("hello")
        check(hello["build"] == {"sha": "beef456", "version": 11, "date": "2026-12-24"} and hello["can_update"] and not hello["updating"], f"the hello says the build that runs, not the files' ({hello['build']})")
        up = ws.op("update_check")
        check(up["installed"] == "beef456" and up["newer"], "... and so does the check for a newer one")
        check(allow_motion(ws) and ws.op("walk", on=1)["ok"], "(the duck on its controller)")
        no = ws.op("update_apply")
        check(not no["ok"] and "controller" in no["error"] and not os.path.exists(asked), "no update under a duck on its controller")
        ws.op("walk", on=0)
        check(ws.op("guide", do="start")["ok"] and not ws.op("update_apply")["ok"] and not os.path.exists(asked), "... nor under one that is being calibrated")
        ws.op("guide", do="stop")
        check(ws.op("update_apply")["ok"] and "install.sh" in open(asked).read(), "at rest: the installer runs as its own unit")
        check(ws.op("update_state")["running"] and ws.op("hello")["updating"], "it is under way, and says so")
        check(not ws.op("walk", on=1)["ok"] and not ws.op("guide", do="start")["ok"] and not ws.op("update_apply")["ok"], "meanwhile the duck does not start, nor calibrate, nor update once more")
        os.remove(unit)
        over = ws.op("update_state")
        check(not over["running"] and "resolve host" in over["said"], f"over, and still this daemon: its last words ({over.get('said')})")
        check(ws.op("walk", on=1)["ok"], "... and the duck may start again")
        check(not over["brought"], "... which no update brought")
        # the daemon an update brought: the installer still runs beside it for a moment - its end is no failure
        d.kill()
        d.wait()
        with open(unit, "w"):
            pass
        d = subprocess.Popen([exe, "--virtual", "--http", "0", "--https", "-1", "--web", web, "--policies", tempfile.mkdtemp(prefix="robotd-nonets-"),
                              "--state", tempfile.mkdtemp(prefix="robotd-state-")], stdout=subprocess.PIPE, text=True, env=env)
        d.stdout.readline()
        ws = Ws(int(d.stdout.readline().split("0.0.0.0:")[1].split("/")[0]))
        under = ws.op("update_state")
        os.remove(unit)
        over = ws.op("update_state")
        check(under["running"] and not over["running"] and over["brought"], f"a daemon that started under an update says that the update brought it ({over})")
    finally:
        d.kill()


def calibration_locked(exe):
    """A real duck whose zeros nobody has set does not get up, also when its file allows motion."""
    d = subprocess.Popen([exe, "--virtual", "--http", "0", "--https", "-1", "--web", os.path.join(KERN, "web"), "--policies", tempfile.mkdtemp(prefix="robotd-nonets-"),
                          "--state", tempfile.mkdtemp(prefix="robotd-state-")], stdout=subprocess.PIPE, text=True, env=dict(os.environ, KERN_VIRTUAL_LOCKED="1"))
    try:
        d.stdout.readline()
        ws = Ws(int(d.stdout.readline().split("0.0.0.0:")[1].split("/")[0]))
        check(allow_motion(ws), "(motion allowed in the file)")
        no = ws.op("walk", on=1)
        check(not no["ok"] and "not calibrated yet (15 of 15 joints)" in no["error"] and not ws.op("state")["walking"], f"a real duck without its zeros does not start ({no.get('error')})")
        text = ws.op("calibration")["text"]
        check(ws.op("save_calibration", text=text.replace("calibrated = false", "calibrated = true"))["ok"] and ws.op("walk", on=1)["ok"], "... with them it does")
    finally:
        d.kill()


def stiff_before_it_walks(exe):
    """Into the zero or the standing pose, slowly and stiff, without the controller (docs/roboter.md "Steif prüfen")."""
    d = subprocess.Popen([exe, "--virtual", "--http", "0", "--https", "-1", "--web", os.path.join(KERN, "web"), "--policies", tempfile.mkdtemp(prefix="robotd-nonets-"),
                          "--state", tempfile.mkdtemp(prefix="robotd-state-")], stdout=subprocess.PIPE, text=True, env=dict(os.environ, KERN_VIRTUAL_LOCKED="1", KERN_ROBOT_PAD="none"))
    try:
        d.stdout.readline()
        ws = Ws(int(d.stdout.readline().split("0.0.0.0:")[1].split("/")[0]))
        rad = lambda: {r["id"]: r["rad"] for r in ws.op("state")["rows"]}
        ws.op("virtual_hand", pos={"23": 2048 - 900, "13": 2048 + 600})
        no = ws.op("hold_pose", key="zero")
        check(not no["ok"] and "not calibrated yet" in no["error"] and not any(r.get("torque") for r in ws.op("state")["rows"]), f"not by zeros nobody has set: nothing takes hold ({no.get('error')})")
        text = ws.op("calibration")["text"]
        ws.op("save_calibration", text=text.replace("calibrated = false", "calibrated = true"))
        no = [ws.op("hold_pose", key=k) for k in ("zero", "stand")]
        check(all(not n["ok"] and "does not allow motion yet" in n["error"] for n in no), f"nor by a file that does not allow motion: the same condition as Start's ({no[0].get('error')})")
        check(allow_motion(ws) and ws.op("hold_pose", key="zero")["ok"], "calibrated and allowed, it goes into the zero pose")
        time.sleep(0.6)
        s = ws.op("state")
        fast = [(time.time(), rad()[23])]
        time.sleep(0.4)
        fast.append((time.time(), rad()[23]))
        pace = abs(fast[1][1] - fast[0][1]) * 57.2958 / (fast[1][0] - fast[0][0])
        check(s["held_pose"]["moving"] and not s["walking"] and all(r["torque"] for r in s["rows"]) and pace < 60, f"on its way: every joint stiff, slowly, no controller ({pace:.0f} deg/s)")
        time.sleep(3)
        s = ws.op("state")
        check(not s["held_pose"]["moving"] and s["held_pose"]["worst_deg"] < 0.5 and not s["walking"] and max(abs(v) for v in rad().values()) < 0.02, f"there: every joint at zero, held, not walking ({s['held_pose']})")
        ws.op("hold_pose", key="stand")
        time.sleep(0.5)
        check(ws.op("stop")["ok"] and "held_pose" not in ws.op("state") and all(r["torque"] for r in ws.op("state")["rows"]), "Stop on the way: it stays stiff where it is")
        at = rad()
        time.sleep(0.6)
        check(max(abs(a - b) for a, b in zip(at.values(), rad().values())) < 0.01, "... and goes no further")
        ws.op("hold_pose", key="stand")
        time.sleep(3)
        s = ws.op("state")
        check(s["held_pose"]["key"] == "stand" and s["held_pose"]["worst_deg"] < 0.5 and abs(rad()[22] + 0.4579) < 0.01 and abs(rad()[24] - 0.453) < 0.01, f"the standing pose, the same way ({s['held_pose']})")
        ws.op("estop")
        s = ws.op("state")
        check("held_pose" not in s and not any(r.get("torque") for r in s["rows"]), "Release all lets it go")
        check(allow_motion(ws) and ws.op("hold_pose", key="stand")["ok"], "stiff again")
        time.sleep(2.5)
        check(ws.op("walk", on=1, twist=[0, 0, 0])["ok"] and "held_pose" not in ws.op("state") and not ws.op("hold_pose", key="zero")["ok"], "Start takes it onto the controller from there; on it no stiff pose")
    finally:
        d.kill()


def lets_go_for_safety(exe):
    """The guard over every servo that holds (docs/roboter.md "Schutz"): a second of too little voltage, a servo that no
    longer answers, the guiding device gone - in the calibration, in a stiff pose, on the way, held by hand - and
    everything is released. A joint whose place cannot be read is not moved."""
    d = subprocess.Popen([exe, "--virtual", "--http", "0", "--https", "-1", "--web", os.path.join(KERN, "web"), "--policies", tempfile.mkdtemp(prefix="robotd-nonets-"),
                          "--state", tempfile.mkdtemp(prefix="robotd-state-")], stdout=subprocess.PIPE, text=True, env=dict(os.environ, KERN_ROBOT_PAD="none"))
    try:
        d.stdout.readline()
        port = int(d.stdout.readline().split("0.0.0.0:")[1].split("/")[0])
        ws = Ws(port)
        check(allow_motion(ws), "(motion allowed)")
        held = lambda s: [r["id"] for r in s["rows"] if r.get("torque")]

        def step(name, limit=8):
            t0 = time.time()
            while time.time() - t0 < limit and ws.op("guide")["guide"]["step"] != name:
                time.sleep(0.02)
            return ws.op("guide")["guide"]["step"] == name

        def calibrating():
            ws.op("guide", do="start", fast=1)
            return step("joint:20")

        ways = {
            "the calibration": calibrating,
            "a stiff pose": lambda: ws.op("hold_pose", key="zero")["ok"] and not time.sleep(3) and "held_pose" in ws.op("state"),
            "on the way into it": lambda: ws.op("virtual_hand", pos={"23": 900}) and ws.op("hold_pose", key="zero")["ok"],
            "held by hand": lambda: ws.op("torque", on=1)["ok"],
            "the idle play": lambda: ws.op("torque", on=1)["ok"] and ws.op("idle", on=1)["ok"],
        }
        for what, begin in ways.items():
            ws.op("torque", on=0)
            check(begin() and held(ws.op("state")), f"({what}: servos hold)")
            ws.op("virtual_volts", volts=5.9)
            time.sleep(0.5)
            ws.op("virtual_volts", volts=7.4)
            time.sleep(1.2)
            check(held(ws.op("state")), f"{what}: half a second under 6.0 V passes")
            ws.op("virtual_volts", volts=5.9)
            time.sleep(2.0)
            s = ws.op("state")
            check(not held(s) and s["halted"] and "fell to 5.9 V" in s["released_why"], f"{what}: a second under 6.0 V, and everything is released ({s.get('released_why')})")
            ws.op("virtual_volts", volts=7.4)
            ws.op("torque", on=0)
            check(begin(), f"({what}, once more)")
            ws.op("virtual_silent", ids=[24])
            time.sleep(2.0)
            s = ws.op("state")
            check(not held(s) and s["halted"] and s["released_why"].endswith("any more: 24"), f"{what}: a servo that no longer answers, and everything is released ({s.get('released_why')})")
            ws.op("virtual_silent", ids=[])
            time.sleep(0.6)
            check(not held(ws.op("state")), f"{what}: back on the wire it is told again to let go")
        check(ws.op("guide")["guide"]["phase"] == "failed", "the calibration it broke off says so")
        # a free joint of the calibration that goes silent - nothing holds it, the calibration needs it all the same
        check(calibrating(), "(the calibration, joint 20 free)")
        ws.op("virtual_silent", ids=[20])
        time.sleep(1.8)
        s = ws.op("state")
        check(s["guide"]["phase"] == "failed" and not held(s), f"also the joint that is free just then ({s['guide'].get('text')})")
        ws.op("virtual_silent", ids=[])
        # on and off are what the servo says, not what it was sent: the joint a person turns next has let go, one that should hold does
        check(calibrating(), "(the calibration, joint 20 free)")
        ws.op("guide", do="ok")
        check(step("held:20"), "(the first joint stiff)")
        ws.op("virtual_stuck", ids=[21])
        ws.op("guide", do="ok")
        s = ws.op("state")
        check(s["guide"]["phase"] == "failed" and s["guide"]["text"] == "servo 21 did not let go: start again" and held(s) == [21],
              f"a joint that does not let go is not given to anyone to turn: the calibration ends and says which ({s['guide'].get('text')}, still on: {held(s)})")
        ws.op("virtual_stuck", ids=[])
        time.sleep(0.6)
        check(not held(ws.op("state")), "... and it is told until it does")
        ws.op("virtual_stuck", ids=[13])
        ws.op("guide", do="start", fast=1)
        t0 = time.time()
        while time.time() - t0 < 8 and ws.op("guide")["guide"]["active"]:
            time.sleep(0.02)
        s = ws.op("state")
        check(s["guide"]["phase"] == "failed" and "servo 13 did not freeze" in s["guide"]["text"] and not held(s), f"a joint that does not get stiff in the hanging duck: everything released, and which ({s['guide'].get('text')})")
        no = ws.op("hold_pose", key="stand")
        check(not no["ok"] and no["error"].startswith("servo 13 does not take hold") and not held(ws.op("state")), f"nor into a stiff pose with a limp joint ({no.get('error')})")
        ws.op("virtual_stuck", ids=[])
        check(ws.op("torque", on=1)["ok"], "(held by hand)")
        ws.op("virtual_stuck", ids=[24])
        no = ws.op("torque", on=0)
        check(not no["ok"] and "servo 24 does not confirm that it let go" in no["error"] and held(ws.op("state")) == [24], f"switched off by hand: the one that did not is named ({no.get('error')})")
        ws.op("virtual_stuck", ids=[])
        ws.op("torque", on=0)
        # no move from a place that is not known
        ws.op("torque", on=1)
        before = ws.op("virtual_hand")["pos"]
        ws.op("virtual_silent", ids=[22])
        no = [ws.op("hold_pose", key="stand"), ws.op("official", key="stand", seconds=2), ws.op("official", key="stand", seconds=2, mode="stream"), ws.op("move", goals={"22": 1500, "23": 1500}, seconds=1)]
        time.sleep(0.4)
        after = ws.op("virtual_hand")["pos"]
        check(all(not n["ok"] and "servo" in n["error"] and "22" in n["error"] for n in no) and max(abs(before[k] - after[k]) for k in before) <= 1, f"a joint that cannot be read: nothing moves ({[n.get('error') for n in no]})")
        ws.op("virtual_silent", ids=[])
        time.sleep(1.5)
        # what the panel shows of a joint without a reading
        ws.op("torque", on=1), ws.op("hold_pose", key="zero")
        time.sleep(2.6)
        ws.op("virtual_silent", ids=[13])
        s = ws.op("state")
        check(s["held_pose"]["missing"] == [13], f"a joint without a reading is said to have none ({s['held_pose']})")
        ws.op("virtual_silent", ids=[])
        # a joint that is confirmed has to stand still, all along
        check(calibrating(), "(the calibration)")
        ws.op("guide", do="ok")
        check(step("held:20"), "(the first joint stiff)")
        ws.op("guide", do="stop")
        # the guiding device: gone, or silent with its connection still open; another page that looks on does not count
        other = Ws(port)
        check(calibrating(), "(the calibration, a second page looks on)")
        t0 = time.time()
        while time.time() - t0 < 24 and other.op("guide")["guide"]["active"]:
            time.sleep(0.5)
        took = time.time() - t0
        s = other.op("state")
        check(18 < took < 22 and not held(s) and s["guide"]["text"] == "the device that guides it is gone", f"the guiding device says nothing for 20 s: released, though another page is there (after {took:.0f} s)")
        check(ws.op("guide", do="start", fast=1)["ok"], "(once more)")
        step("joint:20")
        ws.s.close()
        time.sleep(3)
        back = Ws(port)
        check(back.op("take")["ok"] and back.op("guide")["guide"]["step"] == "joint:20", "back within that time - a page loaded anew - it goes on in its step")
        time.sleep(1)
        back.op("guide", do="stop")
    finally:
        d.kill()


def audited(exe):
    """What the audit of 26.12.2026 found (docs/roboter.md "Schutz"): the emergency stop reaches every servo, a calibration
    cut off comes back whole, the control loop waits for no program and makes up no ticks, only this duck's networks run."""
    bin_dir, state = fakes(), tempfile.mkdtemp(prefix="robotd-state-")
    with open(os.path.join(bin_dir, "curl"), "w") as f:
        f.write('#!/bin/sh\nsleep 3\necho \'{"sha":"cafe123","version":12}\'\n')
    os.chmod(os.path.join(bin_dir, "curl"), 0o755)
    cal_file, offsets = os.path.join(state, "cal.toml"), os.path.join(state, "self-calibration-offsets.json")
    env = dict(os.environ, KERN_ROBOT_PAD="none", PATH=bin_dir + ":" + os.environ["PATH"])

    def duck():
        d = subprocess.Popen([exe, "--virtual", "--http", "0", "--https", "-1", "--web", os.path.join(KERN, "web"), "--policies", tempfile.mkdtemp(prefix="robotd-nonets-"),
                              "--state", state, "--calibration", cal_file], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True, env=env)
        d.stdout.readline()
        return d, Ws(int(d.stdout.readline().split("0.0.0.0:")[1].split("/")[0]))

    d, ws = duck()
    try:
        check(allow_motion(ws) and os.path.exists(cal_file), "(a calibration that allows motion, in its file)")
        on = lambda: [i for i in (20, 21, 22, 23, 24, 30, 31, 32, 33, 34, 10, 11, 12, 13, 14) if ws.op("dump", id=i)["raw"][40]]
        # a search that missed a servo makes the daemon's list shorter - not the emergency stop's
        ws.op("virtual_silent", ids=[24])
        check(len(ws.op("scan")["found"]) == 14, "(a search that misses servo 24)")
        ws.op("virtual_silent", ids=[])
        ws.op("torque", on=1, ids=[20, 21, 22, 23, 24])
        check(24 in on(), "(24 holds, though it is not on the list)")
        check("open" not in ws.op("estop") and on() == [], "Release all reaches all 15 servos, whatever the last search found")
        ws.op("scan")
        # one that does not hear it is named, and told until it does
        ws.op("torque", on=1)
        ws.op("virtual_silent", ids=[13])
        e = ws.op("estop")
        check(e.get("open") == [13] and ws.op("state").get("release_open") == [13], f"who has not confirmed the release is named ({e.get('open')})")
        ws.op("virtual_silent", ids=[])
        time.sleep(0.6)
        check(on() == [] and "release_open" not in ws.op("state"), "... and told again until it has")
        # the control loop and a program that takes three seconds
        check(ws.op("walk", on=1, twist=[0, 0, 0])["ok"] and ws.op("state")["driving"] == "rise", "(the duck on its controller; upright it rises)")
        time.sleep(1.5)
        other = Ws(ws.port)
        t0, before = time.time(), ws.op("state")["walk_ticks"]
        other.send({"seq": 77, "op": "update_check"})
        time.sleep(2)
        asked = time.time()
        s = ws.op("state")
        quick, ticks = time.time() - asked, s["walk_ticks"] - before
        check(s["walking"] and quick < 0.2 and 85 <= ticks <= 115, f"while kernengine.de takes its time the controller keeps its pace and the duck answers ({ticks} ticks in {time.time() - t0:.1f} s, {quick * 1000:.0f} ms)")
        said = {}
        while said.get("seq") != 77:
            said = other.frame()
        check(said["ok"] and said["available"] == "cafe123" and time.time() - t0 >= 2.9, "... and the answer comes when it is there")
        # late ticks are not made up for
        before = ws.op("state")["walk_ticks"]
        t0 = time.time()
        ws.op("virtual_stall", ms=70, ticks=5)
        time.sleep(1)
        ticks = ws.op("state")["walk_ticks"] - before
        check(25 <= ticks <= 42, f"five ticks of 70 ms: the pace goes on after them, nothing is made up ({ticks} in {time.time() - t0:.1f} s)")
        time.sleep(1.2)
        ws.op("virtual_stall", ms=30, ticks=1000)
        time.sleep(5)
        s = ws.op("state")
        check(not s["walking"] and "ticks a second for three seconds" in s["walk_ended"] and not s["halted"], f"three seconds far under its pace: taken off its controller, it holds ({s['walk_ended']})")
        ws.op("walk", on=1, twist=[0, 0, 0])
        time.sleep(1.5)
        ws.op("virtual_stall", ms=600, ticks=1)
        time.sleep(1.2)
        s = ws.op("state")
        check(not s["walking"] and s["halted"] and "stood still for" in s["released_why"], f"a controller that stood still for half a second: released ({s.get('released_why')})")
        ws.op("virtual_stall", ms=0, ticks=0)
        # lying it is not pressed into its standing pose
        ws.op("torque", on=1)
        ws.op("virtual_hand", pos={"23": 2100})
        ws.op("virtual_tilt", axis="pitch", deg=88)
        lay = {r["id"]: r["rad"] for r in ws.op("state")["rows"]}
        check(ws.op("walk", on=1, twist=[0, 0, 0])["ok"], "(started while it lies on its front)")
        time.sleep(0.25)
        s = ws.op("state")
        off = max(abs(r["rad"] - lay[r["id"]]) for r in s["rows"])
        check(s["walking"] and s["driving"] == "lying" and off < 0.01, f"started lying nothing presses it into its standing pose ({s['driving']}, {off:.3f} rad)")
        time.sleep(0.8)
        check(ws.op("state")["driving"] in ("walk", "stand"), "... and its network has it from where it lies")
        ws.op("walk", on=0)
        ws.op("virtual_tilt", axis="pitch", deg=0)
        # a network for other servos: refused where it comes in, and nothing is switched on for one that lies there
        own = open(os.path.join(KERN, "policies", "velstand_hd1910.onnx"), "rb").read()
        no = ws.op("policy", file="velstand.onnx", onnx=base64.b64encode(own.replace(b"hd1910", b"hd1911")).decode())
        check(not no["ok"] and "this duck has HD-1910" in no["error"], f"a walking network for other servos is refused ({no.get('error')})")
        no = ws.op("policy", file="alpha_walking.onnx", onnx=base64.b64encode(own).decode())
        check(not no["ok"] and "trained for the task velstand" in no["error"], f"... and one of another task ({no.get('error')})")
        play = open(os.path.join(KERN, "policies", "play.onnx"), "rb").read()
        no = ws.op("policy", file="alpha_sitstand.onnx", onnx=base64.b64encode(play).decode())
        check(not no["ok"] and "23 numbers in and 9 out" in no["error"], f"... and one of another shape ({no.get('error')})")
        # the calibration and the servos' middles are one thing: cut off after the file was written, before it was closed
        text = ws.op("calibration")["text"]
    finally:
        d.kill()
        d.wait()
    new = text.replace("zero_raw = 2048", "zero_raw = 2000")
    with open(cal_file, "w") as f:
        f.write(new)
    with open(offsets, "w") as f:
        json.dump({"open": True, "virtual": True, "offsets": {"20": 9}, "moved": {"20": 5}, "calibration": text}, f)
    d, ws = duck()
    try:
        off = ws.op("dump", id=20)["raw"]
        check(open(cal_file).read() == text and ws.op("calibration")["text"] == text and off[31] | off[32] << 8 == 9 and not os.path.exists(offsets),
              "a calibration cut off by a power cut: its file and the servos' middles come back together")
    finally:
        d.kill()


def where_its_weight_sits(exe):
    """The scale under the front ends of its soles (docs/eigene-ente.md, step 6): taken only from a duck that stands stiff in
    its standing pose, less what it leans by its own IMU; another weight is another duck."""
    state = tempfile.mkdtemp(prefix="robotd-state-")
    d = subprocess.Popen([exe, "--virtual", "--http", "0", "--https", "-1", "--web", os.path.join(KERN, "web"), "--policies", tempfile.mkdtemp(prefix="robotd-nonets-"),
                          "--state", state], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True, env=dict(os.environ, KERN_ROBOT_PAD="none"))
    try:
        d.stdout.readline()
        ws = Ws(int(d.stdout.readline().split("0.0.0.0:")[1].split("/")[0]))
        row = lambda: [c for c in ws.op("system")["checklist"] if c["key"] == "weight"][0]
        no = ws.op("weight", toes_kg=0.3)
        check(not no["ok"] and "comes first" in no["error"], f"the whole weight first ({no.get('error')})")
        check(ws.op("weight", kg=0.782)["ok"] and not row()["done"], "(weighed: 782 g)")
        no = ws.op("weight", toes_kg=0.3)
        check(not no["ok"] and "press Hold the standing pose first" in no["error"], f"not from a duck that is not stiff ({no.get('error')})")
        check(allow_motion(ws) and ws.op("hold_pose", key="stand")["ok"], "(held in its standing pose)")
        end = time.time() + 15
        while ws.op("state").get("held_pose", {}).get("moving", True) and time.time() < end:
            time.sleep(0.2)
        time.sleep(0.5)
        for bad, why in ((0.9, "a part of the whole"), (0.7, "measure again"), ("0.3", "in kg")):
            no = ws.op("weight", toes_kg=bad)
            check(not no["ok"] and why in no["error"] and "toes_kg" not in ws.op("weight")["weight"], f"{bad!r} is refused ({no.get('error')})")
        w = ws.op("weight", toes_kg=0.2963)["weight"]
        check(abs(w["forward_mm"]) <= 0.1 and w["network_back_mm"] == -2 and w["network_forward_mm"] == 6 and row()["done"], f"level with 296 g on its toes its weight sits where the model has it ({w})")
        w = ws.op("weight", toes_kg=0.2239)["weight"]
        check(abs(w["forward_mm"] + 5) <= 0.1, f"with 224 g it sits 5 mm further back ({w['forward_mm']})")
        ws.op("virtual_tilt", axis="pitch", deg=1)
        time.sleep(0.5)
        w = ws.op("weight", toes_kg=0.2963)["weight"]
        check(abs(abs(w["forward_mm"]) - 2.4) <= 0.2, f"the same reading from a duck that leans by a degree is another balance, by 2.4 mm ({w['forward_mm']})")
        ws.op("virtual_tilt", axis="pitch", deg=9)
        time.sleep(0.5)
        no = ws.op("weight", toes_kg=0.2963)
        check(not no["ok"] and re.search(r"it leans [89] degrees", no["error"]), f"one that leans too far is not weighed ({no.get('error')})")
        w = ws.op("weight", kg=0.79)["weight"]
        check(w["kg"] == 0.79 and "toes_kg" not in w and not row()["done"], "another weight: where it sits is measured again")
    finally:
        d.kill()


def one_thing_moves_it(exe):
    """The second audit of 26.12.2026 (docs/roboter.md "Schutz"): one thing moves the duck at a time, it stands when nobody
    says any more that it should go, no update under a stiff duck, a servo's own fault counts, a duck that did not get up
    waits for a person, and the daemon's end lets go."""
    state = tempfile.mkdtemp(prefix="robotd-state-")
    env = dict(os.environ, KERN_ROBOT_PAD="none", KERN_VIRTUAL_UPDATE="1")
    d = subprocess.Popen([exe, "--virtual", "--http", "0", "--https", "-1", "--web", os.path.join(KERN, "web"), "--policies", tempfile.mkdtemp(prefix="robotd-nonets-"),
                          "--state", state], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True, env=env)
    try:
        d.stdout.readline()
        ws = Ws(int(d.stdout.readline().split("0.0.0.0:")[1].split("/")[0]))
        held = lambda: [i for i in (20, 21, 22, 23, 24, 30, 31, 32, 33, 34, 10, 11, 12, 13, 14) if ws.op("dump", id=i)["raw"][40]]
        done = lambda key: next(c["done"] for c in ws.op("system")["checklist"] if c["key"] == key)
        # a start is one step, everything checked before a servo has its torque - also after everything was released
        s = ws.op("state")
        check("does not allow motion yet" in s.get("start_open", ""), f"what is missing before a start, the daemon says ({s.get('start_open')})")
        ws.op("estop")
        check(not ws.op("walk", on=1, twist=[0, 0, 0])["ok"] and held() == [] and ws.op("state")["halted"], "a start that is refused switches no servo on, and the release stays")
        check(allow_motion(ws) and "start_open" not in ws.op("state"), "(motion allowed: nothing is missing)")
        # the idle play ends where the controller begins
        ws.op("unlatch")
        check(ws.op("idle", on=1)["ok"] and ws.op("state")["idle"], "(the head plays by itself)")
        ws.op("estop")
        ws.op("unlatch")
        ws.op("idle", on=1)
        check(ws.op("walk", on=1, twist=[0, 0, 0])["ok"], "(the duck is started out of it)")
        s = ws.op("state")
        check(s["walking"] and not s["idle"] and not ws.op("idle", on=1)["ok"], "on its controller nothing else moves its head")
        # driving is said again and again
        ws.op("walk", on=0)
        check(ws.op("pickup", pickup="off")["ok"] and ws.op("walk", on=1, twist=[0, 0, 0])["ok"], "(started again without the pause when lifted: this duck's body does not move)")
        time.sleep(1.3)
        w = ws.op("walk", on=1, twist=[0.2, 0, 0])
        check(w["twist_ms"] == 500 and ws.op("state")["commanded"], "a command to go counts for half a second")
        time.sleep(0.8)
        s = ws.op("state")
        check(s["walking"] and not s["commanded"], "said once and never again: the duck stands, on its controller")
        no = ws.op("autonomous", on=1)
        check(not no["ok"] and "distance sensor" in no["error"], f"it does not walk about by the distances of an empty simulated room ({no.get('error')})")
        # the checklist: standing and walking are proved
        check(not done("stood") and not done("walked"), "(neither stood nor walked yet)")
        time.sleep(3)
        check(done("stood") and not done("walked"), "three seconds on end under its network, upright: it stood")
        # (at 0.3 m/s, the pace it is trained at: the virtual duck's body never moves, and told 0.2 its walking network comes to
        # rest in some starts - measured 27.12.2026, the ten leg joints at 1 to 4 rad/s in 5 of 7, at 0.3 never under 35)
        for _ in range(3):
            goes_on(ws, [0.3, 0, 0], 2.4)
            time.sleep(2)
        check(not done("walked"), "three times two and a half seconds are not five on end")
        goes_on(ws, [0.3, 0, 0], 7)
        check(done("walked"), "five seconds on end, legs stepping: it walked")
        # no update under a stiff duck
        ws.op("walk", on=0)
        no = ws.op("update_apply")
        check(not no["ok"] and "press Release all" in no["error"] and len(held()) == 15, f"a stiff duck is not updated ({no.get('error')})")
        # a servo's own fault
        ws.op("virtual_fault", id=12, bits=1)
        time.sleep(1.6)
        check(len(held()) == 15, "a servo's voltage bit alone releases nothing: the battery is measured")
        # one joint presses against something (too much current, which the servo says after two seconds on end): it alone gives way
        ws.op("hold_pose", key="zero")
        time.sleep(3)
        where = ws.op("virtual_hand")["pos"]
        for bits in (8, 32):
            ws.op("virtual_fault", id=11, bits=bits)
            time.sleep(1.8)
            s = ws.op("state")
            row = [r for r in s["rows"] if r["id"] == 11][0]
            check(len(held()) == 15 and not s.get("released_why") and not s.get("halted") and s.get("held_pose", {}).get("key") == "zero" and not row["status"] and abs(row["goal"] - row["pos"]) <= 1,
                  f"a joint that presses against something gives way, the other 14 hold and the pose stays (status {row['status']}, goal {row['goal']} at {row['pos']})")
        check(max(abs(ws.op("virtual_hand")["pos"][k] - where[k]) for k in where) <= 1, "... and nothing moves by it")
        ws.op("virtual_fault", id=12, bits=32, stays=1)
        time.sleep(0.5)
        check(len(held()) == 15, "an overload of half a second releases nothing")
        time.sleep(4)
        s = ws.op("state")
        check(held() == [] and "a servo reports a fault: 12 (overloaded)" in s.get("released_why", ""), f"one that lasts: everything released ({s.get('released_why')})")
        no = ws.op("walk", on=1, twist=[0, 0, 0])
        check(not no["ok"] and "servo 12 reports a fault: overloaded" in no["error"] and held() == [], f"... and no start with it ({no.get('error')})")
        ws.op("virtual_fault", id=12, bits=0)
        for bits, why in ((4, "12 (too hot)"), (2, "the bus stopped answering")):
            check(ws.op("walk", on=1, twist=[0, 0, 0])["ok"], "(started)")
            time.sleep(1.3)
            ws.op("virtual_fault", id=12, bits=bits)
            time.sleep(1.4)
            s = ws.op("state")
            check(not s["walking"] and held() == [] and why in s.get("released_why", ""), f"on its controller a fault ({why}) releases it too ({s.get('released_why')})")
            ws.op("virtual_fault", id=12, bits=0)
        # it does not get up: it waits for a person, not for the hand that sets it upright
        check(ws.op("walk", on=1, twist=[0, 0, 0])["ok"], "(started)")
        time.sleep(1.3)
        ws.op("log", clear=True)
        ws.op("log", on=True)
        ws.op("twin", on=True)
        ws.twins.clear()
        for k in range(1, 9):   # (it tips over, the gyro saying so, and stays on its front)
            ws.op("virtual_tilt", axis="pitch", deg=11 * k, gyro=4.0)
            time.sleep(0.03)
        ws.op("virtual_tilt", axis="pitch", deg=88, gyro=0.0)
        time.sleep(1.2)
        ws.op("log", on=False)
        ws.op("twin", on=False)
        limp = [m for m in ws.twins if m["driving"].startswith("limp")]
        ran = [m for m in ws.twins if "act" in m]
        logged = ws.op("log")["ticks"]
        check(limp and all("act" not in m and "obs" not in m and len(m["target"]) == 14 for m in limp) and abs(logged - len(ran)) <= 5,
              f"limp and posed no network ran: the goals are told, no action that was not one ({len(limp)} ticks; {logged} logged, {len(ran)} with a network)")
        end = time.time() + 40
        while ws.op("state")["walking"] and time.time() < end:
            time.sleep(0.3)
        s = ws.op("state")
        check(not s["walking"] and "it did not get up" in s["walk_ended"] and len(held()) == 15, f"its attempts to get up used up: off its controller, stiff ({s.get('walk_ended')})")
        ws.op("virtual_tilt", axis="pitch", deg=0)
        time.sleep(2)
        check(not ws.op("state")["walking"], "... and set upright it does not start by itself")
        # guided, only the guide switches servos
        ws.op("estop")
        check(ws.op("guide", do="start")["ok"], "(the calibration runs)")
        no = ws.op("torque", on=1)
        check(not no["ok"] and "being calibrated" in no["error"] and not ws.op("torque", on=0, ids=[20])["ok"], f"meanwhile no other hand switches a servo ({no.get('error')})")
        ws.op("estop")
        time.sleep(0.3)
        check(not ws.op("state")["guide"].get("active"), "... but Release all does, and ends it")
        # the daemon's end
        ws.op("torque", on=1)
        check(len(held()) == 15, "(it holds)")
        d.terminate()
        out, _ = d.communicate(timeout=10)
        check(d.returncode == 0 and "all 15 servos released" in out, f"the daemon's end lets the duck go ({d.returncode}, {out[-80:]!r})")
    finally:
        d.kill()


def middles_back(exe):
    """A calibration that broke off while it wrote gives the servos their old middles back; while one has not taken
    it, nothing moves by the calibration file - it was written for the old ones."""
    state = tempfile.mkdtemp(prefix="robotd-state-")
    kept = os.path.join(state, "self-calibration-offsets.json")
    d = subprocess.Popen([exe, "--virtual", "--http", "0", "--https", "-1", "--web", os.path.join(KERN, "web"), "--policies", tempfile.mkdtemp(prefix="robotd-nonets-"),
                          "--state", state], stdout=subprocess.PIPE, text=True)
    try:
        d.stdout.readline()
        ws = Ws(int(d.stdout.readline().split("0.0.0.0:")[1].split("/")[0]))
        check(allow_motion(ws), "(motion allowed)")
        with open(kept, "w") as f:
            json.dump({"open": True, "virtual": True, "offsets": {"20": 0, "99": 0}, "moved": {}}, f)   # (no servo 99 answers)
        no = ws.op("walk", on=1)
        check(not no["ok"] and "middle back" in no["error"] and os.path.exists(kept), f"a servo without its old middle: the duck does not start ({no.get('error')})")
        with open(kept, "w") as f:
            json.dump({"open": True, "virtual": True, "offsets": {"20": 0}, "moved": {}}, f)
        check(ws.op("walk", on=1)["ok"] and not os.path.exists(kept), "... it is tried again with the next start, and with every middle back the duck starts")
        ws.op("walk", on=0)
        with open(kept, "w") as f:
            json.dump({"open": False, "virtual": True, "offsets": {"20": 7}, "moved": {}}, f)
        check(ws.op("walk", on=1)["ok"] and os.path.exists(kept), "a calibration that was written keeps the middles before it for the way back, and they stay out")
    finally:
        d.kill()


def one_driver(exe):
    """One device has the duck's controls (docs/roboter.md "Ein Gerät steuert"): the connection that first asks for
    something that moves or changes the duck. Another one reads and may stop, nothing else, until it takes over - and
    then what the first commanded has ended: the duck stands. A device that is gone lets go the same way."""
    d = subprocess.Popen([exe, "--virtual", "--http", "0", "--https", "-1", "--web", os.path.join(KERN, "web"), "--policies", tempfile.mkdtemp(prefix="robotd-nonets-"),
                          "--state", tempfile.mkdtemp(prefix="robotd-state-")], stdout=subprocess.PIPE, text=True)
    try:
        d.stdout.readline()
        port = int(d.stdout.readline().split("0.0.0.0:")[1].split("/")[0])
        a, b = Ws(port), Ws(port)
        me, other = a.op("hello"), b.op("hello")
        check(me["you"] > 0 and other["you"] > 0 and me["you"] != other["you"] and other["driver"] == 0, f"two devices are two, and nobody has the controls yet ({me['you']}, {other['you']}, {other['driver']})")
        check(a.op("pickup", pickup="off")["ok"] and allow_motion(a) and b.op("state")["driver"] == me["you"], "the first that changes something has the controls")
        check(goes_on(a, [0.1, 0, 0], 1.5), "... and drives")
        no = b.op("walk", on=1, twist=[0, 0, 0])
        check(not no["ok"] and no.get("controls") == "other" and not b.op("gait", gait="alpha")["ok"] and not b.op("save_calibration", text="x")["ok"],
              f"another device is refused what moves or changes the duck ({no.get('error')})")
        check(b.op("system")["ok"] and b.op("calibration")["ok"] and b.op("poses")["ok"] and b.op("ssh_keys")["ok"], "... and reads all it likes")
        a.op("walk", on=1, twist=[0.1, 0, 0])
        s = b.op("state")
        check(s["walking"] and s["commanded"] and s["driver"] == me["you"], f"the duck goes on as its driver told it ({s.get('driving')}, commanded {s.get('commanded')})")
        took = b.op("take")
        s = b.op("state")
        check(took["ok"] and took["driver"] == other["you"] and s["driver"] == other["you"] and s["walking"] and not s["commanded"],
              f"taking over: the controls change hands and the duck stands, still on its controller (walking {s.get('walking')}, commanded {s.get('commanded')})")
        check(not a.op("walk", on=1, twist=[0.1, 0, 0])["ok"] and not b.op("state")["commanded"], "the one before is refused from then on")
        check(a.op("walk", on=0)["ok"] and not b.op("state")["walking"], "... but may stop the duck")
        check(a.op("estop")["ok"] and a.op("torque", on=0)["ok"], "... and let everything go")
        check(b.op("unlatch")["ok"] and b.op("torque", on=1)["ok"] and goes_on(b, [0.1, 0, 0], 1.5), "the new driver drives")
        check(a.op("state")["commanded"], "... the duck walks for it")
        b.s.close()
        time.sleep(0.5)
        s = a.op("state")
        check(s["driver"] == 0 and s["walking"] and not s["commanded"], f"the driver's device gone: the controls are free and the duck stands (driver {s['driver']}, commanded {s.get('commanded')})")
        check(a.op("walk", on=1, twist=[0, 0, 0])["ok"] and a.op("state")["driver"] == me["you"], "... and whoever drives next has them")
        a.op("walk", on=0)
        # the calibration: only the driver takes its steps; it goes on when the controls change hands, and anyone reads and stops it
        b = Ws(port)
        check(not b.op("guide", do="start")["ok"] and not b.op("guide", do="undo")["ok"], "another device does not start the calibration")
        check(a.op("guide", do="start")["ok"] and b.op("guide")["guide"]["phase"] == "lift" and not b.op("guide", do="ok")["ok"], "... the driver does, and the other one reads how far it is")
        check(b.op("take")["ok"] and b.op("guide")["guide"]["phase"] == "lift", "taking over does not break it off")
        check(a.op("guide", do="stop")["ok"] and b.op("guide")["guide"]["phase"] == "failed", "... and the one without the controls may stop it")
        b.s.close()
    finally:
        d.kill()


def goes_on(ws, twist, seconds):
    """Drives as a page does: said again five times a second (the duck stands half a second after the last word)."""
    end, ok = time.time() + seconds, True
    while time.time() < end:
        ok = ws.op("walk", on=1, twist=twist)["ok"] and ok
        time.sleep(0.2)
    return ok


def allow_motion(ws):
    """A calibration file that allows motion (the replica runtime's gates), written to the duck."""
    text = ws.op("calibration")["text"]
    return ws.op("save_calibration", text=text.replace("motion_enabled = false", "motion_enabled = true").replace("imu_mount_verified = false", "imu_mount_verified = true"))["ok"]


def walks_as_trained(ws, where, origin):
    """The duck nobody chose a gait for (game::kBuiltDuck, the simulated one's too): the alpha gait drives it - without
    a command alpha_stand has it, under one the walking network Kern's Lehrer trained for its HD-1910 servos -
    and the log says so, with where the network is from, and warns of no network for other servos."""
    ws.logs.clear()
    w = ws.op("walk", on=1, twist=[0, 0, 0])
    check(w["ok"] and w["walking"], f"{where}: the duck walks without a gait chosen ({w})")
    time.sleep(1.3)   # (the first second it rises into the home pose)
    standing = ws.op("state").get("driving")
    ws.op("walk", on=1, twist=[0.1, 0, 0])
    time.sleep(0.3)
    walking = ws.op("state").get("driving")
    ws.op("walk", on=1, twist=[0, 0, 0])
    check(standing == "stand" and walking == "walk", f"{where}: the alpha gait drives - alpha_stand without a command, alpha_walking under one ({standing}, {walking})")
    said = [m["text"] for m in ws.logs if m.get("cat") == "policy"]
    check(any(t.startswith(f"alpha_walking.onnx ({origin}") and "trained by Kern for this duck's HD-1910 servos" in t and "it runs as trained" in t for t in said),
          f"{where}: the log names the walking network, where it is from, and that it was trained for this duck ({said})")
    check(not any("this duck has HD-1910" in t for t in said) and not any(m.get("level") == "warn" for m in ws.logs if m.get("cat") == "policy"),
          f"{where}: no warning of a network for other servos ({said})")
    check(any(t.startswith("alpha_stand.onnx (") and "gets the duck up after a fall" in t for t in said), f"{where}: the log names the network that stands and gets up ({said})")


def walks_on_velstand(ws, where, origin):
    """The other gait, chosen (docs/walker.md "velstand für die HD-1910"): the velstand gait drives the duck, on the
    one network Kern's Lehrer trained for its HD-1910 servos - it walks and stands as one network - and the log says so,
    with where the network is from, that the pause when lifted is on, and warns of no network for other servos."""
    ws.logs.clear()
    w = ws.op("walk", on=1, twist=[0, 0, 0])
    check(w["ok"] and w["walking"], f"{where}: the duck walks without a gait chosen ({w})")
    time.sleep(1.3)   # (the first second it rises into the home pose)
    standing = ws.op("state").get("driving")
    ws.op("walk", on=1, twist=[0.1, 0, 0])
    time.sleep(0.3)
    walking = ws.op("state").get("driving")
    ws.op("walk", on=1, twist=[0, 0, 0])
    check(standing in ("walk", "held") and walking in ("walk", "held"), f"{where}: velstand drives, standing and walking ({standing}, {walking})")
    said = [m["text"] for m in ws.logs if m.get("cat") == "policy"]
    check(any(t.startswith(f"velstand.onnx ({origin}") and "trained by Kern for this duck's HD-1910 servos" in t and "it runs as trained" in t for t in said),
          f"{where}: the log names the network, where it is from, and that it was trained for this duck ({said})")
    check(not any("this duck has HD-1910" in t for t in said) and not any(m.get("level") == "warn" for m in ws.logs if m.get("cat") == "policy"),
          f"{where}: no warning of a network for other servos ({said})")
    check(any("the pause when lifted: on - measured with velstand.onnx" in t for t in said), f"{where}: the pause when lifted is on, and why ({said})")


def keys_stay_their_users(exe):
    """The board user's SSH keys, written by the daemon as root (as the service runs): after a key is added and after
    one is removed the file is that user's, for it alone. (Removing left a new file of root's, mode 600: the user could
    not read its own keys and ssh refused every one of them - also the ones that stayed.) Needs root: run with sudo."""
    import pwd
    import stat
    home = tempfile.mkdtemp(prefix="robotd-keys-")
    os.chmod(home, 0o755)
    d = subprocess.Popen([exe, "--virtual", "--http", "0", "--https", "-1", "--web", os.path.join(KERN, "web"), "--policies", tempfile.mkdtemp(prefix="robotd-nonets-"),
                          "--state", tempfile.mkdtemp(prefix="robotd-state-"), "--ssh-user", "nobody", "--ssh-home", home], stdout=subprocess.PIPE, text=True)
    try:
        d.stdout.readline()
        ws = Ws(int(d.stdout.readline().split("0.0.0.0:")[1].split("/")[0]))
        file = os.path.join(home, ".ssh", "authorized_keys")
        theirs = lambda: (pwd.getpwuid(os.stat(file).st_uid).pw_name, stat.S_IMODE(os.stat(file).st_mode), stat.S_IMODE(os.stat(os.path.dirname(file)).st_mode))
        def key(name):
            part = lambda b: struct.pack(">I", len(b)) + b
            return "ssh-ed25519 " + base64.b64encode(part(b"ssh-ed25519") + part(os.urandom(32))).decode() + " " + name
        first, second = ws.op("ssh_add", key=key("one")), ws.op("ssh_add", key=key("two"))
        check(first["ok"] and second["ok"] and theirs() == ("nobody", 0o600, 0o700), f"keys added by the daemon as root are their user's, for it alone ({theirs()})")
        gone = ws.op("ssh_remove", fingerprint=second["keys"][-1]["fingerprint"])
        check(gone["ok"] and len(gone["keys"]) == 1 and theirs() == ("nobody", 0o600, 0o700), f"... and after one is removed the file is still that user's ({theirs()})")
    finally:
        d.kill()


def calibration_files(exe):
    """The duck's calibration file is read as the TOML it is, in whichever form a runtime wrote it; and a file that is
    there and cannot be read is said to be that - with why -, moves nothing by factory values and is not written over.
    (A duck calibrated under the FT6 runtime has its joints on one line of inline tables: read line by line that file
    had "0 joints", the daemon took the factory calibration and answered Walk with "does not allow motion".)
    On a serial port (a pseudo-terminal, no servo behind it): there the daemon writes the file."""
    work = tempfile.mkdtemp(prefix="robotd-cal-")
    path = os.path.join(work, "hd1910-calibration.toml")
    names = ["left_hip_yaw", "left_hip_roll", "left_hip_pitch", "left_knee", "left_ankle", "neck_pitch", "head_pitch", "head_yaw", "head_roll", "mouth",
             "right_hip_yaw", "right_hip_roll", "right_hip_pitch", "right_knee", "right_ankle"]
    ids = [20, 21, 22, 23, 24, 30, 31, 32, 33, 34, 10, 11, 12, 13, 14]
    zeros = [1900 + 7 * i for i in range(15)]
    top = lambda q, allowed=True: (f'{q}motion_enabled{q} = {"true" if allowed else "false"}\n{q}imu_mount_verified{q} = true\n{q}imu_mount_quat{q} = [0.5, 0.5, 0.5, 0.5]\n'
                                   f'{q}current_ma_per_count{q} = 0.0\n{q}units_verified{q} = false\n')
    blocks = lambda count=15, allowed=True: top("", allowed) + "".join(
        f'\n[[joints]]\nname = "{names[i]}"\nid = {ids[i]}\nzero_raw = {zeros[i]}\ndirection = {1 if i % 2 else -1}\ncalibrated = true\n' for i in range(count))
    inline = top('"') + '"joints" = [' + ", ".join(
        f'{{ "name" = "{names[i]}", "id" = {ids[i]}, "zero_raw" = {zeros[i]}, "direction" = {1 if i % 2 else -1}, "calibrated" = true }}' for i in range(15)) + "]\n"

    def duck(text):
        with open(path, "w") as f:
            f.write(text)
        master, slave = os.openpty()
        d = subprocess.Popen([exe, "--port", os.ttyname(slave), "--http", "0", "--https", "-1", "--web", os.path.join(KERN, "web"), "--policies", tempfile.mkdtemp(prefix="robotd-nonets-"),
                              "--state", tempfile.mkdtemp(prefix="robotd-state-"), "--calibration", path], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True,
                             env=dict(os.environ, KERN_ROBOT_PAD="none"))
        d.stdout.readline()
        return d, Ws(int(d.stdout.readline().split("0.0.0.0:")[1].split("/")[0])), (master, slave)

    def done(d, fds):
        d.terminate()
        d.wait()
        for fd in fds:
            os.close(fd)

    on_disk = lambda: open(path).read()
    # the FT6 runtime's form: the calibration it is, and written again in Kern's form with every zero kept
    d, ws, fds = duck(inline)
    try:
        h = ws.op("hello")
        check(h["calibration"] == path and "calibration_unread" not in h and h["motion_enabled"] and h["imu_mount_verified"] and h["imu_mount"] == [0.5, 0.5, 0.5, 0.5],
              f"a file with its joints as inline tables is read ({h.get('calibration')}; {h.get('calibration_unread')})")
        text = ws.op("calibration")["text"]
        check(all(f"zero_raw = {z}\n" in text for z in zeros) and text.count("direction = 1\n") == 7, "... with every joint's zero and direction")
        ap = ws.op("imu_apply", mount=[1, 0, 0, 0], verified=True)
        check(ap["ok"] and on_disk() == blocks().replace("[0.5, 0.5, 0.5, 0.5]", "[1.0, 0.0, 0.0, 0.0]"), "a change is written to it: Kern's form, every zero as it was")
    finally:
        done(d, fds)
    # a file that is there and is not a calibration (a joint too few): said, nothing moved, nothing written over it
    broken = blocks(14)
    d, ws, fds = duck(broken)
    try:
        h = ws.op("hello")
        why = "the file has 14 joints, 15 expected"
        check(h.get("calibration_unread") == why and h["calibration"] == f"{path}: {why}", f"a file that cannot be read is said to be that, with why ({h.get('calibration')})")
        w = ws.op("walk", on=1, twist=[0, 0, 0])
        check(not w["ok"] and f"could not be read ({why})" in w["error"] and "not moved with factory values" in w["error"],
              f"the controller does not take the duck with factory values, and says the reason, not 'not allowed' ({w.get('error')})")
        for op, kw in (("official", {"key": "zero"}), ("joints", {"rad": [0] * 15}), ("set_dir", {"id": 20, "dir": 1}), ("imu_apply", {"mount": [1, 0, 0, 0]}), ("calibrate", {"ids": [20]})):
            r = ws.op(op, **kw)
            check(not r["ok"] and "could not be read" in r.get("error", ""), f"{op} is refused while the file is not read ({r.get('error', r)})")
        check(on_disk() == broken, "the file is not written over")
        c = ws.op("calibration")
        check(c["text"] == broken and c.get("unread") == why, "the file is shown as it is, to be repaired")
        steps = {r["key"]: r for r in ws.op("system")["checklist"]}
        check(all(why in steps[k]["note"] for k in ("zero", "imu", "motion")), f"the first start's steps name the file, not open work ({steps['zero']['note']})")
        s = ws.op("save_calibration", text=blocks())
        h = ws.op("hello")
        check(s["ok"] and "calibration_unread" not in h and h["motion_enabled"] and on_disk() == blocks(), "repaired there, it is the calibration")
    finally:
        done(d, fds)
    # a calibration that is read and does not allow motion yet: which of its two it is
    d, ws, fds = duck(blocks(allowed=False))
    try:
        w = ws.op("walk", on=1, twist=[0, 0, 0])
        check(not w["ok"] and f"motion_enabled is false in {path}" in w["error"], f"a calibration that does not allow motion: which entry, in which file ({w.get('error')})")
    finally:
        done(d, fds)
    # no file at all is a new duck: the factory calibration, and the first write makes the file
    os.remove(path)
    d, ws, fds = duck("")
    os.remove(path)
    done(d, fds)
    master, slave = os.openpty()
    d = subprocess.Popen([exe, "--port", os.ttyname(slave), "--http", "0", "--https", "-1", "--web", os.path.join(KERN, "web"), "--policies", tempfile.mkdtemp(prefix="robotd-nonets-"),
                          "--state", tempfile.mkdtemp(prefix="robotd-state-"), "--calibration", path], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True, env=dict(os.environ, KERN_ROBOT_PAD="none"))
    try:
        d.stdout.readline()
        ws = Ws(int(d.stdout.readline().split("0.0.0.0:")[1].split("/")[0]))
        h = ws.op("hello")
        check("no calibration file at" in h["calibration"] and "calibration_unread" not in h, "no file: a new duck, the factory calibration")
        ap = ws.op("imu_apply", mount=[1, 0, 0, 0], verified=True)
        check(ap["ok"] and os.path.exists(path) and on_disk().count("[[joints]]") == 15, "its first calibration writes the file")
    finally:
        done(d, (master, slave))


def guided_calibration(exe):
    """The guided calibration (docs/kalibrieren.md): held in the air every joint freezes after a countdown, then one at
    a time is free, set by hand, made fast, confirmed. Nothing else moves, nothing is written before the end."""
    state = tempfile.mkdtemp(prefix="robotd-state-")
    d = subprocess.Popen([exe, "--virtual", "--http", "0", "--https", "-1", "--web", os.path.join(KERN, "web"), "--policies", tempfile.mkdtemp(prefix="robotd-nonets-"),
                          "--state", state], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True, env=dict(os.environ, KERN_ROBOT_PAD="none", KERN_VIRTUAL_IMU="first"))
    order = [20, 21, 22, 23, 24, 10, 11, 12, 13, 14, 30, 31, 32, 33, 34]
    try:
        d.stdout.readline()
        ws = Ws(int(d.stdout.readline().split("0.0.0.0:")[1].split("/")[0]))
        text = lambda: ws.op("calibration")["text"]
        reads = lambda: {int(k): v for k, v in ws.op("virtual_hand")["pos"].items()}
        free = lambda: [r["id"] for r in ws.op("state")["rows"] if not r.get("torque")]
        now = lambda: ws.op("guide")["guide"]

        def until(step, limit=8):
            t0 = time.time()
            while time.time() - t0 < limit and now()["step"] != step:
                time.sleep(0.02)
            return now()

        def hand(servo, raw):
            return ws.op("virtual_hand", pos={str(servo): raw})["pos"][str(servo)]

        def settled(limit=60):
            t0 = time.time()
            while time.time() - t0 < limit and ws.op("state").get("held_pose", {}).get("moving", True):
                time.sleep(0.05)

        factory = text()
        ws.op("telemetry", on=1)   # (the page's: the IMU is sampled with it)
        ws.op("torque", on=1)
        # it hangs: every joint somewhere, turned far round among them
        hang = {servo: 300 + 250 * k for k, servo in enumerate(order)}
        check(ws.op("guide", do="start", fast=1)["ok"] and now()["phase"] == "lift" and len(free()) == 15, "one press: everything hangs limp, and the countdown runs")
        for servo, raw in hang.items():
            hand(servo, raw)
        no = [ws.op("walk", on=1), ws.op("official", key="stand"), ws.op("guide", do="start")]
        check(all(not r["ok"] for r in no), f"meanwhile nothing else moves the duck ({[r.get('error') for r in no]})")
        g = until("joint:20")
        check(g["step"] == "joint:20" and free() == [20] and all(abs(reads()[s] - hang[s]) <= 1 for s in order), f"frozen where it hung without a press, and only the first joint is free (free: {free()})")
        check(abs(hand(21, 2000) - hang[21]) <= 1, "a joint that is not its turn does not give way")
        zero = {servo: 3500 - 190 * k for k, servo in enumerate(order)}
        ever = []
        # made fast it stays where it is, however far it was turned by hand (Chris' duck, 26.12.2026: the leg pushed forward, the head turned round)
        for raw in (2048 + 4096, -300, 700 - 2 * 4096):
            hand(20, raw)
            ws.op("guide", do="ok"), until("held:20")
            check(now()["step"] == "held:20" and abs(reads()[20] - raw % 4096) <= 1, f"turned to {raw} and made fast: it stays there ({reads()[20]})")
            ws.op("guide", do="again")
        # a joint that presses against something meanwhile gives way: the calibration goes on
        ws.op("virtual_fault", id=24, bits=8)
        time.sleep(1.8)
        check(now()["step"] == "joint:20" and free() == [20], f"another joint reports too much current: it gives way, and the calibration goes on ({now()['step']}, {now().get('text')})")
        # one that runs off all the same is let go at once, and said
        ws.op("virtual_runs", ids=[20])
        hand(20, 2048)
        ws.op("guide", do="ok")
        t0 = time.time()
        while time.time() - t0 < 8 and not now().get("note"):
            time.sleep(0.02)
        g = now()
        check(g["step"] == "joint:20" and "it moved by itself by" in g.get("note", "") and free() == [20], f"a joint that moves by itself is let go, and the step stays ({g.get('note')})")
        ws.op("virtual_runs", ids=[])
        for k, servo in enumerate(order):
            check_step = now()["step"] == f"joint:{servo}" and free() == [servo]
            hand(servo, zero[servo])
            ws.op("guide", do="ok", step=f"joint:{servo}")
            ws.op("guide", do="ok", step=f"joint:{servo}")   # (a second tap means the step before: nothing happens)
            g = until(f"held:{servo}")
            check_step = check_step and g["step"] == f"held:{servo}" and free() == []
            ever.append(check_step)
            if servo == 23:
                direction = int(factory.split("id = 23\n")[1].split("direction = ")[1].split("\n")[0])
                for _ in range(3):
                    ws.op("guide", do="nudge", by=1, step=g["step"])
                time.sleep(0.3)
                zero[23] += 9 * direction
                check(abs(reads()[23] - zero[23]) <= 1 and abs(now()["fine_deg"] - 0.79) < 0.01, f"set finely by quarter degrees ({now()['fine_deg']} deg)")
                for _ in range(30):
                    ws.op("guide", do="nudge", by=-1, step=g["step"])
                check(now()["fine_deg"] >= -5.02 and "by hand" in now()["note"], f"... five degrees at most ({now()['fine_deg']})")
                ws.op("guide", do="again", step=g["step"])
                check(now()["step"] == "joint:23" and free() == [23], "set again: it is free once more")
                hand(23, zero[23])
                ws.op("guide", do="ok")
                until("held:23")
            ws.op("guide", do="ok", step=f"held:{servo}")
        check(all(ever), f"15 joints, each free alone, stiff again, then the next ({ever})")
        check(now()["step"] == "table" and len(now()["confirmed"]) == 15 and free() == [] and text() == factory, "then onto the table, all stiff - and nothing is written yet")
        check(all(abs(reads()[s] - zero[s]) <= 1 for s in order), "every joint stands where the hand left it")
        # one that does not fit is set again, alone
        ws.op("guide", do="joint", id=13, step="table")
        check(now()["step"] == "joint:13" and free() == [13], "a joint that does not fit: tapped, it alone is free again")
        zero[13] -= 40
        hand(13, zero[13])
        ws.op("guide", do="ok"), until("held:13"), ws.op("guide", do="ok")
        check(now()["step"] == "table", "... and then it is back at the table")
        # the IMU: still, then the four tilts; one that is not a tilt is said and asked for again
        ws.op("guide", do="ok")
        check(now()["phase"] == "still", "at the table: it looks at standing still")
        g = until("tilt:fwd")
        check(g["step"] == "tilt:fwd", f"it stood still: the tilts follow ({g['step']}, {g.get('note')})")
        time.sleep(0.8)
        ws.op("guide", do="ok")
        check(now()["step"] == "tilt:fwd" and now().get("note"), f"not tilted: said, and the step stays ({now().get('note')})")
        for step, axis, deg in (("fwd", "pitch", 20), ("back", "pitch", -20), ("left", "roll", -20), ("right", "roll", 20)):
            check(now()["step"] == "tilt:" + step, f"the step is {step} ({now()['step']})")
            ws.op("virtual_tilt", axis=axis, deg=deg)
            time.sleep(1.6)
            check(text() == factory, "(nothing written yet)")
            ws.op("guide", do="ok")
            ws.op("virtual_tilt", axis=axis, deg=0)
        g = until("done")
        check(g["phase"] == "done", f"calibrated ({g['step']}, {g.get('note')}, {g.get('text')})")
        after = text()
        check("motion_enabled = true" in after and "imu_mount_verified = true" in after and after.count("zero_raw = 2048") == 15 and after.count("calibrated = true") == 15, "written at the end: every zero, the IMU, and that the duck may move")
        check(all(abs(v - 2048) <= 1 for v in reads().values()), f"every servo reads its zero where the hand set it ({sorted(set(round(v) for v in reads().values()))})")
        check(ws.op("walk", on=1, twist=[0, 0, 0])["ok"], "the duck starts")
        ws.op("walk", on=0)
        check(ws.op("guide", do="undo")["ok"] and text() == factory and all(abs(v - zero[s]) < 700 for s, v in reads().items()), "the calibration before can be brought back, the servos' middles with it")
        # one joint does not fit after all: from the stiff zero pose it alone is set once more, and it alone is written
        check(ws.op("save_calibration", text=after)["ok"], "(a calibrated duck)")
        after = text()
        no = ws.op("guide", do="fix")
        check(not no["ok"] and "Hold the zero pose first" in no["error"], f"a single joint is set again from the stiff zero pose only ({no.get('error')})")
        check(ws.op("hold_pose", key="zero")["ok"], "(into the zero pose)")
        settled()
        dumps = lambda: {i: ws.op("dump", id=i)["raw"][31:33] for i in order}
        offs = dumps()
        check(ws.op("guide", do="fix", fast=1)["ok"] and now()["step"] == "table" and now()["fix"] and now()["again"] == [] and free() == [], "there all stay stiff and the joint is chosen")
        ws.op("guide", do="ok")
        check(now()["step"] == "table" and "tap the joint" in now()["note"], "nothing chosen: nothing to write")
        was = reads()
        ws.op("guide", do="joint", id=23, step="table")
        check(now()["step"] == "joint:23" and free() == [23], "only the joint tapped is free")
        hand(23, 2048 + 50)
        ws.op("guide", do="ok"), until("held:23"), ws.op("guide", do="ok")
        check(now()["step"] == "table" and now()["again"] == [23] and free() == [] and text() == after, "set and confirmed: back to the choice, nothing written yet")
        ws.op("guide", do="ok")
        g = until("done")
        check(g["step"] == "done" and text() == after and abs(reads()[23] - 2048) <= 1 and all(abs(reads()[s] - was[s]) <= 1 for s in order if s != 23)
              and [i for i, off in dumps().items() if off != offs[i]] == [23], f"written: this joint counts from where it was set, the other 14, the IMU and the file stay ({g['step']}, {g.get('text')})")
        check(ws.op("guide", do="undo")["ok"] and text() == after and [i for i, off in dumps().items() if off != offs[i]] == [], "... and it can be taken back, alone")
        ws.op("hold_pose", key="zero"), settled(), ws.op("guide", do="fix", fast=1)
        ws.op("guide", do="joint", id=11, step="table"), hand(11, 2048 - 30), ws.op("guide", do="stop")
        check(now()["phase"] == "failed" and len(free()) == 15 and text() == after, "stopped on the way: released, nothing written")
        check(ws.op("save_calibration", text=factory)["ok"] and text() == factory, "(the file from before)")
        for servo in order:   # (limp: every joint away from its middle again, as a hanging duck's are)
            hand(servo, zero[servo])
        # broken off: released, nothing written
        ws.op("torque", on=1)
        for how in ("stop", "estop"):
            ws.op("guide", do="start", fast=1)
            until("joint:20")
            ws.op("guide", do="stop") if how == "stop" else ws.op("estop")
            time.sleep(0.2)
            check(now()["phase"] == "failed" and len(free()) == 15 and text() == factory, f"{how}: everything is released, nothing written ({now().get('text')})")
        # the emergency stop while it writes: every servo counts from its old middle again
        was = {i: ws.op("dump", id=i)["raw"][31:33] for i in order}
        ws.op("guide", do="start", fast=1)
        until("joint:20")
        for servo in order:
            ws.op("guide", do="ok"), until(f"held:{servo}"), ws.op("guide", do="ok")
        ws.op("guide", do="ok"), until("tilt:fwd")
        for axis, deg in (("pitch", 20), ("pitch", -20), ("roll", -20), ("roll", 20)):
            ws.op("virtual_tilt", axis=axis, deg=deg)
            time.sleep(1.6)
            ws.op("guide", do="ok")
            ws.op("virtual_tilt", axis=axis, deg=0)
        writing = now()["phase"]
        time.sleep(0.15)
        changed = sum(abs(v - 2048) <= 2 for v in reads().values())
        ws.op("estop")
        time.sleep(0.6)
        check(writing == "writing" and 0 < changed < 15 and now()["phase"] == "failed" and all(ws.op("dump", id=i)["raw"][31:33] == was[i] for i in order) and text() == factory,
              f"Release all while it writes: heard at once, and all is as it was ({writing}, {changed} written by then)")
        # the step is the duck's: a page that is gone finds it again
        ws.op("guide", do="start", fast=1)
        until("joint:20")
        port = ws.port
        ws.s.close()
        time.sleep(1.5)
        ws = Ws(port)
        check(ws.op("guide")["guide"]["step"] == "joint:20", "a page loaded anew is at the step it was in")
        ws.op("virtual_volts", volts=6.0)
        ws.op("guide", do="stop")
        no = ws.op("guide", do="start")
        check(not no["ok"] and "battery" in no["error"], f"not on an empty battery ({no.get('error')})")
    finally:
        d.kill()


def main():
    if "--keys" in sys.argv:   # (sudo python3 robot_daemon_test.py --keys path/to/kern_robotd: the one check that needs root)
        if os.geteuid() != 0:
            print("--keys needs root: the daemon writes the board user's keys as the service does")
            sys.exit(2)
        keys_stay_their_users([a for a in sys.argv[1:] if a != "--keys"][0])
        print(f"{len(FAILS)} failures")
        sys.exit(1 if FAILS else 0)
    if len(sys.argv) > 1:
        exe = sys.argv[1]
    else:
        exe = os.path.join(tempfile.mkdtemp(prefix="robotd-"), "kern_robotd")
        subprocess.run([os.path.join(KERN, "tools", "build_robotd.sh"), exe], check=True, stdout=subprocess.DEVNULL)
    # Exercise the guarded bus in isolation. Startup rejection must precede any UART open.
    subprocess.run(["sh", os.path.join(KERN, "tests", "interlock", "test.sh")], check=True)
    with tempfile.TemporaryDirectory() as state:
        conf = os.path.join(state, "kern-robot.conf")
        env = dict(os.environ, KERN_ROBOT_CONF=conf)
        env.pop("KERN_REQUIRE_INTERLOCK", None)
        def rejected(*args, required=False):
            child = dict(env, KERN_REQUIRE_INTERLOCK="1") if required else env
            result = subprocess.run([exe, "--virtual", *args], env=child, timeout=5)
            check(result.returncode == 4, f"interlock must reject {args} before startup")
        rejected(required=True)
        rejected("--messfahrt", required=True)
        with open(conf, "w") as stream:
            stream.write("KERN_INTERLOCK_PROFILE=/invalid.profile\n")
        rejected()
        with open(conf, "a") as stream:
            stream.write("KERN_INTERLOCK_UART=/dev/ttyS2\n")
        rejected("--messfahrt")
        rejected()
    drives(exe)
    imu_board_places(exe)
    imu_data_is_checked(exe)
    pad_on_the_board(exe)
    one_driver(exe)
    updates(exe)
    calibration_locked(exe)
    stiff_before_it_walks(exe)
    lets_go_for_safety(exe)
    audited(exe)
    one_thing_moves_it(exe)
    where_its_weight_sits(exe)
    middles_back(exe)
    state = tempfile.mkdtemp(prefix="robotd-state-")
    fake_bin, fake_out, ssh_home = fakes(), tempfile.mkdtemp(prefix="robotd-out-"), tempfile.mkdtemp(prefix="robotd-home-")
    env = dict(os.environ, PATH=fake_bin + os.pathsep + os.environ["PATH"], FAKE_OUT=fake_out)
    # The duck's policies folder as the installer fills it: Pollen's set (a copy - the daemon writes there).
    policies = tempfile.mkdtemp(prefix="robotd-policies-")
    for f in os.listdir(os.path.join(KERN, "third_party", "microduck")):
        if f.endswith(".onnx"):
            shutil.copy(os.path.join(KERN, "third_party", "microduck", f), policies)
    p = subprocess.Popen([exe, "--virtual", "--http", "0", "--https", "0", "--policies", policies, "--ssh-home", ssh_home, "--site", "https://example.invalid", "--web", os.path.join(KERN, "web"), "--state", state],
                         stdout=subprocess.PIPE, text=True, env=env)
    try:
        line = p.stdout.readline()
        check("networks of the policy set" in line and int(line.split(": ")[1].split()[0]) >= 10, line.strip())
        line = p.stdout.readline()
        port = int(line.split("0.0.0.0:")[1].split("/")[0])
        # One daemon has the duck: a second one started on the same duck (its state directory) - by hand, beside the
        # service - ends at once and says what runs and how to restart it. (Two on one servo bus read each other's answers.)
        second = subprocess.run([exe, "--virtual", "--http", "0", "--https", "0", "--policies", policies, "--ssh-home", ssh_home, "--site", "https://example.invalid",
                                 "--web", os.path.join(KERN, "web"), "--state", state], capture_output=True, text=True, env=env, timeout=20)
        check(second.returncode == 3 and f"running already (pid {p.pid})" in second.stderr and "systemctl restart kern-robotd" in second.stderr and second.stdout == "",
              f"a second daemon on the same duck ends at once and says who has it (exit {second.returncode}: {second.stderr.strip().splitlines()[:1]})")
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
        # The gait nobody chose is the simulated duck's too (game::kBuiltDuck): alpha, on the walking and the stand-up
        # network the daemon carries itself, trained by Kern's Lehrer for this duck; the other gait, velstand, on its own.
        # Pollen's velstand.onnx, alpha_walking.onnx and alpha_stand.onnx lie in --policies with its set and do not
        # take the built-in ones' place.
        check(h.get("gait") == "alpha" and h.get("pickup") == "auto", f"hello: the gait is alpha, the pause when lifted auto ({h.get('gait')}, {h.get('pickup')})")
        check(h.get("velstand") == "builtin", f"Pollen's velstand.onnx in --policies does not walk this duck: the built-in network does ({h.get('velstand')})")
        check(any(m.get("cat") == "policy" and "velstand.onnx in " in m.get("text", "") and "is not one Kern's Lehrer trained (Pollen's is for XL330 servos)" in m["text"] for m in h.get("log", [])),
              "... and the log says that Pollen's file is not the one that walks it")
        check(h.get("alpha_walking") == "builtin", f"Pollen's alpha_walking.onnx in --policies does not walk this duck: the built-in network does ({h.get('alpha_walking')})")
        check(h.get("alpha_stand") == "builtin", f"Pollen's alpha_stand.onnx in --policies does not stand this duck: the built-in network does ({h.get('alpha_stand')})")
        check(any(m.get("cat") == "policy" and "alpha_stand.onnx in " in m.get("text", "") and "is not one Kern's Lehrer trained (Pollen's is for XL330 servos)" in m["text"] for m in h.get("log", [])),
              "... and the log says that Pollen's file is not the one that stands it")
        check(any(m.get("cat") == "policy" and "alpha_walking.onnx in " in m.get("text", "") and "is not one Kern's Lehrer trained (Pollen's is for XL330 servos)" in m["text"] for m in h.get("log", [])),
              "... and the log says that Pollen's file is not the one that walks")
        bare_args = [exe, "--virtual", "--http", "0", "--https", "0", "--policies", tempfile.mkdtemp(prefix="robotd-nonets-"), "--ssh-home", ssh_home,
                     "--site", "https://example.invalid", "--web", os.path.join(KERN, "web"), "--state", tempfile.mkdtemp(prefix="robotd-state-")]
        bare = subprocess.Popen(bare_args, stdout=subprocess.PIPE, text=True, env=env)
        try:
            line = bare.stdout.readline()
            check("networks of the policy set" in line and int(line.split(": ")[1].split()[0]) == 3, "an empty --policies: the three networks built in (" + line.strip() + ")")
            bws = Ws(int(bare.stdout.readline().split("0.0.0.0:")[1].split("/")[0]))
            bh = bws.op("hello")
            # ... and a duck without a single file walks, stands and gets up: the three are built in
            check(bh["ok"] and bh.get("gait") == "alpha" and bh.get("velstand") == "builtin" and bh.get("alpha_walking") == "builtin" and bh.get("alpha_stand") == "builtin",
                  f"an empty --policies: gait alpha, the three networks built in ({bh.get('gait')}, {bh.get('velstand')}, {bh.get('alpha_walking')}, {bh.get('alpha_stand')})")
            check(allow_motion(bws), "an empty --policies: calibration with motion allowed")
            walks_as_trained(bws, "an empty --policies", "built in")
            bws.op("walk", on=0)
            check(bws.op("gait", gait="velstand")["gait"] == "velstand", "an empty --policies: the gait velstand chosen")
            walks_on_velstand(bws, "an empty --policies, velstand", "built in")
            bws.op("walk", on=0)
        finally:
            bare.terminate()
            bare.wait()
        # The gait chosen is the duck's after a restart too.
        bare = subprocess.Popen(bare_args, stdout=subprocess.PIPE, text=True, env=env)
        try:
            bare.stdout.readline()
            bws = Ws(int(bare.stdout.readline().split("0.0.0.0:")[1].split("/")[0]))
            check(bws.op("hello").get("gait") == "velstand", "started again: the gait chosen before (velstand)")
        finally:
            bare.terminate()
            bare.wait()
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
        # a joint a few degrees on, to see which way it turns: also before the calibration allows motion - and no more
        no = [ws.op("goal", id=22, pos=2300), ws.op("move", goals={"22": 2300}), ws.op("official", key="stand"), ws.op("joints", rad=[0] * 15), ws.op("idle", on=1)]
        check(all(not n["ok"] and "does not allow motion yet" in n["error"] for n in no) and ws.op("goal", id=22, pos=2098)["ok"], f"before the calibration allows motion no way moves a joint further than 5 degrees ({no[0].get('error')})")
        untouched = ws.op("calibration")["text"]
        check(allow_motion(ws), "(motion allowed)")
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
        j = ws.op("joints", rad=[1.5, 0, 0.1, 0, 0, 0, 0, 3.1, 0, 0, 0, 0, 0, 0, 0], seconds=0)
        time.sleep(0.4)
        at = {r["id"]: r["rad"] for r in ws.op("state")["rows"]}
        check(abs(at[20] - 0.5236) < 0.003 and abs(at[32] - 2.967) < 0.003, f"told further, a joint goes to the end of its range in the model, the head's turn too ({at[20]:.3f}, {at[32]:.3f} rad)")
        ws.op("joints", rad=[0, 0, 0.1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0], seconds=0)
        time.sleep(0.3)
        ws.op("save_calibration", text=untouched)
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
        # the battery: under 6.6 V at rest the controller does not take the duck; under 6.0 V under load for a
        # second it ends and everything is released (holding on would drain a pack without a protection); a shorter dip - the peak of getting up - passes
        ws.op("virtual_volts", volts=6.5)
        w = ws.op("walk", on=1)
        check(w["ok"] is False and "battery is empty: 6.5 V" in w["error"] and not ws.op("state")["walking"], f"an empty battery: no walking ({w.get('error')})")
        ws.op("virtual_volts", volts=6.6)
        check(ws.op("walk", on=1)["ok"], "at 6.6 V the controller takes the duck")
        ws.op("virtual_volts", volts=5.9)
        time.sleep(0.5)
        ws.op("virtual_volts", volts=7.4)
        time.sleep(0.8)
        check(ws.op("state")["walking"], "half a second under 6.0 V: it goes on")
        ws.op("virtual_volts", volts=5.9)
        time.sleep(1.4)
        st = ws.op("state")
        check(not st["walking"] and "battery fell to 5.9 V" in st.get("walk_ended", "") and st["halted"] and "5.9 V" in st["released_why"] and not any(r["torque"] for r in st["rows"]),
              f"a second under 6.0 V ends the walk and releases everything ({st.get('walk_ended')})")
        ws.op("virtual_volts", volts=7.4)
        t0 = time.time()
        walks_as_trained(ws, "Pollen's set in --policies", "built in")
        time.sleep(max(0.0, 2.0 - (time.time() - t0)))
        st = ws.op("state")
        ticks = st.get("walk_ticks", 0)
        check(st["walking"] and 80 <= ticks <= 110, f"the control loop runs at 50 Hz (ticks in 2 s: {ticks})")
        # ... and says its pace, as the panel shows it: the ticks of the last full second and how long one takes on
        # this computer (on the duck's, the same numbers tell whether it keeps the 50 Hz it was trained at)
        time.sleep(1.5)   # (a full second of the network: the first one is the rise into the home pose)
        st = ws.op("state")
        print(f"  the controller keeps {st.get('tick_hz')} Hz, {st.get('tick_ms')} ms a tick, the slowest {st.get('tick_worst_ms')} ms")
        check(isinstance(st.get("tick_hz"), (int, float)) and 45 <= st["tick_hz"] <= 51 and 0 < st.get("tick_ms", 0) < 20 and st.get("tick_worst_ms", 99) >= st["tick_ms"],
              f"the state says the controller's pace ({st.get('tick_hz')} Hz, {st.get('tick_ms')} ms, slowest {st.get('tick_worst_ms')})")
        check(all(r["torque"] == 1 for r in st["rows"]), "every servo armed while walking")
        # (The pose a network stands in is checked on velstand, below, as the mean of three seconds: the virtual servos
        # stand at their goals at once and the virtual IMU never moves, so a network swings its legs about its pose and
        # one moment says nothing - measured 27.12.2026: 0.11 to 0.78 rad off, the mean 0.13 to 0.22, also on a busy
        # computer. The same duck without a floor under it may count as one in a hand: the pause when lifted is off.)
        stand = {22: -0.4579, 12: 0.4579, 24: 0.453, 14: -0.453}
        check(ws.op("goal", id=22, pos=2000)["ok"] is False, "while walking nothing else drives the servos")
        # (without the pause when lifted: held, no network runs, and nothing is logged for the digital twin below)
        check(ws.op("pickup", pickup="off")["ok"], "(the controller without the pause when lifted)")
        end = time.time() + 5   # (set anew, the controller begins with the rise)
        # (the state still says "held" when it is read before the setting's first tick)
        while (st := ws.op("state")).get("driving") in ("rise", "held") and time.time() < end:
            time.sleep(0.1)
        check(st.get("driving") in ("walk", "stand"), f"Kern's controller drives ({st.get('driving')})")
        time.sleep(2.2)   # (with the log and the twin below: three seconds on end, the checklist's "stood")
        ws.op("log", on=True)
        time.sleep(1.0)
        lg = ws.op("log", on=False, csv=True)
        rows = [l for l in lg["csv"].splitlines() if l and not l.startswith("#")]
        check(lg["ok"] and lg["ticks"] >= 40 and len(rows[-1].split(",")) == 75, f"the robot log: {lg['ticks']} ticks of 61 observations and 14 actions")
        # the digital twin, live (docs/roboter.md "Zwilling"): while a connection asks for it, every control tick as it
        # happens - what the duck measured, what its controller saw and commanded -, the numbers the robot log keeps
        ws.op("log", clear=True)
        ws.op("twin", on=True)
        ws.op("log", on=True)
        time.sleep(1.0)
        lg = ws.op("log", on=False, csv=True)
        ws.op("twin", on=False)
        ws.op("state")
        got = list(ws.twins)
        time.sleep(0.4)
        ws.op("state")
        ticks = [m["tick"] for m in got]
        check(len(got) >= 40 and all(b == a + 1 for a, b in zip(ticks, ticks[1:])), f"the twin: every control tick in a second, one after the other ({len(got)}, {ticks[:1]}..{ticks[-1:]})")
        whole = all(len(m["joint"]) == 14 and len(m["speed"]) == 14 and len(m["target"]) == 14 and len(m["quat"]) == 4 and len(m["gyro"]) == 3 and
                    len(m.get("obs", [])) == 61 and len(m.get("act", [])) == 14 and m["driving"] and abs(m["volts"] - 7.4) < 0.05 and m["gain"] == 1 for m in got)
        unit = all(abs(sum(x * x for x in m["quat"]) - 1) < 1e-3 for m in got)
        check(whole and unit, "the twin: a tick has its joints, speeds, targets and their gain, attitude, gyro, supply, the 61 observations and 14 actions")
        rows = [[float(x) for x in l.split(",")] for l in lg["csv"].splitlines() if l and not l.startswith("#") and l[0] in "-0123456789"]
        same = lambda row, m: all(abs(a - b) <= 1e-5 + 1e-5 * abs(b) for a, b in zip(row, m["obs"] + m["act"]))
        # (the log began a tick or so after the twin: each of its rows is the twin's tick of the same place from there)
        at = next((k for k, m in enumerate(got) if rows and same(rows[0], m)), None)
        check(at is not None and len(rows) >= 40 and all(same(r, got[at + k]) for k, r in enumerate(rows) if at + k < len(got)),
              f"the twin's ticks are the robot log's rows, number for number ({len(rows)} rows, from the twin's tick {at})")
        check(len(ws.twins) == len(got), f"the twin off: no more ticks ({len(ws.twins) - len(got)} came)")
        check(ws.op("pickup", pickup="auto")["ok"], "(and with it again)")
        time.sleep(1.3)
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
        # the system pages: overview and checklist, Wi-Fi, SSH keys, updates, camera, voice, speech, microphone, the AI
        sy = ws.op("system")
        ck = {c["key"]: c["done"] for c in sy["checklist"]}
        check(sy["ok"] and "battery" in sy and ck["estop"] and ck["stood"] and ck["motion"], f"the overview and its checklist ({ck})")
        # the duck's weight (the panel's first start): kept with the checklist, beside what the walking network was
        # trained for (its file's robot_mass_kg) and what a duck with HD-1910 servos weighs (the profile)
        check(not ck["weight"] and "kg" not in sy["weight"], f"the duck is not weighed yet ({sy['weight']})")
        check(sy["weight"]["network"] == "alpha_walking.onnx" and abs(float(sy["weight"]["trained"]) - 0.82) < 1e-6 and
              0.5 < sy["weight"]["min"] < sy["weight"]["max"] == 0.82, f"what the walking network was trained for and what the build weighs ({sy['weight']})")
        for bad in (0.2, 3, "0.8", None):
            check(not ws.op("weight", kg=bad)["ok"], f"a weight of {bad!r} is refused")
        wg = ws.op("weight", kg=0.843)
        check(wg["ok"] and wg["weight"]["kg"] == 0.843, "the weight is taken")
        sy = ws.op("system")
        row = [c for c in sy["checklist"] if c["key"] == "weight"][0]
        check(not row["done"] and row["note"] == "0.843 kg" and sy["weight"]["kg"] == 0.843 and ws.op("weight")["weight"]["kg"] == 0.843,
              f"the checklist says what the duck weighs - and that where it sits is open ({row})")
        wf = ws.op("wifi_status")
        check(wf["ok"] and wf["mode"] == "wifi" and wf["devices"][0]["connection"] == "Home:Net", "Wi-Fi status through nmcli (an escaped ':')")
        sc = ws.op("wifi_scan")
        check(sc["ok"] and sc["networks"][0]["ssid"] == "Home:Net" and sc["networks"][0]["in_use"] and sc["networks"][1]["signal"] == 42, "Wi-Fi networks (an escaped ':' in a name)")
        check(ws.op("wifi_connect", ssid="Home:Net", psk="secret123")["ok"], "connect to a network")
        bad = ws.op("wifi_connect", ssid="Cafe", psk="wrongpass")
        check(not bad["ok"] and "wrongpass" not in bad["error"], "a refused connection, its password not repeated")
        check(not ws.op("wifi_connect", ssid="x", psk="short")["ok"], "a password of 5 characters refused")
        hs = ws.op("hotspot", on=True)
        check(hs["ok"] and hs["address"] == "10.42.0.1", "the hotspot")
        key = "ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAIOMqqnkVzrm0SdG6UOoqKLsabgH5C9okWi0dh2l9GKJl chris@laptop"
        ka = ws.op("ssh_add", key=key)
        check(ka["ok"] and ka["keys"][0]["fingerprint"].startswith("SHA256:") and ka["keys"][0]["comment"] == "chris@laptop", "an SSH key added")
        check(not ws.op("ssh_add", key=key)["ok"] and not ws.op("ssh_add", key='command="x" ' + key)["ok"], "the same key twice, and options, refused")
        kr = ws.op("ssh_remove", fingerprint=ka["keys"][0]["fingerprint"])
        check(kr["ok"] and not kr["keys"], "... and removed")
        up = ws.op("update_check")
        check(up["ok"] and up["available"] == "cafe123" and up["newer"], "updates: kernengine.de's build against the duck's")
        hello = ws.op("hello")
        check("build" in hello and hello["site"] and hello["updating"] is False and hello["can_update"] is False, "the hello says which build runs, where updates come from, and that none is under way")
        check(not ws.op("update_apply")["ok"], "the virtual duck is not updated")
        cam = urllib_get(port, "/robot/camera.jpg")
        check(cam.startswith(b"\xff\xd8") and cam.endswith(b"\xff\xd9"), "the camera's still")
        vo = ws.op("voice", tag="greet")
        wav = open(os.path.join(fake_out, "played.wav"), "rb").read()
        check(vo["ok"] and wav[:4] == b"RIFF" and len(wav) > 2000, f"the duck's own voice on the speaker ({len(wav)} bytes)")
        check(ws.op("speak", text="Hallo")["ok"], "speech (espeak-ng)")
        ml = ws.op("mic_level")
        check(ml["ok"] and -25 < ml["dbfs"] < -15, f"the microphone's level ({ml.get('dbfs')} dBFS)")
        check(not ws.op("ai_chat", messages=[{"role": "user", "content": "hi"}])["ok"], "the AI: no endpoint yet")
        ws.op("ai_config", set={"url": "http://mag.local:8000/v1", "model": "qwen", "key": "k"})
        ws.op("walk", on=1)
        ai = ws.op("ai_chat", messages=[{"role": "user", "content": "Lauf ein Stück"}], camera=True)
        req = json.load(open(os.path.join(fake_out, "request.json")))
        check(ai["ok"] and ai["reply"] == "Quak! Ich laufe." and ai["tools"][0]["tool"] == "walk" and ai["tools"][0]["result"] == "done", "the AI answers and walks the duck")
        check(any(t["function"]["name"] == "walk" for t in req["tools"]) and req["messages"][-1]["content"][1]["type"] == "image_url", "... offered the duck's tools and the camera's picture")
        check(ws.op("ai_config")["config"]["key"] == "set", "the AI's key is not shown")
        ws.op("walk", on=0)
        check(not ws.op("power", action="shutdown")["ok"], "the virtual duck is not shut down")
        # the pad on the duck itself: Bluetooth, then the joystick
        bt = ws.op("bt_scan")
        check(bt["ok"] and bt["devices"][0]["mac"] == "E4:17:D8:12:34:56" and "8BitDo" in bt["devices"][0]["name"], "Bluetooth: the pads around")
        check(ws.op("bt_pair", mac="E4:17:D8:12:34:56")["ok"] and not ws.op("bt_pair", mac="nonsense")["ok"], "a pad paired (and a wrong address refused)")
        check(ws.op("pad_state")["ok"], "the pad's state")
        # A velstand network replaces the built-in one when Kern's Lehrer trained it; Pollen's is refused (XL330).
        vel = open(os.path.join(KERN, "third_party", "microduck", "velstand.onnx"), "rb").read()
        own_vel = open(os.path.join(KERN, "policies", "velstand_hd1910.onnx"), "rb").read()
        no = ws.op("policy", file="velstand.onnx", onnx=base64.b64encode(vel).decode())
        check(not no["ok"] and "XL330" in no.get("error", "") and ws.op("hello").get("velstand") == "builtin", f"Pollen's velstand.onnx is not taken ({no.get('error')})")
        check(not ws.op("policy", file="evil.onnx", onnx=base64.b64encode(own_vel).decode())["ok"], "... only files of the policy set")
        check(ws.op("policy", file="velstand.onnx", onnx=base64.b64encode(own_vel).decode())["ok"] and ws.op("hello").get("velstand") == "file", "the Lehrer's velstand as velstand.onnx is the file in --policies now")
        check(ws.op("hello").get("gait") == "alpha" and ws.op("gait", gait="velstand")["gait"] == "velstand", "the gait velstand chosen")
        ws.logs.clear()
        check(ws.op("pickup", pickup="off")["ok"], "(without the pause when lifted)")
        ws.op("walk", on=1)
        seen, drove, end = [], set(), time.time() + 12
        while len(seen) < 60 and time.time() < end:
            st = ws.op("state")
            if st.get("driving") != "rise":
                drove.add(st.get("driving"))
                seen.append({r["id"]: r["rad"] for r in st["rows"]})
            time.sleep(0.05)
        check(drove == {"walk"} and len(seen) == 60, f"the velstand gait drives ({sorted(map(str, drove))})")
        off = max((abs(sum(r[i] for r in seen) / max(1, len(seen)) - v) for i, v in stand.items()), default=9)
        check(off < 0.35, f"standing on velstand: hips and ankles about the trained default pose, over three seconds ({off:.2f} rad)")
        said = [m["text"] for m in ws.logs if m.get("cat") == "policy"]
        check(any(t.startswith("velstand.onnx (the file in ") and "trained by Kern for this duck's HD-1910 servos" in t for t in said) and not any("this duck has HD-1910" in t for t in said),
              f"velstand: the Lehrer's network is said to be this duck's ({said})")
        ws.op("walk", on=0)
        check(not ws.op("gait", gait="trot")["ok"], "... velstand or alpha only")
        check(ws.op("gait", gait="alpha")["gait"] == "alpha", "... the gait alpha chosen")
        # the pause when lifted (the pick-up detector): auto, on or off, nothing else
        pk = ws.op("pickup", pickup="off")
        check(pk["ok"] and pk["pickup"] == "off", "the pick-up pause switched off")
        check(not ws.op("pickup", pickup="sometimes")["ok"], "... auto, on or off only")
        check(ws.op("pickup", pickup="auto")["pickup"] == "auto", "... and back to auto")
        # A newer walking network for this duck comes as alpha_walking.onnx (the policy operation, or the file
        # copied into --policies): one Kern's Lehrer trained takes the built-in one's place, Pollen's does not.
        # The duck says that it runs as trained, and what the pause when lifted does with it - whatever that
        # setting is, it does not call the network one for other servos.
        own = open(os.path.join(KERN, "policies", "velocity_hd1910.onnx"), "rb").read()
        pollens = open(os.path.join(KERN, "third_party", "microduck", "alpha_walking.onnx"), "rb").read()
        no = ws.op("policy", file="alpha_walking.onnx", onnx=base64.b64encode(pollens).decode())
        check(not no["ok"] and "XL330" in no.get("error", "") and ws.op("hello").get("alpha_walking") == "builtin",
              f"Pollen's alpha_walking.onnx is not taken as this duck's walking network ({no.get('error')})")
        check(open(os.path.join(policies, "alpha_walking.onnx"), "rb").read() == pollens, "... and nothing was written")
        check(ws.op("policy", file="alpha_walking.onnx", onnx=base64.b64encode(own).decode())["ok"], "the Lehrer's walking network as alpha_walking.onnx")
        check(ws.op("hello").get("alpha_walking") == "file" and open(os.path.join(policies, "alpha_walking.onnx"), "rb").read() == own,
              "... it is the file in --policies now, and the hello says so")
        # The same for the stand-up network: Pollen's is not taken, the Lehrer's is.
        stand_own = open(os.path.join(KERN, "policies", "standup_hd1910_heavy.onnx"), "rb").read()
        stand_pollens = open(os.path.join(KERN, "third_party", "microduck", "alpha_stand.onnx"), "rb").read()
        no = ws.op("policy", file="alpha_stand.onnx", onnx=base64.b64encode(stand_pollens).decode())
        check(not no["ok"] and "XL330" in no.get("error", "") and ws.op("hello").get("alpha_stand") == "builtin",
              f"Pollen's alpha_stand.onnx is not taken as this duck's stand-up network ({no.get('error')})")
        check(ws.op("policy", file="alpha_stand.onnx", onnx=base64.b64encode(stand_own).decode())["ok"] and ws.op("hello").get("alpha_stand") == "file",
              "the Lehrer's stand-up network as alpha_stand.onnx is the file in --policies now")
        # Without a name (the panel's "Network from a file") each goes where it was trained for; what is for no place is refused.
        for net, place in ((stand_own, "alpha_stand.onnx"), (own, "alpha_walking.onnx")):
            took = ws.op("policy", onnx=base64.b64encode(net).decode())
            check(took["ok"] and took.get("file") == place, f"a network without a name goes to {place} ({took.get('file')}, {took.get('error')})")
        no = ws.op("policy", onnx=base64.b64encode(stand_pollens).decode())
        check(not no["ok"], f"... Pollen's without a name is not taken ({no.get('error')})")
        for setting, says in (("off", None), ("auto", "the pause when lifted: on while the duck stands (alpha_stand), off while alpha_walking.onnx walks"), ("on", "the pause when lifted is on")):
            ws.op("pickup", pickup=setting)
            ws.logs.clear()
            ws.op("walk", on=1)
            time.sleep(0.3)
            ws.op("walk", on=0)
            said = [m["text"] for m in ws.logs if m.get("cat") == "policy"]
            check(any(t.startswith("alpha_walking.onnx (the file in ") and "trained by Kern for this duck's HD-1910 servos" in t for t in said) and not any("this duck has HD-1910" in t for t in said),
                  f"pickup {setting}: the Lehrer's network is said to be this duck's ({said})")
            check(any("pause when lifted" in t for t in said) == (says is not None) and (says is None or any(says in t for t in said)),
                  f"pickup {setting}: what the pause when lifted does with it is said")
        ws.op("pickup", pickup="auto")
        # ... and a daemon started on that folder walks on the file (as after a restart of the service)
        again = subprocess.Popen([exe, "--virtual", "--http", "0", "--https", "0", "--policies", policies, "--ssh-home", ssh_home,
                                  "--site", "https://example.invalid", "--web", os.path.join(KERN, "web"), "--state", tempfile.mkdtemp(prefix="robotd-state-")], stdout=subprocess.PIPE, text=True, env=env)
        try:
            again.stdout.readline()
            aws = Ws(int(again.stdout.readline().split("0.0.0.0:")[1].split("/")[0]))
            ah = aws.op("hello")
            check(ah["ok"] and ah.get("gait") == "alpha" and ah.get("velstand") == "file" and ah.get("alpha_walking") == "file",
                  f"a Lehrer's velstand.onnx and alpha_walking.onnx in --policies are this duck's from the start ({ah.get('velstand')}, {ah.get('alpha_walking')})")
            check(allow_motion(aws), "... calibration with motion allowed")
            walks_as_trained(aws, "the Lehrer's alpha_walking.onnx in --policies", "the file in ")
            aws.op("walk", on=0)
            check(aws.op("gait", gait="velstand")["gait"] == "velstand", "... the gait velstand chosen")
            walks_on_velstand(aws, "the Lehrer's velstand.onnx in --policies", "the file in ")
            aws.op("walk", on=0)
        finally:
            again.terminate()
            again.wait()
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
    # The duck is free again when its daemon has ended, however it ended: the lock is the kernel's, no file left
    # behind holds it. Killed outright, the next one starts.
    start = [exe, "--virtual", "--http", "0", "--https", "0", "--policies", policies, "--ssh-home", ssh_home, "--site", "https://example.invalid",
             "--web", os.path.join(KERN, "web"), "--state", state]
    for how in ("killed", "ended"):
        d = subprocess.Popen(start, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, env=env)
        line = d.stdout.readline()
        check("networks of the policy set" in line, f"after its daemon {how}, the next one has the duck ({line.strip() or d.stderr.read().strip()[:80]})")
        d.kill() if how == "killed" else d.terminate()
        d.wait()
    # The servo bus is one program's too - also for a daemon with a state directory of its own (started by hand with
    # other options beside the service). A pseudo-terminal stands in for the serial port: no servo answers on it.
    master, slave = os.openpty()
    on_bus = lambda: [exe, "--port", os.ttyname(slave), "--http", "0", "--https", "-1", "--web", os.path.join(KERN, "web"), "--policies", policies,
                      "--state", tempfile.mkdtemp(prefix="robotd-state-")]
    first = subprocess.Popen(on_bus(), stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, env=env)
    try:
        first.stdout.readline()
        check("http://" in first.stdout.readline(), "a daemon on a serial port has the bus and serves")
        other = subprocess.run(on_bus(), capture_output=True, text=True, env=env, timeout=20)
        check(other.returncode == 1 and "another program has the servo bus" in other.stderr,
              f"a second program on the same servo bus is refused (exit {other.returncode}: {other.stderr.strip().splitlines()[:1]})")
        drive = subprocess.run([exe, "--messfahrt", "--port", os.ttyname(slave), "--id", "1", "--masse", "0.2", "--laenge", "0.1", "--logs", tempfile.mkdtemp(prefix="robotd-messfahrt-")],
                               capture_output=True, text=True, env=env, timeout=20)
        check(drive.returncode != 0 and "another program has the servo bus" in drive.stderr and "systemctl stop kern-robotd" in drive.stderr,
              f"the measuring drive beside the running daemon is refused and says what to stop ({drive.stderr.strip().splitlines()[:1]})")
    finally:
        first.terminate()
        first.wait()
        os.close(master)
        os.close(slave)
    access(exe)
    tailscale_from_the_panel(exe)
    calibration_files(exe)
    guided_calibration(exe)
    print(f"{len(FAILS)} failures")
    return 1 if FAILS else 0


if __name__ == "__main__":
    sys.exit(main())
