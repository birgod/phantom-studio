#include "font/PhFontFace.hpp"

#include "core/PhImage.hpp"
#include "font/PhFontLibrary.hpp" // FreeType
#include "os/PhFile.hpp"

#include FT_OUTLINE_H

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <mutex>
#include <unordered_map>
#include <utility>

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

} // namespace

struct PhFontFace::Impl {
  std::vector<unsigned char> fileData; // backs FT_New_Memory_Face
  FT_Face face = nullptr;
  PhFontMetrics metrics;
  bool ready = false;

  mutable std::mutex mutex; // guards face glyph slot + caches
  mutable std::unordered_map<char32_t, PhGlyphContours> contourCache;
  mutable std::unordered_map<char32_t, PhGlyphMesh> meshCache;
  mutable std::map<std::pair<char32_t, int>, PhGlyphBitmap> bitmapCache;

  // Assumes mutex held.
  const PhGlyphContours &contoursLocked(char32_t cp) const {
    auto it = contourCache.find(cp);
    if (it != contourCache.end())
      return it->second;

    PhGlyphContours contours;
    if (ready) {
      FT_UInt gi = FT_Get_Char_Index(face, cp);
      if (FT_Load_Glyph(face, gi, FT_LOAD_NO_SCALE) == 0)
        extractContours(face, static_cast<double>(metrics.unitsPerEm),
                        contours);
    }
    return contourCache.emplace(cp, std::move(contours)).first->second;
  }
};

PhFontFace::PhFontFace() : _impl(std::make_unique<Impl>()) {}

PhFontFace::~PhFontFace() { close(); }

bool PhFontFace::isReady() const { return _impl->ready; }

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
  _impl->ready = true;
  return true;
}

void PhFontFace::close() {
  std::lock_guard<std::mutex> lk(_impl->mutex);
  _impl->contourCache.clear();
  _impl->meshCache.clear();
  _impl->bitmapCache.clear();
  if (_impl->face) {
    std::lock_guard<std::mutex> ll(PhFontLibrary::instance().mutex());
    FT_Done_Face(_impl->face);
    _impl->face = nullptr;
  }
  _impl->fileData.clear();
  _impl->metrics = {};
  _impl->ready = false;
}

bool PhFontFace::hasGlyph(char32_t codepoint) const {
  if (!_impl->ready)
    return false;
  std::lock_guard<std::mutex> lk(_impl->mutex);
  return FT_Get_Char_Index(_impl->face, codepoint) != 0;
}

PhGlyphMetrics PhFontFace::glyphMetrics(char32_t codepoint) const {
  PhGlyphMetrics m;
  if (!_impl->ready)
    return m;
  std::lock_guard<std::mutex> lk(_impl->mutex);
  FT_UInt gi = FT_Get_Char_Index(_impl->face, codepoint);
  if (FT_Load_Glyph(_impl->face, gi, FT_LOAD_NO_SCALE) != 0)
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

const PhGlyphContours &PhFontFace::glyphContours(char32_t codepoint) const {
  std::lock_guard<std::mutex> lk(_impl->mutex);
  return _impl->contoursLocked(codepoint);
}

const PhGlyphMesh &PhFontFace::glyphMesh(char32_t codepoint) const {
  std::lock_guard<std::mutex> lk(_impl->mutex);
  auto it = _impl->meshCache.find(codepoint);
  if (it != _impl->meshCache.end())
    return it->second;
  PhGlyphMesh mesh;
  buildMesh(_impl->contoursLocked(codepoint), mesh);
  return _impl->meshCache.emplace(codepoint, std::move(mesh)).first->second;
}

PhGlyphBitmap PhFontFace::glyphBitmap(char32_t codepoint, int pixelSize) const {
  if (!_impl->ready || pixelSize <= 0)
    return {};

  std::lock_guard<std::mutex> lk(_impl->mutex);
  auto key = std::make_pair(codepoint, pixelSize);
  auto cached = _impl->bitmapCache.find(key);
  if (cached != _impl->bitmapCache.end())
    return cached->second;

  PhGlyphBitmap result;
  FT_UInt gi = FT_Get_Char_Index(_impl->face, codepoint);
  FT_Set_Pixel_Sizes(_impl->face, 0, static_cast<FT_UInt>(pixelSize));
  if (FT_Load_Glyph(_impl->face, gi, FT_LOAD_RENDER) == 0) {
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
