#!/usr/bin/env python3
"""A walking network that presses one joint into its stop: the same file for both simulators.

    python3 -I tools/referenz/anschlag_netz.py VELSTAND_ONNX OUT_ONNX [JOINT [ACTION]]

Copies the policy and changes one output of its last layer: action JOINT (the policy's order,
default 5: neck_pitch) is the constant ACTION (default 0.85, a goal of 1.2 rad - the stop is at
1.047 rad), whatever the observation. Every other output is the policy's own. Only numbers of the
last layer change (its weights for that output become 0, its bias ACTION); the file keeps its length
and everything else.

What for (kern/docs/referenzvergleich.md, "Gelenkanschlag"): a servo that presses its joint into the
stop must be held by the stop alone. In Pollen's simulator the robot then stands as before; a
simulator that lets the floor take part of that push creeps. Needs only the standard library.
"""
import struct
import sys


def varint(b, i):
    r = s = 0
    while True:
        x = b[i]
        i += 1
        r |= (x & 0x7F) << s
        s += 7
        if x < 0x80:
            return r, i


def fields(b, start, end):
    """The protobuf fields in b[start:end]: (number, wire type, value or (start, end) of its bytes)."""
    i, out = start, []
    while i < end:
        k, i = varint(b, i)
        f, t = k >> 3, k & 7
        if t == 0:
            v, i = varint(b, i)
        elif t == 1:
            v, i = (i, i + 8), i + 8
        elif t == 5:
            v, i = (i, i + 4), i + 4
        elif t == 2:
            n, i = varint(b, i)
            v, i = (i, i + n), i + n
        else:
            raise ValueError("protobuf wire type %d" % t)
        out.append((f, t, v))
    return out


def main(argv):
    if len(argv) < 3 or len(argv) > 5:
        print(__doc__)
        return 2
    joint = int(argv[3]) if len(argv) > 3 else 5
    action = float(argv[4]) if len(argv) > 4 else 0.85
    b = bytearray(open(argv[1], "rb").read())
    graph = next(v for f, t, v in fields(b, 0, len(b)) if f == 7 and t == 2)
    inits, last = {}, None
    for f, t, v in fields(b, *graph):
        if f == 5 and t == 2:      # an initializer: dims (1), name (8), raw_data (9)
            dims, name, raw = [], "", None
            for ff, tt, vv in fields(b, *v):
                if ff == 1 and tt == 2:
                    j = vv[0]
                    while j < vv[1]:
                        x, j = varint(b, j)
                        dims.append(x)
                elif ff == 1:
                    dims.append(vv)
                elif ff == 8:
                    name = bytes(b[vv[0]:vv[1]]).decode()
                elif ff == 9:
                    raw = vv
            inits[name] = (dims, raw)
        elif f == 1 and t == 2:    # a node: inputs (1), op_type (4)
            ins, op = [], ""
            for ff, tt, vv in fields(b, *v):
                if ff == 1:
                    ins.append(bytes(b[vv[0]:vv[1]]).decode())
                elif ff == 4:
                    op = bytes(b[vv[0]:vv[1]]).decode()
            if op == "Gemm":
                last = ins
    if last is None or len(last) != 3:
        print("the network has no last Gemm layer with weights and a bias")
        return 1
    (wdims, wraw), (bdims, braw) = inits[last[1]], inits[last[2]]
    if wraw is None or braw is None or len(wdims) != 2 or bdims != [wdims[0]] or not 0 <= joint < wdims[0]:
        print(f"the last layer is not as expected: weights {wdims}, bias {bdims}")
        return 1
    rows, cols = wdims
    assert wraw[1] - wraw[0] == 4 * rows * cols and braw[1] - braw[0] == 4 * rows
    start = wraw[0] + 4 * cols * joint          # (the exported actor's Gemm: one row of weights per output)
    b[start:start + 4 * cols] = bytes(4 * cols)
    b[braw[0] + 4 * joint:braw[0] + 4 * joint + 4] = struct.pack("<f", action)
    with open(argv[2], "wb") as f:
        f.write(b)
    print(f"{argv[2]}: action {joint} of {rows} is {struct.unpack('<f', struct.pack('<f', action))[0]:.9g}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
