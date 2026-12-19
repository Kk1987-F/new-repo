#pragma once
// glTF 2.0 单文件装载（P0 子集：POSITION/NORMAL/TEXCOORD_0 + indices + baseColorFactor）。
#include <string>

#include "stratum/asset/mesh.h"

namespace stratum::asset {

bool LoadGltf(const std::string& path, Mesh* out, std::string* error);

}  // namespace stratum::asset
