#pragma once

#include <cstdint>
#include <cstddef>
#include <vector>

namespace bv {

// 单张图片字节上限（防止超大的文件拖慢解析/内存暴涨）。
constexpr size_t kMaxImageBytes = 64 * 1024 * 1024;

// 用 WIC 解码图片头，获取像素尺寸（支持 PNG / JPEG / GIF / BMP / TIFF 等 WIC 可解码格式）。
bool DecodeImageSize(const std::vector<uint8_t>& bytes, int& width, int& height);

// 把 BGRA（非预乘，alpha 可为 255）像素缓冲编码成 PNG 字节。
bool EncodeBgraToPng(const uint8_t* bgra, int width, int height, int stride, std::vector<uint8_t>& out);

}  // namespace bv