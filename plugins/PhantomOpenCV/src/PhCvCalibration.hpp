#pragma once

#include <calibration/PhCalibrationProvider.hpp>

#include <memory>

// Camera calibration through OpenCV: ChArUco boards (objdetect) and lenses and
// poses (calib3d).
std::shared_ptr<PhCalibrationProvider> phCreateCvCalibrationProvider();
