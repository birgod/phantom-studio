#pragma once

#include <cv/PhFaceProvider.hpp>

#include <memory>

inline constexpr const char *kPhDlibProvider = "dlib";

// dlib's ways of finding faces:
//   dlib HOG        detector, no model: faces turned to the camera, quick
//   dlib CNN        detector, mmod_human_face_detector.dat: any angle, slow
//   dlib Landmarks  shape predictor, shape_predictor_68 / _5_face_landmarks
//   dlib ResNet     recogniser, dlib_face_recognition_resnet_model_v1.dat
//                   (128 numbers, the same person under 0.6 apart); needs
//                   dlib's landmarks, which it aligns the face by
std::shared_ptr<PhFaceProvider> phCreateDlibFaceProvider();
