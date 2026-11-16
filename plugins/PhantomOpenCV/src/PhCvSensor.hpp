#pragma once

#include <device/sensor/PhSensor.hpp>

#include <memory>

#include <opencv2/core.hpp>

class PhImage;

// Adapter between sensor frames and OpenCV, beside PhCvImage's colour one.
// Kept apart because the colour adapter's 8-bit contract is what the existing
// nodes rely on (Canny takes nothing else); depth is a measurement in metres
// and goes through as CV_32FC1.
//
// Intrinsics carry the numbers OpenCV's calibration functions want as they
// are, so cv::projectPoints, cv::undistort and cv::solvePnP take a sensor's
// own calibration through these two calls.
namespace PhCv {

// PhImage R32F (metres) -> CV_32FC1. Empty Mat on any other format.
cv::Mat depthToMat(const PhImage &depth);

// CV_32FC1 metres, or CV_16UC1 raw units times `scale` (0.001 for the
// millimetres most depth files hold) -> PhImage R32F. Null on anything else.
std::shared_ptr<PhImage> depthFromMat(const cv::Mat &mat, double scale = 1.0);

// The 3x3 camera matrix K.
cv::Matx33d cameraMatrix(const PhCameraIntrinsics &intrinsics);

// Distortion coefficients in OpenCV's order (k1 k2 p1 p2 k3), or the four of
// its fisheye model for KannalaBrandt4. Empty for no distortion.
cv::Mat distortionCoeffs(const PhCameraIntrinsics &intrinsics);

} // namespace PhCv
