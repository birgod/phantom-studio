#include "animation/PhLottie.hpp"

#include "animation/PhLottieContents.hpp"
#include "animation/PhLottieFile.hpp"
#include "animation/PhLottieFonts.hpp"
#include "codec/PhCodecs.hpp"
#include "core/PhBase64.hpp"
#include "core/PhImage.hpp"
#include "core/PhImageOps.hpp"
#include "core/PhLog.hpp"
#include "os/PhFile.hpp"
#include "serialization/PhArchive.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <mutex>
#include <numbers>
#include <optional>
#include <unordered_map>
#include <utility>
#include <vector>

#include <thorvg.h>
#include <thorvg_lottie.h>

// ThorVG has no getters for trimmed paths, blend modes and effects: what is
// used of these headers has to be looked at with every new version of it.
#include <tvgPaint.h>
#include <tvgPicture.h>
#include <tvgScene.h>
#include <tvgShape.h>
#include <tvgText.h>

namespace {

using Canvas = PhVectorCanvas2d;
using ImagePtr = std::shared_ptr<const PhImage>;
// Of ThorVG's paints, by where their pixels are.
struct Shown {
  ImagePtr image;
  std::optional<PhLottie::Fit> fit; // of one in place of the file's own
};
using ImageMap = std::map<const void *, Shown>;

Canvas::Transform transformOf(const tvg::Matrix &m) {
  return {m.e11, m.e21, m.e12, m.e22, m.e13, m.e23};
}

PhColor colorOf(uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) {
  return {r / 255.0f, g / 255.0f, b / 255.0f, a / 255.0f};
}

// Between two frames of which one has more points ThorVG makes as many as the
// other has, and all the steps.
bool isWhole(const tvg::RenderPath &path) {
  size_t points = 0;
  for (uint32_t i = 0; i < path.cmds.count; ++i)
    points += path.cmds[i] == tvg::PathCommand::CubicTo ? 3
              : path.cmds[i] == tvg::PathCommand::Close ? 0
                                                        : 1;
  return points <= path.pts.count;
}

Canvas::Path pathOf(const tvg::RenderPath &from) {
  using Step = Canvas::Path::Step;
  Canvas::Path path;
  path.steps.reserve(from.cmds.count);
  path.points.reserve(from.pts.count);
  for (uint32_t i = 0; i < from.cmds.count; ++i)
    switch (from.cmds[i]) {
    case tvg::PathCommand::MoveTo:
      path.steps.push_back(Step::Move);
      break;
    case tvg::PathCommand::LineTo:
      path.steps.push_back(Step::Line);
      break;
    case tvg::PathCommand::CubicTo:
      path.steps.push_back(Step::Cubic);
      break;
    case tvg::PathCommand::Close:
      path.steps.push_back(Step::Close);
      break;
    }
  for (uint32_t i = 0; i < from.pts.count; ++i)
    path.points.emplace_back(from.pts[i].x, from.pts[i].y);
  return path;
}

PhOutlines::Rule ruleOf(const tvg::RenderShape &shape) {
  return shape.rule == tvg::FillRule::EvenOdd ? PhOutlines::Rule::EvenOdd
                                              : PhOutlines::Rule::NonZero;
}

Canvas::Mask maskOf(tvg::MaskMethod how) {
  using From = tvg::MaskMethod;
  using To = Canvas::Mask;
  switch (how) {
  case From::Alpha:
    return To::Alpha;
  case From::InvAlpha:
    return To::InvertedAlpha;
  case From::Luma:
    return To::Luma;
  case From::InvLuma:
    return To::InvertedLuma;
  case From::Add:
    return To::Add;
  case From::Subtract:
    return To::Subtract;
  case From::Intersect:
    return To::Intersect;
  case From::Difference:
    return To::Difference;
  case From::Lighten:
    return To::Lighten;
  case From::Darken:
    return To::Darken;
  default:
    return To::None;
  }
}

Canvas::Blend blendOf(tvg::BlendMethod how) {
  using From = tvg::BlendMethod;
  using To = Canvas::Blend;
  switch (how) {
  case From::Multiply:
    return To::Multiply;
  case From::Screen:
    return To::Screen;
  case From::Overlay:
    return To::Overlay;
  case From::Darken:
    return To::Darken;
  case From::Lighten:
    return To::Lighten;
  case From::ColorDodge:
    return To::ColorDodge;
  case From::ColorBurn:
    return To::ColorBurn;
  case From::HardLight:
    return To::HardLight;
  case From::SoftLight:
    return To::SoftLight;
  case From::Difference:
    return To::Difference;
  case From::Exclusion:
    return To::Exclusion;
  case From::Hue:
    return To::Hue;
  case From::Saturation:
    return To::Saturation;
  case From::Color:
    return To::Color;
  case From::Luminosity:
    return To::Luminosity;
  case From::Add:
    return To::Add;
  default:
    return To::Normal;
  }
}

// A gradient of no length shows its last colour.
Canvas::Paint paintOf(tvg::Fill *fill, const tvg::RenderColor &color,
                      float opacity) {
  Canvas::Paint paint(colorOf(color.r, color.g, color.b, color.a));
  paint.opacity = opacity;
  const tvg::Fill::ColorStop *stops = nullptr;
  const uint32_t count = fill ? fill->colorStops(&stops) : 0;
  if (!count)
    return paint;
  const auto &last = stops[count - 1];
  paint.color = colorOf(last.r, last.g, last.b, last.a);
  tvg::Matrix back;
  if (!tvg::inverse(&fill->transform(), &back))
    return paint;
  tvg::Matrix to{};
  if (fill->type() == tvg::Type::LinearGradient) {
    float x1, y1, x2, y2;
    static_cast<tvg::LinearGradient *>(fill)->linear(&x1, &y1, &x2, &y2);
    const float dx = x2 - x1, dy = y2 - y1, square = dx * dx + dy * dy;
    if (!(square > 1e-12f))
      return paint;
    paint.kind = PhVectorPaint::Kind::Linear;
    to = {dx / square,  dy / square, -(x1 * dx + y1 * dy) / square,
          -dy / square, dx / square, (x1 * dy - y1 * dx) / square,
          0.0f,         0.0f,        1.0f};
  } else if (fill->type() == tvg::Type::RadialGradient) {
    float x, y, radius, fx, fy, inner;
    static_cast<tvg::RadialGradient *>(fill)->radial(&x, &y, &radius, &fx, &fy,
                                                     &inner);
    if (!(radius > 1e-6f))
      return paint;
    paint.kind = PhVectorPaint::Kind::Radial;
    paint.focal = {(fx - x) / radius, (fy - y) / radius};
    paint.focalRadius = inner / radius;
    to = {1.0f / radius, 0.0f, -x / radius, 0.0f, 1.0f / radius,
          -y / radius,   0.0f, 0.0f,        1.0f};
  } else {
    return paint;
  }
  paint.toGradient = transformOf(to * back);
  paint.spread = fill->spread() == tvg::FillSpread::Reflect
                     ? PhVectorPaint::Spread::Reflect
                 : fill->spread() == tvg::FillSpread::Repeat
                     ? PhVectorPaint::Spread::Repeat
                     : PhVectorPaint::Spread::Pad;
  for (uint32_t i = 0; i < count; ++i)
    paint.stops.push_back({stops[i].offset, colorOf(stops[i].r, stops[i].g,
                                                    stops[i].b, stops[i].a)});
  return paint;
}

Canvas::Pen penOf(const tvg::RenderStroke &stroke) {
  using Cap = PhOutlines::Pen::Cap;
  using Join = PhOutlines::Pen::Join;
  Canvas::Pen pen;
  pen.width = stroke.width;
  pen.miterLimit = stroke.miterlimit;
  pen.cap = stroke.cap == tvg::StrokeCap::Butt    ? Cap::Butt
            : stroke.cap == tvg::StrokeCap::Round ? Cap::Round
                                                  : Cap::Square;
  pen.join = stroke.join == tvg::StrokeJoin::Miter   ? Join::Miter
             : stroke.join == tvg::StrokeJoin::Round ? Join::Round
                                                     : Join::Bevel;
  pen.dashes.assign(stroke.dash.pattern,
                    stroke.dash.pattern + stroke.dash.count);
  pen.dashOffset = stroke.dash.offset;
  return pen;
}

// As the engine has them: RGBA, straight.
ImagePtr imageOf(const tvg::RenderSurface &from) {
  using Space = tvg::ColorSpace;
  constexpr uint32_t kMost = 1u << 15;
  if (!from.data || !from.w || !from.h || from.w > kMost || from.h > kMost ||
      from.cs == Space::Unknown || from.cs == Space::Grayscale8)
    return nullptr;
  const bool blueFirst = from.cs == Space::ARGB8888 ||
                         from.cs == Space::ARGB8888S ||
                         from.cs == Space::XRGB8888;
  const bool opaque = from.cs == Space::XBGR8888 || from.cs == Space::XRGB8888;
  const bool premultiplied =
      from.cs == Space::ABGR8888 || from.cs == Space::ARGB8888;
  auto image = std::make_shared<PhImage>(
      static_cast<int>(from.w), static_cast<int>(from.h), PhPixelFormat::RGBA8);
  if (!image->isValid())
    return nullptr;
  uint8_t *to = image->data();
  for (uint32_t y = 0; y < from.h; ++y)
    for (uint32_t x = 0; x < from.w; ++x, to += 4) {
      std::memcpy(to, from.buf32 + size_t{y} * from.stride + x, 4);
      if (blueFirst)
        std::swap(to[0], to[2]);
      if (opaque)
        to[3] = 255;
      if (const int a = to[3]; premultiplied && a > 0 && a < 255)
        for (int i = 0; i < 3; ++i)
          to[i] = static_cast<uint8_t>(std::min(to[i] * 255 / a, 255));
    }
  return image;
}

// Takes down a tree of ThorVG's paints as it is at the moment.
class Recorder {
public:
  Recorder(Canvas &canvas, ImageMap &images)
      : _canvas(canvas), _images(images) {}

  // `opacity` on top of its own, where what is around it is seen through.
  void paint(tvg::Paint *paint, const tvg::Matrix &parent, float opacity) {
    const auto *has = PAINT(paint);
    if (has->hidden || !has->opacity)
      return;
    opacity *= has->opacity / 255.0f;
    int clips = 0;
    // A clip may be cut by another one itself.
    for (tvg::Shape *by = has->clipper; by; by = PAINT(by)->clipper, ++clips)
      clip(by, parent);
    Canvas::Show how;
    how.blend = blendOf(has->blendMethod);
    if (const tvg::Mask *mask = has->maskData) {
      if (isPlain(mask->target, mask->method)) {
        clip(static_cast<tvg::Shape *>(mask->target), parent);
        ++clips;
      } else {
        how.how = maskOf(mask->method);
      }
    }
    if (how.how == Canvas::Mask::None && how.blend == Canvas::Blend::Normal) {
      content(paint, parent, opacity);
    } else {
      const int layer = layerOf(paint, parent, opacity, how);
      if (how.how != Canvas::Mask::None) {
        _canvas.beginLayer();
        this->paint(has->maskData->target, parent, 1.0f);
        how.mask = _canvas.endLayer();
      }
      _canvas.show(layer, how);
    }
    while (clips-- > 0)
      _canvas.popClip();
  }

private:
  // Whether a mask is only an edge, which a clip has as well and for less.
  static bool isPlain(tvg::Paint *mask, tvg::MaskMethod method) {
    if (method != tvg::MaskMethod::Alpha || mask->type() != tvg::Type::Shape)
      return false;
    const auto *has = PAINT(mask);
    const auto &shape = tvg::to<tvg::ShapeImpl>(mask)->rs;
    return !has->maskData && !has->clipper && has->opacity == 255 &&
           !has->hidden && !shape.fill && shape.color.a == 255 &&
           !(shape.strokeWidth() > 0.0f) && !shape.trimpath();
  }

  void clip(tvg::Shape *by, const tvg::Matrix &parent) {
    const auto &shape = tvg::to<tvg::ShapeImpl>(by)->rs;
    if (!isWhole(shape.path)) {
      _canvas.pushClip({}, transformOf(parent));
      return;
    }
    _canvas.pushClip(pathOf(shape.path), transformOf(parent * by->transform()),
                     ruleOf(shape));
  }

  // What a paint draws, on a layer. What is still to be done when that is shown
  // is put into `how`.
  int layerOf(tvg::Paint *paint, const tvg::Matrix &parent, float opacity,
              Canvas::Show &how) {
    if (paint->type() == tvg::Type::Scene) {
      how.opacity = opacity;
      return sceneLayer(static_cast<tvg::Scene *>(paint),
                        parent * paint->transform(), how);
    }
    _canvas.beginLayer();
    content(paint, parent, opacity);
    return _canvas.endLayer();
  }

  void content(tvg::Paint *paint, const tvg::Matrix &parent, float opacity) {
    const tvg::Matrix m = parent * paint->transform();
    switch (paint->type()) {
    case tvg::Type::Shape:
      return shape(tvg::to<tvg::ShapeImpl>(paint)->rs, m, opacity);
    case tvg::Type::Scene:
      return scene(static_cast<tvg::Scene *>(paint), m, opacity);
    case tvg::Type::Picture:
      return picture(*tvg::to<tvg::PictureImpl>(paint), m, opacity);
    case tvg::Type::Text:
      return text(*tvg::to<tvg::TextImpl>(paint), m, opacity);
    default:
      return;
    }
  }

  void scene(tvg::Scene *scene, const tvg::Matrix &m, float opacity) {
    const auto *has = tvg::to<::SceneImpl>(scene);
    // One shape that is seen through needs no layer. Of a scene with one in it
    // the same is asked again.
    if (!has->effects && (opacity > 0.999f || has->paints.size() == 1)) {
      for (tvg::Paint *each : has->paints)
        paint(each, m, opacity);
      return;
    }
    Canvas::Show how;
    how.opacity = opacity;
    const int layer = sceneLayer(scene, m, how);
    _canvas.show(layer, how);
  }

  int sceneLayer(tvg::Scene *scene, const tvg::Matrix &m, Canvas::Show &how) {
    const auto *has = tvg::to<::SceneImpl>(scene);
    _canvas.beginLayer();
    for (tvg::Paint *each : has->paints)
      paint(each, m, 1.0f);
    int layer = _canvas.endLayer();
    if (has->effects)
      for (const tvg::RenderEffect *each : *has->effects)
        layer = effect(*each, m, layer, how.tones);
    return layer;
  }

  // The last colours are left to be changed when the layer is shown: that needs
  // no layer of its own.
  int effect(const tvg::RenderEffect &effect, const tvg::Matrix &m, int layer,
             Canvas::Tones &tones) {
    using Kind = tvg::SceneEffect;
    if (tones.amount > 0.0f) {
      Canvas::Show how;
      how.tones = std::exchange(tones, {});
      _canvas.beginLayer();
      _canvas.show(layer, how);
      layer = _canvas.endLayer();
    }
    const float scale = std::sqrt(m.e11 * m.e11 + m.e12 * m.e12);
    switch (effect.type) {
    case Kind::GaussianBlur: {
      const auto &blur =
          static_cast<const tvg::RenderEffectGaussianBlur &>(effect);
      const float sigma = blur.sigma * scale;
      // 1: only across, 2: only down
      return _canvas.blur(layer, {blur.direction == 2 ? 0.0f : sigma,
                                  blur.direction == 1 ? 0.0f : sigma});
    }
    case Kind::DropShadow: {
      const auto &shadow =
          static_cast<const tvg::RenderEffectDropShadow &>(effect);
      const float sigma = shadow.sigma * scale;
      const float angle =
          (90.0f - shadow.angle) * std::numbers::pi_v<float> / 180.0f;
      const float x = shadow.distance * std::cos(angle),
                  y = -shadow.distance * std::sin(angle);
      const PhColor color = colorOf(shadow.color[0], shadow.color[1],
                                    shadow.color[2], shadow.color[3]);
      Canvas::Show how;
      how.tones = {color, color, color, 1.0f};
      how.offset = {m.e11 * x + m.e12 * y, m.e21 * x + m.e22 * y};
      const int blurred = _canvas.blur(layer, {sigma, sigma});
      _canvas.beginLayer();
      _canvas.show(blurred, how);
      _canvas.show(layer);
      return _canvas.endLayer();
    }
    case Kind::Fill: {
      const auto &c = static_cast<const tvg::RenderEffectFill &>(effect).color;
      const PhColor color = colorOf(c[0], c[1], c[2], c[3]);
      tones = {color, color, color, 1.0f};
      return layer;
    }
    case Kind::Tint: {
      const auto &tint = static_cast<const tvg::RenderEffectTint &>(effect);
      const auto &b = tint.black, &w = tint.white;
      const PhColor dark = colorOf(b[0], b[1], b[2]),
                    bright = colorOf(w[0], w[1], w[2]);
      tones = {dark,
               PhColor((dark.r + bright.r) * 0.5f, (dark.g + bright.g) * 0.5f,
                       (dark.b + bright.b) * 0.5f, 1.0f),
               bright, tint.intensity / 255.0f};
      return layer;
    }
    case Kind::Tritone: {
      const auto &tri = static_cast<const tvg::RenderEffectTritone &>(effect);
      const auto &s = tri.shadow, &t = tri.midtone, &h = tri.highlight;
      tones = {colorOf(s[0], s[1], s[2]), colorOf(t[0], t[1], t[2]),
               colorOf(h[0], h[1], h[2]), 1.0f - tri.blender / 255.0f};
      return layer;
    }
    default: // ThorVG makes no other of a Lottie file
      return layer;
    }
  }

  void shape(const tvg::RenderShape &shape, const tvg::Matrix &m,
             float opacity) {
    const bool fills = shape.fill || shape.color.a > 0;
    const bool strokes = shape.strokeWidth() > 0.0f &&
                         (shape.stroke->fill || shape.stroke->color.a > 0);
    if (fills && strokes && opacity < 0.999f) { // as one
      _canvas.beginLayer();
      this->shape(shape, m, 1.0f);
      Canvas::Show how;
      how.opacity = opacity;
      const int layer = _canvas.endLayer();
      _canvas.show(layer, how);
      return;
    }
    if (!fills && !strokes)
      return;
    if (!isWhole(shape.path))
      return;
    tvg::RenderPath trimmed;
    if (shape.trimpath() && !shape.stroke->trim.trim(shape.path, trimmed))
      return;
    const auto path = pathOf(shape.trimpath() ? trimmed : shape.path);
    const auto to = transformOf(m);
    const auto fill = [&] {
      if (fills)
        _canvas.fill(path, to, paintOf(shape.fill, shape.color, opacity),
                     ruleOf(shape));
    };
    if (!shape.strokeFirst())
      fill();
    if (strokes)
      _canvas.stroke(path, to, penOf(*shape.stroke),
                     paintOf(shape.stroke->fill, shape.stroke->color, opacity));
    if (shape.strokeFirst())
      fill();
  }

  void picture(tvg::PictureImpl &picture, const tvg::Matrix &m, float opacity) {
    picture.load();
    const tvg::Matrix moved{1.0f, 0.0f, -picture.origin.x * picture.w,
                            0.0f, 1.0f, -picture.origin.y * picture.h,
                            0.0f, 0.0f, 1.0f};
    if (picture.vector)
      return paint(picture.vector, m * moved, opacity);
    if (!picture.bitmap || !picture.loader)
      return;
    const auto [at, isNew] = _images.try_emplace(picture.bitmap->data);
    if (isNew)
      at->second.image = imageOf(*picture.bitmap);
    const auto &[image, fit] = at->second;
    const float w = picture.loader->w, h = picture.loader->h;
    float x = picture.w / w, y = picture.h / h;
    // Another shape alone stands out.
    const bool isCut =
        fit == PhLottie::Fit::Fill && std::abs(x - y) > 1e-4f * std::max(x, y);
    if (fit != PhLottie::Fit::Stretch)
      x = y = isCut ? std::max(x, y) : std::min(x, y);
    const float part = fit ? 0.5f : 0.0f; // in the middle
    const tvg::Matrix place = m * moved;
    const tvg::Matrix sized{x,    0.0f, part * (picture.w - w * x),
                            0.0f, y,    part * (picture.h - h * y),
                            0.0f, 0.0f, 1.0f};
    if (isCut)
      _canvas.pushClip(PhVectorPath::rect(0.0f, 0.0f, picture.w, picture.h),
                       transformOf(place));
    _canvas.drawImage(image, transformOf(place * sized), opacity);
    if (isCut)
      _canvas.popClip();
  }

  void text(tvg::TextImpl &text, const tvg::Matrix &m, float opacity) {
    if (!text.load() || !text.fm.engine)
      return;
    if (text.outlineWidth > 0.0f)
      text.shape->strokeWidth(text.outlineWidth * text.fm.scale);
    paint(text.shape, m, opacity);
  }

  Canvas &_canvas;
  ImageMap &_images;
};

// Whether the point is in the box around what a paint shows, turned with it.
bool isAround(tvg::Paint *paint, const tvg::Point &point) {
  tvg::Point box[4];
  if (paint->bounds(box) != tvg::Result::Success)
    return false;
  const auto along = [&](const tvg::Point &corner) {
    const tvg::Point edge = corner - box[0], to = point - box[0];
    const float square = edge.x * edge.x + edge.y * edge.y;
    const float at = (to.x * edge.x + to.y * edge.y) / square;
    return square > 0.0f && at >= 0.0f && at <= 1.0f;
  };
  return along(box[1]) && along(box[3]);
}

using Named = std::unordered_map<uint32_t, const std::string *>;

// Which of these layers, by what ThorVG calls them, the point is on.
void findLayers(const tvg::Scene *scene, const tvg::Point &point,
                const Named &named, std::set<std::string> &found) {
  for (tvg::Paint *each : tvg::to<::SceneImpl>(scene)->paints) {
    if (each->type() != tvg::Type::Scene || PAINT(each)->hidden)
      continue;
    if (const auto at = named.find(each->id); at != named.end() &&
                                              !found.contains(*at->second) &&
                                              isAround(each, point))
      found.insert(*at->second);
    findLayers(static_cast<const tvg::Scene *>(each), point, named, found);
  }
}

// Whether a file may name this: something in its own folder.
bool isInside(std::string_view path) {
  if (path.empty() || path.front() == '/' || path.front() == '\\' ||
      path.find(':') != std::string_view::npos)
    return false;
  for (size_t from = 0; from <= path.size();) {
    const size_t end = std::min(path.find_first_of("/\\", from), path.size());
    if (path.substr(from, end - from) == "..")
      return false;
    from = end + 1;
  }
  return true;
}

// ── Pictures within a file ───────────────────────────────────────────────────

constexpr std::string_view kPictureData = "data:image/", kBase64 = "base64,";

// Whether ThorVG reads it itself: it has a PNG and a JPEG reader. By its bytes,
// as browsers go by them and not by what it is said to be.
bool isOfThorVg(std::string_view data) {
  const size_t at = data.substr(0, 64).find(kBase64);
  if (at == std::string_view::npos)
    return false;
  data.remove_prefix(at + kBase64.size());
  return data.starts_with("iVBOR") || data.starts_with("/9j/") ||
         data.starts_with("\\/9j"); // as JSON may have it
}

// Lets ThorVG ask for the picture (Impl::resolve), as for one that is a file,
// where it could not read it. Whether it is such a one.
bool askFor(PhArchive &asset) {
  if (!asset.isObject())
    return false;
  const std::string data = asset.value("p", "");
  if (!data.starts_with(kPictureData) || isOfThorVg(data))
    return false;
  asset["u"] = PhArchive("");
  asset["e"] = PhArchive(0);
  return true;
}
bool askForSlots(PhArchive &slots) {
  bool isAny = false;
  if (slots.isObject())
    for (auto &[name, slot] : slots.members())
      if (slot.isObject() && std::as_const(slot)["p"].isObject())
        isAny |= askFor(slot["p"]);
  return isAny;
}

// The file with that done, or nothing where it is good as it is: nearly always,
// which its text tells.
std::string askingForPictures(std::string_view json) {
  bool isAny = false;
  for (size_t at = json.find("data:image"); at != std::string_view::npos;
       at = json.find("data:image", at + 1))
    isAny |= !isOfThorVg(json.substr(at));
  if (!isAny)
    return {};
  PhArchive file = PhArchive::fromJson(json);
  if (!file.isObject())
    return {};
  isAny = false;
  if (std::as_const(file)["assets"].isArray())
    for (PhArchive &asset : file["assets"].elements())
      isAny |= askFor(asset);
  if (std::as_const(file)["slots"].isObject())
    isAny |= askForSlots(file["slots"]);
  return isAny ? file.toJson() : std::string();
}

// What to call a picture that is not there.
std::string nameOf(const std::string &source) {
  return source.starts_with("data:")
             ? source.substr(0,
                             std::min<size_t>(source.find_first_of(";,"), 40))
             : source;
}

} // namespace

struct PhLottie::Impl {
  // What ThorVG puts before the path of a picture, for it to be known.
  static constexpr std::string_view kFolder = "lottie:";

  std::unique_ptr<tvg::LottieAnimation> animation;
  // Of files of their own, which ThorVG reads from here, those it decoded, and
  // those that are set.
  ImageMap images;
  // Some may be of nobody by now: of those that were set, and of those ThorVG
  // decoded.
  bool areSetOld = false, areDecodedOld = false;
  struct Set {
    ImagePtr given, shown; // the same, or that as ThorVG takes it
    Fit fit = Fit::Fit;
    std::string path; // what it asks for it by
  };
  std::map<std::string, Set> set; // by the slots' names
  uint64_t setCount = 0;          // so far, for the paths
  std::string unset;              // which are, and what the others show
  std::map<std::string, ImagePtr, std::less<>> files;
  std::string folder;
  std::shared_ptr<const Packed> packed;
  std::shared_ptr<const PhLottieContents> contents = nothing();
  std::string given; // the values set, as ThorVG was told
  uint32_t slot = 0; // what it calls them
  float width = 0.0f, height = 0.0f;
  uint32_t abandoned = 0;

  static std::shared_ptr<const PhLottieContents> nothing() {
    static const auto none = std::make_shared<const PhLottieContents>();
    return none;
  }
  static void start() {
    static std::once_flag once;
    std::call_once(once, [] {
      PhLottieFonts::install();
      tvg::Initializer::init(0); // no threads of its own
    });
  }

  void close() {
    animation.reset(); // before the images: it reads them
    images.clear();
    areSetOld = areDecodedOld = false;
    set.clear();
    unset.clear();
    files.clear();
    folder.clear();
    packed.reset();
    contents = nothing();
    given.clear();
    slot = 0;
    width = height = 0.0f;
    abandoned = 0;
  }

  // True even if there is none: ThorVG would look for itself, wherever the path
  // may lead.
  bool resolve(tvg::Paint *paint, std::string_view source) {
    if (paint->type() == tvg::Type::Text) {
      auto &text = static_cast<tvg::Text &>(*paint);
      if (constexpr std::string_view kName = "name:"; source.starts_with(kName))
        return PhLottieFonts::setFont(text,
                                      std::string(source.substr(kName.size())));
      return !folder.empty() && isInside(source) &&
             PhLottieFonts::setFontFile(text,
                                        folder + "/" + std::string(source));
    }
    if (paint->type() != tvg::Type::Picture)
      return true;
    if (source.starts_with(kFolder))
      source.remove_prefix(kFolder.size());
    if (source.starts_with('/'))
      source.remove_prefix(1);
    const auto given = std::ranges::find_if(
        set, [&](const auto &each) { return each.second.path == source; });
    const bool isSet = given != set.end();
    const ImagePtr image = isSet ? given->second.shown : file(source);
    if (!image)
      return true;
    Shown &shown = images[image->data()];
    shown.image = image;
    shown.fit = isSet ? std::optional(given->second.fit) : std::nullopt;
    static_cast<tvg::Picture *>(paint)->load(
        reinterpret_cast<const uint32_t *>(image->data()),
        static_cast<uint32_t>(image->width()),
        static_cast<uint32_t>(image->width()),
        static_cast<uint32_t>(image->height()), tvg::ColorSpace::ABGR8888S,
        true);
    return true;
  }

  bool readPicture(std::string_view name, PhImage &read) const {
    if (name.starts_with("data:")) {
      const size_t at = name.substr(0, 64).find(kBase64);
      const auto bytes = at == std::string_view::npos
                             ? std::nullopt
                             : phBase64Decode(name.substr(at + kBase64.size()));
      return bytes &&
             PhDecodeImage(reinterpret_cast<const uint8_t *>(bytes->data()),
                           bytes->size(), read);
    }
    if (packed)
      if (const std::string *bytes = find(*packed, name))
        return PhDecodeImage(
            reinterpret_cast<const uint8_t *>(bytes->data()), bytes->size(),
            read, name.substr(std::min(name.rfind('.'), name.size())));
    return !folder.empty() && isInside(name) &&
           PhReadImage(folder + "/" + std::string(name), read);
  }

  ImagePtr file(std::string_view name) {
    if (const auto at = files.find(name); at != files.end())
      return at->second;
    ImagePtr &made = files[std::string(name)];
    PhImage read;
    if (!readPicture(name, read)) {
      PH_LOG_WARN("Lottie: the picture \"{}\" is not there or cannot be read",
                  nameOf(std::string(name)));
      return made;
    }
    auto plain = PhImageOps::convert(read, PhPixelFormat::RGBA8);
    if (plain && plain->isValid())
      made = std::move(plain);
    return made;
  }

  static ImagePtr copyOf(const PhImage &image) {
    auto copy = std::make_shared<PhImage>(image.width(), image.height(),
                                          image.format());
    std::copy_n(image.data(), image.totalBytes(), copy->data());
    copy->setColorSpace(image.colorSpace());
    copy->setMipmaps(image.mipmaps());
    return copy;
  }

  // Takes the pictures that are to be set. What of them ThorVG can be asked to
  // show, by the names of their slots.
  std::map<std::string, PhLottieContents::Picture>
  take(const Pictures &pictures) {
    std::map<std::string, Set> next;
    std::map<std::string, PhLottieContents::Picture> taken;
    for (const auto &[name, picture] : pictures) {
      const auto &[image, fit] = picture;
      if (!image || !image->isValid())
        continue;
      Set one;
      if (const auto at = set.find(name); at != set.end() &&
                                          at->second.given == image &&
                                          at->second.fit == fit) {
        one = at->second;
      } else {
        const bool isPlain =
            image->format() == PhPixelFormat::RGBA8 && !image->lightCurve();
        one.given = image;
        one.shown =
            isPlain ? image : PhImageOps::convert(*image, PhPixelFormat::RGBA8);
        one.fit = fit;
        one.path = "set:" + std::to_string(++setCount);
      }
      // A picture is told by where its pixels are: put in two ways it is two.
      if (one.shown && std::ranges::any_of(next, [&](const auto &other) {
            return other.second.shown == one.shown &&
                   other.second.fit != one.fit;
          })) {
        one.shown = copyOf(*one.shown);
        one.path = "set:" + std::to_string(++setCount);
      }
      if (one.shown && one.shown->isValid())
        taken[name] = {one.path, static_cast<double>(one.shown->width()),
                       static_cast<double>(one.shown->height())};
      next[name] = std::move(one);
    }
    set = std::move(next);
    return taken;
  }

  // Once ThorVG has let go of what it does not show any more. The pixels of one
  // it decoded are gone with that, and others may lie there next.
  void forgetOldImages() {
    const bool isDecoded = std::exchange(areDecodedOld, false);
    if (!std::exchange(areSetOld, false) && !isDecoded)
      return;
    std::erase_if(images, [&](const auto &each) {
      const auto &[image, fit] = each.second;
      if (fit)
        return std::ranges::none_of(
            set, [&](const auto &one) { return one.second.shown == image; });
      return isDecoded && std::ranges::none_of(files, [&](const auto &one) {
               return image && one.second == image;
             });
    });
  }

  tvg::Scene *root() const {
    auto *picture = tvg::to<tvg::PictureImpl>(animation->picture());
    picture->load();
    return picture->vector && picture->vector->type() == tvg::Type::Scene
               ? static_cast<tvg::Scene *>(picture->vector)
               : nullptr;
  }

  // The same, as it is then. Left alone if that is what it shows already.
  tvg::Scene *at(const Moment &moment) {
    if (!animation || !std::isfinite(moment.frame) ||
        !std::isfinite(moment.to) || !std::isfinite(moment.way))
      return nullptr;
    const float last = animation->totalFrame();
    const float frame = std::clamp(moment.frame, 0.0f, last);
    if (moment.way > 0.0f)
      animation->tween(frame, std::clamp(moment.to, 0.0f, last),
                       std::min(moment.way, 1.0f));
    else
      animation->frame(frame);
    tvg::Scene *all = root();
    if (all)
      forgetOldImages();
    return all;
  }
};

PhLottie::PhLottie() : _impl(std::make_unique<Impl>()) {}
PhLottie::~PhLottie() { _impl->close(); }

const std::string *PhLottie::find(const Packed &packed,
                                  std::string_view source) {
  if (source.starts_with('/'))
    source.remove_prefix(1);
  if (source.empty())
    return nullptr;
  if (const auto at = packed.find(source); at != packed.end())
    return &at->second;
  const auto nameOf = [](std::string_view path) {
    return path.substr(path.rfind('/') + 1); // 0 without one
  };
  for (const auto &[path, bytes] : packed)
    if (nameOf(path) == nameOf(source))
      return &bytes;
  return nullptr;
}

bool PhLottie::load(std::string_view json, const std::string &folder,
                    std::shared_ptr<const Packed> packed) {
  Impl &all = *_impl;
  all.close();
  // Not only a first look: ThorVG takes whatever it is given for a Lottie file.
  if (json.size() > std::numeric_limits<uint32_t>::max() / 2 ||
      json.find("\"layers\"") == std::string_view::npos)
    return false;
  Impl::start();
  all.folder = folder;
  all.packed = std::move(packed);
  all.animation.reset(tvg::LottieAnimation::gen());
  auto *picture = all.animation->picture();
  picture->resolver(
      [](tvg::Paint *paint, const char *source, void *self) {
        return source && static_cast<Impl *>(self)->resolve(
                             paint, std::string_view(source));
      },
      _impl.get(), false);
  const std::string asking = askingForPictures(json);
  const std::string_view text = asking.empty() ? json : asking;
  if (picture->load(text.data(), static_cast<uint32_t>(text.size()), "lot",
                    std::string(Impl::kFolder).c_str(),
                    true) != tvg::Result::Success ||
      picture->size(&all.width, &all.height) != tvg::Result::Success ||
      !(all.width > 0.0f && all.height > 0.0f) || !std::isfinite(all.width) ||
      !std::isfinite(all.height) || !(frameCount() > 0.0f) || !all.root()) {
    all.close();
    return false;
  }
  all.contents = std::make_shared<const PhLottieContents>(
      json, frameRate(), duration(), [&](const std::string &name) {
        using Use = PhLottieContents::Use;
        // tvg::LottieProperty::Type
        switch (all.animation->slotType(name.c_str())) {
        case 2:
          return Use::Number;
        case 3:
        case 4:
          return Use::Point;
        case 6:
          return Use::Color;
        case 7:
          return Use::Percent;
        case 8:
          return Use::Gradient;
        case 9:
          return Use::Text;
        case 10:
          return Use::Picture;
        default:
          return Use::None;
        }
      });
  return true;
}

std::shared_ptr<const PhLottieContents> PhLottie::contents() const {
  return _impl->contents;
}

const std::vector<PhLottie::Slot> &PhLottie::openValues() const {
  return _impl->contents->openValues();
}

const std::vector<PhLottie::Marker> &PhLottie::markers() const {
  return _impl->contents->markers();
}

bool PhLottie::setValues(const std::map<std::string, PhVariant> &values,
                         const PhArchive &theme, const Pictures &pictures) {
  Impl &all = *_impl;
  if (!isLoaded())
    return false;
  PhArchive shown = all.contents->pictures(all.take(pictures), theme);
  askForSlots(shown);
  std::string json = all.contents->slotJson(values, theme, shown);
  if (json == all.given)
    return false;
  all.areSetOld = true;
  std::string unset;
  for (const auto &[name, slot] : std::as_const(shown).members()) {
    const std::string path = slot["p"].value("p", "");
    unset += name + (path.starts_with("set:") ? "\n" : slot.toJson());
    // One within the theme is decoded anew each time.
    all.areDecodedOld |= path.starts_with("data:");
  }
  all.areDecodedOld |= unset != all.unset;
  all.unset = std::move(unset);
  // The file's own first: a value left out now is one of them again.
  if (all.slot)
    all.animation->del(std::exchange(all.slot, 0));
  if (!json.empty())
    all.slot = all.animation->gen(json.c_str());
  if (all.slot)
    all.animation->apply(all.slot);
  all.given = std::move(json);
  return true;
}

bool PhLottie::open(const std::string &path) {
  _impl->close();
  PhFile file(path);
  if (!file.open(PhFile::ReadOnly))
    return false;
  const PhLottieFile read = PhLottieFile::read(file.readAll(), path);
  if (read.animations.empty())
    return false;
  const PhLottieFile::Animation &first = read.animations[read.first];
  if (!load(first.json, read.folder, read.packed))
    return false;
  if (const auto theme = read.theme(first.theme))
    setValues({}, _impl->contents->themed(theme->rules, first.name));
  return true;
}

bool PhLottie::isOne(std::string_view json) {
  // Without reading all of one that cannot be.
  for (const char *name : {"\"layers\"", "\"w\"", "\"h\"", "\"op\""})
    if (json.find(name) == std::string_view::npos)
      return false;
  const PhArchive file = PhArchive::fromJson(json);
  return file["layers"].isArray() && file["w"].isNumber() &&
         file["h"].isNumber() && file["op"].isNumber();
}

std::vector<std::string> PhLottie::missingPictures() const {
  std::vector<std::string> names;
  for (const auto &[name, image] : _impl->files)
    if (!image)
      names.push_back(nameOf(name));
  return names;
}

bool PhLottie::isLoaded() const { return _impl->animation != nullptr; }
float PhLottie::width() const { return _impl->width; }
float PhLottie::height() const { return _impl->height; }

float PhLottie::frameCount() const {
  return isLoaded() ? _impl->animation->totalFrame() : 0.0f;
}

double PhLottie::duration() const {
  const float seconds = isLoaded() ? _impl->animation->duration() : 0.0f;
  return std::isfinite(seconds) ? seconds : 0.0;
}

float PhLottie::frameRate() const {
  const double seconds = duration();
  return seconds > 0.0 ? static_cast<float>(frameCount() / seconds) : 0.0f;
}

std::set<std::string>
PhLottie::layersAt(const Moment &moment, const PhVector2f &point,
                   const std::vector<std::string> &names) {
  std::set<std::string> found;
  Named named;
  for (const std::string &name : names)
    named.emplace(tvg::Accessor::id(name.c_str()), &name);
  if (const tvg::Scene *root = named.empty() ? nullptr : _impl->at(moment))
    findLayers(root, {point.x(), point.y()}, named, found);
  return found;
}

void PhLottie::draw(const Moment &moment, PhVectorCanvas2d &canvas,
                    const PhVectorCanvas2d::Transform &transform) {
  Impl &all = *_impl;
  if (!isLoaded())
    return;
  if (tvg::Scene *root = all.at(moment)) {
    const auto &t = transform;
    const tvg::Matrix m{t[0], t[2], t[4], t[1], t[3], t[5], 0.0f, 0.0f, 1.0f};
    Recorder(canvas, all.images).paint(root, m, 1.0f);
  }
  if (const uint32_t now = all.animation->abandonedExpressions();
      now != all.abandoned) {
    if (!all.abandoned)
      PH_LOG_WARN("Lottie: an expression took too long or too much memory, and "
                  "is left out");
    all.abandoned = now;
  }
}

void PhLottie::draw(const Moment &moment, PhVectorCanvas2d &canvas) {
  if (isLoaded())
    draw(moment, canvas,
         {static_cast<float>(canvas.width()) / width(), 0.0f, 0.0f,
          static_cast<float>(canvas.height()) / height(), 0.0f, 0.0f});
}

uint32_t PhLottie::abandonedExpressions() const { return _impl->abandoned; }
