"""Run the production GTAO shaders on planes and a depth edge (Linux, Mesa EGL/GLES, NumPy).
Run with python3 kern/tests/gtao_gpu.py. No window, assets or engine build required.
"""
import ctypes as ct
import math
import os
from pathlib import Path
import re

import numpy as np


def require(condition, message):
    if not condition:
        raise RuntimeError(message)


def pointer(function, *args):
    function.restype = ct.c_void_p
    return ct.c_void_p(function(*args))


def init():
    os.environ.setdefault("EGL_PLATFORM", "surfaceless")
    egl = ct.CDLL("libEGL.so.1")
    display = pointer(egl.eglGetDisplay, 0)
    require(egl.eglInitialize(display, None, None), "EGL initialization failed")
    config, count = ct.c_void_p(), ct.c_int()
    attrs = (ct.c_int * 5)(0x3033, 1, 0x3040, 64, 0x3038)  # pbuffer, OpenGL ES 3
    require(egl.eglChooseConfig(display, attrs, ct.byref(config), 1, ct.byref(count))
            and count.value, "No GLES 3 EGL configuration")
    context = pointer(egl.eglCreateContext, display, config, None, (ct.c_int * 3)(0x3098, 3, 0x3038))
    require(context and egl.eglMakeCurrent(display, None, None, context), "No surfaceless context")
    return ct.CDLL("libGLESv2.so.2")


def program(vertex, fragment):
    p = gl.glCreateProgram()
    status, log = ct.c_int(), ct.create_string_buffer(4096)
    for kind, source in ((0x8B31, vertex), (0x8B30, fragment)):
        shader = gl.glCreateShader(kind)
        gl.glShaderSource(shader, 1, ct.byref(ct.c_char_p(source.encode())), None)
        gl.glCompileShader(shader)
        gl.glGetShaderiv(shader, 0x8B81, ct.byref(status))
        gl.glGetShaderInfoLog(shader, len(log), None, log)
        require(status.value, log.value)
        gl.glAttachShader(p, shader)
        gl.glDeleteShader(shader)
    gl.glLinkProgram(p)
    gl.glGetProgramiv(p, 0x8B82, ct.byref(status))
    gl.glGetProgramInfoLog(p, len(log), None, log)
    require(status.value, log.value)
    return p


def check(width, height, half, quality):
    w, h = ((width + 1) // 2, (height + 1) // 2) if half else (width, height)
    textures, fbo = (ct.c_uint * 3)(), ct.c_uint()
    gl.glGenTextures(3, textures)
    depth, raw, filtered = textures
    for tex in textures:
        gl.glBindTexture(0x0DE1, tex)
        for key in (0x2800, 0x2801):
            gl.glTexParameteri(0x0DE1, key, 0x2600)  # nearest
        if tex == depth:
            gl.glTexStorage2D(0x0DE1, 1, 0x81A6, width, height)  # depth24
        else:
            gl.glTexStorage2D(0x0DE1, 1, 0x822F, w, h)  # RG16F
    gl.glGenFramebuffers(1, ct.byref(fbo))
    gl.glBindFramebuffer(0x8D40, fbo)
    gl.glViewport(0, 0, w, h)

    near, far = 0.05, 6000.0
    sy = 1 / math.tan(math.radians(30))
    sx = sy * height / width
    a, b = (far + near) / (near - far), 2 * near * far / (near - far)
    gl.glUseProgram(main)
    for key, values in ((b"uFullSize", (width, height)), (b"uAoSize", (w, h)),
                        (b"uProj", (sx, sy, a, b)), (b"uRadius", (0.8,)), (b"uPower", (2.2,))):
        uniform = getattr(gl, f"glUniform{len(values)}f")
        uniform(gl.glGetUniformLocation(main, key), *map(ct.c_float, values))
    gl.glUniform1i(gl.glGetUniformLocation(main, b"uSlices"), (1, 2, 3, 9)[quality])
    gl.glUniform1i(gl.glGetUniformLocation(main, b"uSteps"), (2, 2, 3, 3)[quality])

    def render(inverse_distance):
        data = np.rint((1 - a + b * inverse_distance) * 0.5 * 0xffffffff).astype(np.uint32)
        gl.glBindTexture(0x0DE1, depth)
        gl.glTexSubImage2D(0x0DE1, 0, 0, 0, width, height, 0x1902, 0x1405, ct.c_void_p(data.ctypes.data))
        for shader, source, dest in ((main, depth, raw), (denoise, raw, filtered)):
            gl.glFramebufferTexture2D(0x8D40, 0x8CE0, 0x0DE1, dest, 0)
            require(gl.glCheckFramebufferStatus(0x8D40) == 0x8CD5, "Incomplete RG16F framebuffer")
            gl.glBindTexture(0x0DE1, source)
            gl.glUseProgram(shader)
            gl.glDrawArrays(4, 0, 3)
        rgba = np.empty((h, w, 4), dtype=np.float32)
        gl.glReadPixels(0, 0, w, h, 0x1908, 0x1406, ct.c_void_p(rgba.ctypes.data))
        error = gl.glGetError()
        require(not error and np.isfinite(rgba).all(), f"Invalid readback, GL error {error:#x}")
        return rgba[:, :, 0]

    # A tilted plane must stay clear in every row and column, including the viewport border.
    y, x = np.ogrid[:height, :width]
    plane = render((1 + 0.19 * ((x + 0.5) * 2 / width - 1) / sx
                    + 0.63 * ((y + 0.5) * 2 / height - 1) / sy) / 5)
    clear = min(plane.mean(0).min(), plane.mean(1).min())
    # A 30 cm step must occlude the farther plane and leave the nearer plane clear.
    distance = np.full((height, width), 5.0)
    distance[:, width // 2:] = 4.7
    edge = render(1 / distance)[h // 3:2 * h // 3]
    behind = edge[:, w // 2 - 5:w // 2 - 1].mean()
    front = edge[:, w // 2 + 2:w // 2 + 8].mean()
    gl.glDeleteFramebuffers(1, ct.byref(fbo))
    gl.glDeleteTextures(3, textures)
    print(f"{width}x{height} half={half} q={quality} clear={clear:.4f} behind={behind:.4f} front={front:.4f}")
    return clear > 0.95 and behind < 0.86 and front > 0.95


if __name__ == "__main__":
    gl = init()
    source = (Path(__file__).resolve().parents[1] / "src/gfx/gtao.cpp").read_text()
    shaders = dict(re.findall(r'(\w+) = R"GLSL\((.*?)\)GLSL"', source, re.S))
    main = program(shaders["kFullscreenVertex"], shaders["kMain"])
    denoise = program(shaders["kFullscreenVertex"], shaders["kDenoise"])
    results = [check(w, h, half, q) for w, h in ((705, 1240), (1281, 721), (512, 2049))
               for half, q in ((True, 0), (True, 1), (False, 2), (True, 3))]
    require(all(results), f"GTAO passed {sum(results)}/{len(results)} cases")
