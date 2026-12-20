// P1 场景文档读写：固定字段顺序 + 固定小数位，保证 Save→Load→Save 字节级一致（B2）。
#include "stratum/scene/scene_document.h"

#include <cstddef>
#include <cstdio>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <utility>

#include "../asset/io_util.h"
#include "../asset/json.h"

namespace stratum::scene {
namespace {

using stratum::asset::json::Value;

glm::vec3 ReadVec3(const Value* value, const glm::vec3& fallback) {
  if (value == nullptr || !value->IsArray() || value->array.size() < 3) return fallback;
  return {static_cast<float>(value->array[0].NumberOr(fallback.x)),
          static_cast<float>(value->array[1].NumberOr(fallback.y)),
          static_cast<float>(value->array[2].NumberOr(fallback.z))};
}

glm::vec2 ReadVec2(const Value* value, const glm::vec2& fallback) {
  if (value == nullptr || !value->IsArray() || value->array.size() < 2) return fallback;
  return {static_cast<float>(value->array[0].NumberOr(fallback.x)),
          static_cast<float>(value->array[1].NumberOr(fallback.y))};
}

glm::vec4 ReadVec4(const Value* value, const glm::vec4& fallback) {
  if (value == nullptr || !value->IsArray() || value->array.size() < 4) return fallback;
  return {static_cast<float>(value->array[0].NumberOr(fallback.x)),
          static_cast<float>(value->array[1].NumberOr(fallback.y)),
          static_cast<float>(value->array[2].NumberOr(fallback.z)),
          static_cast<float>(value->array[3].NumberOr(fallback.w))};
}

float ReadNumber(const Value* object, const char* key, float fallback) {
  if (object == nullptr) return fallback;
  const Value* value = object->Find(key);
  return value != nullptr ? static_cast<float>(value->NumberOr(fallback)) : fallback;
}

std::uint32_t ReadU32(const Value* object, const char* key, std::uint32_t fallback) {
  const float value = ReadNumber(object, key, static_cast<float>(fallback));
  return value <= 0.0f ? 0u : static_cast<std::uint32_t>(value);
}

LightDesc ReadLight(const Value& value) {
  LightDesc light;
  light.direction = ReadVec3(value.Find("direction"), light.direction);
  light.color = ReadVec3(value.Find("color"), light.color);
  light.intensity = ReadNumber(&value, "intensity", light.intensity);
  light.ambient = ReadNumber(&value, "ambient", light.ambient);
  return light;
}

MeshInstanceDesc ReadMesh(const Value& value) {
  MeshInstanceDesc mesh;
  if (const Value* gltf = value.Find("gltf")) mesh.gltf = gltf->StringOr("");
  mesh.position = ReadVec3(value.Find("position"), mesh.position);
  mesh.rotationY = ReadNumber(&value, "rotationY", mesh.rotationY);
  mesh.scale = ReadVec3(value.Find("scale"), mesh.scale);
  return mesh;
}

SpriteInstanceDesc ReadSpriteInstance(const Value& value) {
  SpriteInstanceDesc desc;
  if (const Value* name = value.Find("name")) desc.name = name->StringOr("");
  desc.position = ReadVec3(value.Find("position"), desc.position);
  desc.size = ReadVec2(value.Find("size"), desc.size);
  desc.rotationDeg = ReadNumber(&value, "rotationDeg", desc.rotationDeg);
  desc.tint = ReadVec4(value.Find("tint"), desc.tint);
  desc.uvMin = ReadVec2(value.Find("uvMin"), desc.uvMin);
  desc.uvMax = ReadVec2(value.Find("uvMax"), desc.uvMax);
  desc.layer = ReadU32(&value, "layer", desc.layer);
  desc.spinDegreesPerSecond = ReadNumber(&value, "spinDegreesPerSecond", desc.spinDegreesPerSecond);
  return desc;
}

std::string EscapeJson(const std::string& text) {
  std::string out;
  out.reserve(text.size() + 8);
  for (const char c : text) {
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if (static_cast<unsigned char>(c) < 0x20u) {
          char buffer[8];
          std::snprintf(buffer, sizeof(buffer), "\\u%04X", static_cast<unsigned>(static_cast<unsigned char>(c)));
          out += buffer;
        } else {
          out.push_back(c);
        }
        break;
    }
  }
  return out;
}

void WriteVec3(std::ostringstream& out, const glm::vec3& value) {
  out << '[' << value.x << ", " << value.y << ", " << value.z << ']';
}

void WriteVec2(std::ostringstream& out, const glm::vec2& value) { out << '[' << value.x << ", " << value.y << ']'; }

void WriteVec4(std::ostringstream& out, const glm::vec4& value) {
  out << '[' << value.x << ", " << value.y << ", " << value.z << ", " << value.w << ']';
}

}  // namespace

bool LoadSceneDocument(const std::string& path, SceneDocument* out, std::string* error) {
  const std::string text = stratum::asset::ReadTextFile(path, error);
  if (text.empty()) return false;
  Value root;
  std::string parseError;
  if (!stratum::asset::json::Parse(text, &root, &parseError)) {
    if (error != nullptr) *error = "scene JSON: " + parseError;
    return false;
  }

  SceneDocument document;
  if (const Value* version = root.Find("version")) document.version = version->StringOr("1.0");

  if (const Value* camera = root.Find("camera")) {
    document.camera.position = ReadVec3(camera->Find("position"), document.camera.position);
    document.camera.target = ReadVec3(camera->Find("target"), document.camera.target);
    document.camera.fovY = ReadNumber(camera, "fovY", document.camera.fovY);
    document.camera.nearZ = ReadNumber(camera, "near", document.camera.nearZ);
    document.camera.farZ = ReadNumber(camera, "far", document.camera.farZ);
    document.camera.moveSpeed = ReadNumber(camera, "moveSpeed", document.camera.moveSpeed);
  }

  if (const Value* lights = root.Find("lights"); lights != nullptr && lights->IsArray()) {
    for (const Value& light : lights->array) document.lights.push_back(ReadLight(light));
  } else if (const Value* light = root.Find("light")) {
    document.lights.push_back(ReadLight(*light));
  }

  if (const Value* meshes = root.Find("meshes"); meshes != nullptr && meshes->IsArray()) {
    for (const Value& mesh : meshes->array) document.meshes.push_back(ReadMesh(mesh));
  } else if (const Value* mesh = root.Find("mesh")) {
    document.meshes.push_back(ReadMesh(*mesh));
  }

  if (const Value* sprites = root.Find("sprites")) {
    document.sprites.count = ReadU32(sprites, "count", document.sprites.count);
    document.sprites.columns = ReadU32(sprites, "columns", document.sprites.columns);
    document.sprites.atlasColumns = ReadU32(sprites, "atlasColumns", document.sprites.atlasColumns);
    document.sprites.atlasRows = ReadU32(sprites, "atlasRows", document.sprites.atlasRows);
    document.sprites.origin = ReadVec3(sprites->Find("origin"), document.sprites.origin);
    document.sprites.spacing = ReadVec2(sprites->Find("spacing"), document.sprites.spacing);
    document.sprites.size = ReadVec2(sprites->Find("size"), document.sprites.size);
    document.sprites.alpha = ReadNumber(sprites, "alpha", document.sprites.alpha);
    document.sprites.spinDegreesPerSecond =
        ReadNumber(sprites, "spinDegreesPerSecond", document.sprites.spinDegreesPerSecond);
  }

  if (const Value* instances = root.Find("spriteInstances"); instances != nullptr && instances->IsArray()) {
    for (const Value& item : instances->array) document.spriteInstances.push_back(ReadSpriteInstance(item));
  }

  if (const Value* hud = root.Find("hud")) {
    if (const Value* textValue = hud->Find("text")) document.hudText = textValue->StringOr("");
  }

  *out = std::move(document);
  return true;
}

bool SaveSceneDocument(const std::string& path, const SceneDocument& document, std::string* error) {
  std::ostringstream out;
  out << std::fixed << std::setprecision(4);
  out << "{\n";
  out << "  \"version\": \"" << EscapeJson(document.version) << "\",\n";
  out << "  \"camera\": {\n";
  out << "    \"position\": ";
  WriteVec3(out, document.camera.position);
  out << ",\n    \"target\": ";
  WriteVec3(out, document.camera.target);
  out << ",\n    \"fovY\": " << document.camera.fovY << ",\n";
  out << "    \"near\": " << document.camera.nearZ << ",\n";
  out << "    \"far\": " << document.camera.farZ << ",\n";
  out << "    \"moveSpeed\": " << document.camera.moveSpeed << "\n";
  out << "  },\n";

  out << "  \"lights\": [\n";
  for (std::size_t i = 0; i < document.lights.size(); ++i) {
    const LightDesc& light = document.lights[i];
    out << "    {\n      \"direction\": ";
    WriteVec3(out, light.direction);
    out << ",\n      \"color\": ";
    WriteVec3(out, light.color);
    out << ",\n      \"intensity\": " << light.intensity << ",\n      \"ambient\": " << light.ambient
        << "\n    }";
    out << (i + 1 < document.lights.size() ? ",\n" : "\n");
  }
  out << "  ],\n";

  out << "  \"meshes\": [\n";
  for (std::size_t i = 0; i < document.meshes.size(); ++i) {
    const MeshInstanceDesc& mesh = document.meshes[i];
    out << "    {\n      \"gltf\": \"" << EscapeJson(mesh.gltf) << "\",\n      \"position\": ";
    WriteVec3(out, mesh.position);
    out << ",\n      \"rotationY\": " << mesh.rotationY << ",\n      \"scale\": ";
    WriteVec3(out, mesh.scale);
    out << "\n    }";
    out << (i + 1 < document.meshes.size() ? ",\n" : "\n");
  }
  out << "  ],\n";

  out << "  \"sprites\": {\n";
  out << "    \"count\": " << document.sprites.count << ",\n";
  out << "    \"columns\": " << document.sprites.columns << ",\n";
  out << "    \"atlasColumns\": " << document.sprites.atlasColumns << ",\n";
  out << "    \"atlasRows\": " << document.sprites.atlasRows << ",\n";
  out << "    \"origin\": ";
  WriteVec3(out, document.sprites.origin);
  out << ",\n    \"spacing\": ";
  WriteVec2(out, document.sprites.spacing);
  out << ",\n    \"size\": ";
  WriteVec2(out, document.sprites.size);
  out << ",\n    \"alpha\": " << document.sprites.alpha << ",\n";
  out << "    \"spinDegreesPerSecond\": " << document.sprites.spinDegreesPerSecond << "\n";
  out << "  },\n";

  if (!document.spriteInstances.empty()) {
    out << "  \"spriteInstances\": [\n";
    for (std::size_t i = 0; i < document.spriteInstances.size(); ++i) {
      const SpriteInstanceDesc& desc = document.spriteInstances[i];
      out << "    {\n      \"name\": \"" << EscapeJson(desc.name) << "\",\n      \"position\": ";
      WriteVec3(out, desc.position);
      out << ",\n      \"size\": ";
      WriteVec2(out, desc.size);
      out << ",\n      \"rotationDeg\": " << desc.rotationDeg << ",\n      \"tint\": ";
      WriteVec4(out, desc.tint);
      out << ",\n      \"uvMin\": ";
      WriteVec2(out, desc.uvMin);
      out << ",\n      \"uvMax\": ";
      WriteVec2(out, desc.uvMax);
      out << ",\n      \"layer\": " << desc.layer
          << ",\n      \"spinDegreesPerSecond\": " << desc.spinDegreesPerSecond << "\n    }";
      out << (i + 1 < document.spriteInstances.size() ? ",\n" : "\n");
    }
    out << "  ],\n";
  }

  out << "  \"hud\": {\n    \"text\": \"" << EscapeJson(document.hudText) << "\"\n  }\n";
  out << "}\n";

  std::ofstream file(path, std::ios::binary | std::ios::trunc);
  if (!file) {
    if (error != nullptr) *error = "cannot write " + path;
    return false;
  }
  const std::string text = out.str();
  file.write(text.data(), static_cast<std::streamsize>(text.size()));
  if (!file) {
    if (error != nullptr) *error = "write failed: " + path;
    return false;
  }
  return true;
}

}  // namespace stratum::scene
