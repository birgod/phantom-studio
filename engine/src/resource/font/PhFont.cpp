#include "PhFont.hpp"
#include "PhFontLibrary.hpp" // FreeType — must precede msdfgen-ext
#include "PhFilePath.hpp"
#include "PhImage.hpp"
#include "PhReflection.hpp"

#include <msdfgen/msdfgen.h>
#include <msdfgen/msdfgen-ext.h>

#include <mapbox/earcut.hpp>

#include <array>
#include <cmath>
#include <cstring>
#include <fstream>
#include <map>
#include <mutex>
#include <tuple>
#include <unordered_map>

namespace {

// Flatten one msdfgen contour into an em-normalized, Y-up polyline. Linear
// edges contribute a single point; curves are subdivided.
void flattenContour(const msdfgen::Contour &contour, double upem,
                    std::vector<PhVector2f> &out) {
  constexpr int kCurveSteps = 10;
  for (const msdfgen::EdgeHolder &edge : contour.edges) {
    const msdfgen::EdgeSegment *seg = edge;
    int steps = dynamic_cast<const msdfgen::LinearSegment *>(seg) ? 1
                                                                  : kCurveSteps;
    for (int i = 0; i < steps; ++i) {
      msdfgen::Point2 p = seg->point(static_cast<double>(i) / steps);
      out.emplace_back(static_cast<float>(p.x / upem),
                       static_cast<float>(p.y / upem));
    }
  }
}

double signedArea(const std::vector<PhVector2f> &r) {
  double a = 0.0;
  for (size_t i = 0, n = r.size(); i < n; ++i) {
    const PhVector2f &p = r[i];
    const PhVector2f &q = r[(i + 1) % n];
    a += static_cast<double>(p.x()) * q.y() - static_cast<double>(q.x()) * p.y();
  }
  return 0.5 * a;
}

bool pointInRing(const PhVector2f &pt, const std::vector<PhVector2f> &r) {
  bool inside = false;
  for (size_t i = 0, j = r.size() - 1; i < r.size(); j = i++) {
    float xi = r[i].x(), yi = r[i].y(), xj = r[j].x(), yj = r[j].y();
    if (((yi > pt.y()) != (yj > pt.y())) &&
        (pt.x() < (xj - xi) * (pt.y() - yi) / (yj - yi) + xi))
      inside = !inside;
  }
  return inside;
}

std::vector<std::array<float, 2>> toRing(const std::vector<PhVector2f> &src,
                                         bool reverse) {
  std::vector<std::array<float, 2>> out(src.size());
  for (size_t i = 0; i < src.size(); ++i) {
    const PhVector2f &p = reverse ? src[src.size() - 1 - i] : src[i];
    out[i] = {p.x(), p.y()};
  }
  return out;
}

// Triangulate glyph contours using even-odd nesting: a contour at even
// containment depth is a filled outer, odd depth is a hole of the smallest
// enclosing outer. Each (outer + its holes) group is triangulated with earcut.
void buildMesh(const PhGlyphContours &contours, PhGlyphMesh &mesh) {
  const int n = static_cast<int>(contours.size());
  if (n == 0)
    return;

  std::vector<int> depth(n, 0);
  std::vector<PhVector2f> rep(n);
  for (int i = 0; i < n; ++i)
    rep[i] = contours[i].empty() ? PhVector2f(0.0f, 0.0f) : contours[i][0];
  for (int i = 0; i < n; ++i)
    for (int j = 0; j < n; ++j)
      if (i != j && pointInRing(rep[i], contours[j]))
        depth[i]++;

  for (int i = 0; i < n; ++i) {
    if (depth[i] % 2 != 0)
      continue; // hole, handled by its outer

    std::vector<std::vector<std::array<float, 2>>> poly;
    poly.push_back(toRing(contours[i], signedArea(contours[i]) < 0.0));
    for (int h = 0; h < n; ++h)
      if (depth[h] == depth[i] + 1 && pointInRing(rep[h], contours[i]))
        poly.push_back(toRing(contours[h], signedArea(contours[h]) > 0.0));

    std::vector<uint32_t> idx = mapbox::earcut<uint32_t>(poly);
    uint32_t base = static_cast<uint32_t>(mesh.vertices.size());
    for (const auto &ring : poly)
      for (const auto &p : ring)
        mesh.vertices.emplace_back(p[0], p[1]);
    for (uint32_t v : idx)
      mesh.indices.push_back(base + v);
  }
}

} // namespace

struct PhFont::Impl {
  std::string sourcePath;
  std::vector<unsigned char> fileData; // backs FT_New_Memory_Face
  FT_Face face = nullptr;
  msdfgen::FontHandle *msdfFont = nullptr;
  PhFontMetrics metrics;
  bool ready = false;

  mutable std::mutex mutex; // guards face glyph slot + caches
  mutable std::unordered_map<char32_t, PhGlyphContours> contourCache;
  mutable std::unordered_map<char32_t, PhGlyphMesh> meshCache;
  mutable std::map<std::tuple<char32_t, int, int>, PhGlyphBitmap> bitmapCache;

  // Assumes mutex held.
  const PhGlyphContours &contoursLocked(char32_t cp) const {
    auto it = contourCache.find(cp);
    if (it != contourCache.end())
      return it->second;

    PhGlyphContours contours;
    if (ready) {
      FT_UInt gi = FT_Get_Char_Index(face, cp);
      if (FT_Load_Glyph(face, gi, FT_LOAD_NO_SCALE) == 0) {
        msdfgen::Shape shape;
        if (readFreetypeOutline(shape, &face->glyph->outline) == 0) {
          double upem = static_cast<double>(metrics.unitsPerEm);
          for (const msdfgen::Contour &c : shape.contours) {
            std::vector<PhVector2f> ring;
            flattenContour(c, upem, ring);
            if (ring.size() >= 3)
              contours.push_back(std::move(ring));
          }
        }
      }
    }
    return contourCache.emplace(cp, std::move(contours)).first->second;
  }
};

PhFont::PhFont() : _impl(std::make_unique<Impl>()) {}

PhFont::~PhFont() {
  if (_impl->msdfFont)
    msdfgen::destroyFont(_impl->msdfFont);
  if (_impl->face) {
    std::lock_guard<std::mutex> lk(PhFontLibrary::instance().mutex());
    FT_Done_Face(_impl->face);
  }
}

void PhFont::setSourcePath(const std::string &path) {
  _impl->sourcePath = path;
}

const std::string &PhFont::getSourcePath() const { return _impl->sourcePath; }

bool PhFont::loadSource(const std::string &path) {
  setSourcePath(path);
  return true;
}

bool PhFont::isFaceReady() const { return _impl->ready; }

const PhFontMetrics &PhFont::metrics() const { return _impl->metrics; }

void PhFont::onLoad() {
  if (_impl->ready || _impl->sourcePath.empty())
    return;

  std::filesystem::path fsPath = PhFilePath::resolve(_impl->sourcePath);
  std::ifstream in(fsPath, std::ios::binary);
  if (!in)
    return;
  _impl->fileData.assign(std::istreambuf_iterator<char>(in),
                         std::istreambuf_iterator<char>());
  if (_impl->fileData.empty())
    return;

  auto &lib = PhFontLibrary::instance();
  {
    std::lock_guard<std::mutex> lk(lib.mutex());
    if (FT_New_Memory_Face(lib.handle(), _impl->fileData.data(),
                           static_cast<FT_Long>(_impl->fileData.size()), 0,
                           &_impl->face) != 0) {
      _impl->face = nullptr;
      return;
    }
  }

  float upem = static_cast<float>(_impl->face->units_per_EM);
  _impl->metrics.unitsPerEm = _impl->face->units_per_EM;
  _impl->metrics.ascent = _impl->face->ascender / upem;
  _impl->metrics.descent = _impl->face->descender / upem;
  _impl->metrics.lineHeight = _impl->face->height / upem;

  _impl->msdfFont = msdfgen::adoptFreetypeFont(_impl->face);
  _impl->ready = true;
}

void PhFont::onUnload() {
  std::lock_guard<std::mutex> lk(_impl->mutex);
  _impl->contourCache.clear();
  _impl->meshCache.clear();
  _impl->bitmapCache.clear();
  if (_impl->msdfFont) {
    msdfgen::destroyFont(_impl->msdfFont);
    _impl->msdfFont = nullptr;
  }
  if (_impl->face) {
    std::lock_guard<std::mutex> ll(PhFontLibrary::instance().mutex());
    FT_Done_Face(_impl->face);
    _impl->face = nullptr;
  }
  _impl->ready = false;
}

bool PhFont::hasGlyph(char32_t codepoint) const {
  if (!_impl->ready)
    return false;
  std::lock_guard<std::mutex> lk(_impl->mutex);
  return FT_Get_Char_Index(_impl->face, codepoint) != 0;
}

PhGlyphMetrics PhFont::glyphMetrics(char32_t codepoint) const {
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

float PhFont::kerning(char32_t left, char32_t right) const {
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

const PhGlyphContours &PhFont::glyphContours(char32_t codepoint) const {
  std::lock_guard<std::mutex> lk(_impl->mutex);
  return _impl->contoursLocked(codepoint);
}

const PhGlyphMesh &PhFont::glyphMesh(char32_t codepoint) const {
  std::lock_guard<std::mutex> lk(_impl->mutex);
  auto it = _impl->meshCache.find(codepoint);
  if (it != _impl->meshCache.end())
    return it->second;
  PhGlyphMesh mesh;
  buildMesh(_impl->contoursLocked(codepoint), mesh);
  return _impl->meshCache.emplace(codepoint, std::move(mesh)).first->second;
}

PhGlyphBitmap PhFont::glyphBitmap(char32_t codepoint, int pixelSize,
                                  PhFontRenderMode mode, float pxRange) const {
  if (!_impl->ready || pixelSize <= 0 || mode == PhFontRenderMode::Polygon)
    return {};

  std::lock_guard<std::mutex> lk(_impl->mutex);
  auto key = std::make_tuple(codepoint, pixelSize, static_cast<int>(mode));
  auto cached = _impl->bitmapCache.find(key);
  if (cached != _impl->bitmapCache.end())
    return cached->second;

  PhGlyphBitmap result;
  FT_UInt gi = FT_Get_Char_Index(_impl->face, codepoint);

  if (mode == PhFontRenderMode::Raster) {
    FT_Set_Pixel_Sizes(_impl->face, 0, static_cast<FT_UInt>(pixelSize));
    if (FT_Load_Glyph(_impl->face, gi, FT_LOAD_RENDER) == 0) {
      const FT_Bitmap &bmp = _impl->face->glyph->bitmap;
      if (bmp.width > 0 && bmp.rows > 0 &&
          bmp.pixel_mode == FT_PIXEL_MODE_GRAY) {
        auto img = std::make_shared<PhImage>(
            static_cast<int>(bmp.width), static_cast<int>(bmp.rows),
            PhImage::Format::R8);
        for (unsigned y = 0; y < bmp.rows; ++y)
          std::memcpy(img->data() + y * bmp.width,
                      bmp.buffer + y * bmp.pitch, bmp.width);
        result.image = std::move(img);
        result.offsetX = _impl->face->glyph->bitmap_left;
        result.offsetY = _impl->face->glyph->bitmap_top;
      }
    }
    return _impl->bitmapCache.emplace(key, std::move(result)).first->second;
  }

  // SDF / MSDF via msdfgen from the outline.
  if (FT_Load_Glyph(_impl->face, gi, FT_LOAD_NO_SCALE) != 0)
    return _impl->bitmapCache.emplace(key, std::move(result)).first->second;

  msdfgen::Shape shape;
  if (readFreetypeOutline(shape, &_impl->face->glyph->outline) != 0 ||
      shape.contours.empty())
    return _impl->bitmapCache.emplace(key, std::move(result)).first->second;
  shape.normalize();

  double upem = static_cast<double>(_impl->metrics.unitsPerEm);
  double scale = static_cast<double>(pixelSize) / upem;
  double range = pxRange / scale;
  int pad = static_cast<int>(std::ceil(pxRange));

  msdfgen::Shape::Bounds b = shape.getBounds();
  int w = static_cast<int>(std::ceil((b.r - b.l) * scale)) + 2 * pad;
  int h = static_cast<int>(std::ceil((b.t - b.b) * scale)) + 2 * pad;
  if (w <= 0 || h <= 0)
    return _impl->bitmapCache.emplace(key, std::move(result)).first->second;

  msdfgen::Vector2 sc(scale, scale);
  msdfgen::Vector2 tr(pad / scale - b.l, pad / scale - b.b);

  if (mode == PhFontRenderMode::MSDF) {
    msdfgen::edgeColoringSimple(shape, 3.0);
    msdfgen::Bitmap<float, 3> field(w, h);
    msdfgen::generateMSDF(field, shape, range, sc, tr);
    auto img = std::make_shared<PhImage>(w, h, PhImage::Format::RGB8);
    uint8_t *dst = img->data();
    for (int y = 0; y < h; ++y)
      for (int x = 0; x < w; ++x) {
        const float *px = field(x, h - 1 - y);
        uint8_t *o = dst + (static_cast<size_t>(y) * w + x) * 3;
        o[0] = msdfgen::pixelFloatToByte(px[0]);
        o[1] = msdfgen::pixelFloatToByte(px[1]);
        o[2] = msdfgen::pixelFloatToByte(px[2]);
      }
    result.image = std::move(img);
  } else { // SDF
    msdfgen::Bitmap<float, 1> field(w, h);
    msdfgen::generateSDF(field, shape, range, sc, tr);
    auto img = std::make_shared<PhImage>(w, h, PhImage::Format::R8);
    uint8_t *dst = img->data();
    for (int y = 0; y < h; ++y)
      for (int x = 0; x < w; ++x)
        dst[static_cast<size_t>(y) * w + x] =
            msdfgen::pixelFloatToByte(*field(x, h - 1 - y));
    result.image = std::move(img);
  }

  result.offsetX = static_cast<int>(std::round(b.l * scale)) - pad;
  result.offsetY = static_cast<int>(std::round(b.t * scale)) + pad;
  result.pxRange = pxRange;
  return _impl->bitmapCache.emplace(key, std::move(result)).first->second;
}

PH_REGISTRATION {
  PhType<PhFont>("PhFont")
      .constructor<>()
      .base_class<PhResource>()
      .type_meta("extensions", "ttf otf")
      .type_meta("preload", false)
      .property("sourcePath", &PhFont::getSourcePath, &PhFont::setSourcePath);
}
