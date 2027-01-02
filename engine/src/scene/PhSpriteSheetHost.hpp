#pragma once

#include "core/PhRef.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhSpriteSheet.hpp"
#include "resource/texture/PhSpriteSheetResource.hpp"

#include <string>

// A component whose picture may be a sheet of them (PhSpriteSheet), played
// while the scene is: the same for each kind of scene, on that kind's component
// base. Nothing it plays is written to its properties, so `frame` can be led by
// a timeline or a graph as well.
template <typename Base> class PhSpriteSheetHost : public Base {
public:
  using Base::Base;

  int columns() const { return _shown.columns(); }
  void setColumns(int columns) { tell(_shown.setColumns(columns), "columns"); }
  int rows() const { return _shown.rows(); }
  void setRows(int rows) { tell(_shown.setRows(rows), "rows"); }
  int margin() const { return _shown.margin(); }
  void setMargin(int pixels) { tell(_shown.setMargin(pixels), "margin"); }
  int spacing() const { return _shown.spacing(); }
  void setSpacing(int pixels) { tell(_shown.setSpacing(pixels), "spacing"); }
  PhRef<PhSpriteSheetResource> sheet() const { return _sheet.shared(); }
  void setSheet(PhRef<PhSpriteSheetResource> sheet) {
    if (_sheet.shared() == sheet.shared())
      return;
    _sheet = sheet.shared();
    this->onStateChanged(); // see playsNothing
    this->notifyPropertyChanged("sheet");
  }
  const std::string &animation() const { return _animation; }
  void setAnimation(const std::string &animation) {
    if (_animation == animation)
      return;
    _animation = animation;
    this->notifyPropertyChanged("animation");
  }
  std::string animationOptions() const {
    std::string options = "\tAll";
    if (_sheet)
      for (const std::string &name : _sheet->animations())
        options += "\n" + name;
    return options;
  }
  int frame() const { return _shown.frame(); }
  void setFrame(int frame) { tell(_shown.setFrame(frame), "frame"); }
  int frameCount() const { return _shown.frameCount(); }
  void setFrameCount(int count) {
    tell(_shown.setFrameCount(count), "frameCount");
  }
  float frameRate() const { return _shown.frameRate(); }
  void setFrameRate(float framesPerSecond) {
    const bool played = !playsNothing();
    const bool changed = _shown.setFrameRate(framesPerSecond);
    if (played == playsNothing())
      this->onStateChanged();
    tell(changed, "frameRate");
  }
  PhSpritePlayMode playMode() const { return _shown.playMode(); }
  void setPlayMode(PhSpritePlayMode mode) {
    tell(_shown.setPlayMode(mode), "playMode");
  }
  bool autoPlay() const { return _autoPlay; }
  void setAutoPlay(bool autoPlay) {
    if (_autoPlay == autoPlay)
      return;
    _autoPlay = autoPlay;
    this->notifyPropertyChanged("autoPlay");
  }

  int currentFrame() const { return shown().currentFrame(); }
  bool playing() const { return _shown.isPlaying(); }
  void play() { shown().play(); }
  void pause() { _shown.pause(); }
  void stop() { _shown.stop(); }

  void onStart() override {
    Base::onStart();
    _shown.stop();
    if (_autoPlay)
      shown().play();
  }
  void onUpdate(double deltaTime) override {
    Base::onUpdate(deltaTime);
    shown().pass(deltaTime);
  }
  void onStop() override {
    _shown.stop();
    Base::onStop();
  }

protected:
  // As the file has it now: it may have been read again since.
  PhSpriteSheet &shown() const {
    _shown.setFrames(_sheet ? _sheet->frames() : nullptr, _animation);
    return _shown;
  }

  // Nothing says how long a part is seen, so that none follows another: time
  // may go by without it (PhNode::isAtRest).
  bool playsNothing() const { return !_sheet && _shown.frameRate() <= 0.0f; }

private:
  void tell(bool changed, const char *name) {
    if (changed)
      this->notifyPropertyChanged(name);
  }

  mutable PhSpriteSheet _shown;
  PhRef<PhSpriteSheetResource> _sheet;
  std::string _animation;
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
      .property("margin", &T::margin, &T::setMargin)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, PhSpriteSheet::kWidestGap)
      .meta(PhMeta::Unit, "px")
      .meta(PhMeta::Description,
            "How far the pictures are from each edge of the sheet.")
      .property("spacing", &T::spacing, &T::setSpacing)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, PhSpriteSheet::kWidestGap)
      .meta(PhMeta::Unit, "px")
      .meta(PhMeta::Description, "How far they are from one another.")
      .property("sheet", &T::sheet, &T::setSheet)
      .meta(PhMeta::Description,
            "The file Aseprite or TexturePacker wrote with the texture, which "
            "says where each picture is, in place of columns and rows.")
      .method("animationOptions", &T::animationOptions)
      .property("animation", &T::animation, &T::setAnimation)
      .meta(PhMeta::OptionsMethod, "animationOptions")
      .meta(PhMeta::Description,
            "Which of the sheet's animations is played. All its pictures while "
            "it has none of that name.")
      .property("frame", &T::frame, &T::setFrame)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "Which one is shown, and the first that is played: from 0 at the "
            "top left, along each row and then down, or as a Sheet's "
            "animation has them.")
      .property("frameCount", &T::frameCount, &T::setFrameCount)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "How many are played from Frame on, of a sheet with several "
            "animations or with empty places at its end. 0 is all of them.")
      .property("frameRate", &T::frameRate, &T::setFrameRate)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Max, PhSpriteSheet::kFastest)
      .meta(PhMeta::Description,
            "How many are shown a second while the scene plays. 0 is as long "
            "each as the Sheet says; without one it stays on Frame, which a "
            "timeline or a graph can then lead.")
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
