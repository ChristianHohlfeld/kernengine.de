"""Check the real tone-map composite on Mesa EGL/GLES. Run with python3 kern/tests/composite_gpu.py."""
import ctypes as ct
from pathlib import Path
import re

import numpy as np
import gtao_gpu as egl


def texture(unit, pixels):
    gl.glActiveTexture(0x84C0 + unit)
    gl.glBindTexture(0x0DE1, names[unit])
    for key in (0x2800, 0x2801):
        gl.glTexParameteri(0x0DE1, key, 0x2600)
    data = np.asarray(pixels, dtype=np.float32)
    gl.glTexImage2D(0x0DE1, 0, 0x881A, 2, 1, 0, 0x1908, 0x1406, ct.c_void_p(data.ctypes.data))


def render(deferred, ao=False, glow=False):
    gl.glUniform1i(loc("uDeferred"), deferred)
    gl.glUniform1i(loc("uAoOn"), ao)
    gl.glUniform1f(loc("uS1"), ct.c_float(.13 if glow else 0))
    gl.glDrawArrays(4, 0, 3)
    out = np.empty((2, 4), dtype=np.float32)
    gl.glReadPixels(0, 0, 2, 1, 0x1908, 0x1406, ct.c_void_p(out.ctypes.data))
    egl.require(gl.glGetError() == 0, "GL error during composite")
    return out[:, :3]


if __name__ == "__main__":
    gl = egl.gl = egl.init()
    root = Path(__file__).resolve().parents[1] / "src/gfx"
    source = (root / "bloom.cpp").read_text()
    shaders = dict(re.findall(r'(\w+) = R"GLSL\((.*?)\)GLSL"', source, re.S))
    header = re.search(r'kHead = "(.*?)";', source)[1].replace('\\n', '\n')
    tone = re.search(r'kGlslToneMap = R"GLSL\((.*?)\)GLSL"', (root / "standard_shader.cpp").read_text(), re.S)[1]
    program = egl.program(shaders["kFullscreenVertex"], header + "uniform float uExposure;\n" + tone + shaders["kCombine"])
    gl.glUseProgram(program)

    def loc(name):
        return gl.glGetUniformLocation(program, name.encode())

    names, fbo = (ct.c_uint * 8)(), ct.c_uint()
    gl.glGenTextures(8, names)
    sky = [.25, .375, .5, 1]
    texture(0, [[0, 0, 0, 1], sky])  # forward colour
    texture(1, [[.3, .2, .1, 1], [0, 0, 0, 1]])
    texture(2, [[1, 1, 1, 1], [0, 0, 0, 1]])
    texture(3, np.zeros((2, 4)))
    texture(4, [[.8, .8, .8, .25], [0, 0, 0, 1]])
    texture(5, [[.35, 1, 0, 1], [1, 1, 0, 1]])
    texture(6, [[.5, 0, 0, 1], [1, 0, 0, 1]])  # surface, background
    texture(7, np.zeros((2, 4)))
    gl.glGenFramebuffers(1, ct.byref(fbo))
    gl.glBindFramebuffer(0x8D40, fbo)
    gl.glFramebufferTexture2D(0x8D40, 0x8CE0, 0x0DE1, names[7], 0)
    gl.glViewport(0, 0, 2, 1)
    for i, key in enumerate(("tScene", "tHdr", "tB1", "tB2", "tAoShare", "tAo", "tDepth")):
        gl.glUniform1i(loc(key), i)
    gl.glUniform2f(loc("uAoScale"), ct.c_float(1), ct.c_float(1))
    gl.glUniform1f(loc("uExposure"), ct.c_float(1))
    gl.glUniform1i(loc("uGrade"), 1)
    base = render(True)
    egl.require(np.all(base[0] > .1), "opaque HDR was lost")
    egl.require(np.all(render(False)[0] == 0), "forward colour was lost")
    egl.require(np.all(render(True, ao=True)[0] < base[0]), "occlusion was lost")
    egl.require(np.all(render(True, glow=True)[0] > base[0]), "bloom was lost")
    texture(0, [[*base[0], 1], sky])
    for ao in (False, True):
        for glow in (False, True):
            new, old = render(True, ao, glow), render(False, ao, glow)
            egl.require(np.all(new[1] == sky[:3]), "sky was tone mapped twice")
            egl.require(np.max(np.abs(new - old)) < 1 / 255, "composites disagree")
    print("Forward and deferred tone mapping agree with and without AO and bloom")
