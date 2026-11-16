#pragma once

#include <cv/PhFaceProvider.hpp>

#include <memory>
#include <string>

inline constexpr const char *kPhCvFaceProvider = "opencv";

// OpenCV's ways of finding faces:
//   OpenCV Haar   detector, the frontal cascade the plugin carries: quickest,
//                 least sure, faces turned to the camera
//   OpenCV YuNet  detector, face_detection_yunet_*.onnx: sure and quick at
//                 any size, and gives five points (PhFaceLandmarks::Points5)
//   OpenCV SFace  recogniser, face_recognition_sface_*.onnx: 128 numbers,
//                 the same person under 0.637 apart (cosine); needs five
//                 points, YuNet's or the 68's
//
// `haarFolder` is where the cascade is: the bundle's resources/.
std::shared_ptr<PhFaceProvider>
phCreateCvFaceProvider(const std::string &haarFolder);
