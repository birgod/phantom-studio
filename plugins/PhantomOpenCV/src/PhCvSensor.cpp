#include "PhCvSensor.hpp"
#include <PhImage.hpp>
#include <cstring>

namespace PhCv {

cv::Mat depthToMat(const PhImage &depth) {
  if (!depth.isValid() || depth.format() != PhPixelFormat::R32F)
    return {};
  cv::Mat mat(depth.height(), depth.width(), CV_32FC1);
  std::memcpy(mat.data, depth.data(), depth.totalBytes());
  return mat;
}

std::shared_ptr<PhImage> depthFromMat(const cv::Mat &mat, double scale) {
  if (mat.empty() || mat.channels() != 1)
    return nullptr;
  cv::Mat metres;
  if (mat.type() == CV_32FC1 && scale == 1.0)
    metres = mat;
  else if (mat.type() == CV_32FC1 || mat.type() == CV_16UC1)
    mat.convertTo(metres, CV_32FC1, scale);
  else
    return nullptr;

  auto image = std::make_shared<PhImage>(mat.cols, mat.rows,
                                         PhPixelFormat::R32F);
  if (!image->isValid())
    return nullptr;
  const size_t rowBytes = static_cast<size_t>(mat.cols) * sizeof(float);
  for (int y = 0; y < mat.rows; ++y)
    std::memcpy(image->data() + y * rowBytes, metres.ptr(y), rowBytes);
  return image;
}

cv::Matx33d cameraMatrix(const PhSensorIntrinsics &k) {
  return cv::Matx33d(k.fx, 0.0, k.cx, //
                     0.0, k.fy, k.cy, //
                     0.0, 0.0, 1.0);
}

cv::Mat distortionCoeffs(const PhSensorIntrinsics &k) {
  switch (k.distortion) {
  case PhSensorDistortion::BrownConrady:
  case PhSensorDistortion::InverseBrownConrady: {
    cv::Mat coeffs(1, 5, CV_64F);
    for (int i = 0; i < 5; ++i)
      coeffs.at<double>(i) = k.coeffs[i];
    return coeffs;
  }
  case PhSensorDistortion::KannalaBrandt4: {
    cv::Mat coeffs(1, 4, CV_64F);
    for (int i = 0; i < 4; ++i)
      coeffs.at<double>(i) = k.coeffs[i];
    return coeffs;
  }
  default:
    return {};
  }
}

} // namespace PhCv
