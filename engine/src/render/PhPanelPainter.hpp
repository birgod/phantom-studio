#pragma once

#include "core/PhColor.hpp"
#include "font/PhTextLayout.hpp"
#include "math/PhMatrix.hpp"
#include "math/PhRect.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhShape2d.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class PhFontFace;
class PhGpuCommandBuffer;
enum class PhGpuTextureFormat : uint8_t;

/**
 * @brief How a control on a panel looks: a list of flat shapes and texts
 *
 * What draws a control -- a slider, a meter -- says it here, in pixels from the
 * top-left of what it is on, y down, each thing over the ones before it. The
 * list is all there is of it: triangles are made of it for the GPU, and a
 * browser that shows the same panel is sent the same list (json).
 */
class PH_API PhPanelPainter {
public:
  struct Item {
    enum class Kind : uint8_t {
      Rect,  // filled; `radius` rounds its corners
      Line,  // `points`, `width` wide, round at its ends
      Area,  // `points` filled, which go around it, convex
      Text,  // `text` in `rect`, as wide as it is
      Shade, // `rect`, from corner to corner of `corners`
    };
    Kind kind = Kind::Rect;
    PhColor color;
    PhRectf rect;
    float radius = 0.0f;
    float width = 0.0f; // of a line; how high a text's letters are
    std::vector<PhVector2f> points;
    // Top left, top right, bottom left, bottom right.
    std::vector<PhColor> corners;
    std::string text;
    PhTextAlign align = PhTextAlign::Center;
    std::optional<PhRectf> clip; // nothing of it is seen outside of this
  };

  PhPanelPainter();
  ~PhPanelPainter();
  PhPanelPainter(const PhPanelPainter &) = delete;
  PhPanelPainter &operator=(const PhPanelPainter &) = delete;

  void clear();
  // What is drawn from here on is seen inside of `rect` only: rows that scroll.
  // Until it is said again, or no longer.
  void clipTo(const PhRectf &rect);
  void clipNoMore();
  void rect(const PhRectf &rect, const PhColor &color, float radius = 0.0f);
  // The edge of one, inside it.
  void frame(const PhRectf &rect, float width, const PhColor &color,
             float radius = 0.0f);
  void line(std::vector<PhVector2f> points, float width, const PhColor &color);
  void area(std::vector<PhVector2f> points, const PhColor &color);
  void disc(const PhVector2f &center, float radius, const PhColor &color);
  // From one angle to another in degrees, 0 to the right and on clockwise.
  void arc(const PhVector2f &center, float radius, float from, float to,
           float width, const PhColor &color);
  // A rect of a colour at each corner, and between them what is between those:
  // two and two alike go from one side to the other.
  void shade(const PhRectf &rect, const PhColor &topLeft,
             const PhColor &topRight, const PhColor &bottomLeft,
             const PhColor &bottomRight);
  // One line of text, in the middle of `rect` from top to bottom. Made smaller
  // when it is wider than that.
  void text(const std::string &text, const PhRectf &rect, float height,
            const PhColor &color, PhTextAlign align = PhTextAlign::Center);

  // How far each character of a line begins from its start, as text() writes it
  // in this height, and at last how long it is: one more than its code points.
  // All at the start without a face.
  std::vector<float> places(const std::string &text, float height) const;

  const std::vector<Item> &items() const;
  // The list as JSON, for a page that draws it on a canvas of its own
  // (phPanelPageHtml).
  std::string json() const;

  // The texts are in this face; without one that is ready there are none.
  void setFace(std::shared_ptr<const PhFontFace> face);
  const std::shared_ptr<const PhFontFace> &face() const;
  // One the machine has, for a panel nobody chose a font for. Null when it has
  // none. Any thread.
  static std::shared_ptr<const PhFontFace> systemFace();

  // As triangles, a run of one colour each; of shades it is white, and each
  // corner of the shape has its own.
  struct Batch {
    PhColor color;
    PhShape2d shape;
  };
  const std::vector<Batch> &batches();

  // Inside a render pass. `toClip` takes the pixels of the list to clip space.
  void draw(PhGpuCommandBuffer &cb, const PhMatrix4f &toClip, float opacity,
            PhGpuTextureFormat colorFormat);
  // Lets go of what it has on the GPU.
  void release();

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
