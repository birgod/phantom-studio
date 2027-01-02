#pragma once

#include "audio/device/PhAudioStem.hpp"
#include "core/PhTransport.hpp"
#include "reflection/PhApi.hpp"
#include "scene/PhScene.hpp"

#include <atomic>
#include <memory>
#include <mutex>
#include <optional>

/**
 * @brief A scene as a player: what a clip of a timeline in another scene plays
 *
 * Everything in the scene -- its timelines, its particles, its sound -- starts
 * as it does when the scene is started, and knows nothing of who did it.
 *
 * Commands are taken down from any thread. The scene's own runtime carries out
 * the last one at the beginning of its next step (take).
 *
 * A scene plays from its beginning: there is no putting it in the middle. One
 * told to be further in than it can make up for starts over, unless that is
 * where it has got to.
 */
class PH_API PhScenePlayer final : public PhTransport {
public:
  // How far in it can still begin as if it had begun in time, and how far off
  // it may be to be let go on, in seconds.
  static constexpr double kMakesUpFor = 0.25;
  static constexpr double kSamePlace = 0.1;

  enum class Action { None, Start, Restart, Stop, Pause, Resume };
  struct Step {
    Action action = Action::None;
    // How long ago it should have begun, or gone on.
    double late = 0.0;
  };
  // The clip it is played by, on the mix clock, and how its sound comes in and
  // goes out there.
  struct Span {
    double begin = 0.0;
    double end = PhAudioStem::kNever;
    double fadeIn = 0.0;
    double fadeOut = 0.0;
    // Whether it is held at the end, rather than stopped.
    bool isHeld = false;
  };

  // All that is heard of the scene.
  const std::shared_ptr<PhAudioStem> &sound() const { return _sound; }

  // How all of it is heard while no clip plays it, for whoever has the scenes
  // of a show come and go (PhSceneDirector). From its next step on, and through
  // being started; none lets it be heard as it is. Any thread.
  void setFade(const std::optional<PhAudioStem::Fade> &fade);

  // ── Of the scene's runtime ────────────────────────────────────────────────
  // What to do as a step begins, at `mixTime`.
  Step take(PhScene::SceneState state, double mixTime);
  // The scene was started -- it began at `mixTime` -- or stopped, by this or by
  // anyone.
  void started(bool byPlayer, double mixTime = 0.0);
  void stopped(double mixTime = 0.0);
  // What the scene's contents show, `shared` being the seconds all scenes count
  // (PhShowClock::contentSeconds). One this started counts from its own
  // beginning, `step` being how long its first step is: it looks the same each
  // time, whenever it begins.
  double contentTime(double shared, double step, PhScene::SceneState state);

  // ── PhTransport ───────────────────────────────────────────────────────────
  void play() override;
  void pause() override;
  void stop() override;
  void seek(double seconds) override { cue(seconds); }
  void cue(double position) override;
  bool isCued() const override;
  void playAt(double mixTime, double position) override;
  void playAt(double mixTime, double position, const Span &span);
  // Paused, and there where the clip is paused: to be played on from it is to
  // go on, however far its pictures got.
  void pauseAtPosition(double position);
  // Where the clip it is played by is now. It stops, of itself, when the mix
  // clock gets to the end.
  void setSpan(const Span &span);

  PhPlaybackState playbackState() const override { return _state; }
  double position() const override { return _position; }
  double duration() const override { return 0.0; }

  void setLoop(bool) override {}
  bool loop() const override { return false; }
  void setRate(double) override {}
  double rate() const override { return 1.0; }
  void setMute(bool) override {}
  bool mute() const override { return false; }
  void setVolume(float) override {}
  float volume() const override { return 1.0f; }

private:
  struct Order {
    enum class Kind { Play, PlayAt, Cue, Pause, Stop } kind = Kind::Stop;
    double mixTime = 0.0;
    std::optional<double> position;
    std::optional<Span> span;
  };
  void order(Order order);
  void applySpan(double mixTime);

  mutable std::mutex _mutex;
  std::optional<Order> _order;
  std::optional<Span> _span;
  std::optional<PhAudioStem::Fade> _fade;
  bool _isFadeOver = false; // it was taken away, and the sound is to open again

  std::shared_ptr<PhAudioStem> _sound = std::make_shared<PhAudioStem>();
  std::atomic<PhPlaybackState> _state{PhPlaybackState::Stopped};
  std::atomic<double> _position{0.0};

  // The runtime's own.
  bool _isPlayers = false; // started by this
  double _began = 0.0;
  // When its beginning was, all of it played without a pause. ⚠️ On the mix
  // clock, as the timeline counts: under load that one and the pictures' part.
  double _zero = 0.0;
  std::optional<double> _origin;
  double _shared = 0.0;
};
