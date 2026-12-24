#pragma once

#include "core/PhColor.hpp"
#include "core/PhDiagnostic.hpp"
#include "font/PhTextLayout.hpp" // PhTextAlign
#include "graph/PhGraphNode.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>
#include <string>

class PhDrawing;

// Nodes that make a drawing (PhDrawing) out of numbers and texts: each draws
// over what comes in at `under`, so that a row of them is one picture, the last
// on top. Show Drawing puts it on a layer. Places are from the top-left, y
// down; angles in degrees clockwise.
class PH_API PhDrawingNode : public PhGraphNode {
public:
  ~PhDrawingNode() override;

  PhColor color() const { return _color; }
  void setColor(const PhColor &color);

  PhDiagnostic status() const { return _status.get(); }

  void process() override;

protected:
  PhDrawingNode();
  // Its own marks. What it says is wrong, or nothing.
  virtual std::string draw(PhDrawing &drawing) = 0;

  // Sets a property, and says so.
  template <typename T> void change(T &field, const T &value, const char *name);

private:
  PhColor _color{1.0f, 1.0f, 1.0f, 1.0f};
  PhStatus _status{this};
};

enum class PhDrawnShape : uint8_t { Circle, Rectangle, Polygon, Star };

// One shape or many alike: one for each place, each with its own size, turn and
// colour where there are lists of those.
class PH_API PhDrawShapesNode : public PhDrawingNode {
public:
  PhDrawShapesNode();
  ~PhDrawShapesNode() override;

  PhDrawnShape shape() const { return _shape; }
  void setShape(PhDrawnShape shape);
  int sides() const { return _sides; } // of a polygon; a star's points
  void setSides(int sides);
  PhVector2f size() const { return _size; }
  void setSize(const PhVector2f &size);
  // 0 fills them.
  float lineWidth() const { return _lineWidth; }
  void setLineWidth(float width);
  float corner() const { return _corner; } // of a rectangle
  void setCorner(float radius);

protected:
  std::string draw(PhDrawing &drawing) override;

private:
  PhDrawnShape _shape = PhDrawnShape::Circle;
  int _sides = 5;
  PhVector2f _size{20.0f, 20.0f};
  float _lineWidth = 0.0f;
  float _corner = 0.0f;
};

// A line through places, or what is inside of it. It is broken where a place
// has a number that is none. With a number for each place at `line` it is as
// many lines as there are different ones: the outlines Find Blobs gives, or the
// ways of all that a tracker follows.
//
// `colors` and `widths` are for each place where there are as many of them, and
// otherwise for each line; `from` and `to`, the part of its length that is seen
// (0 to 1), and `dashOffset` are for each line.
class PH_API PhDrawLineNode : public PhDrawingNode {
public:
  PhDrawLineNode();
  ~PhDrawLineNode() override;

  float lineWidth() const { return _lineWidth; }
  void setLineWidth(float width);
  bool closed() const { return _closed; }
  void setClosed(bool closed);
  bool filled() const { return _filled; }
  void setFilled(bool filled);
  bool smooth() const { return _smooth; } // a curve through the places
  void setSmooth(bool smooth);
  // How long each piece and each hole is; one line without both.
  float dash() const { return _dash; }
  void setDash(float length);
  float gap() const { return _gap; }
  void setGap(float length);

protected:
  std::string draw(PhDrawing &drawing) override;

private:
  float _lineWidth = 2.0f;
  bool _closed = false;
  bool _filled = false;
  bool _smooth = false;
  float _dash = 0.0f;
  float _gap = 0.0f;
};

enum class PhPlotStyle : uint8_t { Line, Area, Bars, Dots };

// The numbers of a list from left to right across a box, the larger the higher.
// More of them than a line can show are drawn from the least to the most of
// each stretch, as a waveform is.
class PH_API PhDrawPlotNode : public PhDrawingNode {
public:
  PhDrawPlotNode();
  ~PhDrawPlotNode() override;

  PhPlotStyle style() const { return _style; }
  void setStyle(PhPlotStyle style);
  PhVector2f position() const { return _position; } // the top-left corner
  void setPosition(const PhVector2f &position);
  PhVector2f size() const { return _size; }
  void setSize(const PhVector2f &size);
  double minimum() const { return _minimum; }
  void setMinimum(double minimum);
  double maximum() const { return _maximum; }
  void setMaximum(double maximum);
  // From the least to the most there is, instead of the two above.
  bool autoRange() const { return _autoRange; }
  void setAutoRange(bool automatic);
  float lineWidth() const { return _lineWidth; }
  void setLineWidth(float width);

protected:
  std::string draw(PhDrawing &drawing) override;

private:
  PhPlotStyle _style = PhPlotStyle::Line;
  PhVector2f _position{0.0f, 0.0f};
  PhVector2f _size{400.0f, 200.0f};
  double _minimum = 0.0;
  double _maximum = 1.0;
  bool _autoRange = false;
  float _lineWidth = 2.0f;
};

// A text, or one at each place.
class PH_API PhDrawTextNode : public PhDrawingNode {
public:
  PhDrawTextNode();
  ~PhDrawTextNode() override;

  const std::string &text() const { return _text; }
  void setText(const std::string &text);
  float height() const { return _height; }
  void setHeight(float height);
  PhTextAlign align() const { return _align; }
  void setAlign(PhTextAlign align);

protected:
  std::string draw(PhDrawing &drawing) override;

private:
  std::string _text;
  float _height = 24.0f;
  PhTextAlign _align = PhTextAlign::Left;
};

// The way a pen has gone since the last time, while it is down: with a layer
// that keeps what it is shown (Show Drawing), a hand writes on it.
class PH_API PhDrawStrokeNode : public PhDrawingNode {
public:
  PhDrawStrokeNode();
  ~PhDrawStrokeNode() override;

  float lineWidth() const { return _lineWidth; }
  void setLineWidth(float width);

  void onStart() override;

protected:
  std::string draw(PhDrawing &drawing) override;

private:
  float _lineWidth = 8.0f;
  bool _down = false;
  PhVector2f _last{0.0f, 0.0f};
};

// Other places for a line to go through than those that come in: smoother, then
// fewer, then the same way apart (PhPolyline), whichever of them is asked for.
// What comes in is what Draw Line takes, and what it gives is too, so that it
// goes between the two; the lines have their numbers at `line` as before, and
// their points one after another. A line stays broken where a place has a
// number that is none, and is then as many points as asked for in each part.
//
// `turn` is where the line goes at each point, in degrees clockwise, and
// `lengths` how long each line is, in the order they come.
class PH_API PhReshapeLineNode : public PhGraphNode {
public:
  PhReshapeLineNode();
  ~PhReshapeLineNode() override;

  bool closed() const { return _closed; }
  void setClosed(bool closed);
  // All of these are off at 0, and in what the places are in: pixels.
  float smoothing() const { return _smoothing; } // to both sides of a place
  void setSmoothing(float radius);
  float tolerance() const { return _tolerance; } // of leaving points out
  void setTolerance(float distance);
  float spacing() const { return _spacing; }
  void setSpacing(float distance);
  int count() const { return _count; } // of each line, in place of spacing
  void setCount(int count);

  PhDiagnostic status() const { return _status.get(); }

  void process() override;

private:
  template <typename T> void change(T &field, const T &value, const char *name);

  bool _closed = false;
  float _smoothing = 0.0f;
  float _tolerance = 0.0f;
  float _spacing = 0.0f;
  int _count = 0;
  PhStatus _status{this};
};
