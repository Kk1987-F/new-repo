// glTF 2.0 单文件装载（P0 子集）：内嵌 base64 buffer / 外部 .bin、float 顶点、uint16/uint32 索引。
#include "stratum/asset/gltf_loader.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "io_util.h"
#include "json.h"

namespace stratum::asset {
namespace {

int Base64Value(char c) {
  if (c >= 'A' && c <= 'Z') return c - 'A';
  if (c >= 'a' && c <= 'z') return c - 'a' + 26;
  if (c >= '0' && c <= '9') return c - '0' + 52;
  if (c == '+') return 62;
  if (c == '/') return 63;
  return -1;
}

bool DecodeBase64(const std::string& text, std::vector<std::uint8_t>* out, std::string* error) {
  out->clear();
  out->reserve(text.size() * 3 / 4 + 4);
  std::uint32_t accumulator = 0;
  int bits = 0;
  for (const char c : text) {
    if (c == '=' || c == '\n' || c == '\r' || c == ' ' || c == '\t') continue;
    const int value = Base64Value(c);
    if (value < 0) {
      *error = "bad base64 payload";
      return false;
    }
    accumulator = (accumulator << 6) | static_cast<std::uint32_t>(value);
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      out->push_back(static_cast<std::uint8_t>((accumulator >> bits) & 0xFFu));
    }
  }
  return true;
}

struct AccessorInfo {
  std::size_t byteOffset = 0;
  std::size_t byteStride = 0;
  std::uint32_t count = 0;
  int componentType = 0;
  int components = 0;
};

bool ResolveAccessor(const json::Value& doc, const std::vector<std::uint8_t>& buffer, int index,
                     int expectedComponents, AccessorInfo* info, std::string* error) {
  const json::Value* accessors = doc.Find("accessors");
  const json::Value* views = doc.Find("bufferViews");
  if (accessors == nullptr || views == nullptr || !accessors->IsArray() || !views->IsArray()) {
    *error = "gltf: missing accessors/bufferViews";
    return false;
  }
  if (index < 0 || static_cast<std::size_t>(index) >= accessors->array.size()) {
    *error = "gltf: accessor index out of range";
    return false;
  }
  const json::Value& accessor = accessors->array[static_cast<std::size_t>(index)];
  const json::Value* viewIndex = accessor.Find("bufferView");
  if (viewIndex == nullptr || !viewIndex->IsNumber()) {
    *error = "gltf: accessor without bufferView";
    return false;
  }
  const int viewId = static_cast<int>(viewIndex->number);
  if (viewId < 0 || static_cast<std::size_t>(viewId) >= views->array.size()) {
    *error = "gltf: bufferView index out of range";
    return false;
  }
  const json::Value& view = views->array[static_cast<std::size_t>(viewId)];
  const json::Value* viewOffset = view.Find("byteOffset");
  const json::Value* stride = view.Find("byteStride");
  const json::Value* accOffset = accessor.Find("byteOffset");
  const json::Value* componentType = accessor.Find("componentType");
  const json::Value* count = accessor.Find("count");
  const json::Value* type = accessor.Find("type");
  if (componentType == nullptr || count == nullptr || type == nullptr) {
    *error = "gltf: accessor missing fields";
    return false;
  }
  info->byteOffset = static_cast<std::size_t>(viewOffset ? viewOffset->NumberOr(0.0) : 0.0) +
                     static_cast<std::size_t>(accOffset ? accOffset->NumberOr(0.0) : 0.0);
  info->componentType = static_cast<int>(componentType->number);
  info->count = static_cast<std::uint32_t>(count->number);

  const std::string typeName = type->StringOr("");
  int components = 0;
  if (typeName == "SCALAR") components = 1;
  else if (typeName == "VEC2") components = 2;
  else if (typeName == "VEC3") components = 3;
  else if (typeName == "VEC4") components = 4;
  else {
    *error = "gltf: unsupported accessor type " + typeName;
    return false;
  }
  if (expectedComponents > 0 && components != expectedComponents) {
    *error = "gltf: accessor component mismatch";
    return false;
  }
  info->components = components;

  std::size_t elementSize = 0;
  switch (info->componentType) {
    case 5121: elementSize = static_cast<std::size_t>(components); break;
    case 5123: elementSize = static_cast<std::size_t>(components) * 2u; break;
    case 5125:
    case 5126: elementSize = static_cast<std::size_t>(components) * 4u; break;
    default:
      *error = "gltf: unsupported componentType";
      return false;
  }
  info->byteStride = stride != nullptr ? static_cast<std::size_t>(stride->NumberOr(0.0)) : elementSize;
  if (info->byteStride == 0) info->byteStride = elementSize;
  const std::size_t required = info->byteOffset + info->byteStride * (info->count > 0 ? info->count - 1 : 0) + elementSize;
  if (required > buffer.size()) {
    *error = "gltf: accessor overruns buffer";
    return false;
  }
  return true;
}

bool ReadFloats(const json::Value& doc, const std::vector<std::uint8_t>& buffer, int accessorIndex,
                int expectedComponents, std::vector<float>* out, std::string* error) {
  AccessorInfo info;
  if (!ResolveAccessor(doc, buffer, accessorIndex, expectedComponents, &info, error)) return false;
  if (info.componentType != 5126) {
    *error = "gltf: expected float accessor";
    return false;
  }
  out->resize(static_cast<std::size_t>(info.count) * static_cast<std::size_t>(info.components));
  for (std::uint32_t i = 0; i < info.count; ++i) {
    const std::uint8_t* src = buffer.data() + info.byteOffset + info.byteStride * i;
    float element[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    std::memcpy(element, src, static_cast<std::size_t>(info.components) * sizeof(float));
    for (int c = 0; c < info.components; ++c) {
      (*out)[static_cast<std::size_t>(i) * static_cast<std::size_t>(info.components) + static_cast<std::size_t>(c)] =
          element[c];
    }
  }
  return true;
}

bool ReadIndices(const json::Value& doc, const std::vector<std::uint8_t>& buffer, int accessorIndex,
                 std::vector<std::uint32_t>* out, std::string* error) {
  AccessorInfo info;
  if (!ResolveAccessor(doc, buffer, accessorIndex, 1, &info, error)) return false;
  out->resize(info.count);
  for (std::uint32_t i = 0; i < info.count; ++i) {
    const std::uint8_t* src = buffer.data() + info.byteOffset + info.byteStride * i;
    std::uint32_t value = 0;
    switch (info.componentType) {
      case 5121: value = src[0]; break;
      case 5123: {
        std::uint16_t v = 0;
        std::memcpy(&v, src, sizeof(v));
        value = v;
        break;
      }
      case 5125:
        std::memcpy(&value, src, sizeof(value));
        break;
      default:
        *error = "gltf: unsupported index componentType";
        return false;
    }
    (*out)[i] = value;
  }
  return true;
}

glm::vec4 ReadBaseColor(const json::Value& doc, const json::Value* materialIndex) {
  glm::vec4 color(1.0f);
  if (materialIndex == nullptr || !materialIndex->IsNumber()) return color;
  const json::Value* materials = doc.Find("materials");
  if (materials == nullptr || !materials->IsArray()) return color;
  const std::size_t index = static_cast<std::size_t>(materialIndex->number);
  if (index >= materials->array.size()) return color;
  const json::Value* pbr = materials->array[index].Find("pbrMetallicRoughness");
  if (pbr == nullptr) return color;
  const json::Value* factor = pbr->Find("baseColorFactor");
  if (factor == nullptr || !factor->IsArray() || factor->array.size() < 3) return color;
  for (std::size_t i = 0; i < 4; ++i) {
    color[static_cast<glm::length_t>(i)] =
        i < factor->array.size() ? static_cast<float>(factor->array[i].NumberOr(1.0)) : 1.0f;
  }
  return color;
}

}  // namespace

bool LoadGltf(const std::string& path, Mesh* out, std::string* error) {
  const std::string text = ReadTextFile(path, error);
  if (text.empty()) return false;

  json::Value doc;
  std::string jsonError;
  if (!json::Parse(text, &doc, &jsonError)) {
    *error = "gltf: JSON parse failed: " + jsonError;
    return false;
  }

  const json::Value* buffers = doc.Find("buffers");
  if (buffers == nullptr || !buffers->IsArray() || buffers->array.empty()) {
    *error = "gltf: no buffers";
    return false;
  }
  const json::Value& bufferDesc = buffers->array[0];
  const std::string uri = (bufferDesc.Find("uri") != nullptr) ? bufferDesc.Find("uri")->StringOr("") : "";
  std::vector<std::uint8_t> buffer;
  if (uri.rfind("data:", 0) == 0) {
    const std::size_t comma = uri.find(',');
    const std::size_t marker = uri.find(";base64,");
    if (marker == std::string::npos || comma == std::string::npos) {
      *error = "gltf: only base64 data URIs are supported";
      return false;
    }
    if (!DecodeBase64(uri.substr(marker + 8), &buffer, error)) return false;
  } else if (!uri.empty()) {
    if (!ReadFileBytes(DirectoryOf(path) + uri, &buffer, error)) return false;
  } else {
    *error = "gltf: GLB buffers are not supported";
    return false;
  }

  const json::Value* meshes = doc.Find("meshes");
  if (meshes == nullptr || !meshes->IsArray() || meshes->array.empty()) {
    *error = "gltf: no meshes";
    return false;
  }
  const json::Value& mesh = meshes->array[0];
  const json::Value* primitives = mesh.Find("primitives");
  if (primitives == nullptr || !primitives->IsArray() || primitives->array.empty()) {
    *error = "gltf: no primitives";
    return false;
  }

  out->vertices.clear();
  out->indices.clear();
  out->subMeshes.clear();

  for (const json::Value& primitive : primitives->array) {
    const json::Value* mode = primitive.Find("mode");
    if (mode != nullptr && static_cast<int>(mode->NumberOr(4.0)) != 4) {
      *error = "gltf: only triangle primitives are supported";
      return false;
    }
    const json::Value* attributes = primitive.Find("attributes");
    if (attributes == nullptr) {
      *error = "gltf: primitive without attributes";
      return false;
    }
    const json::Value* position = attributes->Find("POSITION");
    const json::Value* normal = attributes->Find("NORMAL");
    const json::Value* uv = attributes->Find("TEXCOORD_0");
    const json::Value* indices = primitive.Find("indices");
    if (position == nullptr || !position->IsNumber() || indices == nullptr || !indices->IsNumber()) {
      *error = "gltf: primitive missing POSITION/indices";
      return false;
    }

    std::vector<float> positions;
    std::vector<float> normals;
    std::vector<float> uvs;
    std::vector<std::uint32_t> indices32;
    if (!ReadFloats(doc, buffer, static_cast<int>(position->number), 3, &positions, error)) return false;
    if (normal != nullptr && normal->IsNumber()) {
      if (!ReadFloats(doc, buffer, static_cast<int>(normal->number), 3, &normals, error)) return false;
    }
    if (uv != nullptr && uv->IsNumber()) {
      if (!ReadFloats(doc, buffer, static_cast<int>(uv->number), 2, &uvs, error)) return false;
    }
    if (!ReadIndices(doc, buffer, static_cast<int>(indices->number), &indices32, error)) return false;

    const std::size_t vertexCount = positions.size() / 3;
    if (vertexCount == 0 || indices32.empty()) {
      *error = "gltf: empty primitive";
      return false;
    }
    const auto baseVertex = static_cast<std::uint32_t>(out->vertices.size());
    for (std::size_t i = 0; i < vertexCount; ++i) {
      Vertex vertex;
      vertex.position = {positions[i * 3], positions[i * 3 + 1], positions[i * 3 + 2]};
      if (normals.size() == vertexCount * 3) {
        vertex.normal = {normals[i * 3], normals[i * 3 + 1], normals[i * 3 + 2]};
      }
      if (uvs.size() == vertexCount * 2) {
        vertex.uv = {uvs[i * 2], uvs[i * 2 + 1]};
      }
      out->vertices.push_back(vertex);
    }

    SubMesh subMesh;
    subMesh.firstIndex = static_cast<std::uint32_t>(out->indices.size());
    subMesh.indexCount = static_cast<std::uint32_t>(indices32.size());
    subMesh.baseColor = ReadBaseColor(doc, primitive.Find("material"));
    for (const std::uint32_t index : indices32) {
      if (index >= vertexCount) {
        *error = "gltf: index out of range";
        return false;
      }
      out->indices.push_back(baseVertex + index);
    }
    out->subMeshes.push_back(subMesh);
  }

  out->ComputeBounds();
  if (out->vertices.empty() || out->indices.empty()) {
    *error = "gltf: empty mesh";
    return false;
  }
  return true;
}

}  // namespace stratum::asset
