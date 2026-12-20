#!/usr/bin/env python3
"""P2：把上层内嵌的 GLSL 文本提取出来，做 Vulkan 变换后编译为 SPIR-V。

为什么从 .cpp 提取而不是仓库另存一份 shader：
- C1 要求 src/render 零改动；上层通过 ShaderDesc{GLSL_Text, debugName} 传源码；
- Vulkan 后端按 debugName 找 build/spirv/<debugName>.spv；
- 从源码提取可保证 GL 与 VK 的着色器逻辑逐字一致，避免两份副本漂移。

Vulkan 与 GL 的三处差异在此统一处理：
1. PushBlock（GL 侧 UBO binding=1）→ push_constant 块；
2. sampler2D 补 set/binding（VK 要求显式描述符）；
3. 顶点着色器 gl_Position.z 由 GL 的 [-w,w] 映射到 VK 的 [0,w]。
"""

import argparse
import os
import re
import struct
import subprocess
import sys

# debugName -> (source .cpp, 常量名, 阶段)
SHADERS = [
    ("mesh.vs", "src/render/renderer.cpp", "kMeshVertexShader", "vert"),
    ("mesh.fs", "src/render/renderer.cpp", "kMeshFragmentShader", "frag"),
    ("sprite.vs", "src/render/renderer.cpp", "kSpriteVertexShader", "vert"),
    ("sprite.fs", "src/render/renderer.cpp", "kSpriteFragmentShader", "frag"),
    ("post.vs", "src/render/post_process.cpp", "kFullscreenVertexShader", "vert"),
    ("pipeline.post.bright", "src/render/post_process.cpp", "kBrightFragmentShader", "frag"),
    ("pipeline.post.blur", "src/render/post_process.cpp", "kBlurFragmentShader", "frag"),
    ("pipeline.post.tonemap", "src/render/post_process.cpp", "kTonemapFragmentShader", "frag"),
    ("pipeline.post.bloomadd", "src/render/post_process.cpp", "kBloomAddFragmentShader", "frag"),
    ("pipeline.post.fxaa", "src/render/post_process.cpp", "kFxaaFragmentShader", "frag"),
]

SPIRV_MAGIC = 0x07230203


def extract_cpp(root, path):
    full = os.path.join(root, path)
    with open(full, "r", encoding="utf-8-sig") as handle:
        return handle.read()


def extract_literal(text, name):
    pattern = re.compile(
        r"constexpr\s+char\s+" + re.escape(name) + r"\[\]\s*=\s*R\"\((.*?)\)\";", re.S
    )
    match = pattern.search(text)
    if match is None:
        raise RuntimeError("未找到内嵌着色器常量: " + name)
    return match.group(1)


def add_stage_locations(glsl):
    """SPIR-V 要求跨阶段 in/out 显式 location；GL 版本靠名字匹配。

    顶点 out 与片元 in 的声明顺序一致（本仓库 9 个着色器均如此），
    因此按声明顺序编号即可让两侧对上。
    """
    counter = {"in": 0, "out": 0}

    def replace(match):
        qualifier, type_name, name = match.group(1), match.group(2), match.group(3)
        location = counter[qualifier]
        counter[qualifier] += 1
        return "layout(location = %d) %s %s %s;" % (location, qualifier, type_name, name)

    return re.sub(
        r"(?m)^(in|out)\s+(vec[234]|float|mat[234]|int)\s+(\w+);",
        replace,
        glsl,
    )


def to_vulkan(glsl, stage, debug_name=""):
    # 1) Vulkan 语义的 GLSL 不需要 profile 说明。
    glsl = glsl.replace("#version 460 core", "#version 460")
    glsl = add_stage_locations(glsl)
    # 2) 逐 draw 常量：GL 用 UBO binding=1，VK 用 push constants。
    glsl = glsl.replace(
        "layout(std140, binding = 1) uniform PushBlock",
        "layout(push_constant) uniform PushBlock",
    )
    # 3) 帧常量 UBO：显式 set/binding。
    glsl = glsl.replace(
        "layout(std140, binding = 0) uniform FrameBlock",
        "layout(set = 0, binding = 0, std140) uniform FrameBlock",
    )
    # 4) 纹理采样器：显式 set/binding。
    glsl = glsl.replace(
        "uniform sampler2D uTex;",
        "layout(set = 0, binding = 2) uniform sampler2D uTex;",
    )
    # 5) GL clip z [-w,w] → VK clip z [0,w]。
    if stage == "vert":
        glsl, count = re.subn(
            r"(gl_Position\s*=\s*[^;]+;)",
            r"\1\n  gl_Position.z = (gl_Position.z + gl_Position.w) * 0.5;",
            glsl,
        )
        if count == 0:
            raise RuntimeError("顶点着色器未找到 gl_Position 赋值，无法做 VK 深度映射")
    # 6) 全屏后处理 pass 的纹理是“离屏渲染目标”，VK 的负高度视口使
    #    采样 v 与 GL 相反；这里只为 post.* 片元着色器翻转 v，让
    #    bright/tonemap/bloomAdd/FXAA 之间的 load 与 sample 方向一致。
    #    （精灵/网格采样的是上传纹理，行序已按 GL 约定排列，不能翻。）
    if stage == "frag" and debug_name.startswith("pipeline.post."):
        head, separator, body = glsl.partition("void main() {")
        if separator == "":
            raise RuntimeError("后处理片元着色器未找到 main()，无法翻转 v")
        body = body.replace("vUv", "uv")
        glsl = head + separator + "\n  vec2 uv = vec2(vUv.x, 1.0 - vUv.y);" + body
    return glsl


def find_glslang(explicit):
    if explicit:
        return explicit
    sdk = os.environ.get("VULKAN_SDK", "")
    if sdk:
        candidate = os.path.join(sdk, "Bin", "glslangValidator.exe")
        if os.path.isfile(candidate):
            return candidate
        candidate = os.path.join(sdk, "bin", "glslangValidator")
        if os.path.isfile(candidate):
            return candidate
    for name in ("glslangValidator.exe", "glslangValidator"):
        for directory in os.environ.get("PATH", "").split(os.pathsep):
            candidate = os.path.join(directory, name)
            if os.path.isfile(candidate):
                return candidate
    raise RuntimeError("找不到 glslangValidator（可用 --glslang 指定）")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--root", default=os.getcwd())
    parser.add_argument("--out", default=os.path.join("build", "spirv"))
    parser.add_argument("--glslang", default=None)
    args = parser.parse_args()

    root = os.path.abspath(args.root)
    out_dir = os.path.abspath(args.out)
    src_dir = os.path.join(out_dir, "src")
    os.makedirs(src_dir, exist_ok=True)

    glslang = find_glslang(args.glslang)
    cache = {}
    failures = 0
    for debug_name, cpp_path, constant, stage in SHADERS:
        if cpp_path not in cache:
            cache[cpp_path] = extract_cpp(root, cpp_path)
        glsl = to_vulkan(extract_literal(cache[cpp_path], constant), stage, debug_name)
        stage_path = os.path.join(src_dir, debug_name + "." + stage)
        with open(stage_path, "w", encoding="utf-8", newline="\n") as handle:
            handle.write(glsl)
        spv_path = os.path.join(out_dir, debug_name + ".spv")
        command = [
            glslang,
            "-V",
            "--target-env",
            "vulkan1.2",
            "-o",
            spv_path,
            stage_path,
        ]
        result = subprocess.run(command, capture_output=True, text=True)
        if result.returncode != 0:
            failures += 1
            sys.stderr.write(
                "stratum/spirv: %s 编译失败\n%s%s\n"
                % (debug_name, result.stdout, result.stderr)
            )
            continue
        with open(spv_path, "rb") as handle:
            header = handle.read(4)
        if len(header) != 4 or struct.unpack("<I", header)[0] != SPIRV_MAGIC:
            failures += 1
            sys.stderr.write("stratum/spirv: %s 输出不是 SPIR-V\n" % debug_name)
            continue
        print("stratum/spirv: %-24s -> %s" % (debug_name, os.path.relpath(spv_path, root)))

    if failures:
        return 1
    print("stratum/spirv: OK (%d shaders)" % len(SHADERS))
    return 0


if __name__ == "__main__":
    sys.exit(main())
