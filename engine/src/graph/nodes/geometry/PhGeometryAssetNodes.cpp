#include "graph/nodes/geometry/PhGeometryAssetNodes.hpp"

#include "core/PhGeometryModify.hpp"
#include "core/PhGeometryParts.hpp"
#include "core/PhImage.hpp"
#include "core/PhMesh3d.hpp"
#include "core/PhMeshExtrude.hpp"
#include "core/PhMeshModify.hpp"
#include "font/PhFontFace.hpp"
#include "graph/PhGraphMeta.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/font/PhFontResource.hpp"
#include "resource/texture/PhTextureResource.hpp"
#include "resource/vector/PhSvgResource.hpp"

#include <array>
#include <cmath>
#include <format>
#include <unordered_map>

using Part = PhGeometryPart;

// ── Text ─────────────────────────────────────────────────────────────────────

PhGeometryTextNode::PhGeometryTextNode() : PhGeometryNode("Text") {}
PhGeometryTextNode::~PhGeometryTextNode() = default;

PhRef<PhFontResource> PhGeometryTextNode::font() const { return _font; }
void PhGeometryTextNode::setFont(PhRef<PhFontResource> font) {
  if (_font.get() == font.get())
    return;
  _font = std::move(font);
  notifyPropertyChanged("font");
}

std::vector<PhRef<PhResource>> PhGeometryTextNode::resources() const {
  return {PhRef<PhResource>(_font)};
}

PhGeometryNode::Geometry
PhGeometryTextNode::make(PhGeometryMaking &making) const {
  const PhFontChoice choice = phFontChoiceOf(_font.get());
  if (!choice.isReady()) {
    making.report(PhDiagnostic::error(
        _font ? "The font cannot be read."
              : "Choose a font: the machine has none that would do."));
    return nullptr;
  }
  PhTextSettings settings;
  settings.setFallback(choice);
  settings.align = _align;
  settings.lineSpacing = _lineSpacing;
  const PhTextLayout layout = phLayoutText(*choice.face, _text, settings);
  const PhMeshExtrude::Settings how{
      .depth = _depth, .bevel = _bevel, .tolerance = _size * 0.0005f};

  const float width = layout.width * _size, height = layout.height * _size;
  const float left = _align == PhTextAlign::Left    ? 0.0f
                     : _align == PhTextAlign::Right ? -width
                                                    : width * -0.5f;
  const float baseline = height * 0.5f - layout.top * _size;
  // The same letter is made once.
  std::unordered_map<uint64_t, Geometry> letters;
  std::vector<Geometry> all;
  int32_t piece = 0;
  for (const PhPositionedGlyph &glyph : layout.glyphs) {
    const PhFontFace &face = layout.faceOf(glyph, *choice.face);
    const auto [found, isNew] =
        letters.try_emplace(face.keyOf(glyph.glyph), nullptr);
    if (isNew) {
      std::vector<PhMeshExtrude::Outline> outlines =
          face.glyphContours(glyph.glyph);
      const auto &[a, b, c, d] = glyph.shape;
      for (PhMeshExtrude::Outline &outline : outlines)
        for (PhVector2f &point : outline)
          point = {(a * point.x() + c * point.y()) * _size,
                   (b * point.x() + d * point.y()) * _size};
      const PhMeshExtrude::Solid solid = PhMeshExtrude::extrude(outlines, how);
      found->second =
          solid.faces.empty()
              ? std::make_shared<PhGeometry>()
              : PhGeometryModify::fromMesh(
                    *PhMeshExtrude::meshOf(
                        solid, static_cast<uint32_t>(_sideMaterial)),
                    true);
    }
    if (found->second->isEmpty())
      continue;
    Eigen::Matrix4f place = Eigen::Matrix4f::Identity();
    place(0, 3) = left + glyph.x * _size;
    place(1, 3) = baseline + glyph.y * _size;
    auto letter = std::make_shared<PhGeometry>(
        *PhGeometryModify::transform(found->second, PhMatrix4f(place)));
    letter->setColumn(Part::Faces, "piece",
                      std::vector<int32_t>(letter->faceCount(), piece));
    letter->setColumn(Part::Points, "piece",
                      std::vector<int32_t>(letter->pointCount(), piece));
    ++piece;
    all.push_back(std::move(letter));
  }
  if (all.empty())
    making.report(PhDiagnostic::info("There is nothing to be seen in it."));
  return PhGeometryModify::merge(all);
}

// ── SVG ──────────────────────────────────────────────────────────────────────

PhGeometrySvgNode::PhGeometrySvgNode() : PhGeometryNode("SVG") {}
PhGeometrySvgNode::~PhGeometrySvgNode() = default;

PhRef<PhSvgResource> PhGeometrySvgNode::picture() const { return _picture; }
void PhGeometrySvgNode::setPicture(PhRef<PhSvgResource> picture) {
  if (_picture.get() == picture.get())
    return;
  _picture = std::move(picture);
  notifyPropertyChanged("picture");
}

std::vector<PhRef<PhResource>> PhGeometrySvgNode::resources() const {
  return {PhRef<PhResource>(_picture)};
}

PhGeometryNode::Geometry
PhGeometrySvgNode::make(PhGeometryMaking &making) const {
  const auto drawing = _picture ? _picture->drawing() : nullptr;
  if (!drawing) {
    if (!_picture)
      making.report(PhDiagnostic::info("Choose an SVG."));
    else
      making.report(_picture->status());
    return making.hasFailed() ? nullptr : std::make_shared<PhGeometry>();
  }
  const PhVectorPicture &picture = drawing->picture;
  const float longer = std::max(picture.size.x(), picture.size.y());
  if (drawing->surface.indices.empty() || !(longer > 0.0f)) {
    making.report(PhDiagnostic::info("There is nothing to be seen in it."));
    return std::make_shared<PhGeometry>();
  }
  const PhMeshExtrude::Solid solid = picture.solid(
      _size / longer,
      {.depth = _depth, .bevel = _bevel, .tolerance = _size * 0.0002f}, {});
  if (!drawing->notInPicture.empty())
    making.report(PhDiagnostic::warning(
        std::format("Not shown in 3D: {}.", drawing->notInPicture)));
  if (solid.faces.empty())
    return std::make_shared<PhGeometry>();
  return PhGeometryModify::fromMesh(
      *PhMeshExtrude::meshOf(solid, static_cast<uint32_t>(_sideMaterial)),
      true);
}

// ── Picture Colors ───────────────────────────────────────────────────────────

PhGeometryPictureNode::PhGeometryPictureNode()
    : PhGeometryNode("Picture Colors") {
  addInput("geometry", "geometry");
}
PhGeometryPictureNode::~PhGeometryPictureNode() = default;

PhRef<PhTextureResource> PhGeometryPictureNode::picture() const {
  return _picture;
}
void PhGeometryPictureNode::setPicture(PhRef<PhTextureResource> picture) {
  if (_picture.get() == picture.get())
    return;
  _picture = std::move(picture);
  notifyPropertyChanged("picture");
}

std::vector<PhRef<PhResource>> PhGeometryPictureNode::resources() const {
  return {PhRef<PhResource>(_picture)};
}

PhGeometryNode::Geometry
PhGeometryPictureNode::make(PhGeometryMaking &making) const {
  const Geometry from = making.input("geometry");
  if (!isName(_column)) {
    making.report(PhDiagnostic::error(
        "A value has a name of letters, digits and _, as in \"color\"."));
    return nullptr;
  }
  if (!_picture) {
    making.report(PhDiagnostic::info("Choose a picture."));
    return from;
  }
  const auto image = _picture->acquireImage();
  if (!image || !image->isValid()) {
    making.report(PhDiagnostic::error("The picture cannot be read."));
    return nullptr;
  }
  // Where the points have none, those of the corners there: any at a seam.
  const PhGeometryColumn *ofPoints = from->column(Part::Points, "uv"),
                         *ofCorners = from->column(Part::Corners, "uv");
  if (!ofPoints && !ofCorners) {
    making.report(PhDiagnostic::warning(
        "It has no texture coordinates: put a Texture Layout before this."));
    return from;
  }
  // By corner, a picture that begins again somewhere is not mixed up there.
  const Part part = ofCorners && !_brightness ? Part::Corners : Part::Points;
  std::vector<PhVector2f> uvs(from->count(part), PhVector2f(0.0f, 0.0f));
  float numbers[4];
  if (part == Part::Corners || ofPoints) {
    const PhGeometryColumn &column =
        part == Part::Corners ? *ofCorners : *ofPoints;
    for (size_t i = 0; i < uvs.size(); ++i) {
      column.read(i, numbers);
      uvs[i] = {numbers[0], numbers[1]};
    }
  } else {
    for (size_t c = 0; c < from->cornerCount(); ++c) {
      ofCorners->read(c, numbers);
      uvs[from->corners()[c]] = {numbers[0], numbers[1]};
    }
  }
  auto made = std::make_shared<PhGeometry>(*from);
  if (_brightness) {
    std::vector<float> values;
    for (const PhVector2f &uv : uvs)
      values.push_back(PhMeshModify::brightness(*image, uv));
    made->setColumn(part, _column, std::move(values));
    return made;
  }
  const bool isLight = image->colorSpace().transfer == PhColorTransfer::Linear;
  const auto light = [&](float each) {
    return isLight ? each : std::pow(std::max(each, 0.0f), 2.2f);
  };
  std::vector<PhVector4f> values;
  for (const PhVector2f &uv : uvs) {
    const PhColor color = PhMeshModify::colorAt(*image, uv);
    values.emplace_back(light(color.r), light(color.g), light(color.b),
                        color.a);
  }
  made->setColumn(part, _column, std::move(values));
  return made;
}

// ── Registration ─────────────────────────────────────────────────────────────

PH_REGISTRATION {
  using Text = PhGeometryTextNode;
  PhType<Text>("GeometryTextNode")
      .module("Geometry")
      .constructor<>()
      .base<PhGeometryNode>()
      .typeMeta(PhMeta::Label, "Text")
      .typeMeta(PhMeta::Category, "Geometry")
      .typeMeta(PhMeta::Description,
                "Letters as solids, read looking along Z. Each is a \"piece\" "
                "of its own, for a Repeat.")
      .property("text", &Text::text, &Text::setText)
      .meta(PhMeta::Widget, "multiline")
      .property("font", &Text::font, &Text::setFont)
      .meta(PhMeta::Description, "Without one, a font of the machine's own.")
      .property("size", &Text::size, &Text::setSize)
      .meta(PhMeta::Min, 0.001)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "How high a line is.")
      .property("depth", &Text::depth, &Text::setDepth)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Unit, "m")
      .property("bevel", &Text::bevel, &Text::setBevel)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.001)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "How much of its edges is rounded off.")
      .property("sideMaterial", &Text::sideMaterial, &Text::setSideMaterial)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "The number of the one its sides have. The renderer needs that "
            "many: without it, they are not drawn.")
      .property("align", &Text::align, &Text::setAlign)
      .property("lineSpacing", &Text::lineSpacing, &Text::setLineSpacing)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.05);

  using Svg = PhGeometrySvgNode;
  PhType<Svg>("GeometrySvgNode")
      .module("Geometry")
      .constructor<>()
      .base<PhGeometryNode>()
      .typeMeta(PhMeta::Label, "SVG")
      .typeMeta(PhMeta::Category, "Geometry")
      .typeMeta(PhMeta::Description,
                "A drawing given a thickness, in its colours, seen the right "
                "way round looking along Z.")
      .property("picture", &Svg::picture, &Svg::setPicture)
      .property("size", &Svg::size, &Svg::setSize)
      .meta(PhMeta::Min, 0.001)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "Of the longer side of the drawing.")
      .property("depth", &Svg::depth, &Svg::setDepth)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Unit, "m")
      .property("bevel", &Svg::bevel, &Svg::setBevel)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.001)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "How much of its edges is rounded off.")
      .property("sideMaterial", &Svg::sideMaterial, &Svg::setSideMaterial)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "The number of the one its sides have. The renderer needs that "
            "many: without it, they are not drawn.");

  using Picture = PhGeometryPictureNode;
  PhType<Picture>("GeometryPictureNode")
      .module("Geometry")
      .constructor<>()
      .base<PhGeometryNode>()
      .typeMeta(PhMeta::Label, "Picture Colors")
      .typeMeta(PhMeta::Category, "Geometry")
      .typeMeta(PhMeta::Description,
                "What a picture has at the texture coordinates of a geometry, "
                "as a value of it: its colours, or how bright it is, for a "
                "height or to say where something grows.")
      .property("picture", &Picture::picture, &Picture::setPicture)
      .property("column", &Picture::column, &Picture::setColumn)
      .meta(PhMeta::Label, "Name")
      .meta(PhMeta::Description,
            "What the value is called: \"color\" is what it is drawn with.")
      .property("brightness", &Picture::brightness, &Picture::setBrightness)
      .meta(PhMeta::Description,
            "One number for each point, from 0 for black to 1 for white.");
}
