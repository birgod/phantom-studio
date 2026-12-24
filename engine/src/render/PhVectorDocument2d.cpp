#include "render/PhVectorDocument2d.hpp"

#include "core/PhImage.hpp"
#include "render/PhVectorRenderer2d.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace {

using PhVectorTransforms::joined;
using Node = PhVectorDocument::Node;
using Clip = PhVectorDocument::Clip;
using Canvas = PhVectorCanvas2d;

// Masks may name shapes that are masked, and those others: past so many nodes
// a drawing is made to take forever, and goes no further.
constexpr int kMostNodes = 1'000'000;
constexpr float kTolerance = 0.05f; // of a pixel

class Drawer {
public:
  explicit Drawer(Canvas &canvas) : _canvas(canvas) {}

  void node(const Node &node, const PhVectorTransform &around, float opacity) {
    if (--_left < 0)
      return;
    const PhVectorTransform m = joined(node.transform, around);
    const float own = std::clamp(node.opacity, 0.0f, 1.0f);
    if (!(own > 0.0f))
      return;
    const float scale = PhVectorTransforms::scaleOf(m);
    const PhVector2f sigma(node.blur * scale);
    const bool isBlurred = sigma.x() > 0.0f || sigma.y() > 0.0f;
    // What lies over itself shows through when it is faded in parts.
    const bool isOne =
        own >= 1.0f || (node.children.empty() && !(node.fill && node.stroke));
    const int clips = node.clip ? cut(*node.clip, m) : 0;
    if (isOne && !isBlurred && !node.mask) {
      content(node, m, opacity * own);
    } else {
      int mask = -1;
      if (node.mask) {
        _canvas.beginLayer();
        this->node(*node.mask->content, m, 1.0f);
        mask = _canvas.endLayer();
      }
      _canvas.beginLayer();
      content(node, m, 1.0f);
      int layer = _canvas.endLayer();
      if (isBlurred)
        layer = _canvas.blur(layer, sigma);
      Canvas::Show show;
      show.opacity = opacity * own;
      show.mask = mask;
      if (node.mask)
        show.how =
            node.mask->byOpacity ? Canvas::Mask::Alpha : Canvas::Mask::Luma;
      _canvas.show(layer, show);
    }
    for (int i = 0; i < clips; ++i)
      _canvas.popClip();
  }

private:
  void content(const Node &node, const PhVectorTransform &m, float opacity) {
    for (const Node &child : node.children)
      this->node(child, m, opacity);
    if (node.path.steps.empty())
      return;
    const auto paintOf = [&](const PhVectorDocument::Paint &paint) {
      Canvas::Paint result{static_cast<const PhVectorPaint &>(paint)};
      result.focal = paint.focal;
      result.focalRadius = paint.focalRadius;
      result.opacity = opacity;
      return result;
    };
    if (node.fill)
      _canvas.fill(node.path, m, paintOf(*node.fill), node.rule);
    if (node.stroke)
      _canvas.stroke(node.path, m, node.pen, paintOf(*node.stroke));
  }

  // How many clips it took.
  int cut(const Clip &clip, const PhVectorTransform &m) {
    int count = 1;
    if (clip.parts.size() == 1 && !clip.parts.front().clip) {
      const Clip::Part &part = clip.parts.front();
      _canvas.pushClip(part.path, joined(part.transform, m), part.rule);
    } else {
      // In one of several: as one path around all of them.
      Clip parts;
      parts.parts = clip.parts;
      Canvas::Path path;
      for (const PhOutlines::Outline &outline : parts.outlines(m, kTolerance)) {
        for (size_t i = 0; i < outline.size(); ++i) {
          if (i == 0)
            path.moveTo(outline[i]);
          else
            path.lineTo(outline[i]);
        }
        path.close();
      }
      _canvas.pushClip(path, Canvas::kIdentity);
    }
    if (clip.also)
      count += cut(*clip.also, m);
    return count;
  }

  Canvas &_canvas;
  int _left = kMostNodes;
};

} // namespace

void PhVectorDocument2d::draw(const PhVectorDocument &document,
                              PhVectorCanvas2d &canvas,
                              const PhVectorTransform &places) {
  Drawer(canvas).node(document.root, places, 1.0f);
}

std::shared_ptr<PhImage>
PhVectorDocument2d::image(const PhVectorDocument &document, int size) {
  const PhVector2f &whole = document.size;
  const float scale = static_cast<float>(size) / std::max(whole.x(), whole.y());
  if (size <= 0 || !std::isfinite(scale) || !(scale > 0.0f))
    return nullptr;
  const auto pixels = [&](float side) {
    return std::clamp(static_cast<int>(std::lround(side * scale)), 1, size);
  };
  PhVectorCanvas2d canvas(pixels(whole.x()), pixels(whole.y()));
  draw(document, canvas, {scale, 0.0f, 0.0f, scale, 0.0f, 0.0f});
  return PhVectorRenderer2d().image(canvas);
}
