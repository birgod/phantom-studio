#pragma once

#include "math/PhRect.hpp"
#include "reflection/PhApi.hpp"

// How the pictures of a sheet follow one another.
enum class PhSpritePlayMode {
  Loop,         // from the last to the first again
  Once,         // the last one stays
  BackAndForth, // from the last back to the first, and on again
};

// Which part of a picture a sprite shows: one of `columns` times `rows` parts
// of the same size, counted from 0 at the top left, along each row and then
// down. And how they follow one another while it plays. A picture that is no
// sheet is one of a single part.
//
// A sheet has as many animations as wanted: `frame` is where one begins, and
// `frameCount` how long it is.
class PH_API PhSpriteSheet {
public:
  static constexpr int kMostParts = 4096; // to a side
  static constexpr float kFastest = 240.0f;

  // Each is held to what makes sense. False where that changes nothing.
  bool setColumns(int columns);
  bool setRows(int rows);
  bool setFrame(int frame);
  bool setFrameCount(int count);
  bool setFrameRate(float framesPerSecond);
  bool setPlayMode(PhSpritePlayMode mode);

  int columns() const { return _columns; }
  int rows() const { return _rows; }
  // The one that is seen while it does not play, and that it begins with. What
  // is beyond the last goes on at the first.
  int frame() const { return _frame; }
  // How many it plays; 0 is all from `frame` to the last of the sheet.
  int frameCount() const { return _frameCount; }
  float frameRate() const { return _frameRate; } // 0 stands still
  PhSpritePlayMode playMode() const { return _playMode; }

  // On from where it is; from the beginning if it is over.
  void play();
  void pause() { _isPlaying = false; }
  // Back to the beginning.
  void stop();
  bool isPlaying() const { return _isPlaying; }
  // Time goes by.
  void pass(double seconds);

  // Which part is seen now.
  int currentFrame() const;
  // Where that is, in fractions of the picture from its top left.
  PhRectf source() const;

private:
  int length() const;
  int played() const; // of `length`

  int _columns = 1;
  int _rows = 1;
  int _frame = 0;
  int _frameCount = 0;
  float _frameRate = 0.0f;
  PhSpritePlayMode _playMode = PhSpritePlayMode::Loop;

  bool _isPlaying = false;
  double _at = 0.0; // in parts since the beginning
};
