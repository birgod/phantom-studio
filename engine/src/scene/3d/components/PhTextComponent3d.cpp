#include "scene/3d/components/PhTextComponent3d.hpp"

#include "font/PhFontFace.hpp"
#include "font/PhFontSystem.hpp"
#include "font/PhTextPhrases.hpp"
#include "os/PhThread.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhPanelPainter.hpp"
#include "resource/3d/PhMesh3dResource.hpp"
#include "resource/font/PhFontResource.hpp"
#include "scene/3d/PhNode3d.hpp"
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
PhRef<PhFontResource> PhTextComponent3d::fallbackFont() const {
  return _fallbackFont;
}
void PhTextComponent3d::setFallbackFont(PhRef<PhFontResource> font) {
  if (_fallbackFont.get() == font.get())
    return;
  _fallbackFont = std::move(font);
  notifyPropertyChanged("fallbackFont");
}
void PhTextComponent3d::setFallbackSize(float size) {
  if (std::isfinite(size))
    change(_fallbackSize,
           std::clamp(size, kPhLeastFallbackSize, kPhMostFallbackSize),
           "fallbackSize");
}
void PhTextComponent3d::setFallbackOffset(float offset) {
  if (std::isfinite(offset))
    change(_fallbackOffset, offset, "fallbackOffset");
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
void PhTextComponent3d::setWrapLength(float metres) {
  change(_wrapLength, std::max(metres, 0.0f), "wrapLength");
}
void PhTextComponent3d::setWrapsAtPhrases(bool wraps) {
  change(_wrapsAtPhrases, wraps, "wrapAtPhrases");
}
void PhTextComponent3d::setJustified(bool justified) {
  change(_isJustified, justified, "justified");
}
void PhTextComponent3d::setClosesUpPunctuation(bool closes) {
  change(_closesUp, closes, "closeUpPunctuation");
}
void PhTextComponent3d::setHangsPunctuation(bool hangs) {
  change(_hangs, hangs, "hangingPunctuation");
}
void PhTextComponent3d::setReadsRuby(bool reads) {
  change(_readsRuby, reads, "ruby");
}
void PhTextComponent3d::setVertical(bool vertical) {
  change(_isVertical, vertical, "vertical");
}
void PhTextComponent3d::setUprightDigits(int digits) {
  change(_uprightDigits, std::clamp(digits, 0, 4), "uprightDigits");
}

PhTextLayout PhTextComponent3d::layoutOf() const {
  PhTextSettings settings;
  settings.fallback = _fallback;
  settings.fallbackSize = _fallbackSize;
  settings.fallbackOffset = _fallbackOffset;
  settings.align = _align;
  settings.lineSpacing = _lineSpacing;
  settings.wrapLength = _wrapLength / _size;
  settings.isVertical = _isVertical;
  settings.uprightDigits = _uprightDigits;
  settings.isJustified = _isJustified;
  settings.closesUp = _closesUp;
  settings.hangs = _hangs;
  const PhRubyText text =
      _readsRuby ? phReadRuby(_text) : PhRubyText{_text, {}};
  settings.rubies = text.rubies;
  std::vector<uint32_t> phrases;
  if (_wrapsAtPhrases && _wrapLength > 0.0f) {
    const std::vector<char32_t> points = phDecodeUtf8(text.text);
    settings.phrases = phrases = phPhraseStarts({points.data(), points.size()});
  }
  return phLayoutText(*_face, text.text, settings);
}

bool PhTextComponent3d::lookAround() {
  std::shared_ptr<const PhFontFace> face;
  if (_font) {
    _font->load();
    face = _font->face();
  } else {
    face = PhPanelPainter::systemFace();
  }
  std::shared_ptr<const PhFontFace> fallback;
  if (_fallbackFont) {
    _fallbackFont->load();
    fallback = _fallbackFont->face();
  }
  const bool ownSides = hasMaterial(1);
  const uint64_t fontsRevision = PhFontSystem::revision();
  if (face == _face && fallback == _fallback && ownSides == _ownSides &&
      fontsRevision == _fontsRevision)
    return false;
  // Which slot the sides have is in the meshes.
  if (face != _face || ownSides != _ownSides)
    _letters.clear();
  _face = std::move(face);
  _fallback = std::move(fallback);
  _fontsRevision = fontsRevision;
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
    const auto [made, isNew] = _letters.try_emplace(glyphOf(layout, glyph));
    if (!isNew)
      continue;
    Work &one = work.emplace_back(
        layout.faceOf(glyph, *_face).glyphContours(glyph.glyph), &made->second);
    const auto &[a, b, c, d] = glyph.shape;
    for (PhMeshExtrude::Outline &outline : one.outlines)
      for (PhVector2f &point : outline)
        point = {(a * point.x() + c * point.y()) * _size,
                 (b * point.x() + d * point.y()) * _size};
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
      work[i].letter->solid =
          PhMeshExtrude::extrude(work[i].outlines, settings);
  };
  std::vector<std::jthread> others;
  for (size_t i = 1;
       i < std::min<size_t>(work.size(), PhThread::backgroundComputeThreads());
       ++i)
    others.emplace_back(make);
  make();
}

PhTextComponent3d::Corner
PhTextComponent3d::cornerOf(const PhTextLayout &layout) const {
  const float width = layout.width * _size, height = layout.height * _size;
  // How much of it is before the node, along the lines.
  const float before = _align == PhTextAlign::Left    ? 0.0f
                       : _align == PhTextAlign::Right ? 1.0f
                                                      : 0.5f;
  Corner corner;
  corner.left = width * (layout.isVertical ? -0.5f : -before);
  corner.top = height * (layout.isVertical ? before : 0.5f);
  corner.baseline = corner.top - layout.top * _size;
  return corner;
}

std::shared_ptr<const PhMeshModifierComponent3d::Pieces>
PhTextComponent3d::pieces() {
  if (!_face || !_face->isReady())
    return nullptr;
  From from{_text,          _face,         _fallback,       _fontsRevision,
            _size,          _depth,        _bevel,          _lineSpacing,
            _wrapLength,    _fallbackSize, _fallbackOffset, _bevelSteps,
            _uprightDigits, _align,        _ownSides,       _wrapsAtPhrases,
            _isJustified,   _closesUp,     _hangs,          _readsRuby,
            _isVertical};
  if (from == _apartFrom)
    return _apart;
  _apartFrom = std::move(from);
  const PhTextLayout layout = layoutOf();
  makeLetters(layout);
  const Corner corner = cornerOf(layout);
  auto letters = std::make_shared<Pieces>();
  std::unordered_map<Glyph, uint32_t, HashOf> shapes;
  for (const PhPositionedGlyph &glyph : layout.glyphs) {
    Letter &letter = _letters.at(glyphOf(layout, glyph));
    if (letter.solid.faces.empty())
      continue;
    if (!letter.mesh) {
      PhMeshExtrude::Solid solid = letter.solid;
      PhAABB box;
      for (const PhMesh3d::Vertex &vertex : solid.vertices)
        box.expand(vertex.position);
      letter.middle = PhVector3f((box.min.x() + box.max.x()) * 0.5f,
                                 (box.min.y() + box.max.y()) * 0.5f, 0.0f);
      for (PhMesh3d::Vertex &vertex : solid.vertices) {
        vertex.position = vertex.position - letter.middle;
        vertex.texCoord = {vertex.texCoord.x() / _size,
                           vertex.texCoord.y() / _size};
      }
      letter.mesh = std::make_shared<PhMesh3dResource>(
          PhMeshExtrude::meshOf(solid, _ownSides ? 1 : 0));
    }
    const auto [shape, isNew] = shapes.try_emplace(
        glyphOf(layout, glyph), static_cast<uint32_t>(letters->shapes.size()));
    if (isNew)
      letters->shapes.push_back(letter.mesh);
    letters->shapeOf.push_back(shape->second);
    letters->places.emplace_back(
        corner.left + glyph.x * _size + letter.middle.x(),
        corner.baseline + glyph.y * _size + letter.middle.y(), 0.0f);
  }
  _apart = letters->places.empty() ? nullptr : std::move(letters);
  return _apart;
}

PhMeshModifierComponent3d::Mesh PhTextComponent3d::modify(const Mesh &) {
  if (!_face || !_face->isReady()) {
    report(_font ? PhDiagnostic::error("The font cannot be read.")
                 : PhDiagnostic::error("Choose a font: the machine has none "
                                       "that would do."));
    return nullptr;
  }
  const PhTextLayout layout = layoutOf();

  makeLetters(layout);

  std::unordered_set<Glyph, HashOf> used;
  size_t vertexCount = 0, faceCount = 0, sideCount = 0;
  std::unordered_set<char32_t> absent;
  for (const PhPositionedGlyph &glyph : layout.glyphs) {
    const PhMeshExtrude::Solid &solid =
        _letters.at(glyphOf(layout, glyph)).solid;
    vertexCount += solid.vertices.size();
    faceCount += solid.faces.size();
    sideCount += solid.sides.size();
    used.insert(glyphOf(layout, glyph));
    if (glyph.glyph == PhGlyph{})
      absent.insert(glyph.codepoint);
  }
  const size_t missing = absent.size();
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
  const auto [left, top, baseline] = cornerOf(layout);
  // A picture on the faces covers the whole text; one on the sides is as large
  // as a letter.
  const float across = width > 0.0f ? 1.0f / width : 0.0f;
  const float down = height > 0.0f ? 1.0f / height : 0.0f;

  PhMeshExtrude::Solid whole;
  whole.vertices.reserve(vertexCount);
  whole.faces.reserve(faceCount);
  whole.sides.reserve(sideCount);
  for (const PhPositionedGlyph &glyph : layout.glyphs) {
    const PhMeshExtrude::Solid &solid =
        _letters.at(glyphOf(layout, glyph)).solid;
    const auto first = static_cast<uint32_t>(whole.vertices.size());
    const float x = left + glyph.x * _size, y = baseline + glyph.y * _size;
    for (PhMesh3d::Vertex vertex : solid.vertices) {
      vertex.position.x() += x;
      vertex.position.y() += y;
      vertex.texCoord = {vertex.texCoord.x() / _size,
                         vertex.texCoord.y() / _size};
      whole.vertices.push_back(vertex);
    }
    for (const uint32_t index : solid.faces) {
      PhMesh3d::Vertex &vertex = whole.vertices[first + index];
      vertex.texCoord = {(vertex.position.x() - left) * across,
                         (top - vertex.position.y()) * down};
      whole.faces.push_back(first + index);
    }
    for (const uint32_t index : solid.sides)
      whole.sides.push_back(first + index);
  }

  if (missing > 0)
    report(PhDiagnostic::warning(
        std::format("No font of this computer has {} of its {} letters.",
                    missing, used.size())));
  else
    report(PhDiagnostic::ok(
        std::format("{} triangles.", (faceCount + sideCount) / 3)));
  return PhMeshExtrude::meshOf(whole, _ownSides ? 1 : 0);
}

void PhTextComponent3d::onUnload() {
  _letters.clear();
  _apart.reset();
  _apartFrom = {};
  _face.reset();
  _fallback.reset();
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
      .meta(PhMeta::Widget, "phrases")
      .meta(PhMeta::WidgetSource, "wrapAtPhrases")
      .property("font", &Text::font, &Text::setFont)
      .meta(PhMeta::Description,
            "With none, one that the machine has, which on another machine may "
            "be another.")
      .property("fallbackFont", &Text::fallbackFont, &Text::setFallbackFont)
      .meta(PhMeta::Description,
            "For the letters the font lacks, as Japanese ones beside a Latin "
            "font. None is one of the machine's own that goes with it.")
      .property("fallbackSize", &Text::fallbackSize, &Text::setFallbackSize)
      .meta(PhMeta::Min, kPhLeastFallbackSize)
      .meta(PhMeta::Max, kPhMostFallbackSize)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "How large the letters the font lacks are beside its own: 0.9 is a "
            "tenth smaller.")
      .property("fallbackOffset", &Text::fallbackOffset,
                &Text::setFallbackOffset)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "How far up those letters are moved, as a part of the size; to the "
            "right in lines that go down.")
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
            "From one line to the next, against what the font asks for.")
      .property("wrapLength", &Text::wrapLength, &Text::setWrapLength)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "How long a line may be before it goes on in the next. 0 is as "
            "long as it is.")
      .property("wrapAtPhrases", &Text::wrapsAtPhrases,
                &Text::setWrapsAtPhrases)
      .meta(PhMeta::Description,
            "Lines of Japanese end with a whole phrase, as in a title. Click "
            "between two letters under the text to part one elsewhere.")
      .property("justified", &Text::isJustified, &Text::setJustified)
      .meta(PhMeta::Description,
            "Lines that go on in the next are as long as the wrap length: what "
            "is missing goes between their words, and between Chinese and "
            "Japanese letters. The last of a paragraph is aligned as ever.")
      .property("closeUpPunctuation", &Text::closesUpPunctuation,
                &Text::setClosesUpPunctuation)
      .meta(
          PhMeta::Description,
          "Brackets, commas and full stops of Chinese and Japanese without the "
          "empty half they have, where two of them meet and at both ends of "
          "a line.")
      .property("hangingPunctuation", &Text::hangsPunctuation,
                &Text::setHangsPunctuation)
      .meta(PhMeta::Description,
            "A Chinese or Japanese comma or full stop that a line has no room "
            "for stands beyond its end, and takes no letter along to the "
            "next line.")
      .property("ruby", &Text::readsRuby, &Text::setReadsRuby)
      .meta(PhMeta::Description,
            "Small letters over others say how those are read. Write them "
            "behind Chinese characters as 漢字《かんじ》, and behind others "
            "with a bar before the first: ｜Tokyo《とうきょう》. Letters in "
            "two of the brackets have dots over them: 《《so》》.")
      .property("vertical", &Text::isVertical, &Text::setVertical)
      .meta(PhMeta::Description,
            "Lines go down, and from right to left. Aligned left they begin at "
            "the node, and right they end there.")
      .property("uprightDigits", &Text::uprightDigits, &Text::setUprightDigits)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 4)
      .meta(PhMeta::EditorVisibleWhen, "vertical")
      .meta(PhMeta::EditorVisibleEquals, "true")
      .meta(PhMeta::Description,
            "Numbers of so many digits at most stand upright in such lines, "
            "side by side. Longer ones lie, as Latin letters do.");
}
