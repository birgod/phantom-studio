#pragma once

#include "core/PhColor.hpp"
#include "font/PhFontChoice.hpp"
#include "font/PhTextLayout.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhMaterial2d.hpp"
#include "render/PhShape2d.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

// What is drawn on a layer (PhDrawingLayerComponent), as a list of shapes,
// lines and texts, each over the ones before: X to the right and Y down, angles
// in degrees clockwise, 0 to the right. A drawing pin of a graph carries one
// from node to node, each adding its own.
//
// ⚠️ A mark with a number in it that is none is left out, and a line is broken
// there: they come from sensors and formulas.
class PH_API PhDrawing {
public:
  struct Mark {
    enum class Kind : uint8_t {
      Shape, // inside of `points`
      Band,  // between `points`, taken in pairs
      Line,  // along `points`
      Rect,
      Round, // an ellipse, or the part of it between two angles
      Text,
    };
    Kind kind = Kind::Shape;
    PhColor color{1.0f, 1.0f, 1.0f, 1.0f};
    std::vector<PhVector2f> points;
    // The middle of a rect or an ellipse; where a text is aligned to, half way
    // up.
    PhVector2f at{0.0f, 0.0f};
    PhVector2f half{0.0f, 0.0f}; // of the size of a rect or an ellipse
    float turn = 0.0f;           // about `at`
    // Of a line. A rect or an ellipse is filled at 0, and drawn around
    // otherwise.
    float width = 0.0f;
    // Of a line, one for each of `points`, or none where they are all alike.
    std::vector<float> widths;
    std::vector<PhColor> colors;
    bool flat = false;   // its ends, instead of round
    float corner = 0.0f; // of a rect
    float from = 0.0f, to = 360.0f;
    float height = 0.0f; // of letters
    std::string text;
    PhTextAlign align = PhTextAlign::Left;
  };
  using Marks = std::vector<Mark>;

  // How a line is drawn.
  struct Pen {
    float width = 1.0f;
    // One for each point, between which they go from one to the next; ignored
    // if they are not as many.
    std::vector<float> widths;
    std::vector<PhColor> colors;
    bool closed = false;
    bool smooth = false; // a curve through the points
    // So long a piece is drawn and so long a one left out, by turns, from
    // `dashOffset` into them on. Without both it is one line.
    float dash = 0.0f, gap = 0.0f, dashOffset = 0.0f;
    // The part of its length that is seen, 0 to 1. A closed one can go on past
    // its first point: from 0.75 to 1.25.
    float from = 0.0f, to = 1.0f;
  };

  size_t count() const { return _count; }
  bool empty() const { return _count == 0; }

  void clear();
  // What is drawn from here on is about `at`, turned and `scale` times as
  // large, until the next one or clear().
  void place(const PhVector2f &at, float turn = 0.0f, float scale = 1.0f);

  void add(Mark mark);
  // All of another, as it was placed there.
  void add(const PhDrawing &other);
  void line(const std::vector<PhVector2f> &points, float width,
            const PhColor &color, bool closed = false);
  void line(const std::vector<PhVector2f> &points, const PhColor &color,
            const Pen &pen);
  void rect(const PhVector2f &middle, const PhVector2f &size,
            const PhColor &color, float corner = 0.0f, float width = 0.0f,
            float turn = 0.0f);
  void ellipse(const PhVector2f &middle, const PhVector2f &size,
               const PhColor &color, float width = 0.0f, float turn = 0.0f,
               float from = 0.0f, float to = 360.0f);
  void shape(std::vector<PhVector2f> points, const PhColor &color);
  void text(std::string text, const PhVector2f &at, float height,
            const PhColor &color, PhTextAlign align = PhTextAlign::Left,
            float turn = 0.0f);

  // The points of a curve through these, as `Pen::smooth` has it.
  static std::vector<PhVector2f> smoothed(const std::vector<PhVector2f> &points,
                                          bool closed);

  // The marks in their order. Parts are never changed once they are here, and
  // copies of a drawing share them.
  const std::vector<std::shared_ptr<const Marks>> &parts();
  // The first `count` of them, forgotten.
  void dropParts(size_t count);

private:
  void seal();

  std::vector<std::shared_ptr<const Marks>> _parts;
  Marks _open; // what was added since the last part
  size_t _count = 0;
  PhVector2f _at{0.0f, 0.0f};
  float _turn = 0.0f;
  float _scale = 1.0f;
};

// A drawing in triangles, each corner in the colour of its mark: one draw of
// PhShapeRenderer2d, however many colours there are.
class PH_API PhDrawingShape {
public:
  // How the drawing is laid out: `pixels` of the layer across all of `frame`,
  // the drawing's own size.
  struct Frame {
    PhVector2f frame{1.0f, 1.0f};
    PhVector2f pixels{1.0f, 1.0f};
    bool clip = true; // to the frame
    bool operator==(const Frame &) const = default;
  };
  // It is sent to the GPU anew whenever something is added.
  static constexpr size_t MostTriangles = 500000;

  void clear();
  void setFrame(const Frame &frame) { _frame = frame; }
  // False when it is full, and not all of them are in it. Without a font that
  // is ready there are no texts.
  bool add(const PhDrawing::Marks &marks, const PhFontChoice &font);

  // In (0, 0)-(1, 1), Y up.
  const PhShape2d &shape() const { return _shape; }

private:
  void mark(const PhDrawing::Mark &mark, const PhFontChoice &font);

  Frame _frame;
  PhShape2d _shape;
  std::vector<float> _corners; // of the mark being made, and its triangles
  std::vector<uint32_t> _triangles;
  std::vector<float> _along; // where on a line each corner is
};

class PH_API PhDrawingMaterial2d : public PhMaterial2d {
public:
  const char *shaderKey() const override { return "drawing2d"; }
  const char *vertShaderPath() const override {
    return "exe://shader/drawing2d.vert.spv";
  }
  const char *fragShaderPath() const override {
    return "exe://shader/drawing2d.frag.spv";
  }
  bool usesTexture() const override { return false; }
  PhByteArray fragmentUniform(float opacity, bool hasTexture,
                              const PhColor &tint) const override;
};
