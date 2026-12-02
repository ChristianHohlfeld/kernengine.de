#!/usr/bin/env python3
"""Import BAM pendulum recordings without guessing missing arm mass or current.

An archive is opened read-only. Source SHA-256, member path, original time origin
and rejected records are retained. The resulting CSV is an observation/command
trace, not a hardware certificate or an automatic training/holdout split.
"""
import argparse
import bisect
import csv
import hashlib
import io
import json
import math
from pathlib import Path, PurePosixPath
import tarfile
import zipfile

MAX_MEMBER = 32 * 1024 * 1024
MAX_SAMPLES = 500_000


def number(x, name):
    if isinstance(x, bool) or not isinstance(x, (int, float)) or not math.isfinite(x):
        raise ValueError(f"{name}: expected finite number")
    return float(x)


def normalize(d, kp_ref, dt, max_gap):
    mass = number(d["mass"], "mass")
    length = number(d["length"], "length")
    if "arm_mass" in d and "arm-mass" in d:
        if number(d["arm_mass"], "arm_mass") != number(d["arm-mass"], "arm-mass"):
            raise ValueError("conflicting arm-mass metadata")
    arm = number(d["arm_mass"] if "arm_mass" in d else d["arm-mass"], "arm mass")
    kp = number(d["kp"], "kp")
    if mass < 0 or arm < 0 or mass + arm <= 0 or length <= 0 or kp <= 0:
        raise ValueError(f"invalid load/gain: tip={mass}, arm={arm}, length={length}, kp={kp}")
    # Same ideal uniform-rod + tip-point-mass geometry as BAM Pendulum.
    total = mass + arm
    com = length if arm == 0 else length * (mass + arm / 2) / total
    inertia = 0.0 if arm == 0 else mass * (length - com)**2 + arm * (length**2 / 12 + (length / 2 - com)**2)
    entries = d["entries"]
    source_stream = "entries"
    voltage_key = "input_volts"
    # HD1910's archive contains processed/idealized entries plus the original
    # asynchronous telemetry. Only the latter supplies synchronized position,
    # command, enable, timestamp and measured terminal voltage.
    if str(d.get("motor","")).lower() in {"hd1910","hd-1910"} and isinstance(d.get("telemetry"),list):
        entries = d["telemetry"]
        source_stream = "telemetry"
        voltage_key = "vin"
    if not isinstance(entries, list) or not 2 <= len(entries) <= MAX_SAMPLES:
        raise ValueError("invalid number of samples")
    rows = []
    timestamp_keys = [key for key in ("timestamp", "time", "t") if all(isinstance(e, dict) and key in e for e in entries)]
    declared_dt = None
    if not timestamp_keys:
        if any(any(key in e for key in ("timestamp","time","t")) for e in entries):
            raise ValueError("partial timestamps")
        declared_dt = number(d["dt"],"declared dt")
        if not 0 < declared_dt <= max_gap:
            raise ValueError("declared dt outside gap limit")
    time_key = timestamp_keys[0] if timestamp_keys else "declared_dt"
    # A declared sampling interval is not a measured per-sample timestamp.
    # Preserve that distinction in the manifest.
    for index,e in enumerate(entries):
        t = number(e[time_key], time_key) if timestamp_keys else index*declared_dt
        target = number(e["goal_position"], "goal_position")
        angle = number(e["position"], "position")
        speed = number(e["speed"], "speed")
        voltage = number(e[voltage_key], voltage_key)
        powered = e["torque_enable"]
        if (type(powered) not in (bool, int, float) or powered not in (0, 1)
                or voltage < 0 or voltage > 1000 or t < 0):
            raise ValueError("invalid power, voltage or timestamp")
        if rows and (t <= rows[-1][0] or t - rows[-1][0] > max_gap):
            raise ValueError("nonmonotonic timestamps or excessive acquisition gap")
        rows.append((t, target, angle, speed, voltage, int(powered)))
    origin = rows[0][0]
    rows = [(r[0] - origin, *r[1:]) for r in rows]
    times = [r[0] for r in rows]
    ticks = math.floor((times[-1] + 1e-10) / dt)
    if not 1 <= ticks < MAX_SAMPLES:
        raise ValueError("recording duration outside grid limits")
    out = []
    for k in range(ticks + 1):
        t = k * dt
        i = min(len(rows)-1, bisect.bisect_right(times, t + 1e-12)-1)
        a = rows[i]
        b = rows[min(i+1, len(rows)-1)]
        fraction = min(1.0, max(0.0, (t-a[0])/(b[0]-a[0]))) if b[0]>a[0] else 0
        # The command and enable flag are discrete. Never interpolate them.
        out.append((t, a[1], a[2]+fraction*(b[2]-a[2]),
                    a[3]+fraction*(b[3]-a[3]), a[4], a[5]))
    metadata = dict(mass=total, arm=com, inertia=inertia, horizontal=1,
                    gain_scale=kp/kp_ref)
    if not all(math.isfinite(x) and abs(x) < 3.4e38 for x in metadata.values()):
        raise ValueError("load outside Float32 range")
    if not all(math.isfinite(x) and abs(x) < 3.4e38 for row in out for x in row):
        raise ValueError("sample outside Float32 range")
    return metadata, out, dict(original_samples=len(entries), source_time_origin=origin,
                              source_tip_mass=mass, source_arm_mass=arm, source_length=length,
                              source_kp=kp, source_vin=d.get("vin"), trajectory=d.get("trajectory"), source_time_key=time_key, source_declared_dt=declared_dt,
                              source_stream=source_stream, source_voltage_key=voltage_key,
                              source_trace_sha256=hashlib.sha256(json.dumps(
                                  [mass,arm,length,kp,rows],separators=(",",":"),allow_nan=False).encode()).hexdigest(),
                              zero_declared_arm_mass=arm==0,
                              positive_source_load_inertia=arm>0,
                              source_motor=d.get("motor"), source_kd=d.get("kd"))


def csv_text(metadata, rows):
    s = io.StringIO(newline="")
    for key, value in metadata.items():
        s.write(f"# {key} {value:.17g}\n")
    w = csv.writer(s, lineterminator="\n")
    w.writerow(("time","target","angle","speed","voltage","enabled"))
    for row in rows:
        w.writerow([f"{v:.17g}" for v in row[:-1]] + [row[-1]])
    return s.getvalue()


def members(path):
    if zipfile.is_zipfile(path):
        with zipfile.ZipFile(path) as a:
            for m in a.infolist():
                if not m.is_dir() and m.filename.lower().endswith(".json"):
                    if m.file_size > MAX_MEMBER:
                        yield m.filename, None
                    else:
                        yield m.filename, a.read(m)
    else:
        with tarfile.open(path, "r:*") as a:
            for m in a:
                if m.isfile() and m.name.lower().endswith(".json"):
                    if m.size > MAX_MEMBER:
                        yield m.name, None
                    else:
                        with a.extractfile(m) as f:
                            yield m.name, f.read()


def digest_file(path):
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1024*1024), b""):
            h.update(chunk)
    return h.hexdigest()


def import_archive(path, output, device, kp_ref, dt, max_gap):
    output.mkdir(parents=True, exist_ok=True)
    records, seen = [], set()
    for name, data in members(path):
        record = {"member": name}
        if data is None:
            records.append(dict(record,status="rejected",reason="member too large"))
            continue
        record["sha256"] = hashlib.sha256(data).hexdigest()
        try:
            d = json.loads(data)
            if not isinstance(d, dict) or not {"entries","mass","length","kp"} <= d.keys():
                continue
            if str(d.get("motor", "")).lower() not in {device, device+"-m288", "hd-1910" if device=="hd1910" else "xl330-m288-t"}:
                raise ValueError("unknown or mismatched motor identity")
            if d.get("aborted") or any(p.upper().startswith("ABORTED") for p in PurePosixPath(name).parts):
                raise ValueError("aborted recording")
            if record["sha256"] in seen:
                records.append(dict(record,status="duplicate"))
                continue
            meta, rows, info = normalize(d, kp_ref, dt, max_gap)
            identity = info["source_trace_sha256"]
            if identity in seen:
                records.append(dict(record,status="duplicate",**info))
                continue
            file = identity+".csv"
            (output/file).write_text(csv_text(meta, rows), encoding="utf-8")
            seen.add(record["sha256"])
            seen.add(identity)
            records.append(dict(record, status="converted", file=file, grid_samples=len(rows), **info))
        except (ValueError, KeyError, TypeError, OverflowError) as e:
            records.append(dict(record,status="rejected",reason=str(e)))
    report = dict(archive=path.name, archive_sha256=digest_file(path), device=device,
                  reference_kp=kp_ref, grid_seconds=dt, max_gap_seconds=max_gap,
                  hardware_release_ready=False, independent_split_verified=False,
                  records=records)
    (output/"manifest.json").write_text(json.dumps(report,indent=2,allow_nan=False)+"\n",encoding="utf-8")
    n=sum(r["status"]=="converted" for r in records)
    print(f"{device}: {n} converted unique files, {len(records)-n} rejected/duplicate")
    from collections import Counter
    print("Rejection reasons:", Counter(r.get("reason") for r in records if r["status"]=="rejected").most_common(10))
    print("Declared zero arm mass:", sum(r.get("zero_declared_arm_mass",False) for r in records))
    print("Source directories:", Counter(str(PurePosixPath(r["member"]).parent) for r in records if r["status"]=="converted").most_common(20))
    return n


def self_test():
    d=dict(mass=.1, length=.2, kp=100, motor="xl330")
    d["arm-mass"]=.03
    d["entries"]=[
        dict(timestamp=.003, goal_position=.5, position=0.,speed=1.,input_volts=5.,torque_enable=True),
        dict(timestamp=.011, goal_position=-.5,position=.008,speed=1.,input_volts=4.9,torque_enable=False),
        dict(timestamp=.023, goal_position=-.5,position=.020,speed=1.,input_volts=4.8,torque_enable=False)]
    meta, rows, info=normalize(d,200,.005,.05)
    assert abs(meta["mass"]-.13)<1e-12
    assert abs(meta["inertia"]+meta["mass"]*meta["arm"]**2-(.1+.03/3)*.2**2)<1e-12
    assert meta["gain_scale"]==.5 and info["source_time_origin"]==.003
    assert len(rows)==5 and rows[1][1]==.5 and rows[1][-1]==1 and rows[2][-1]==0
    assert abs(rows[1][2]-.005)<1e-12
    assert "speed,voltage,enabled" in csv_text(meta,rows)
    for bad in (dict(d,arm_mass=.04), dict(d,entries=[d["entries"][0],d["entries"][0]])):
        try:
            normalize(bad,200,.005,.05)
        except ValueError:
            pass
        else:
            raise AssertionError("invalid input accepted")
    zero=dict(d,**{"arm-mass":0.0})
    m,_,i=normalize(zero,200,.005,.05)
    assert m["inertia"]==0 and i["zero_declared_arm_mass"] and not i["positive_source_load_inertia"]
    hd=dict(d,motor="hd1910",dt=.005)
    hd["telemetry"]=[{**{k:v for k,v in e.items() if k not in ("timestamp","input_volts")},
                       "t":e["timestamp"],"vin":e["input_volts"]} for e in d["entries"]]
    hd["entries"]=[{"position":999}]*7
    m,rr,ii=normalize(hd,32,.005,.05)
    assert ii["source_stream"]=="telemetry" and ii["source_time_key"]=="t"
    assert ii["source_voltage_key"]=="vin" and rr[0][2]==0 and rr[0][4]==5
    assert len(rr)==5 and rr[2][-1]==0
    dropout=dict(d,entries=[dict(e,input_volts=0.0) for e in d["entries"]])
    _, power_rows, _=normalize(dropout,200,.005,.05)
    assert all(row[4]==0 for row in power_rows)
    assert power_rows[0][-1]==1 and power_rows[-1][-1]==0
    for invalid_voltage in (-1.0,1001.0):
        bad=dict(d,entries=[dict(e,input_volts=invalid_voltage) for e in d["entries"]])
        try:
            normalize(bad,200,.005,.05)
        except ValueError:
            pass
        else:
            raise AssertionError("invalid terminal voltage accepted")
    print("BAM importer self-test passed")


if __name__=="__main__":
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("archive",nargs="?",type=Path)
    p.add_argument("--out",type=Path)
    p.add_argument("--device",choices=("xl330","hd1910"))
    p.add_argument("--kp-ref",type=float)
    p.add_argument("--dt",type=float,default=.005)
    p.add_argument("--max-gap",type=float,default=.05)
    p.add_argument("--self-test",action="store_true")
    a=p.parse_args()
    if a.self_test:
        self_test()
    else:
        if not (a.archive and a.out and a.device and a.kp_ref and
                math.isfinite(a.kp_ref) and a.kp_ref>0 and
                0<a.dt<=.1 and a.dt<=a.max_gap<=1):
            p.error("archive, --out, --device, positive --kp-ref and valid grid/gap required")
        if not import_archive(a.archive,a.out,a.device,a.kp_ref,a.dt,a.max_gap):
            raise SystemExit("no valid recordings; inspect manifest.json")
