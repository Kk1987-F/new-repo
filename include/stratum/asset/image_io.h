#pragma once
// 图像输出（参考帧 / 截图）：app 只通过本接口写 PNG，不直接依赖 stb。
#include <cstdint>
#include <string>

namespace stratum::asset {

bool WritePng(const std::string& path, std::uint32_t width, std::uint32_t height, const std::uint8_t* rgba,
              bool flipVertically);

}  // namespace stratum::asset
