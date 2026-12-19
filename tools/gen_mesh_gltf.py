"""生成 P0 场景网格 assets/mesh01.gltf。

网格：64x40 高度场，5120 个三角形，按 z 切成 2 个 primitive（2 个材质），
缓冲区以 base64 内嵌，保证单文件、无外部 .bin 依赖。
"""
import base64
import json
import math
import struct
from pathlib import Path

X_SEGMENTS = 64
Z_SEGMENTS = 40
X_MIN, X_MAX = -10.0, 10.0
Z_MIN, Z_MAX = -8.0, 8.0


def height(x: float, z: float) -> float:
    return (
        0.55 * math.sin(0.55 * x) * math.cos(0.42 * z)
        + 0.18 * math.sin(1.7 * x + 0.6 * z)
        + 0.08 * math.cos(2.3 * z)
    )


def normal(x: float, z: float):
    dx = (
        0.55 * 0.55 * math.cos(0.55 * x) * math.cos(0.42 * z)
        + 0.18 * 1.7 * math.cos(1.7 * x + 0.6 * z)
    )
    dz = (
        -0.55 * 0.42 * math.sin(0.55 * x) * math.sin(0.42 * z)
        + 0.18 * 0.6 * math.cos(1.7 * x + 0.6 * z)
        - 0.08 * 2.3 * math.sin(2.3 * z)
    )
    length = math.sqrt(dx * dx + 1.0 + dz * dz)
    return (-dx / length, 1.0 / length, -dz / length)


def grid_point(i: int, j: int):
    x = X_MIN + (X_MAX - X_MIN) * i / X_SEGMENTS
    z = Z_MIN + (Z_MAX - Z_MIN) * j / Z_SEGMENTS
    return x, height(x, z), z


def build_primitive(material_index: int, south_half: bool):
    vertices = []
    indices = []
    lookup = {}

    def vertex_id(i: int, j: int):
        key = (i, j)
        if key not in lookup:
            x, y, z = grid_point(i, j)
            u = (x - X_MIN) / (X_MAX - X_MIN)
            v = (z - Z_MIN) / (Z_MAX - Z_MIN)
            nx, ny, nz = normal(x, z)
            lookup[key] = len(vertices)
            vertices.append((x, y, z, nx, ny, nz, u, v))
        return lookup[key]

    for j in range(Z_SEGMENTS):
        z_center = Z_MIN + (Z_MAX - Z_MIN) * (j + 0.5) / Z_SEGMENTS
        if (z_center >= 0.0) != south_half:
            continue
        for i in range(X_SEGMENTS):
            i00 = vertex_id(i, j)
            i10 = vertex_id(i + 1, j)
            i01 = vertex_id(i, j + 1)
            i11 = vertex_id(i + 1, j + 1)
            indices.extend((i00, i01, i11, i00, i11, i10))
    return vertices, indices


def pack_floats(values):
    return struct.pack("<%df" % len(values), *values)


def main():
    root = Path(__file__).resolve().parent.parent
    output = root / "assets" / "mesh01.gltf"

    primitives = []
    blobs = []
    buffer_views = []
    accessors = []

    def add_accessor(data: bytes, component_type: int, count: int, accessor_type: str, with_bounds=False,
                     min_value=None, max_value=None):
        offset = sum(len(b) for b in blobs)
        # 4 字节对齐，满足 glTF accessor 约束。
        if offset % 4 != 0:
            pad = 4 - (offset % 4)
            blobs.append(b"\x00" * pad)
            offset += pad
        blobs.append(data)
        buffer_views.append({"buffer": 0, "byteOffset": offset, "byteLength": len(data)})
        accessor = {
            "bufferView": len(buffer_views) - 1,
            "componentType": component_type,
            "count": count,
            "type": accessor_type,
        }
        if with_bounds:
            accessor["min"] = min_value
            accessor["max"] = max_value
        accessors.append(accessor)
        return len(accessors) - 1

    for material_index, south_half in ((0, False), (1, True)):
        vertices, indices = build_primitive(material_index, south_half)
        positions = []
        normals = []
        uvs = []
        for v in vertices:
            positions.extend(v[0:3])
            normals.extend(v[3:6])
            uvs.extend(v[6:8])
        mins = [min(v[c] for v in vertices) for c in range(3)]
        maxs = [max(v[c] for v in vertices) for c in range(3)]
        pos_accessor = add_accessor(pack_floats(positions), 5126, len(vertices), "VEC3", True, mins, maxs)
        normal_accessor = add_accessor(pack_floats(normals), 5126, len(vertices), "VEC3")
        uv_accessor = add_accessor(pack_floats(uvs), 5126, len(vertices), "VEC2")
        index_accessor = add_accessor(struct.pack("<%dI" % len(indices), *indices), 5125, len(indices), "SCALAR")
        primitives.append(
            {
                "attributes": {
                    "POSITION": pos_accessor,
                    "NORMAL": normal_accessor,
                    "TEXCOORD_0": uv_accessor,
                },
                "indices": index_accessor,
                "material": material_index,
                "mode": 4,
            }
        )

    binary = b"".join(blobs)
    gltf = {
        "asset": {"version": "2.0", "generator": "stratum-engine tools/gen_mesh_gltf.py"},
        "scene": 0,
        "scenes": [{"nodes": [0]}],
        "nodes": [{"mesh": 0, "name": "terrain"}],
        "meshes": [{"name": "terrain", "primitives": primitives}],
        "materials": [
            {"name": "grass", "pbrMetallicRoughness": {"baseColorFactor": [0.34, 0.6, 0.31, 1.0]}},
            {"name": "rock", "pbrMetallicRoughness": {"baseColorFactor": [0.55, 0.55, 0.58, 1.0]}},
        ],
        "buffers": [
            {
                "byteLength": len(binary),
                "uri": "data:application/octet-stream;base64," + base64.b64encode(binary).decode("ascii"),
            }
        ],
        "bufferViews": buffer_views,
        "accessors": accessors,
    }
    output.write_text(json.dumps(gltf, separators=(",", ":")), encoding="utf-8")
    triangles = sum(accessors[p["indices"]]["count"] // 3 for p in primitives)
    print(f"wrote {output} ({output.stat().st_size} bytes, {triangles} triangles, {len(primitives)} primitives)")


if __name__ == "__main__":
    main()
