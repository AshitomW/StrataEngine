#!/usr/bin/env python3
"""Transform Vulkan GLSL shaders -> SPIR-V -> validated WGSL + binding map."""

import os
import re
import subprocess
import sys
import tempfile

DEPTH_TEXTURE_NAMES = {
    "uDepthTex",
    "uSceneDepth",
    "uOpaqueDepth",
    "uShadowAtlas",
    "uPrevDepth",
    "uCurrDepth",
}

SAMPLER_DIM_MAP = {
    "sampler2D": ("texture2D", "2d"),
    "sampler2DArray": ("texture2DArray", "2d_array"),
    "sampler3D": ("texture3D", "3d"),
    "samplerCube": ("textureCube", "cube"),
}

IMAGE_DIM_MAP = {
    "image2D": "2d",
    "image2DArray": "2d_array",
    "image3D": "3d",
}

STORAGE_FMT_MAP = {
    "rgba16f": "rgba16f",
    "rgba8": "rgba8",
    "r16f": "r16f",
    "rg16f": "rg16f",
    "r32f": "r32f",
    "rgba32f": "rgba32f",
}


def transform_glsl(src: str, is_comp: bool, is_vert: bool):
    map_lines = []
    samplers = {}  # name -> (sampler_type, tex_type, set_idx, binding_idx, samp_binding)

    # 1. Parse and collect UBOs
    for m in re.finditer(
        r"layout\s*\(\s*set\s*=\s*(\d+)\s*,\s*binding\s*=\s*(\d+)\s*\)\s*uniform\s+(\w+)\s*\{",
        src,
    ):
        set_idx, binding = int(m.group(1)), int(m.group(2))
        map_lines.append(f"ubo {set_idx} {binding} {binding}")

    # 2. Parse and collect SSBOs
    for m in re.finditer(
        r"layout\s*\([^)]*\bset\s*=\s*(\d+)\s*,\s*binding\s*=\s*(\d+)\s*\)\s*(readonly\s+|writeonly\s+)?buffer\s+(\w+)\s*\{",
        src,
    ):
        set_idx, binding = int(m.group(1)), int(m.group(2))
        qual = (m.group(3) or "").strip()
        is_ro = 1 if qual == "readonly" else 0
        map_lines.append(f"ssbo {set_idx} {binding} {binding} {is_ro}")

    # 3. Split combined image-samplers into separate texture + sampler bindings
    def replace_sampler_decl(m):
        set_idx = int(m.group(1))
        binding = int(m.group(2))
        stype = m.group(3)
        name = m.group(4)
        tex_type, dim = SAMPLER_DIM_MAP[stype]
        samp_binding = 16 + binding
        is_depth = 1 if name in DEPTH_TEXTURE_NAMES else 0
        samplers[name] = (stype, tex_type, set_idx, binding, samp_binding)
        map_lines.append(f"tex {set_idx} {binding} {samp_binding} {binding} {dim} {is_depth}")
        return (
            f"layout(set = {set_idx}, binding = {binding}) uniform {tex_type} {name}_tex;\n"
            f"layout(set = {set_idx}, binding = {samp_binding}) uniform sampler {name}_samp;"
        )

    src = re.sub(
        r"layout\s*\(\s*set\s*=\s*(\d+)\s*,\s*binding\s*=\s*(\d+)\s*\)\s*uniform\s+(sampler2DArray|sampler2D|sampler3D|samplerCube)\s+(\w+)\s*;",
        replace_sampler_decl,
        src,
    )

    # 4. Collect storage images
    for m in re.finditer(
        r"layout\s*\(\s*set\s*=\s*(\d+)\s*,\s*binding\s*=\s*(\d+)\s*,\s*(\w+)\s*\)\s*uniform\s+(readonly\s+|writeonly\s+)?(image2DArray|image2D|image3D)\s+(\w+)\s*;",
        src,
    ):
        set_idx = int(m.group(1))
        binding = int(m.group(2))
        fmt_raw = m.group(3)
        qual = (m.group(4) or "writeonly").strip()
        itype = m.group(5)
        dim = IMAGE_DIM_MAP[itype]
        fmt = STORAGE_FMT_MAP.get(fmt_raw, fmt_raw)
        access = "read" if qual == "readonly" else "write"
        map_lines.append(f"storage_tex {set_idx} {binding} {binding} {dim} {fmt} {access}")

    # 5. Rewrite sampling / size / fetch calls to construct combined sampler inline
    if samplers:
        names_pat = "|".join(re.escape(n) for n in sorted(samplers.keys(), key=len, reverse=True))
        call_re = re.compile(
            rf"\b(texture|textureLod|textureGrad|texelFetch|textureSize)\s*\(\s*({names_pat})\s*(?=[,)])"
        )

        def replace_call(m):
            fn = m.group(1)
            name = m.group(2)
            stype = samplers[name][0]
            return f"{fn}({stype}({name}_tex, {name}_samp)"

        src = call_re.sub(replace_call, src)

    # 6. Lower push constants to a dynamic uniform buffer binding
    pc_set = 1 if is_comp else 3
    pc_re = re.compile(r"layout\s*\(\s*push_constant\s*\)\s*uniform\s+(\w+)\s*\{")
    if pc_re.search(src):
        src = pc_re.sub(rf"layout(set = {pc_set}, binding = 0) uniform \1 {{", src, count=1)
        map_lines.append(f"pc {pc_set} 0")

    # Note: naga automatically flips gl_Position.y when converting Vulkan SPIR-V -> WGSL.
    _ = is_vert

    return src, map_lines


def main():
    args = sys.argv[1:]
    is_vert = False
    if "--vert" in args:
        is_vert = True
        args.remove("--vert")

    if len(args) != 5:
        print("Usage: gen_wgsl.py <glslc> <naga> <in.glsl> <out.wgsl> <out.wgsl.map> [--vert]", file=sys.stderr)
        sys.exit(2)

    glslc, naga, in_glsl, out_wgsl, out_map = args
    ext = os.path.splitext(in_glsl)[1].lower()
    is_comp = (ext == ".comp")
    if ext == ".vert":
        is_vert = True

    with open(in_glsl, "r", encoding="utf-8") as f:
        src = f.read()

    transformed, map_lines = transform_glsl(src, is_comp=is_comp, is_vert=is_vert)

    os.makedirs(os.path.dirname(os.path.abspath(out_wgsl)), exist_ok=True)
    os.makedirs(os.path.dirname(os.path.abspath(out_map)), exist_ok=True)

    with tempfile.TemporaryDirectory() as td:
        tmp_glsl = os.path.join(td, os.path.basename(in_glsl))
        tmp_spv = os.path.join(td, os.path.basename(in_glsl) + ".spv")
        with open(tmp_glsl, "w", encoding="utf-8") as f:
            f.write(transformed)

        res = subprocess.run(
            [glslc, "--target-env=vulkan1.1", tmp_glsl, "-o", tmp_spv],
            capture_output=True,
            text=True,
        )
        if res.returncode != 0:
            print(f"[gen_wgsl] glslc failed for {in_glsl}:\n{res.stderr}", file=sys.stderr)
            print("--- Transformed GLSL snippet ---", file=sys.stderr)
            print(transformed[:2000], file=sys.stderr)
            sys.exit(res.returncode)

        res = subprocess.run(
            [naga, tmp_spv, out_wgsl],
            capture_output=True,
            text=True,
        )
        if res.returncode != 0:
            print(f"[gen_wgsl] naga SPIR-V->WGSL failed for {in_glsl}:\n{res.stderr}", file=sys.stderr)
            sys.exit(res.returncode)

        # Validate generated WGSL
        res = subprocess.run(
            [naga, out_wgsl],
            capture_output=True,
            text=True,
        )
        if res.returncode != 0:
            print(f"[gen_wgsl] naga validation failed for {out_wgsl}:\n{res.stderr}", file=sys.stderr)
            sys.exit(res.returncode)

    with open(out_map, "w", encoding="utf-8") as f:
        for line in map_lines:
            f.write(line + "\n")


if __name__ == "__main__":
    main()
