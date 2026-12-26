#include "scene/3d/components/PhMeshWeightComponent3d.hpp"

#include "core/PhImage.hpp"
#include "core/PhMeshModify.hpp"
#include "math/PhNoise.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/texture/PhTextureResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhScene3d.hpp"
#include "scene/3d/PhShapeOutline3d.hpp"
#include "scene/PhFalloffProperties.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <utility>

namespace {
const PhColor kGizmoSelectedColor{1.0f, 0.6f, 0.1f, 1.0f};
}

PhMeshWeightComponent3d::PhMeshWeightComponent3d() {
  // From the lower end of the mesh to the upper.
  _falloff.area = PhFalloffArea::Linear;
  _falloff.direction = PhFalloffAxis::Y;
  _falloff.falloff = 1.0f;
}
PhMeshWeightComponent3d::~PhMeshWeightComponent3d() = default;

void PhMeshWeightComponent3d::setSource(PhMeshWeightSource source) {
  PhMeshModifierComponent3d::change(_source, source, "source");
}
void PhMeshWeightComponent3d::setStrength(float share) {
  PhMeshModifierComponent3d::change(_strength, std::clamp(share, 0.0f, 1.0f),
                                    "strength");
}
PhRef<PhNode3d> PhMeshWeightComponent3d::where() const { return _where; }
void PhMeshWeightComponent3d::setWhere(PhRef<PhNode3d> where) {
  if (_where.get() == where.get())
    return;
  _where = std::move(where);
  startAgain();
  notifyPropertyChanged("where");
}
void PhMeshWeightComponent3d::setFalloffCurve(const PhAnimationChannel &curve) {
  if (_falloff.hasCurve(curve))
    return;
  _falloff.falloffCurve = curve;
  startAgain();
  notifyPropertyChanged("falloffCurve");
}
void PhMeshWeightComponent3d::setRadius(float metres) {
  PhMeshModifierComponent3d::change(_radius, std::max(metres, 0.0f), "radius");
}
void PhMeshWeightComponent3d::setBoxSize(const PhVector3f &size) {
  PhMeshModifierComponent3d::change(
      _boxSize, PhVector3f(size.toEigen().cwiseMax(0.0f)), "boxSize");
}
void PhMeshWeightComponent3d::setLength(float metres) {
  PhMeshModifierComponent3d::change(_length, std::max(metres, 0.0f), "length");
}
void PhMeshWeightComponent3d::setSize(float metres) {
  PhMeshModifierComponent3d::change(_size, std::max(metres, 0.001f), "size");
}
void PhMeshWeightComponent3d::setContrast(float share) {
  PhMeshModifierComponent3d::change(_contrast, std::clamp(share, 0.0f, 1.0f),
                                    "contrast");
}
PhRef<PhTextureResource> PhMeshWeightComponent3d::picture() const {
  return _picture;
}
void PhMeshWeightComponent3d::setPicture(PhRef<PhTextureResource> picture) {
  if (_picture.get() == picture.get())
    return;
  _picture = std::move(picture);
  _image.reset();
  startAgain();
  notifyPropertyChanged("picture");
}

bool PhMeshWeightComponent3d::hasLiveContent() const {
  if (_source == PhMeshWeightSource::Noise)
    return _speed != 0.0f;
  return _source == PhMeshWeightSource::Picture && _picture &&
         _picture->isLive();
}

PhVector3f PhMeshWeightComponent3d::halfSize() const {
  if (isBox())
    return _boxSize * 0.5f;
  const float reach = isLinear() ? _length * 0.5f : _radius;
  return {reach, reach, reach};
}

bool PhMeshWeightComponent3d::lookAround() {
  switch (_source) {
  case PhMeshWeightSource::Area: {
    PhMatrix4f to = PhMatrix4f::Identity();
    if (const PhNode3d *area = _where.get(); area && area != node() && node()) {
      const Eigen::Matrix4f frame = area->worldMatrix().toEigen();
      // Squashed flat there is nothing in it.
      const Eigen::Matrix4f way =
          std::abs(frame.determinant()) > 1e-18f
              ? Eigen::Matrix4f(frame.inverse() *
                                node()->worldMatrix().toEigen())
              : Eigen::Matrix4f::Zero();
      to = PhMatrix4f(way);
    }
    return std::exchange(_toArea, to) != to;
  }
  case PhMeshWeightSource::Noise: {
    const PhScene *scene = node() ? node()->scene() : nullptr;
    const double time = scene && _speed != 0.0f ? scene->contentTime() : 0.0;
    return std::exchange(_time, time) != time;
  }
  case PhMeshWeightSource::Picture:
    break;
  }
  auto image = _picture ? _picture->acquireImage() : nullptr;
  const bool another = image != _image;
  _image = std::move(image);
  return another;
}

std::vector<float>
PhMeshWeightComponent3d::weigh(const PhMesh3d &mesh,
                               const std::vector<float> *before) {
  const auto vertices = PhMeshModify::verticesOf(mesh);
  std::vector<float> weights(vertices.size(), 1.0f);
  const auto keep = [&] {
    if (before && before->size() == weights.size())
      weights = *before;
    return weights;
  };
  if (_source == PhMeshWeightSource::Picture) {
    if (!_picture) {
      report(PhDiagnostic::info("Choose the picture."));
      return keep();
    }
    if (!_image || !_image->isValid()) {
      report(PhDiagnostic::warning(
          "The picture is not there to be read: it is still being loaded, or "
          "is only on the graphics card."));
      return keep();
    }
  }

  const auto curve = _falloff.curve();
  const PhVector3f half = halfSize();
  const Eigen::Matrix4f toArea = _toArea.toEigen();
  const bool isNowhere = toArea.isZero(0.0f);
  const double scale = 1.0 / _size, moment = _time * _speed;
  const auto of = [&](const PhMesh3d::Vertex &vertex) {
    switch (_source) {
    case PhMeshWeightSource::Area:
      return isNowhere
                 ? 0.0f
                 : _falloff.share(
                       PhVector3f(Eigen::Vector3f(
                           (toArea * vertex.position.toEigen().homogeneous())
                               .head<3>())),
                       half, curve);
    case PhMeshWeightSource::Noise: {
      const auto noise = static_cast<float>(PhNoise::smooth(
          vertex.position.x() * scale, vertex.position.y() * scale,
          vertex.position.z() * scale, moment, static_cast<uint64_t>(_seed)));
      // From even slopes to nothing but all and none.
      const float level = noise * 0.5f + 0.5f;
      const float way = std::max(1.0f - _contrast, 1e-3f);
      return std::clamp((level - 0.5f) / way + 0.5f, 0.0f, 1.0f);
    }
    case PhMeshWeightSource::Picture:
      return std::clamp(PhMeshModify::brightness(*_image, vertex.texCoord),
                        0.0f, 1.0f);
    }
    return 1.0f;
  };
  double sum = 0.0;
  for (size_t v = 0; v < weights.size(); ++v) {
    float weight = of(vertices[v]);
    if (!std::isfinite(weight))
      weight = 0.0f;
    if (_inverted)
      weight = 1.0f - weight;
    if (before && v < before->size()) {
      const float was = (*before)[v];
      weight = _mix == PhMeshWeightMix::Multiply
                   ? was * std::lerp(1.0f, weight, _strength)
                   : was + weight * (_mix == PhMeshWeightMix::Add ? _strength
                                                                  : -_strength);
    } else {
      weight = std::lerp(1.0f, weight, _strength);
    }
    weights[v] = std::clamp(weight, 0.0f, 1.0f);
    sum += weights[v];
  }
  report(PhDiagnostic::ok(std::format(
      "{:.0f} % of what comes after it, all in all.",
      weights.empty() ? 0.0
                      : 100.0 * sum / static_cast<double>(weights.size()))));
  return weights;
}

void PhMeshWeightComponent3d::renderGizmo(const PhEditorDrawContext &context) {
  if (!context.selected || !hasArea() || !node())
    return;
  const PhNode3d *area = _where ? _where.get() : node();
  const PhMatrix4f world = area->worldMatrix();
  const PhShapeOutline3d outline{context.batch, world, kGizmoSelectedColor};
  outline.area(_falloff, halfSize());
}

PH_REGISTRATION {
  using W = PhMeshWeightComponent3d;
  using Source = PhMeshWeightSource;
  PhEnum<Source>("MeshWeightSource")
      .module("Scene3d")
      .value("Area", Source::Area)
      .value("Noise", Source::Noise)
      .value("Picture", Source::Picture);
  PhEnum<PhMeshWeightMix>("MeshWeightMix")
      .module("Scene3d")
      .value("Multiply", PhMeshWeightMix::Multiply)
      .value("Add", PhMeshWeightMix::Add)
      .value("Subtract", PhMeshWeightMix::Subtract);
  PhType<W> type("MeshWeightComponent3d");
  type.module("Scene3d")
      .constructor<>()
      .base<PhMeshModifierComponent3d>()
      .typeMeta(PhMeta::PresetCategory, "Geometry")
      .typeMeta(PhMeta::RequiresComponents, "MeshComponent3d")
      .typeMeta(PhMeta::Label, "Mesh Weight")
      .typeMeta(PhMeta::Description,
                "How much of the changes listed after it, such as Displace or "
                "Twist, each point of the mesh gets.")
      .property("source", &W::source, &W::setSource)
      .meta(PhMeta::Description,
            "What says how much: where a point is, noise, or how bright a "
            "picture is there.")
      .property("mix", &W::mix, &W::setMix)
      .meta(PhMeta::Description,
            "How it goes together with a Mesh Weight before it.")
      .property("invert", &W::inverted, &W::setInverted)
      .meta(PhMeta::Description, "None where there would be all of it.")
      .property("strength", &W::strength, &W::setStrength)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Description, "At 0 it changes nothing.")
      .readOnlyProperty("hasArea", &W::hasArea)
      .meta(PhMeta::Transient)
      .meta(PhMeta::EditorVisible, false)
      .readOnlyProperty("isSphere", &W::isSphere)
      .meta(PhMeta::Transient)
      .meta(PhMeta::EditorVisible, false)
      .readOnlyProperty("isBox", &W::isBox)
      .meta(PhMeta::Transient)
      .meta(PhMeta::EditorVisible, false)
      .property("where", &W::where, &W::setWhere)
      .meta(PhMeta::EditorVisibleWhen, "hasArea")
      .meta(PhMeta::Description,
            "The node the area lies about, to be moved, turned and sized with "
            "it. With none, this one.")
      .property(
          "area", [](const W &w) { return w.falloff().area; },
          [](W &w, PhFalloffArea area) {
            w.change(&PhFalloff::area, area, "area");
          })
      .meta(PhMeta::EditorVisibleWhen, "hasArea")
      .meta(PhMeta::Description,
            "Linear: more and more along an axis, and all of it from there on.")
      .property("radius", &W::radius, &W::setRadius)
      .meta(PhMeta::EditorVisibleWhen, "isSphere")
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "The sphere's.")
      .property("boxSize", &W::boxSize, &W::setBoxSize)
      .meta(PhMeta::EditorVisibleWhen, "isBox")
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "The box's, from side to side.")
      .property("length", &W::length, &W::setLength)
      .meta(PhMeta::EditorVisibleWhen, "isLinear")
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "How far it is from where there is nothing of it to where there is "
            "all of it, the node in the middle.")
      .property(
          "falloff", [](const W &w) { return w.falloff().falloff; },
          [](W &w, float falloff) {
            w.change(&PhFalloff::falloff, std::clamp(falloff, 0.0f, 1.0f),
                     "falloff");
          })
      .meta(PhMeta::EditorVisibleWhen, "hasArea")
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Description,
            "How softly it begins at the edge of its area: 0 all at once, 1 "
            "growing all the way to the middle.");
  phRegisterFalloff(type, "hasArea");
  type.property("size", &W::size, &W::setSize)
      .meta(PhMeta::EditorVisibleWhen, "source")
      .meta(PhMeta::EditorVisibleEquals, Source::Noise)
      .meta(PhMeta::Min, 0.001)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "How large its patches are.")
      .property("contrast", &W::contrast, &W::setContrast)
      .meta(PhMeta::EditorVisibleWhen, "source")
      .meta(PhMeta::EditorVisibleEquals, Source::Noise)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Description,
            "0 goes softly from one to the other, 1 is all or none.")
      .property("speed", &W::speed, &W::setSpeed)
      .meta(PhMeta::EditorVisibleWhen, "source")
      .meta(PhMeta::EditorVisibleEquals, Source::Noise)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Unit, "/s")
      .meta(PhMeta::Description, "How quickly it becomes another.")
      .property("seed", &W::seed, &W::setSeed)
      .meta(PhMeta::EditorVisibleWhen, "source")
      .meta(PhMeta::EditorVisibleEquals, Source::Noise)
      .meta(PhMeta::Description, "Another number, another noise.")
      .property("picture", &W::picture, &W::setPicture)
      .meta(PhMeta::EditorVisibleWhen, "source")
      .meta(PhMeta::EditorVisibleEquals, Source::Picture)
      .meta(PhMeta::Description,
            "Laid on by the mesh's texture coordinates: white is all, black "
            "none. One the processor can read: a file or a camera, and not one "
            "that is drawn.");
}
