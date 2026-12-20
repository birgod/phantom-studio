#include "PhDlibModelResource.hpp"

#include <asset/PhAssetMeta.hpp>
#include <reflection/PhReflection.hpp>

#include <fstream>
#include <string_view>

PhDlibModelKind phDlibModelKind(const std::string &path) {
  std::ifstream file(path, std::ios::binary);
  if (!file)
    return PhDlibModelKind::Missing;
  // A network starts with its version and then its loss layer's name.
  char head[64] = {};
  file.read(head, sizeof(head));
  const std::string_view bytes(head, static_cast<size_t>(file.gcount()));
  if (bytes.find("loss_mmod") != std::string_view::npos)
    return PhDlibModelKind::FaceDetector;
  if (bytes.find("loss_metric") != std::string_view::npos)
    return PhDlibModelKind::FaceDescriptor;
  return PhDlibModelKind::ShapePredictor;
}

std::string PhDlibModelResource::kind() const {
  switch (_kind) {
  case PhDlibModelKind::FaceDetector:
    return "Face detector (dlib CNN)";
  case PhDlibModelKind::FaceDescriptor:
    return "Face recogniser (dlib ResNet)";
  case PhDlibModelKind::ShapePredictor:
    return "Landmarks (dlib Landmarks)";
  case PhDlibModelKind::Missing:
    return "File not found";
  }
  return {};
}

void PhDlibModelResource::sourceChanged() {
  _kind = phDlibModelKind(filePath());
}

PH_REGISTRATION {
  PhType<PhDlibModelResource>("DlibModelResource")
      .module("Dlib")
      .type_meta(PhMeta::Category, "AI")
      .constructor<>()
      .base_class<PhAiModelResource>()
      .type_meta(PhMeta::Extensions, "dat")
      .readonly_property("kind", &PhDlibModelResource::kind)
      .meta(PhMeta::Description,
            "Which way of finding faces the file is for: dlib CNN (a "
            "detector), dlib Landmarks (a shape predictor) or dlib ResNet (a "
            "recogniser).");
}
