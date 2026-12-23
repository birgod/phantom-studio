#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

struct tsf;

// One of the sounds of a SoundFont. Bank 128 has the drum kits.
struct PhSoundFontPreset {
  int bank = 0;
  int program = 0;
  std::string name;
};

/**
 * @brief The recordings of a SoundFont, and how they make its sounds
 *
 * It does not change once read, and any number of players read it at once.
 */
class PhSoundFont {
private:
  tsf *_font = nullptr;
  size_t _bytes = 0;
  std::vector<PhSoundFontPreset> _presets;

  friend class PhSoundFontVoices;

  PhSoundFont() = default;

public:
  ~PhSoundFont();
  PhSoundFont(const PhSoundFont &) = delete;
  PhSoundFont &operator=(const PhSoundFont &) = delete;

  // Null when it is none, and `why`. What a file says is checked before any of
  // it is believed.
  static std::shared_ptr<const PhSoundFont> read(std::span<const uint8_t> file,
                                                 std::string *why = nullptr);

  // By bank and program.
  const std::vector<PhSoundFontPreset> &presets() const { return _presets; }
  // Which of them; -1 when it has none such.
  int find(int bank, int program) const;
  size_t bytes() const { return _bytes; }
};

/**
 * @brief The notes that are on, of sixteen channels
 *
 * Made on the control thread; from then on realtime-safe.
 */
class PhSoundFontVoices {
private:
  std::shared_ptr<const PhSoundFont> _font;
  tsf *_player = nullptr;

public:
  // Recordings played at once, of which a note often has two or more.
  static constexpr int kVoices = 256;
  static constexpr int kChannels = 16;

  PhSoundFontVoices(std::shared_ptr<const PhSoundFont> font, int sampleRate);
  ~PhSoundFontVoices();
  PhSoundFontVoices(const PhSoundFontVoices &) = delete;
  PhSoundFontVoices &operator=(const PhSoundFontVoices &) = delete;

  const std::shared_ptr<const PhSoundFont> &font() const { return _font; }

  // Channels count from 0. The notes that are on keep the sound they have;
  // `preset` is an index, and none, -1, is silent.
  void setPreset(int channel, int preset);
  void setBendRange(int channel, float semitones);
  void noteOn(int channel, int key, float velocity);
  void noteOff(int channel, int key);
  void bend(int channel, float amount); // -1 to 1
  // As MIDI has them: volume, pan, expression, the sustain pedal, RPN.
  void control(int channel, int number, float value);
  void allOff();

  // Interleaved, two channels, over what is there.
  void render(float *stereo, int frames);
};
