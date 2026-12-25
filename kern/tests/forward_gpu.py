"""Render the production forward shader into floating-point targets with Mesa EGL/GLES.

Run from anywhere with python3 kern/tests/forward_gpu.py (C++20 compiler and NumPy).
"""
import ctypes as ct
import os
from pathlib import Path
import subprocess
import tempfile

import numpy as np

import gtao_gpu as egl
from gtao_gpu import require


def standard_program():
    # Build exactly the source the engine sends to WebGL, including all shared functions.
    root = Path(__file__).resolve().parents[1]
    with tempfile.TemporaryDirectory() as work:
        main = Path(work) / "main.cpp"
        main.write_text(r'''
#include <fstream>
#include "kern/gfx/shader.h"
int main() {
  const auto s = kern::build_standard_shader({});
  std::ofstream("standard.vert") << s.vertex;
  std::ofstream("standard.frag") << s.fragment;
}
''')
        subprocess.run([os.environ.get("CXX", "c++"), "-std=c++20", "-I", root / "include",
                        main, root / "src/gfx/standard_shader.cpp", "-o", "emit"], cwd=work, check=True)
        subprocess.run(["./emit"], cwd=work, check=True)
        return egl.program(*[(Path(work) / ("standard." + suffix)).read_text() for suffix in ("vert", "frag")])


def setup(p, size):
    fbo, buffers = ct.c_uint(), (ct.c_uint * 3)()
    gl.glGenFramebuffers(1, ct.byref(fbo))
    gl.glBindFramebuffer(0x8D40, fbo)
    gl.glGenTextures(3, buffers)
    for i, t in enumerate(buffers):
        gl.glBindTexture(0x0DE1, t)
        gl.glTexStorage2D(0x0DE1, 1, 0x8814, size, size)  # RGBA32F for readback
        gl.glFramebufferTexture2D(0x8D40, 0x8CE0 + i, 0x0DE1, t, 0)
    gl.glBindTexture(0x0DE1, 0)
    gl.glDrawBuffers(3, (ct.c_uint * 3)(0x8CE0, 0x8CE1, 0x8CE2))
    require(gl.glCheckFramebufferStatus(0x8D40) == 0x8CD5, "Three float targets unavailable")
    gl.glViewport(0, 0, size, size)
    gl.glUseProgram(p)
    pos = (ct.c_float * 9)(-1, -1, 0, 3, -1, 0, -1, 3, 0)
    buf = ct.c_uint()
    gl.glGenBuffers(1, ct.byref(buf))
    gl.glBindBuffer(0x8892, buf)
    gl.glBufferData(0x8892, ct.sizeof(pos), pos, 0x88E4)
    gl.glVertexAttribPointer(0, 3, 0x1406, 0, 0, None)
    gl.glEnableVertexAttribArray(0)
    identity = np.eye(4, dtype=np.float32)
    gl.glUniformMatrix4fv(gl.glGetUniformLocation(p, b"uViewProjection"), 1, 0, ct.c_void_p(identity.ctypes.data))
    for base, dims in ((4, 4), (9, 3)):
        for i in range(dims):
            gl.glVertexAttrib4f(base + i, *map(ct.c_float, identity[i]))
    for i in (2, 8):
        gl.glVertexAttrib4f(i, *map(ct.c_float, [1, 1, 1, 1]))
    gl.glVertexAttrib3f(1, *map(ct.c_float, [0, 0, 1]))


def test(p):
    size = 65
    setup(p, size)

    def put(name, *values):
        loc = gl.glGetUniformLocation(p, name.encode())
        require(loc >= 0, name)
        if len(values) == 1 and isinstance(values[0], int):
            gl.glUniform1i(loc, values[0])
        else:
            getattr(gl, f"glUniform{len(values)}f")(loc, *map(ct.c_float, values))

    def draw(target=1):
        gl.glDrawArrays(4, 0, 3)
        gl.glReadBuffer(0x8CE0 + target)
        pixels = np.empty((size, size, 4), dtype=np.float32)
        gl.glReadPixels(0, 0, size, size, 0x1908, 0x1406, ct.c_void_p(pixels.ctypes.data))
        require(gl.glGetError() == 0 and np.isfinite(pixels).all(), "Invalid GL state or non-finite pixel")
        return pixels[size // 2, size // 2, :3]

    put("uSunShadowMap", 1)
    put("uLinearColor", 1)
    put("uEye", 0, 0, 3)
    put("uSunDirection", 0, 0, 1)
    put("uExposure", 1.0)
    put("uAoOut", 1)
    put("uEnvIntensity", 1.0)
    for key in ("uEnvGround", "uEnvHorizon", "uEnvZenith"):
        put(key, 1, 1, 1)
    put("uMaterial", 1, 1, 1, 1)
    for metal in (0, 0.5, 1):
        for rough in (0.0, 0.25, 0.5, 0.8, 1.0):
            put("uPbr", rough, metal)
            white = draw()
            require(np.allclose(white, 1, atol=0.005), f"White furnace {metal} {rough}: {white}")
    require(np.allclose(draw(2), 1, atol=0.005), "Environment should be occluded")
    put("uEnvIntensity", 0.0)
    put("uMaterial", 0.8, 0.25, 0.05, 1)
    put("uPbr", 0.45, 0.8)
    put("uSunColor", 1, 1, 1)
    sun = draw()
    require(sun[0] > sun[1] > sun[2] > 0, "Metal tint missing")
    require(np.allclose(draw(2), 0), "Direct light must bypass AO")
    put("uSunColor", 0, 0, 0)
    put("uPointLightCount", 1)
    put("uPointPosRange[0]", 0, 0, 1, 2)
    put("uPointColorIntensity[0]", 1, 1, 1, 1 / (0.12 * np.pi * 0.75**2 / 1.25))
    require(np.allclose(draw(), sun, rtol=0.001), "Inconsistent local and solar BRDF")
    for pos in [(0, 0, 2), (0, 0, -1), (0, 0, 0)]:
        put("uPointPosRange[0]", *pos, 2)
        require(np.allclose(draw(), 0), f"Unexpected light at {pos}")
    put("uUnlit", 1)
    put("uSunColor", 100, 100, 100)
    put("uEmissive", 1, 0, 0)
    require(np.allclose(draw(), [1.8, 0.25, 0.05], atol=0.002), "Unlit emissive changed")
    print("Forward GLES passed: furnace, AO split, metal tint, sun/point parity, range, unlit emission")


if __name__ == "__main__":
    gl = egl.gl = egl.init()
    test(standard_program())
