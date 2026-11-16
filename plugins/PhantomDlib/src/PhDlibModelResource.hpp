#pragma once

#include <resource/ai/PhAiModelResource.hpp>

#include <string>

// What a dlib .dat is, read from its first bytes: a network says which loss it
// was trained with; a shape predictor says nothing of itself.
enum class PhDlibModelKind {
  Missing,
  FaceDetector,   // loss_mmod: mmod_human_face_detector.dat
  FaceDescriptor, // loss_metric: dlib_face_recognition_resnet_model_v1.dat
  ShapePredictor, // anything else: shape_predictor_*_face_landmarks.dat
};

PhDlibModelKind phDlibModelKind(const std::string &path);

// A dlib model file, imported into the project (or referenced where it lies),
// for a Face Tracker or a Detect Faces node to name.
class PhDlibModelResource : public PhAiModelResource {
private:
  PhDlibModelKind _kind = PhDlibModelKind::Missing;

public:
  PhDlibModelKind modelKind() const { return _kind; }
  std::string kind() const;

protected:
  void sourceChanged() override;
};
