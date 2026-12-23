#include "scene/3d/components/PhTextComponent3d.hpp"

#include "font/PhFontFace.hpp"
#include "os/PhThread.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhPanelPainter.hpp"
#include "resource/font/PhFontResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/components/PhMeshRendererComponent3d.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>
#include <atomic>
#include <format>
#include <thread>
#include <unordered_set>
#include <vector>

PhTextComponent3d::PhTextComponent3d() = default;
PhTextComponent3d::~PhTextComponent3d() = default;

void PhTextComponent3d::setText(const std::string &text) {
  change(_text, text, "text");
}
PhRef<PhFontResource> PhTextComponent3d::font() const { return _font; }
void PhTextComponent3d::setFont(PhRef<PhFontResource> font) {
  if (_font.get() == font.get())
    return;
  _font = std::move(font);
  // Opened in the next step, which finds another face.
  notifyPropertyChanged("font");
}
void PhTextComponent3d::setSize(float metres) {
  if (_size != metres)
    _letters.clear();
  change(_size, std::max(metres, 0.001f), "size");
}
void PhTextComponent3d::setDepth(float metres) {
  if (_depth != metres)
    _letters.clear();
  change(_depth, std::max(metres, 0.0f), "depth");
}
void PhTextComponent3d::setBevel(float metres) {
  if (_bevel != metres)
    _letters.clear();
  change(_bevel, std::max(metres, 0.0f), "bevel");
}
void PhTextComponent3d::setBevelSteps(int steps) {
  if (_bevelSteps != steps)
    _letters.clear();
  change(_bevelSteps, std::clamp(steps, 1, 16), "bevelSteps");
}
void PhTextComponent3d::setAlign(PhTextAlign align) {
  change(_align, align, "align");
}
void PhTextComponent3d::setLineSpacing(float lines) {
  change(_lineSpacing, std::max(lines, 0.01f), "lineSpacing");
}

bool PhTextComponent3d::lookAround() {
  std::shared_ptr<const PhFontFace> face;
  if (_font) {
    _font->load();
    face = _font->face();
  } else {
    face = PhPanelPainter::systemFace();
  }
  bool ownSides = true;
  if (const auto *renderer =
          node() ? node()->getComponent<PhMeshRendererComponent3d>() : nullptr)
    ownSides = renderer->getMaterialAt(1) || renderer->getLiveMaterialAt(1);
  if (face == _face && ownSides == _ownSides)
    return false;
  if (face != _face)
    _letters.clear();
  _face = std::move(face);
  _ownSides = ownSides;
  return true;
}

void PhTextComponent3d::makeLetters(const PhTextLayout &layout) {
  struct Work {
    std::vector<PhMeshExtrude::Outline> outlines;
    Letter *letter = nullptr;
  };
  std::vector<Work> work;
  for (const PhPositionedGlyph &glyph : layout.glyphs) {
    const auto [made, isNew] = _letters.try_emplace(glyph.codepoint);
    if (!isNew)
      continue;
    Work &one =
        work.emplace_back(_face->glyphContours(glyph.codepoint), &made->second);
    for (PhMeshExtrude::Outline &outline : one.outlines)
      for (PhVector2f &point : outline)
        point = {point.x() * _size, point.y() * _size};
  }
  PhMeshExtrude::Settings settings;
  settings.depth = _depth;
  settings.bevel = _bevel;
  settings.bevelSteps = _bevelSteps;
  // Nobody sees it, and half of the points are gone.
  settings.tolerance = _size * 0.0005f;

  // A size or a depth that moves makes all of them anew in every step.
  std::atomic<size_t> next{0};
  const auto make = [&] {
    for (size_t i = next++; i < work.size(); i = next++)
      *work[i].letter = PhMeshExtrude::extrude(work[i].outlines, settings);
  };
  std::vector<std::jthread> others;
  for (size_t i = 1;
       i < std::min<size_t>(work.size(), PhThread::backgroundComputeThreads());
       ++i)
    others.emplace_back(make);
  make();
}

PhMeshModifierComponent3d::Mesh PhTextComponent3d::modify(const Mesh &) {
  if (!_face || !_face->isReady()) {
    report(_font ? PhDiagnostic::error("The font cannot be read.")
                 : PhDiagnostic::error("Choose a font: the machine has none "
                                       "that would do."));
    return nullptr;
  }
  const PhTextLayout layout = phLayoutText(*_face, _text, _align, _lineSpacing);

  makeLetters(layout);

  std::unordered_set<char32_t> used;
  size_t vertexCount = 0, faceCount = 0, sideCount = 0, missing = 0;
  for (const PhPositionedGlyph &glyph : layout.glyphs) {
    const Letter &solid = _letters.at(glyph.codepoint);
    vertexCount += solid.vertices.size();
    faceCount += solid.faces.size();
    sideCount += solid.sides.size();
    if (used.insert(glyph.codepoint).second &&
        !_face->hasGlyph(glyph.codepoint))
      ++missing;
  }
  // A text of ever other letters does not keep them all.
  constexpr size_t kMostKept = 256;
  if (_letters.size() > std::max(kMostKept, used.size()))
    std::erase_if(_letters,
                  [&](const auto &each) { return !used.contains(each.first); });
  if (faceCount == 0) {
    report(PhDiagnostic::info("There is nothing to be seen in the text."));
    return nullptr;
  }

  const float width = layout.width * _size, height = layout.height * _size;
  const float left = _align == PhTextAlign::Left    ? 0.0f
                     : _align == PhTextAlign::Right ? -width
                                                    : width * -0.5f;
  const float top = height * 0.5f;
  const float baseline = top - _face->metrics().ascent * _size;
  // A picture on the faces covers the whole text; one on the sides is as large
  // as a letter.
  const float across = width > 0.0f ? 1.0f / width : 0.0f;
  const float down = height > 0.0f ? 1.0f / height : 0.0f;

  std::vector<PhMesh3d::Vertex> vertices;
  std::vector<uint32_t> indices(faceCount + sideCount);
  vertices.reserve(vertexCount);
  size_t face = 0, side = faceCount;
  for (const PhPositionedGlyph &glyph : layout.glyphs) {
    const Letter &solid = _letters.at(glyph.codepoint);
    const auto first = static_cast<uint32_t>(vertices.size());
    const float x = left + glyph.x * _size, y = baseline + glyph.y * _size;
    for (PhMesh3d::Vertex vertex : solid.vertices) {
      vertex.position.x() += x;
      vertex.position.y() += y;
      vertex.texCoord = {vertex.texCoord.x() / _size,
                         vertex.texCoord.y() / _size};
      vertices.push_back(vertex);
    }
    for (const uint32_t index : solid.faces) {
      PhMesh3d::Vertex &vertex = vertices[first + index];
      vertex.texCoord = {(vertex.position.x() - left) * across,
                         (top - vertex.position.y()) * down};
      indices[face++] = first + index;
    }
    for (const uint32_t index : solid.sides)
      indices[side++] = first + index;
  }

  auto mesh = std::make_shared<PhMesh3d>();
  mesh->setVertexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(vertices.data()),
                  vertices.size() * sizeof(PhMesh3d::Vertex)),
      static_cast<uint32_t>(vertices.size()));
  mesh->setIndexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(indices.data()),
                  indices.size() * sizeof(uint32_t)),
      static_cast<uint32_t>(indices.size()));
  const auto faces = static_cast<uint32_t>(faceCount);
  const auto sides = static_cast<uint32_t>(sideCount);
  if (_ownSides && sides > 0) {
    mesh->addSubMesh({0, faces, 0, 0});
    mesh->addSubMesh({faces, sides, 0, 1});
  } else {
    mesh->addSubMesh({0, faces + sides, 0, 0});
  }

  if (missing > 0)
    report(PhDiagnostic::warning(
        std::format("{} of its {} letters {} not in the font: choose another.",
                    missing, used.size(), missing == 1 ? "is" : "are")));
  else
    report(PhDiagnostic::ok(std::format("{} triangles.", indices.size() / 3)));
  return mesh;
}

void PhTextComponent3d::onUnload() {
  _letters.clear();
  _face.reset();
  PhMeshModifierComponent3d::onUnload();
}

PH_REGISTRATION {
  using Text = PhTextComponent3d;
  PhType<Text>("TextComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhMeshModifierComponent3d>()
      .typeMeta(PhMeta::NodePreset, "Text 3D")
      .typeMeta(PhMeta::PresetCategory, "Geometry")
      .typeMeta(PhMeta::CompanionComponents, "MeshComponent3d")
      .typeMeta(PhMeta::Unique)
      .typeMeta(PhMeta::Label, "Text 3D")
      .property("text", &Text::text, &Text::setText)
      .meta(PhMeta::Widget, "multiline")
      .property("font", &Text::font, &Text::setFont)
      .meta(PhMeta::Description,
            "With none, one that the machine has, which on another machine may "
            "be another.")
      .property("size", &Text::size, &Text::setSize)
      .meta(PhMeta::Min, 0.001)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "How high a line of it is, about.")
      .property("depth", &Text::depth, &Text::setDepth)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "How thick the letters are. The sides have the renderer's second "
            "material, or the first where there is no other.")
      .property("bevel", &Text::bevel, &Text::setBevel)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.002)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "How much of their edges is taken off, at most half the depth. "
            "Thin letters lose less.")
      .readOnlyProperty("bevelled", &Text::bevelled)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .property("bevelSteps", &Text::bevelSteps, &Text::setBevelSteps)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 16)
      .meta(PhMeta::EditorVisibleWhen, "bevelled")
      .meta(PhMeta::EditorVisibleEquals, "true")
      .meta(PhMeta::Description,
            "In how many steps the edges are rounded. 1 cuts them off "
            "straight.")
      .property("align", &Text::align, &Text::setAlign)
      .meta(PhMeta::Description,
            "Which side of the text is at the node, and what its lines are "
            "lined up by.")
      .property("lineSpacing", &Text::lineSpacing, &Text::setLineSpacing)
      .meta(PhMeta::Min, 0.01)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "From one line to the next, against what the font asks for.");
}
