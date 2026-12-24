#pragma once

#include "reflection/PhReflection.hpp"
#include "render/PhSpriteSheet.hpp"

// A component whose picture may be a sheet of them (PhSpriteSheet), played
// while the scene is: the same for each kind of scene, on that kind's component
// base. Nothing it plays is written to its properties, so `frame` can be led by
// a timeline or a graph as well.
template <typename Base> class PhSpriteSheetHost : public Base {
public:
  using Base::Base;

  int columns() const { return _sheet.columns(); }
  void setColumns(int columns) { tell(_sheet.setColumns(columns), "columns"); }
  int rows() const { return _sheet.rows(); }
  void setRows(int rows) { tell(_sheet.setRows(rows), "rows"); }
  int frame() const { return _sheet.frame(); }
  void setFrame(int frame) { tell(_sheet.setFrame(frame), "frame"); }
  int frameCount() const { return _sheet.frameCount(); }
  void setFrameCount(int count) {
    tell(_sheet.setFrameCount(count), "frameCount");
  }
  float frameRate() const { return _sheet.frameRate(); }
  void setFrameRate(float framesPerSecond) {
    tell(_sheet.setFrameRate(framesPerSecond), "frameRate");
  }
  PhSpritePlayMode playMode() const { return _sheet.playMode(); }
  void setPlayMode(PhSpritePlayMode mode) {
    tell(_sheet.setPlayMode(mode), "playMode");
  }
  bool autoPlay() const { return _autoPlay; }
  void setAutoPlay(bool autoPlay) {
    if (_autoPlay == autoPlay)
      return;
    _autoPlay = autoPlay;
    this->notifyPropertyChanged("autoPlay");
  }

  int currentFrame() const { return _sheet.currentFrame(); }
  bool playing() const { return _sheet.isPlaying(); }
  void play() { _sheet.play(); }
  void pause() { _sheet.pause(); }
  void stop() { _sheet.stop(); }

  void onStart() override {
    Base::onStart();
    _sheet.stop();
    if (_autoPlay)
      _sheet.play();
  }
  void onUpdate(double deltaTime) override {
    Base::onUpdate(deltaTime);
    _sheet.pass(deltaTime);
  }
  void onStop() override {
    _sheet.stop();
    Base::onStop();
  }

protected:
  const PhSpriteSheet &sheet() const { return _sheet; }

private:
  void tell(bool changed, const char *name) {
    if (changed)
      this->notifyPropertyChanged(name);
  }

  PhSpriteSheet _sheet;
  bool _autoPlay = true;
};

// What it has in common, on the type of one kind.
template <typename T> void phRegisterSpriteSheet(PhType<T> &type) {
  type.property("columns", &T::columns, &T::setColumns)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, PhSpriteSheet::kMostParts)
      .meta(PhMeta::Description,
            "Of a picture that is a sheet of others, all of the same size: "
            "how many there are side by side. One of them is shown.")
      .property("rows", &T::rows, &T::setRows)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, PhSpriteSheet::kMostParts)
      .meta(PhMeta::Description, "How many there are above one another.")
      .property("frame", &T::frame, &T::setFrame)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "Which one is shown, and the first that is played: from 0 at the "
            "top left, along each row and then down.")
      .property("frameCount", &T::frameCount, &T::setFrameCount)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "How many are played from Frame on, of a sheet with several "
            "animations or with empty places at its end. 0 is all of them.")
      .property("frameRate", &T::frameRate, &T::setFrameRate)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Max, PhSpriteSheet::kFastest)
      .meta(PhMeta::Description,
            "How many are shown a second while the scene plays. 0 stays on "
            "Frame, which a timeline or a graph can then lead.")
      .property("playMode", &T::playMode, &T::setPlayMode)
      .property("autoPlay", &T::autoPlay, &T::setAutoPlay)
      .meta(PhMeta::Description,
            "Play as the scene starts to; otherwise `play` does.")
      .readOnlyProperty("currentFrame", &T::currentFrame)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description, "Which one is seen now.")
      .readOnlyProperty("playing", &T::playing)
      .meta(PhMeta::Transient)
      .method("play", &T::play)
      .meta(PhMeta::Description,
            "Go on from where it is, or from Frame if it is over.")
      .method("pause", &T::pause)
      .method("stop", &T::stop)
      .meta(PhMeta::Description, "Stand still, on Frame again.");
}
