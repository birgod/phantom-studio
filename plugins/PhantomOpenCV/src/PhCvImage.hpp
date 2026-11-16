#pragma once

#include <memory>

#include <opencv2/core.hpp>

class PhImage;

// Adapter between the engine's CPU image and OpenCV. Conversions copy pixel
// data and keep channel order as-is (PhImage RGB/RGBA <-> cv::Mat with matching
// channel count); OpenCV operations that assume BGR are avoided in the nodes.
// Float and BGR PhImage formats are out of scope and yield empty/null.
namespace PhCv {

// PhImage (R8/RGB8/RGBA8) -> cv::Mat (CV_8UC1/3/4). Empty Mat on unsupported.
cv::Mat toMat(const PhImage &image);

// cv::Mat (CV_8UC1/3/4) -> PhImage (R8/RGB8/RGBA8). Null on unsupported.
std::shared_ptr<PhImage> toImage(const cv::Mat &mat);

} // namespace PhCv
