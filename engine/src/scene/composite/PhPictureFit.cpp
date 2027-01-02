#include "scene/composite/PhPictureFit.hpp"

#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhSceneComposite.hpp"

#include <cmath>

namespace {

bool hasArea(const PhVector2f &size) {
  return size.x() > 0.0f && size.y() > 0.0f;
}

} // namespace

PhVector2f phLayerPixels(PhLayer &node) {
  PhMatrix4f toCanvas = node.worldMatrix();
  if (auto *canvas = PhSceneComposite::enclosingCanvas(&node);
      canvas && canvas != &node)
    toCanvas = canvas->worldMatrix().inverse() * toCanvas;
  return {node.size().x() * std::hypot(toCanvas(0, 0), toCanvas(1, 0)),
          node.size().y() * std::hypot(toCanvas(0, 1), toCanvas(1, 1))};
}

PhVector2f phCameraPictureSize(const PhVector2f &layer, PhVector2f camera,
                               PhPictureFit fit, bool inLayerPixels) {
  if (!hasArea(layer))
    return {0.0f, 0.0f};
  // A camera not published yet is taken to be the layer, until it is.
  if (!hasArea(camera))
    camera = layer;
  const float layerAspect = layer.x() / layer.y();
  const float cameraAspect = camera.x() / camera.y();
  const bool wider = layerAspect > cameraAspect;

  if (!inLayerPixels) {
    if (fit != PhPictureFit::Fill)
      return camera;
    // The part of the camera's pixels the layer's shape keeps.
    return wider ? PhVector2f(camera.x(), camera.x() / layerAspect)
                 : PhVector2f(camera.y() * layerAspect, camera.y());
  }

  switch (fit) {
  case PhPictureFit::Fill:
    return layer;
  case PhPictureFit::Fit:
    // The letterbox the frame occupies.
    return wider ? PhVector2f(layer.y() * cameraAspect, layer.y())
                 : PhVector2f(layer.x(), layer.x() / cameraAspect);
  case PhPictureFit::Stretch:
    // As many pixels as the layer covers, in the frame's shape.
    break;
  }
  const float area = layer.x() * layer.y();
  return {std::sqrt(area * cameraAspect), std::sqrt(area / cameraAspect)};
}

PhRectf phFitRect(const PhVector2f &layer, const PhVector2f &picture) {
  if (!hasArea(layer) || !hasArea(picture))
    return {0.0f, 0.0f, 1.0f, 1.0f};
  // How wide the picture is for the layer, both of one height.
  const float across = picture.x() * layer.y() / (picture.y() * layer.x());
  if (across < 1.0f)
    return {(1.0f - across) * 0.5f, 0.0f, across, 1.0f};
  return {0.0f, (1.0f - 1.0f / across) * 0.5f, 1.0f, 1.0f / across};
}

PhRectf phFillRect(const PhVector2f &layer, const PhVector2f &picture) {
  // The other way round, each is the other's.
  return phFitRect(picture, layer);
}