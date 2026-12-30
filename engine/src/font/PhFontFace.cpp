#include "font/PhFontFace.hpp"

#include "core/PhImage.hpp"
#include "font/PhFontLibrary.hpp" // FreeType
#include "os/PhFile.hpp"

#include FT_OUTLINE_H
#include FT_TRUETYPE_TABLES_H

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <map>
#include <mutex>
#include <optional>
#include <span>
#include <unordered_map>
#include <utility>

#include <hb-ot.h>
#include <hb.h>
#include <tesselator.h>

namespace {

// How many lines to draw a curve as: enough that none is off it by more than
// this part of the em, a fifth of a pixel in a letter 2000 pixels high. A small
// curve has a few more than that takes, for the sides of a solid letter.
int stepsFor(double bend, int least) {
  constexpr double kOff = 1e-4;
  constexpr int kMost = 64;
  const double steps = std::ceil(std::sqrt(bend / kOff));
  return steps < kMost ? std::max(static_cast<int>(steps), least) : kMost;
}

// Extract glyph contours straight from a FreeType outline (FT_LOAD_NO_SCALE, so
// coordinates are in font units) into em-normalized, Y-up polylines. Béziers
// are flattened; the previous on-curve point seeds each segment.
struct OutlineSink {
  PhGlyphContours *contours;
  std::vector<PhVector2f> current;
  double em;
  FT_Vector last{0, 0};

  void flush() {
    if (current.size() >= 3)
      contours->push_back(std::move(current));
    current.clear();
  }
  PhVector2f n(const FT_Vector *v) const {
    return PhVector2f(static_cast<float>(v->x / em),
                      static_cast<float>(v->y / em));
  }
};

int outlineMoveTo(const FT_Vector *to, void *user) {
  auto *s = static_cast<OutlineSink *>(user);
  s->flush();
  s->current.push_back(s->n(to));
  s->last = *to;
  return 0;
}
int outlineLineTo(const FT_Vector *to, void *user) {
  auto *s = static_cast<OutlineSink *>(user);
  s->current.push_back(s->n(to));
  s->last = *to;
  return 0;
}
int outlineConicTo(const FT_Vector *ctrl, const FT_Vector *to, void *user) {
  auto *s = static_cast<OutlineSink *>(user);
  double x0 = s->last.x, y0 = s->last.y;
  const int steps = stepsFor(
      std::hypot(x0 - 2.0 * ctrl->x + to->x, y0 - 2.0 * ctrl->y + to->y) /
          s->em / 4.0,
      10);
  for (int i = 1; i <= steps; ++i) {
    double t = static_cast<double>(i) / steps, u = 1.0 - t;
    double x = u * u * x0 + 2 * u * t * ctrl->x + t * t * to->x;
    double y = u * u * y0 + 2 * u * t * ctrl->y + t * t * to->y;
    s->current.emplace_back(static_cast<float>(x / s->em),
                            static_cast<float>(y / s->em));
  }
  s->last = *to;
  return 0;
}
int outlineCubicTo(const FT_Vector *c1, const FT_Vector *c2,
                   const FT_Vector *to, void *user) {
  auto *s = static_cast<OutlineSink *>(user);
  double x0 = s->last.x, y0 = s->last.y;
  const double bend = std::max(
      std::hypot(x0 - 2.0 * c1->x + c2->x, y0 - 2.0 * c1->y + c2->y),
      std::hypot(c1->x - 2.0 * c2->x + to->x, c1->y - 2.0 * c2->y + to->y));
  const int steps = stepsFor(bend / s->em * 0.75, 12);
  for (int i = 1; i <= steps; ++i) {
    double t = static_cast<double>(i) / steps, u = 1.0 - t;
    double x = u * u * u * x0 + 3 * u * u * t * c1->x + 3 * u * t * t * c2->x +
               t * t * t * to->x;
    double y = u * u * u * y0 + 3 * u * u * t * c1->y + 3 * u * t * t * c2->y +
               t * t * t * to->y;
    s->current.emplace_back(static_cast<float>(x / s->em),
                            static_cast<float>(y / s->em));
  }
  s->last = *to;
  return 0;
}

// Decompose the current glyph slot's outline (already FT_Load_Glyph'd with
// FT_LOAD_NO_SCALE) into em-normalized contours.
void extractContours(FT_Face face, double em, PhGlyphContours &out) {
  FT_Outline_Funcs funcs{};
  funcs.move_to = outlineMoveTo;
  funcs.line_to = outlineLineTo;
  funcs.conic_to = outlineConicTo;
  funcs.cubic_to = outlineCubicTo;
  OutlineSink sink{&out, {}, em, {0, 0}};
  if (FT_Outline_Decompose(&face->glyph->outline, &funcs, &sink) == 0)
    sink.flush();
}

struct PathSink {
  PhVectorPath path;
  double em;
  PhVector2f last{0.0f, 0.0f};

  PhVector2f n(const FT_Vector *v) const {
    return PhVector2f(static_cast<float>(v->x / em),
                      static_cast<float>(v->y / em));
  }
  void end() {
    if (!path.steps.empty())
      path.close();
  }
};

// The outline of the current glyph slot, as extractContours() has it.
PhVectorPath extractPath(FT_Face face, double em) {
  FT_Outline_Funcs funcs{};
  funcs.move_to = [](const FT_Vector *to, void *user) {
    auto *s = static_cast<PathSink *>(user);
    s->end();
    s->path.moveTo(s->last = s->n(to));
    return 0;
  };
  funcs.line_to = [](const FT_Vector *to, void *user) {
    auto *s = static_cast<PathSink *>(user);
    s->path.lineTo(s->last = s->n(to));
    return 0;
  };
  funcs.conic_to = [](const FT_Vector *ctrl, const FT_Vector *to, void *user) {
    auto *s = static_cast<PathSink *>(user);
    const PhVector2f handle = s->n(ctrl), end = s->n(to);
    s->path.cubicTo(s->last + (handle - s->last) * (2.0f / 3.0f),
                    end + (handle - end) * (2.0f / 3.0f), end);
    s->last = end;
    return 0;
  };
  funcs.cubic_to = [](const FT_Vector *c1, const FT_Vector *c2,
                      const FT_Vector *to, void *user) {
    auto *s = static_cast<PathSink *>(user);
    s->path.cubicTo(s->n(c1), s->n(c2), s->n(to));
    s->last = s->n(to);
    return 0;
  };
  PathSink sink{{}, em};
  if (FT_Outline_Decompose(&face->glyph->outline, &funcs, &sink) != 0)
    return {};
  sink.end();
  return std::move(sink.path);
}

// Triangulate glyph contours with libtess2 under the non-zero winding rule that
// fonts use. Feeding all contours lets the tessellator resolve counters, cross
// bars and nested/self-winding outlines (e.g. the 'A' counter) correctly —
// cases a simple polygon-with-holes triangulator cannot handle.
void buildMesh(const PhGlyphContours &contours, PhGlyphMesh &mesh) {
  if (contours.empty())
    return;

  TESStesselator *tess = tessNewTess(nullptr);
  if (!tess)
    return;

  std::vector<std::vector<TESSreal>> rings;
  rings.reserve(contours.size());
  for (const std::vector<PhVector2f> &c : contours) {
    if (c.size() < 3)
      continue;
    std::vector<TESSreal> pts;
    pts.reserve(c.size() * 2);
    for (const PhVector2f &p : c) {
      pts.push_back(p.x());
      pts.push_back(p.y());
    }
    rings.push_back(std::move(pts));
    tessAddContour(tess, 2, rings.back().data(), sizeof(TESSreal) * 2,
                   static_cast<int>(c.size()));
  }

  if (tessTesselate(tess, TESS_WINDING_NONZERO, TESS_POLYGONS, 3, 2, nullptr)) {
    const TESSreal *verts = tessGetVertices(tess);
    const int vcount = tessGetVertexCount(tess);
    const TESSindex *elems = tessGetElements(tess);
    const int ecount = tessGetElementCount(tess);

    mesh.vertices.reserve(vcount);
    for (int i = 0; i < vcount; ++i)
      mesh.vertices.emplace_back(static_cast<float>(verts[i * 2]),
                                 static_cast<float>(verts[i * 2 + 1]));

    mesh.indices.reserve(ecount * 3);
    for (int i = 0; i < ecount; ++i) {
      const TESSindex *poly = &elems[i * 3];
      if (poly[0] == TESS_UNDEF || poly[1] == TESS_UNDEF ||
          poly[2] == TESS_UNDEF)
        continue;
      mesh.indices.push_back(static_cast<uint32_t>(poly[0]));
      mesh.indices.push_back(static_cast<uint32_t>(poly[1]));
      mesh.indices.push_back(static_cast<uint32_t>(poly[2]));
    }
  }

  tessDeleteTess(tess);
}

// As far as the font says of itself.
bool hasSerifs(FT_Face face) {
  const auto *about =
      static_cast<const TT_OS2 *>(FT_Get_Sfnt_Table(face, FT_SFNT_OS2));
  if (!about)
    return false;
  constexpr int kLatinText = 2, kFirstWith = 2, kLastWith = 10;
  if (about->panose[0] == kLatinText && about->panose[1] >= kFirstWith)
    return about->panose[1] <= kLastWith;
  const int family = about->sFamilyClass >> 8;
  return (family >= 1 && family <= 5) || family == 7;
}

} // namespace

struct PhFontFace::Impl {
  std::vector<unsigned char> fileData; // backs FT_New_Memory_Face
  FT_Face face = nullptr;
  hb_font_t *shaper = nullptr; // reads fileData too; never changed
  PhFontMetrics metrics;
  std::string file;
  int index = 0;
  PhFontLook look;
  uint32_t serial = 0; // never the same twice
  bool ready = false;

  mutable std::mutex mutex; // guards face glyph slot + caches
  mutable std::unordered_map<PhGlyph, PhGlyphContours> contourCache;
  mutable std::unordered_map<PhGlyph, PhGlyphMesh> meshCache;
  mutable std::map<std::pair<PhGlyph, int>, PhGlyphBitmap> bitmapCache;

  bool measuresDown = false; // has what lines that go down need
  // Of a TrueType font that has it, how far below the top of its place each
  // glyph begins. HarfBuzz takes that of a part where a glyph is made of parts.
  std::span<const uint8_t> vmtx; // in fileData
  size_t vmtxPairs = 0;          // glyphs with an advance there as well
  std::optional<float> topBearing(PhGlyph glyph) const {
    const size_t of = static_cast<size_t>(glyph);
    const size_t at = of < vmtxPairs ? of * 4 + 2 : vmtxPairs * 2 + of * 2;
    if (vmtxPairs == 0 || at + 2 > vmtx.size())
      return std::nullopt;
    return static_cast<float>(
               static_cast<int16_t>(vmtx[at] << 8 | vmtx[at + 1])) /
           static_cast<float>(metrics.unitsPerEm);
  }

  // Hands over each glyph of it, with its place.
  template <typename Take>
  void shape(std::span<const char32_t> text, size_t from, size_t count,
             uint32_t script, hb_direction_t direction, bool ligatures,
             Take &&take) const {
    hb_buffer_t *buffer = hb_buffer_create();
    hb_buffer_add_utf32(buffer, reinterpret_cast<const uint32_t *>(text.data()),
                        static_cast<int>(text.size()),
                        static_cast<unsigned>(from), static_cast<int>(count));
    hb_buffer_set_script(buffer, hb_script_from_iso15924_tag(script));
    hb_buffer_set_direction(buffer, direction);
    hb_buffer_guess_segment_properties(buffer);
    const hb_feature_t apart[] = {
        {HB_TAG('l', 'i', 'g', 'a'), 0, HB_FEATURE_GLOBAL_START,
         HB_FEATURE_GLOBAL_END},
        {HB_TAG('c', 'l', 'i', 'g'), 0, HB_FEATURE_GLOBAL_START,
         HB_FEATURE_GLOBAL_END}};
    hb_shape(shaper, buffer, apart, ligatures ? 0 : 2);
    unsigned made = 0;
    const hb_glyph_info_t *infos = hb_buffer_get_glyph_infos(buffer, &made);
    const hb_glyph_position_t *places =
        hb_buffer_get_glyph_positions(buffer, &made);
    for (unsigned i = 0; i < made; ++i)
      take(infos[i], places[i]);
    hb_buffer_destroy(buffer);
  }

  // Assumes mutex held.
  const PhGlyphContours &contoursLocked(PhGlyph glyph) const {
    auto it = contourCache.find(glyph);
    if (it != contourCache.end())
      return it->second;

    PhGlyphContours contours;
    if (ready) {
      if (FT_Load_Glyph(face, static_cast<FT_UInt>(glyph), FT_LOAD_NO_SCALE) ==
          0)
        extractContours(face, static_cast<double>(metrics.unitsPerEm),
                        contours);
    }
    return contourCache.emplace(glyph, std::move(contours)).first->second;
  }
};

PhFontFace::PhFontFace() : _impl(std::make_unique<Impl>()) {}

PhFontFace::~PhFontFace() { close(); }

bool PhFontFace::isReady() const { return _impl->ready; }
const std::string &PhFontFace::file() const { return _impl->file; }
int PhFontFace::index() const { return _impl->index; }
PhFontLook PhFontFace::look() const { return _impl->look; }
uint64_t PhFontFace::keyOf(PhGlyph glyph) const {
  return static_cast<uint64_t>(_impl->serial) << 32 |
         static_cast<uint32_t>(glyph);
}
const PhFontMetrics &PhFontFace::metrics() const { return _impl->metrics; }

bool PhFontFace::open(const std::string &file, int index) {
  close();
  if (file.empty())
    return false;

  PhFile fontFile(file);
  if (!fontFile.open(PhFile::ReadOnly))
    return false;
  _impl->fileData = fontFile.readAllBytes();
  if (_impl->fileData.empty())
    return false;

  auto &lib = PhFontLibrary::instance();
  {
    std::lock_guard<std::mutex> lk(lib.mutex());
    if (FT_New_Memory_Face(lib.handle(), _impl->fileData.data(),
                           static_cast<FT_Long>(_impl->fileData.size()), index,
                           &_impl->face) != 0) {
      _impl->face = nullptr;
      _impl->fileData.clear();
      return false;
    }
  }

  float upem = static_cast<float>(_impl->face->units_per_EM);
  _impl->metrics.unitsPerEm = _impl->face->units_per_EM;
  _impl->metrics.ascent = _impl->face->ascender / upem;
  _impl->metrics.descent = _impl->face->descender / upem;
  _impl->metrics.lineHeight = _impl->face->height / upem;
  // The number of a variable font has the one of its instances above bit 16.
  hb_blob_t *blob =
      hb_blob_create(reinterpret_cast<const char *>(_impl->fileData.data()),
                     static_cast<unsigned>(_impl->fileData.size()),
                     HB_MEMORY_MODE_READONLY, nullptr, nullptr);
  hb_face_t *shaped =
      hb_face_create(blob, static_cast<unsigned>(index) & 0xffff);
  hb_blob_destroy(blob);
  // None in what is no OpenType; that is laid out letter by letter.
  if (hb_face_get_glyph_count(shaped) > 0) {
    _impl->shaper = hb_font_create(shaped);
    hb_font_set_scale(_impl->shaper, _impl->metrics.unitsPerEm,
                      _impl->metrics.unitsPerEm);
    if (const int instance = index >> 16; instance > 0)
      hb_font_set_var_named_instance(_impl->shaper,
                                     static_cast<unsigned>(instance - 1));
    if (const float weight =
            hb_style_get_value(_impl->shaper, HB_STYLE_TAG_WEIGHT);
        weight >= 1.0f && weight <= 1000.0f)
      _impl->look.weight = static_cast<int>(std::lround(weight));
    hb_font_make_immutable(_impl->shaper);
    hb_blob_t *down =
        hb_face_reference_table(shaped, HB_TAG('v', 'm', 't', 'x'));
    unsigned size = 0;
    const char *bytes = hb_blob_get_data(down, &size);
    _impl->measuresDown = size > 0;
    hb_blob_t *outlines =
        hb_face_reference_table(shaped, HB_TAG('g', 'l', 'y', 'f'));
    hb_blob_t *header =
        hb_face_reference_table(shaped, HB_TAG('v', 'h', 'e', 'a'));
    unsigned headerSize = 0;
    const auto *of = reinterpret_cast<const uint8_t *>(
        hb_blob_get_data(header, &headerSize));
    if (hb_blob_get_length(outlines) > 0 && headerSize >= 36 &&
        index >> 16 == 0) {
      _impl->vmtx = {reinterpret_cast<const uint8_t *>(bytes), size};
      _impl->vmtxPairs = static_cast<size_t>(of[34] << 8 | of[35]);
    }
    hb_blob_destroy(header);
    hb_blob_destroy(outlines);
    hb_blob_destroy(down);
  }
  hb_face_destroy(shaped);
  _impl->file = file;
  _impl->index = index;
  _impl->look.hasSerifs = hasSerifs(_impl->face);
  static std::atomic<uint32_t> serials{0};
  _impl->serial = ++serials;
  _impl->ready = true;
  return true;
}

void PhFontFace::close() {
  std::lock_guard<std::mutex> lk(_impl->mutex);
  _impl->contourCache.clear();
  _impl->meshCache.clear();
  _impl->bitmapCache.clear();
  hb_font_destroy(std::exchange(_impl->shaper, nullptr));
  if (_impl->face) {
    std::lock_guard<std::mutex> ll(PhFontLibrary::instance().mutex());
    FT_Done_Face(_impl->face);
    _impl->face = nullptr;
  }
  _impl->fileData.clear();
  _impl->measuresDown = false;
  _impl->vmtx = {};
  _impl->vmtxPairs = 0;
  _impl->metrics = {};
  _impl->file.clear();
  _impl->index = 0;
  _impl->look = {};
  _impl->ready = false;
}

PhGlyph PhFontFace::glyphOf(char32_t codepoint) const {
  if (!_impl->ready)
    return {};
  std::lock_guard<std::mutex> lk(_impl->mutex);
  return PhGlyph{FT_Get_Char_Index(_impl->face, codepoint)};
}

std::vector<PhShapedGlyph>
PhFontFace::shape(std::span<const char32_t> text, size_t from, size_t count,
                  uint32_t script, bool isRightToLeft, bool ligatures) const {
  std::vector<PhShapedGlyph> glyphs;
  if (!_impl->ready || count == 0)
    return glyphs;
  if (!_impl->shaper) {
    for (size_t i = from; i < from + count; ++i) {
      if (i > from)
        glyphs.back().advance += kerning(text[i - 1], text[i]);
      const PhGlyph glyph = glyphOf(text[i]);
      glyphs.push_back({glyph, static_cast<uint32_t>(i),
                        glyphMetrics(glyph).advance, 0.0f, 0.0f});
    }
    if (isRightToLeft)
      std::ranges::reverse(glyphs);
    return glyphs;
  }
  const float em = 1.0f / static_cast<float>(_impl->metrics.unitsPerEm);
  _impl->shape(
      text, from, count, script,
      isRightToLeft ? HB_DIRECTION_RTL : HB_DIRECTION_LTR, ligatures,
      [&](const hb_glyph_info_t &info, const hb_glyph_position_t &place) {
        glyphs.push_back({PhGlyph{info.codepoint}, info.cluster,
                          static_cast<float>(place.x_advance) * em,
                          static_cast<float>(place.x_offset) * em,
                          static_cast<float>(place.y_offset) * em});
      });
  return glyphs;
}

std::vector<PhShapedGlyph> PhFontFace::shapeDown(std::span<const char32_t> text,
                                                 size_t from, size_t count,
                                                 uint32_t script,
                                                 bool ligatures) const {
  std::vector<PhShapedGlyph> glyphs;
  if (!_impl->ready || count == 0)
    return glyphs;
  const float em = 1.0f / static_cast<float>(_impl->metrics.unitsPerEm);
  if (_impl->shaper)
    _impl->shape(
        text, from, count, script, HB_DIRECTION_TTB, ligatures,
        [&](const hb_glyph_info_t &info, const hb_glyph_position_t &place) {
          glyphs.push_back({PhGlyph{info.codepoint}, info.cluster,
                            static_cast<float>(-place.y_advance) * em,
                            static_cast<float>(place.x_offset) * em,
                            static_cast<float>(place.y_offset) * em});
        });
  else
    for (size_t i = from; i < from + count; ++i)
      glyphs.push_back({glyphOf(text[i]), static_cast<uint32_t>(i)});
  if (_impl->measuresDown) {
    for (size_t i = 0; i < glyphs.size(); ++i) {
      PhShapedGlyph &glyph = glyphs[i];
      // A mark is where the shaping puts it.
      const bool isAlone =
          (i == 0 || glyphs[i - 1].cluster != glyph.cluster) &&
          (i + 1 == glyphs.size() || glyphs[i + 1].cluster != glyph.cluster);
      if (const auto top = _impl->topBearing(glyph.glyph); top && isAlone)
        glyph.y = -(glyphMetrics(glyph.glyph).bearingY + *top);
    }
    return glyphs;
  }
  // The font says nothing of such lines: each letter has a square of its own,
  // and a mark goes on from it as it would in a line across.
  float pen = 0.0f;
  for (size_t i = 0; i < glyphs.size(); ++i) {
    PhShapedGlyph &glyph = glyphs[i];
    const float width = glyphMetrics(glyph.glyph).advance;
    const bool isMark = i > 0 && glyphs[i - 1].cluster == glyph.cluster;
    if (!isMark)
      pen = width * -0.5f;
    glyph.advance = isMark ? 0.0f : 1.0f;
    glyph.x = pen;
    glyph.y = -kSquareTop;
    pen += width;
  }
  return glyphs;
}

PhGlyphMetrics PhFontFace::glyphMetrics(PhGlyph glyph) const {
  PhGlyphMetrics m;
  if (!_impl->ready)
    return m;
  std::lock_guard<std::mutex> lk(_impl->mutex);
  if (FT_Load_Glyph(_impl->face, static_cast<FT_UInt>(glyph),
                    FT_LOAD_NO_SCALE) != 0)
    return m;
  float upem = static_cast<float>(_impl->metrics.unitsPerEm);
  const FT_Glyph_Metrics &gm = _impl->face->glyph->metrics;
  m.advance = gm.horiAdvance / upem;
  m.bearingX = gm.horiBearingX / upem;
  m.bearingY = gm.horiBearingY / upem;
  m.width = gm.width / upem;
  m.height = gm.height / upem;
  m.hasOutline = _impl->face->glyph->outline.n_contours > 0;
  return m;
}

float PhFontFace::kerning(char32_t left, char32_t right) const {
  if (!_impl->ready || !FT_HAS_KERNING(_impl->face))
    return 0.0f;
  std::lock_guard<std::mutex> lk(_impl->mutex);
  FT_UInt gl = FT_Get_Char_Index(_impl->face, left);
  FT_UInt gr = FT_Get_Char_Index(_impl->face, right);
  FT_Vector kv;
  if (FT_Get_Kerning(_impl->face, gl, gr, FT_KERNING_UNSCALED, &kv) != 0)
    return 0.0f;
  return kv.x / static_cast<float>(_impl->metrics.unitsPerEm);
}

const PhGlyphContours &PhFontFace::glyphContours(PhGlyph glyph) const {
  std::lock_guard<std::mutex> lk(_impl->mutex);
  return _impl->contoursLocked(glyph);
}

PhVectorPath PhFontFace::glyphPath(PhGlyph glyph) const {
  std::lock_guard<std::mutex> lk(_impl->mutex);
  if (!_impl->ready || FT_Load_Glyph(_impl->face, static_cast<FT_UInt>(glyph),
                                     FT_LOAD_NO_SCALE) != 0)
    return {};
  return extractPath(_impl->face,
                     static_cast<double>(_impl->metrics.unitsPerEm));
}

const PhGlyphMesh &PhFontFace::glyphMesh(PhGlyph glyph) const {
  std::lock_guard<std::mutex> lk(_impl->mutex);
  auto it = _impl->meshCache.find(glyph);
  if (it != _impl->meshCache.end())
    return it->second;
  PhGlyphMesh mesh;
  buildMesh(_impl->contoursLocked(glyph), mesh);
  return _impl->meshCache.emplace(glyph, std::move(mesh)).first->second;
}

PhGlyphBitmap PhFontFace::glyphBitmap(PhGlyph glyph, int pixelSize) const {
  if (!_impl->ready || pixelSize <= 0)
    return {};

  std::lock_guard<std::mutex> lk(_impl->mutex);
  auto key = std::make_pair(glyph, pixelSize);
  auto cached = _impl->bitmapCache.find(key);
  if (cached != _impl->bitmapCache.end())
    return cached->second;

  PhGlyphBitmap result;
  FT_Set_Pixel_Sizes(_impl->face, 0, static_cast<FT_UInt>(pixelSize));
  if (FT_Load_Glyph(_impl->face, static_cast<FT_UInt>(glyph), FT_LOAD_RENDER) ==
      0) {
    const FT_Bitmap &bmp = _impl->face->glyph->bitmap;
    if (bmp.width > 0 && bmp.rows > 0 && bmp.pixel_mode == FT_PIXEL_MODE_GRAY) {
      auto img = std::make_shared<PhImage>(static_cast<int>(bmp.width),
                                           static_cast<int>(bmp.rows),
                                           PhImage::Format::R8);
      for (unsigned y = 0; y < bmp.rows; ++y)
        std::memcpy(img->data() + y * bmp.width, bmp.buffer + y * bmp.pitch,
                    bmp.width);
      result.image = std::move(img);
      result.offsetX = _impl->face->glyph->bitmap_left;
      result.offsetY = _impl->face->glyph->bitmap_top;
    }
  }
  return _impl->bitmapCache.emplace(key, std::move(result)).first->second;
}
