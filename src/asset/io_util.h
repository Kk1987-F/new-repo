#pragma once
// 资产层私有文件读取工具：避免每个 loader 重复实现二进制/文本读取。
#include <cstdint>
#include <fstream>
#include <string>
#include <vector>

namespace stratum::asset {

inline bool ReadFileBytes(const std::string& path, std::vector<std::uint8_t>* out, std::string* error) {
  std::ifstream in(path, std::ios::binary);
  if (!in) {
    if (error != nullptr) *error = "cannot open " + path;
    return false;
  }
  in.seekg(0, std::ios::end);
  const std::streamoff size = in.tellg();
  if (size < 0) {
    if (error != nullptr) *error = "cannot stat " + path;
    return false;
  }
  in.seekg(0, std::ios::beg);
  out->resize(static_cast<std::size_t>(size));
  if (size > 0) {
    in.read(reinterpret_cast<char*>(out->data()), size);
    if (!in) {
      if (error != nullptr) *error = "cannot read " + path;
      return false;
    }
  }
  return true;
}

inline std::string ReadTextFile(const std::string& path, std::string* error) {
  std::vector<std::uint8_t> bytes;
  if (!ReadFileBytes(path, &bytes, error)) return {};
  return std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size());
}

inline std::string DirectoryOf(const std::string& path) {
  const std::size_t slash = path.find_last_of("/\\");
  return slash == std::string::npos ? std::string() : path.substr(0, slash + 1);
}

}  // namespace stratum::asset
