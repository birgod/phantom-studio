#pragma once

#include "core/PhOutlines.hpp"
#include "core/PhVectorPath.hpp"
#include "core/PhVectorPicture.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhMaterial2d.hpp"

#include <cstdint>
#include <memory>
#include <vector>

class PhImage;

/**
 * @brief Takes down a picture of paths, for PhVectorRenderer2d to draw
 *
 * For what moves: nothing is cut into triangles that fit together, so a path
 * that is another one every frame costs no more than one that stays. (A
 * picture that stays as it is is a PhVectorPicture, once and for all.)
 *
 * In pixels from the top-left, X to the right and Y down. What comes later
 * lies over what came before. Needs no GPU.
 */
class PH_API PhVectorCanvas2d {
public:
  // From a path's own places to the picture's.
  using Transform = PhVectorTransform;
  static constexpr Transform kIdentity = PhVectorTransforms::kIdentity;
  using Path = PhVectorPath;
  // Its tolerance is not used: a round one is round at any size.
  using Pen = PhVectorPen;
  // Its gradient is in the path's own places.
  struct Paint : PhVectorPaint {
    // Instead of colours: a picture, straight, from 0 to 1 across and down the
    // gradient's places, its edge going on past them. One that is given again
    // has to be the same still, and is then not sent to the GPU again. Of one
    // brighter than white only what SDR shows is there.
    std::shared_ptr<const PhImage> image;
    Paint() = default;
    Paint(const PhVectorPaint &paint) : PhVectorPaint(paint) {}
    Paint(const PhColor &plain) { color = plain; }
    float opacity = 1.0f;
    // With what is under it in the same layer.
    PhBlendMode2d blend = PhBlendMode2d::Normal;
    // Radial: the circle the colours start from, where it is not the origin.
    // In the gradient's places, so that they end at 1 from the origin.
    PhVector2f focal{0.0f, 0.0f};
    float focalRadius = 0.0f;
  };

  enum class Blend : uint8_t {
    Normal,
    Multiply,
    Screen,
    Overlay,
    Darken,
    Lighten,
    ColorDodge,
    ColorBurn,
    HardLight,
    SoftLight,
    Difference,
    Exclusion,
    Hue,
    Saturation,
    Color,
    Luminosity,
    Add,
    HardMix
  };
  // What a mask leaves of a layer. From Add on both are masks, and what is
  // shown is the two as one: its opacity, and no colour but white.
  enum class Mask : uint8_t {
    None,
    Alpha,
    InvertedAlpha,
    Luma,
    InvertedLuma,
    Add,
    Subtract,
    Intersect,
    Difference,
    Lighten,
    Darken
  };
  // Other colours for a layer, by how light its own are: those of what is
  // black, halfway and white, and what is between them. Their opacity is
  // multiplied with the layer's. Three times the same one paints it over.
  struct Tones {
    PhColor dark, middle, bright;
    float amount = 0.0f; // 1: only these, 0: only its own
  };
  struct Show {
    float opacity = 1.0f;
    // With what is under it in the same layer; over nothing it is Normal.
    Blend blend = Blend::Normal;
    Mask how = Mask::None;
    int mask = -1; // another layer
    Tones tones;
    // Moves the layer, and not its mask.
    PhVector2f offset{0.0f, 0.0f};
  };

  // What its colours are added, faded and put out of focus in, and what the
  // texture it is drawn into has to hold (phHoldsLinearLight). The colours
  // given are a signal either way, as picked on screen, and may be brighter
  // than white in linear light. Gradients go from one to the next, and blends
  // and masks look at them, as a signal in both.
  enum class Terms : uint8_t { Signal, LinearLight };

  PhVectorCanvas2d(int width, int height, Terms terms = Terms::Signal);

  // Starts anew, and keeps the memory.
  void reset(int width, int height, Terms terms = Terms::Signal);
  int width() const { return _width; }
  int height() const { return _height; }
  Terms terms() const { return _terms; }

  void fill(const Path &path, const Transform &transform, const Paint &paint,
            PhOutlines::Rule rule = PhOutlines::Rule::NonZero);
  void stroke(const Path &path, const Transform &transform, const Pen &pen,
              const Paint &paint);
  // A pixel of it is as large as 1 of the path's places.
  void drawImage(std::shared_ptr<const PhImage> image,
                 const Transform &transform, float opacity = 1.0f);

  // Until popClip(), only what is inside of this too is drawn.
  void pushClip(const Path &path, const Transform &transform,
                PhOutlines::Rule rule = PhOutlines::Rule::NonZero);
  void popClip();

  // What is drawn until endLayer() goes on a picture of its own, which is seen
  // only where it is shown or masks another: to fade several shapes as one, to
  // mask, blend or blur them. Clips from outside of it do not cut it, but cut
  // what is shown of it. endLayer() gives what to call it by.
  void beginLayer();
  int endLayer();
  // A layer out of focus, as another one. `sigma` across and down.
  int blur(int layer, const PhVector2f &sigma);
  void show(int layer, const Show &how);
  void show(int layer) { show(layer, Show{}); }

  // ── What PhVectorRenderer2d reads ──────────────────────────────────────

  // Whole pixels, the last ones not included.
  struct Box {
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    bool empty() const { return x1 <= x0 || y1 <= y0; }
    int width() const { return x1 - x0; }
    int height() const { return y1 - y0; }
    Box cut(const Box &other) const;
    Box with(const Box &other) const;
    bool operator==(const Box &) const = default;
  };
  // Three corners each, that go round what is inside as often as the path does,
  // or for a stroke lie over one another.
  struct Triangles {
    uint32_t first = 0, count = 0;
  };
  struct ClipPath {
    Triangles path;
    bool evenOdd = false;
  };
  struct Gradient {
    // From the picture's places to the gradient's, as Transform.
    Transform toGradient{};
    Paint paint;
  };
  struct Op {
    enum class Kind : uint8_t { Fill, Stroke, Show } kind = Kind::Fill;
    Box box;      // nothing is drawn outside of it
    int clip = 0; // of clips
    Triangles path;
    bool evenOdd = false;
    PhBlendMode2d blend = PhBlendMode2d::Normal; // of a fill or a stroke
    PhColor color{0.0f, 0.0f, 0.0f, 0.0f};       // premultiplied, in its terms
    int gradient = -1; // or image, instead of the colour
    int layer = -1;    // of passes
    int under = -1;    // what is under it, where the blend has to read that
    Show show;
  };
  struct Pass {
    Box box; // what of the picture it is of
    std::vector<Op> ops;
    int blurOf = -1; // another pass, instead of ops
    PhVector2f sigma{0.0f, 0.0f};
  };
  // How often the picture's size can be halved for this to still be as large,
  // up to 3 times: a layer is drawn on a texture of one of these few sizes, for
  // them to be used again.
  int halvings(int width, int height) const;
  // Whether the GPU's own blending does it: nothing has to read what is there.
  static bool blendsInPlace(Blend blend, Terms terms);

  // What is not in a layer is the last pass; each comes after those it shows.
  size_t passCount() const { return _passes.size() + 1; }
  const Pass &pass(size_t index) const {
    return index < _passes.size() ? _passes[index] : _open.front().pass;
  }
  const std::vector<PhVector2f> &corners() const { return _corners; }
  const std::vector<Gradient> &gradients() const { return _gradients; }
  const std::vector<std::vector<ClipPath>> &clips() const { return _clips; }

private:
  struct Cut {
    Box box;
    int clip = 0;
  };
  struct Open {
    Pass pass;
    std::vector<Cut> cuts;
    float held = 0.0f; // how many pictures' worth of layers it shows
  };
  Box whole() const { return {0, 0, _width, _height}; }
  bool color(Op &op, const Transform &transform, const Paint &paint,
             float opacity);
  void add(Op op, const Box &box);
  int goOn();
  float worth(int pass) const;

  int _width = 0, _height = 0;
  Terms _terms = Terms::Signal;
  std::vector<Pass> _passes;
  std::vector<Open> _open; // the picture itself first
  std::vector<PhVector2f> _corners;
  std::vector<Gradient> _gradients;
  std::vector<std::vector<ClipPath>> _clips; // the first one cuts nothing
};
