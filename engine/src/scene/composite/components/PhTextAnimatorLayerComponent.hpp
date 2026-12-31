#pragma once

#include "core/PhColor.hpp"
#include "core/PhVectorPath.hpp"
#include "font/PhTextLayout.hpp"
#include "math/PhRect.hpp"
#include "math/PhTween.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "scene/composite/components/PhLayerModifierComponent.hpp"

#include <cstdint>
#include <span>
#include <string>
#include <vector>

// Moves the letters of the PhTextLayerComponent it is beside, each by itself:
// says where they go and what they look like there, and how much of that each
// of them has just now. Several do so together. The text keeps its size; what
// is moved may be outside of it.
class PH_API PhTextAnimatorLayerComponent : public PhLayerModifierComponent {
public:
  // What is moved as one piece, about its own anchor. Characters are letters
  // and the spaces between them, which take their turn as well. Phrases are
  // words, and those of a text that has no spaces between them as well as they
  // can be told (phPhraseStarts).
  enum class Unit { Letters, Words, Lines, Characters, Phrases };
  // How it is said how much of it each has: one after the other gets to its
  // place in the text (or leaves it), or by where in the text it is.
  enum class Selection { Sequence, Range };
  // Which of them is the first.
  enum class Order { Forward, Backward, FromMiddle, ToMiddle, Random };
  // Over a range, from its start to its end.
  enum class Falloff { Square, RampUp, RampDown, Triangle, Round, Smooth };
  // Where on an outline the part of it is that is drawn.
  enum class DrawnFrom { Start, Middle, End };

  Unit unit() const { return _unit; }
  void setUnit(Unit unit) { change(_unit, unit, "unit"); }
  Selection selection() const { return _selection; }
  void setSelection(Selection how) { change(_selection, how, "selection"); }
  Order order() const { return _order; }
  void setOrder(Order order) { change(_order, order, "order"); }
  // Of a random order, and of the wiggling.
  int seed() const { return _seed; }
  void setSeed(int seed) { change(_seed, seed, "seed"); }

  // Of a sequence: 0 where none has begun and 1 where all are done.
  float progress() const { return _progress; }
  void setProgress(float progress) { change(_progress, progress, "progress"); }
  // 0 has each begin where the one before is done, and 1 all at once.
  float overlap() const { return _overlap; }
  void setOverlap(float overlap);
  PhTweenEasing easing() const { return _easing; }
  void setEasing(PhTweenEasing easing) { change(_easing, easing, "easing"); }
  // From its place in the text, and not to it.
  bool leaving() const { return _leaving; }
  void setLeaving(bool leaving) { change(_leaving, leaving, "leaving"); }
  // Seconds in which it goes from the progress on by itself. 0: it does not.
  float duration() const { return _duration; }
  void setDuration(float seconds);

  // Of a range: 0 to 1 along the text, either of them first.
  float start() const { return _start; }
  void setStart(float at) { change(_start, at, "start"); }
  float end() const { return _end; }
  void setEnd(float at) { change(_end, at, "end"); }
  float offset() const { return _offset; }
  void setOffset(float by) { change(_offset, by, "offset"); }
  Falloff falloff() const { return _falloff; }
  void setFalloff(Falloff falloff) { change(_falloff, falloff, "falloff"); }

  // Of a square falloff: at 1 what is in the range in part has that part of it,
  // and at 0 all or nothing of it, from its middle on.
  float smoothness() const { return _smoothness; }
  void setSmoothness(float smoothness);

  // Times how much each has of it.
  float amount() const { return _amount; }
  void setAmount(float amount) { change(_amount, amount, "amount"); }
  // How much of that is by chance, for each and for each thing done to it.
  float wiggle() const { return _wiggle; }
  void setWiggle(float part);
  float wiggleSpeed() const { return _wiggleSpeed; }
  void setWiggleSpeed(float speed);
  float wigglePhase() const { return _wigglePhase; }
  void setWigglePhase(float phase) {
    change(_wigglePhase, phase, "wigglePhase");
  }

  // What is done to each: in pixels of the layer (Y up), degrees and times its
  // size, about a place in its own box: (0, 0) is where it begins on the line
  // it is written on, and (1, 1) where it ends, as high as a capital letter.
  const PhVector2f &position() const { return _position; }
  void setPosition(const PhVector2f &by) { change(_position, by, "position"); }
  float rotation() const { return _rotation; }
  void setRotation(float degrees) { change(_rotation, degrees, "rotation"); }
  const PhVector2f &scale() const { return _scale; }
  void setScale(const PhVector2f &scale) { change(_scale, scale, "scale"); }
  const PhVector2f &anchor() const { return _anchor; }
  void setAnchor(const PhVector2f &at) { change(_anchor, at, "anchor"); }
  // Pixels between a letter and the next.
  float letterSpacing() const { return _letterSpacing; }
  void setLetterSpacing(float pixels) {
    change(_letterSpacing, pixels, "letterSpacing");
  }
  float opacity() const { return _opacity; }
  void setOpacity(float opacity);
  bool recolors() const { return _recolors; }
  void setRecolors(bool recolors) { change(_recolors, recolors, "recolor"); }
  const PhColor &color() const { return _color; }
  void setColor(const PhColor &color) { change(_color, color, "color"); }
  // Of the line around it, if the text has one.
  bool recolorsOutline() const { return _recolorsOutline; }
  void setRecolorsOutline(bool recolors) {
    change(_recolorsOutline, recolors, "recolorOutline");
  }
  const PhColor &outlineColor() const { return _outlineColor; }
  void setOutlineColor(const PhColor &color) {
    change(_outlineColor, color, "outlineColor");
  }

  // How much of each is drawn: its outline first, which is all there at
  // kOutlined, and then what is inside of it. 1 is all.
  static constexpr float kOutlined = 0.6f;
  float drawn() const { return _drawn; }
  void setDrawn(float part);
  DrawnFrom drawnFrom() const { return _drawnFrom; }
  void setDrawnFrom(DrawnFrom from) { change(_drawnFrom, from, "drawnFrom"); }
  // Of that line in pixels of the layer, where the text has none of its own: it
  // is as the letter is, and gone once that is there. 0 goes by the font size.
  float drawnWidth() const { return _drawnWidth; }
  void setDrawnWidth(float width);
  // Those that move are only seen within their place in the text, as if they
  // came from behind its edges: as high as what is written in their line.
  bool masked() const { return _masked; }
  void setMasked(bool masked) { change(_masked, masked, "masked"); }

  bool hasLiveContent() const override;
  void onRewind() override;
  void lookAround() override;

  struct Text {
    const PhTextLayout &layout;
    PhTextAlign align = PhTextAlign::Left;
    float fontSize = 1.0f;
    float capHeight = 0.7f; // for a font size of 1
    PhColor color;
    PhColor outlineColor{0.0f, 0.0f, 0.0f, 1.0f};
    // Of what is laid out, where anything moves its phrases.
    std::span<const uint32_t> phrases{};
    // What each glyph covers, for a font size of 1, where anything masks them,
    // and how far in pixels the line around it goes beyond that.
    std::span<const PhRectf> covers{};
    float beyond = 0.0f;
  };
  struct Letter {
    // From the glyph's own outline to pixels, the first line's baseline at 0.
    PhVectorTransform places;
    PhColor color; // with its opacity, as the other has it
    PhColor outlineColor;
    // Where the middle of its foot is, wherever it is moved from there.
    PhVector2f middle{0.0f, 0.0f};
    // As drawn() has it, and the others where that is less than 1.
    float drawn = 1.0f;
    DrawnFrom drawnFrom = DrawnFrom::Start;
    float drawnWidth = 0.0f;
    // It is only seen within each of these, which are what becomes of a square
    // from 0 to 1.
    std::vector<PhVectorTransform> windows{};
    // How much of the colour is still the one that the text has, and of how
    // opaque it is.
    float kept = 1.0f, keptOpacity = 1.0f;
    // The same of the colour of its outline.
    float outlineKept = 1.0f, outlineKeptOpacity = 1.0f;
    // What is left of the opacity of all else around it.
    float opacity = 1.0f;
  };
  // One for each glyph of the layout, as all of them together have it.
  static std::vector<Letter>
  arranged(const Text &text,
           std::span<const PhTextAnimatorLayerComponent *const> animators);

  // How many of them there are in a text, before it is laid out in a font: a
  // letter there is with the marks on it, and ligatures are none.
  static int countOf(const std::string &text, Unit unit);

private:
  // One of the things done, each of which wiggles by itself.
  enum class Channel {
    X,
    Y,
    Rotation,
    Scale,
    Spacing,
    Opacity,
    Color,
    OutlineColor,
    Drawn
  };

  bool isDone() const;
  // How much each of so many units has, before any chance.
  std::vector<float> amounts(int count) const;
  float ofChannel(float amount, int unit, Channel channel) const;

  Unit _unit = Unit::Letters;
  Selection _selection = Selection::Sequence;
  Order _order = Order::Forward;
  int _seed = 0;
  float _progress = 0.0f, _overlap = 0.8f, _duration = 0.0f;
  PhTweenEasing _easing = PhTweenEasing::EaseOutCubic;
  bool _leaving = false;
  float _start = 0.0f, _end = 1.0f, _offset = 0.0f;
  Falloff _falloff = Falloff::Square;
  float _smoothness = 1.0f;
  float _amount = 1.0f;
  float _wiggle = 0.0f, _wiggleSpeed = 1.0f, _wigglePhase = 0.0f;
  PhVector2f _position{0.0f, 0.0f};
  float _rotation = 0.0f;
  PhVector2f _scale{1.0f, 1.0f};
  PhVector2f _anchor{0.5f, 0.5f};
  float _letterSpacing = 0.0f;
  float _opacity = 1.0f;
  bool _recolors = false;
  PhColor _color{1.0f, 0.5f, 0.0f, 1.0f};
  bool _recolorsOutline = false;
  PhColor _outlineColor{1.0f, 0.5f, 0.0f, 1.0f};
  float _drawn = 1.0f, _drawnWidth = 0.0f;
  DrawnFrom _drawnFrom = DrawnFrom::Start;
  bool _masked = false;
  PhContentPace _playing, _wiggling;
};