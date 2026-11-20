#include "media/PhAvbFrame.hpp"

#include "video/PhVideoFramePool.hpp"

#include <cstring>

PhYuvEncoding phAvbYuvEncoding(const avb_video_frame &frame) {
  PhYuvEncoding encoding;
  switch (frame.color_matrix) {
  case AVB_COLOR_MATRIX_BT601:
    encoding.matrix = PhYuvMatrix::BT601;
    break;
  case AVB_COLOR_MATRIX_BT709:
    encoding.matrix = PhYuvMatrix::BT709;
    break;
  case AVB_COLOR_MATRIX_BT2020_NCL:
    encoding.matrix = PhYuvMatrix::BT2020;
    break;
  default:
    encoding.matrix = frame.width > 1024 || frame.height >= 600
                          ? PhYuvMatrix::BT709
                          : PhYuvMatrix::BT601;
    break;
  }
  encoding.fullRange = frame.color_range == AVB_COLOR_RANGE_FULL;
  return encoding;
}

std::shared_ptr<PhImage> phAvbFrameToNv12(const avb_video_frame &frame,
                                          PhVideoFramePool &pool) {
  const int w = frame.width;
  const int h = frame.height;
  if (w <= 0 || h <= 0 || frame.memory_type != AVB_VIDEO_MEMORY_CPU ||
      frame.format != AVB_PIXEL_FORMAT_NV12 || frame.plane_count < 2 ||
      !frame.plane_data[0] || !frame.plane_data[1])
    return nullptr;

  auto image = pool.acquireImage(w, h, PhPixelFormat::NV12);
  if (!image || !image->isValid())
    return nullptr;
  for (int plane = 0; plane < 2; ++plane) {
    const size_t rowBytes =
        phImageRowBytes(phImagePlaneWidth(w, PhPixelFormat::NV12, plane),
                        phImagePlaneFormat(PhPixelFormat::NV12, plane));
    const int rows = phImagePlaneHeight(h, PhPixelFormat::NV12, plane);
    const size_t srcStride =
        frame.plane_stride[plane] > 0
            ? static_cast<size_t>(frame.plane_stride[plane])
            : rowBytes;
    uint8_t *dst =
        image->data() + phImagePlaneOffset(w, h, PhPixelFormat::NV12, plane);
    for (int y = 0; y < rows; ++y)
      std::memcpy(dst + y * rowBytes, frame.plane_data[plane] + y * srcStride,
                  rowBytes);
  }
  image->setYuvEncoding(phAvbYuvEncoding(frame));
  return image;
}
