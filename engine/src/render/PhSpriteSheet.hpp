#pragma once

#include "math/PhRect.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>
#include <vector>

struct PhSpriteFrames;

// How the pictures of a sheet follow one another.
enum class PhSpritePlayMode {
  Loop,         // from the last to the first again
  Once,         // the last one stays
  BackAndForth, // from the last back to the first, and on again
};

// Which part of a picture a sprite shows: one of `columns` times `rows` parts
// of the same size, counted from 0 at the top left, along each row and then
// down, with a margin around them and a space between. Or one of those a file
// lists (PhSpriteFrames), as they follow one another in it or in one of its
// animations. And how they follow one another while it plays. A picture that is
// no sheet is one of a single part.
//
// A sheet has as many animations as wanted: `frame` is where one begins, and
// `frameCount` how long it is.
class PH_API PhSpriteSheet {
public:
  static constexpr int kMostParts = 4096; // to a side
  static constexpr int kWidestGap = 4096; // pixels
  static constexpr float kFastest = 240.0f;

  // Each is held to what makes sense. False where that changes nothing.
  bool setColumns(int columns);
  bool setRows(int rows);
  bool setMargin(int pixels);
  bool setSpacing(int pixels);
  bool setFrame(int frame);
  bool setFrameCount(int count);
  bool setFrameRate(float framesPerSecond);
  bool setPlayMode(PhSpritePlayMode mode);
  // Those of a file in place of columns and rows; null goes back to these. One
  // without any shows nothing. All that are in it while it has no `animation`
  // of the name. Of another animation it begins at the beginning.
  void setFrames(std::shared_ptr<const PhSpriteFrames> frames,
                 const std::string &animation);

  int columns() const { return _columns; }
  int rows() const { return _rows; }
  int margin() const { return _margin; }
  int spacing() const { return _spacing; }
  // The one that is seen while it does not play, and that it begins with. What
  // is beyond the last goes on at the first.
  int frame() const { return _frame; }
  // How many it plays; 0 is all from `frame` to the last.
  int frameCount() const { return _frameCount; }
  // 0 is as a file has it, and otherwise stands still.
  float frameRate() const { return _frameRate; }
  PhSpritePlayMode playMode() const { return _playMode; }

  // On from where it is; from the beginning if it is over.
  void play();
  void pause() { _isPlaying = false; }
  // Back to the beginning.
  void stop();
  bool isPlaying() const { return _isPlaying; }
  // Time goes by.
  void pass(double seconds);

  // Which part is seen now, counted as `frame` is.
  int currentFrame() const;
  // Where that is in a picture of so many pixels, in fractions of it from its
  // top left. Without its size, as if there were no margin and no space.
  // Empty where there is nothing to see.
  PhRectf source(const PhVector2i &picture = PhVector2i(0, 0)) const;
  // The same with the empty edges that were trimmed off when it was packed,
  // which can reach out of the picture: how large what is shown is.
  PhRectf whole(const PhVector2i &picture = PhVector2i(0, 0)) const;

private:
  int all() const;
  int length() const;
  int round() const;          // steps until it is at the beginning again
  int partAt(int step) const; // of `length`
  double secondsAt(int step) const;
  bool isTimed() const;
  PhRectf ofFile(const PhRectf &pixels, const PhVector2i &picture) const;

  int _columns = 1;
  int _rows = 1;
  int _margin = 0;
  int _spacing = 0;
  int _frame = 0;
  int _frameCount = 0;
  float _frameRate = 0.0f;
  PhSpritePlayMode _playMode = PhSpritePlayMode::Loop;

  std::shared_ptr<const PhSpriteFrames> _frames;
  std::string _animation;
  std::vector<int> _order; // of _frames, those that are played

  bool _isPlaying = false;
  double _at = 0.0; // in parts since the beginning
};
