#pragma once

#include "audio/dsp/PhAudioProcessor.hpp"
#include "audio/plugin/PhAudioPlugin.hpp"
#include "core/PhSignal.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// What came to be different about one since its last update().
struct PhAudioPluginNews {
  bool parameters = false; // which there are
  bool values = false;
  bool state = false; // what is to be saved is something else
  bool window = false;
  bool running = false; // started, stopped, its latency, or gone
};

/**
 * @brief A plugin, run
 *
 * Between the plugin, which wants to be talked to by one thread or the other
 * and never waits, and everything that knows nothing of that: its knobs are
 * turned and read from any thread, and it starts by itself with the rate and
 * the block of whoever plays it. It outlives the plugin, whose code may go (the
 * format it is of was turned off): it is silent then.
 *
 * Opened by the server (PhAudioPluginServer), which also updates it.
 *
 * Played by several voices at once, it is there once for each: the server opens
 * it again, as it is set, and those are its voices(). They follow it: what is
 * turned here is turned there.
 */
class PH_API PhAudioPluginInstance final : private PhAudioPluginHost {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  explicit PhAudioPluginInstance(PhAudioPluginInfo info);
  ~PhAudioPluginInstance() override;
  PhAudioPluginInstance(const PhAudioPluginInstance &) = delete;
  PhAudioPluginInstance &operator=(const PhAudioPluginInstance &) = delete;

  // ── Any thread ────────────────────────────────────────────────────────────

  const PhAudioPluginInfo &info() const;
  // Each further output of a name of its own.
  PhAudioPluginShape shape() const;
  // Each of a name of its own. Never null.
  std::shared_ptr<const std::vector<PhAudioPluginParameter>> parameters() const;
  // By their place in parameters().
  std::optional<size_t> find(std::string_view name) const;
  double value(size_t index) const;
  // Held within its ends. What `keeps` is to be saved with the plugin; what a
  // graph does while it plays is not.
  void setValue(size_t index, double value, bool keeps);
  int latency() const;
  // The plugin itself is gone.
  bool isGone() const;
  // Has it start for `setup`, soon.
  void want(const PhAudioPluginSetup &setup);

  // More than these are not opened.
  static constexpr int kMostVoices = 64;
  // Has it there so many times, soon, for as long as what this gives is held.
  std::shared_ptr<const int> needVoices(int count);
  // How many there are, this one among them. They come all at once.
  int voices() const;
  // The first is not asked for: it is this one. Null where there is none.
  std::shared_ptr<PhAudioPluginInstance> voice(int index) const;
  // The plugin would not be opened as often as it is needed.
  bool isShortOfVoices() const;

  // ── Main thread ───────────────────────────────────────────────────────────

  bool open(PhAudioPluginFormat &format, std::string &why);
  void close();
  std::string text(size_t index) const;
  std::vector<uint8_t> state() const;
  bool setState(std::span<const uint8_t> state);

  bool hasWindow() const;
  bool openWindow(std::string &why);
  void closeWindow();
  bool isWindowOpen() const;

  void update();
  // Whether it is to be opened again, and what came of it: null when it could
  // not be.
  bool wantsVoice() const;
  void addVoice(std::shared_ptr<PhAudioPluginInstance> voice);
  // In update(), and so on the main thread.
  PhSignal<PhAudioPluginNews> &news();

  // ── Audio thread ──────────────────────────────────────────────────────────

  enum class Answer {
    Played,
    NotReady, // it is starting, gone, or of another shape by now
    Taken,    // another plays it
  };
  // Without Played, `block`'s output is left as it came. One player at a time:
  // `player` is whoever asks, and has it until it stops asking.
  Answer process(const void *player, PhAudioPluginBlock &block);

private:
  void updateVoices();

  void parameterMoved(uint32_t id, double value) override;
  void stateChanged() override;
  void parametersChanged() override;
  void restartNeeded() override;
  void editorResized(PhAudioPluginSize size) override;
};
