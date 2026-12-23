#include "scene/3d/components/PhSvgComponent3d.hpp"

#include "core/PhMesh3d.hpp"
#include "core/PhMeshExtrude.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/3d/PhUnlitMaterial3dResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/components/PhMeshRendererComponent3d.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>
#include <format>

PhSvgComponent3d::PhSvgComponent3d() = default;
PhSvgComponent3d::~PhSvgComponent3d() = default;

PhRef<PhSvgResource> PhSvgComponent3d::picture() const { return _picture; }
void PhSvgComponent3d::setPicture(PhRef<PhSvgResource> picture) {
  if (_picture.get() == picture.get())
    return;
  _picture = std::move(picture);
  // Read in the background: a step finds it when it is there.
  notifyPropertyChanged("picture");
}
void PhSvgComponent3d::setSize(float metres) {
  change(_size, std::max(metres, 0.001f), "size");
}
void PhSvgComponent3d::setDepth(float metres) {
  change(_depth, std::max(metres, 0.0f), "depth");
}
void PhSvgComponent3d::setBevel(float metres) {
  change(_bevel, std::max(metres, 0.0f), "bevel");
}
void PhSvgComponent3d::setBevelSteps(int steps) {
  change(_bevelSteps, std::clamp(steps, 1, 16), "bevelSteps");
}

bool PhSvgComponent3d::lookAround() {
  auto drawing = _picture ? _picture->drawing() : nullptr;
  // One being read again keeps what there was until it is there.
  if (!drawing && _picture &&
      _picture->loadStatus() == PhResourceStatus::Loading)
    drawing = _drawing;
  bool ownSides = false, lit = true;
  if (const auto *renderer =
          node() ? node()->getComponent<PhMeshRendererComponent3d>()
                 : nullptr) {
    const auto at = [&](uint32_t slot) {
      const auto live = renderer->getLiveMaterialAt(slot);
      return live ? live : renderer->getMaterialAt(slot);
    };
    ownSides = at(1) != nullptr;
    lit = !dynamic_cast<const PhUnlitMaterial3dResource *>(at(0).get());
  }
  if (drawing == _drawing && ownSides == _ownSides && lit == _lit)
    return false;
  _drawing = std::move(drawing);
  _ownSides = ownSides;
  _lit = lit;
  return true;
}

PhMeshModifierComponent3d::Mesh PhSvgComponent3d::modify(const Mesh &) {
  if (!_drawing) {
    report(!_picture ? PhDiagnostic::info("Choose an SVG.")
           : _picture->loadStatus() == PhResourceStatus::Loading
               ? PhDiagnostic::info("The picture is being read.")
               : _picture->status());
    return nullptr;
  }
  const PhVectorPicture &picture = _drawing->picture;
  const float longer = std::max(picture.size.x(), picture.size.y());
  if (_drawing->surface.indices.empty() || longer <= 0.0f) {
    report(PhDiagnostic::info("There is nothing to be seen in the picture."));
    return nullptr;
  }
  // Seconds of standing still, in every step while a setting moves.
  constexpr size_t kMostTriangles = 60000;
  if (const size_t count = _drawing->surface.indices.size() / 3;
      count > kMostTriangles) {
    report(PhDiagnostic::error(
        std::format("The picture is too detailed to be made a solid: its "
                    "surface has {} triangles, and {} are the most.",
                    count, kMostTriangles)));
    return nullptr;
  }

  const float scale = _size / longer;
  PhMeshExtrude::Settings settings;
  settings.depth = _depth;
  settings.bevel = _bevel;
  settings.bevelSteps = _bevelSteps;
  // Nobody sees it, and half of the points are gone.
  settings.tolerance = _size * 0.0002f;
  const PhVectorPicture::SolidColors colors{
      .faces = _colored, .sides = _colored && !_ownSides, .linear = _lit};
  PhMeshExtrude::Solid solid = picture.solid(scale, settings, colors);
  const auto faces = static_cast<uint32_t>(solid.faces.size());
  const auto sides = static_cast<uint32_t>(solid.sides.size());
  if (faces == 0) {
    report(PhDiagnostic::info("There is nothing to be seen in the picture."));
    return nullptr;
  }

  // A picture on the faces covers the whole drawing; one on the sides is as
  // large as it.
  const float left = picture.size.x() * scale * -0.5f;
  const float top = picture.size.y() * scale * 0.5f;
  std::vector<bool> ofFace(solid.vertices.size());
  for (const uint32_t index : solid.faces)
    ofFace[index] = true;
  for (size_t i = 0; i < solid.vertices.size(); ++i) {
    PhMesh3d::Vertex &vertex = solid.vertices[i];
    vertex.texCoord =
        ofFace[i] ? PhVector2f{(vertex.position.x() - left) / (left * -2.0f),
                               (top - vertex.position.y()) / (top * 2.0f)}
                  : PhVector2f{vertex.texCoord.x() / _size,
                               vertex.texCoord.y() / _size};
  }

  std::vector<uint32_t> indices = std::move(solid.faces);
  indices.insert(indices.end(), solid.sides.begin(), solid.sides.end());
  auto mesh = std::make_shared<PhMesh3d>();
  mesh->setVertexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(solid.vertices.data()),
                  solid.vertices.size() * sizeof(PhMesh3d::Vertex)),
      static_cast<uint32_t>(solid.vertices.size()));
  mesh->setIndexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(indices.data()),
                  indices.size() * sizeof(uint32_t)),
      static_cast<uint32_t>(indices.size()));
  if (_ownSides && sides > 0) {
    mesh->addSubMesh({0, faces, 0, 0});
    mesh->addSubMesh({faces, sides, 0, 1});
  } else {
    mesh->addSubMesh({0, faces + sides, 0, 0});
  }
  const PhDiagnostic read = _picture ? _picture->status() : PhDiagnostic{};
  report(
      read.severity == PhSeverity::Warning
          ? read
          : PhDiagnostic::ok(std::format("{} triangles.", indices.size() / 3)));
  return mesh;
}

void PhSvgComponent3d::onUnload() {
  _drawing.reset();
  PhMeshModifierComponent3d::onUnload();
}

PH_REGISTRATION {
  using Svg = PhSvgComponent3d;
  PhType<Svg>("SvgComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhMeshModifierComponent3d>()
      .typeMeta(PhMeta::NodePreset, "SVG 3D")
      .typeMeta(PhMeta::PresetCategory, "Geometry")
      .typeMeta(PhMeta::CompanionComponents, "MeshComponent3d")
      .typeMeta(PhMeta::Unique)
      .typeMeta(PhMeta::Label, "SVG 3D")
      .property("picture", &Svg::picture, &Svg::setPicture)
      .property("size", &Svg::size, &Svg::setSize)
      .meta(PhMeta::Min, 0.001)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "How long the longer side of the picture is.")
      .property("depth", &Svg::depth, &Svg::setDepth)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "How thick it is. The sides have the renderer's second material, "
            "or the first where there is no other.")
      .property("bevel", &Svg::bevel, &Svg::setBevel)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.002)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "How much of its edges is taken off, at most half the depth. Thin "
            "shapes lose less.")
      .readOnlyProperty("bevelled", &Svg::bevelled)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .property("bevelSteps", &Svg::bevelSteps, &Svg::setBevelSteps)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 16)
      .meta(PhMeta::EditorVisibleWhen, "bevelled")
      .meta(PhMeta::EditorVisibleEquals, "true")
      .meta(PhMeta::Description,
            "In how many steps the edges are rounded. 1 cuts them off "
            "straight.")
      .property("colored", &Svg::colored, &Svg::setColored)
      .meta(PhMeta::Description,
            "In the picture's colours, which the material's multiply: a white "
            "one shows them as they are. Off, the material's alone.");
}
