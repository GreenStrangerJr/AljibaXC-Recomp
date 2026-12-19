#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Regenerates recomp/host/core/gpu/ge_shaders.inc (SPIR-V of the Vulkan
renderer's shaders) after a shader edit, keeping the file's 4 licence lines.

    regen_shaders.py [glslangValidator]      write the header
    regen_shaders.py --check [glslang]       exit 1 if the committed header is stale

Needs glslang (glslangValidator: Vulkan SDK, or a package manager). The
shader list is the one the committed header was made with; a new shader
variant is added here and in the renderer together.
"""

import os
import subprocess
import sys
import tempfile

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
GPU = os.path.join(ROOT, "recomp", "host", "core", "gpu")
OUT = os.path.join(GPU, "ge_shaders.inc")
TOOL = os.path.join(ROOT, "recomp", "host", "core", "tools", "embed_shaders.py")
SHADERS = [
    "kGeVertexShader=ge.vert",
    "kGeRawVertexShader=GE_RAW_VERTICES@ge.vert",
    "kGeCheckVertexShader=GE_RAW_VERTICES,GE_CHECK_DECODE@ge.vert",
    "kGeFragmentShader=ge.frag",
    "kGeFragmentShaderPlain=GE_NO_SPECIALIZATION@ge.frag",
    "kGeFragmentShaderPlainAlphaFree=GE_NO_SPECIALIZATION,GE_NO_ALPHA_TEST@ge.frag",
    "kRotateVertexShader=rotate.vert",
    "kRotateFragmentShader=rotate.frag",
]


def main(argv):
    check = "--check" in argv
    args = [a for a in argv[1:] if a != "--check"]
    glslang = args[0] if args else "glslangValidator"
    with open(OUT, encoding="utf-8", newline="") as f:
        current = f.read()
    licence = "".join(current.splitlines(keepends=True)[:4])
    with tempfile.TemporaryDirectory() as tmp:
        body_path = os.path.join(tmp, "ge_shaders.inc")
        subprocess.run([sys.executable, TOOL, glslang, body_path] + SHADERS,
                       cwd=os.path.join(GPU, "shaders"), check=True, stdout=subprocess.DEVNULL)
        with open(body_path, encoding="utf-8", newline="") as f:
            fresh = licence + f.read()
    if check:
        if fresh != current:
            print("ge_shaders.inc is stale: run tools/claude/regen_shaders.py")
            return 1
        print("ge_shaders.inc matches the shaders")
        return 0
    with open(OUT, "w", encoding="utf-8", newline="") as f:
        f.write(fresh)
    print("ge_shaders.inc " + ("unchanged" if fresh == current else "regenerated"))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
