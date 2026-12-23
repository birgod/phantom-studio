#include "PhSoundFont.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <map>
#include <optional>

#define TSF_IMPLEMENTATION
#define TSF_NO_STDIO
#define TSF_STATIC
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#elif defined(_MSC_VER)
#pragma warning(push, 0)
#endif
#include <tsf.h>
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic pop
#elif defined(_MSC_VER)
#pragma warning(pop)
#endif

namespace {

uint32_t wordAt(std::span<const uint8_t> of, size_t at) {
  return static_cast<uint32_t>(of[at] | of[at + 1] << 8 | of[at + 2] << 16) |
         static_cast<uint32_t>(of[at + 3]) << 24;
}
uint16_t halfAt(std::span<const uint8_t> of, size_t at) {
  return static_cast<uint16_t>(of[at] | of[at + 1] << 8);
}
bool isNamed(std::span<const uint8_t> of, size_t at, const char *name) {
  return std::memcmp(of.data() + at, name, 4) == 0;
}

using Chunks = std::map<std::string, std::span<const uint8_t>, std::less<>>;

// The chunks one after the other in `of`; nothing when one of them says it is
// longer than what there is, or is there twice.
std::optional<Chunks> chunksOf(std::span<const uint8_t> of) {
  Chunks chunks;
  size_t at = 0;
  while (at + 8 <= of.size()) {
    std::string name(reinterpret_cast<const char *>(of.data() + at), 4);
    const size_t size = wordAt(of, at + 4);
    at += 8;
    if (size > of.size() - at)
      return std::nullopt;
    if (name == "LIST") {
      if (size < 4)
        return std::nullopt;
      name.assign(reinterpret_cast<const char *>(of.data() + at), 4);
      if (!chunks.emplace(name, of.subspan(at + 4, size - 4)).second)
        return std::nullopt;
    } else if (!chunks.emplace(name, of.subspan(at, size)).second) {
      return std::nullopt;
    }
    // One of an odd length is followed by a byte of nothing, which the library
    // does not know of.
    if (size % 2 != 0)
      return std::nullopt;
    at += size;
  }
  return chunks;
}

// A table of the file: rows of one length, the last of which only says where
// the one before it ends.
struct Table {
  std::span<const uint8_t> bytes;
  size_t row = 1;

  size_t rows() const { return bytes.size() / row; }
  bool isWhole() const { return !bytes.empty() && bytes.size() % row == 0; }
  uint16_t half(size_t index, size_t offset) const {
    return halfAt(bytes, index * row + offset);
  }

  // Whether each row's number at `offset` goes on from that of the row before,
  // and none is past `end`.
  bool leadsInto(size_t offset, size_t end) const {
    for (size_t i = 0; i < rows(); ++i)
      if (half(i, offset) > end ||
          (i > 0 && half(i, offset) < half(i - 1, offset)))
        return false;
    return true;
  }
};

constexpr const char *kBroken = "it is damaged";

// The library follows the numbers of a file wherever they lead. Why it cannot;
// empty when it can.
std::string refusal(std::span<const uint8_t> file) {
  if (file.size() < 12 || !isNamed(file, 0, "RIFF") ||
      !isNamed(file, 8, "sfbk"))
    return "it is no SoundFont";
  const size_t size = wordAt(file, 4);
  if (size > file.size() - 8 || size < 4)
    return "it is cut short";
  const auto parts = chunksOf(file.subspan(12, size - 4));
  if (!parts || !parts->contains("sdta") || !parts->contains("pdta"))
    return kBroken;
  const auto sound = chunksOf(parts->find("sdta")->second);
  const auto tables = chunksOf(parts->find("pdta")->second);
  if (!sound || !tables)
    return kBroken;
  if (!sound->contains("smpl") || sound->find("smpl")->second.size() < 2)
    return "it has no recordings of its own";

  const auto table = [&](const char *name, size_t row) {
    const auto found = tables->find(std::string_view(name));
    return Table{found != tables->end() ? found->second
                                        : std::span<const uint8_t>(),
                 row};
  };
  const Table presets = table("phdr", 38), presetZones = table("pbag", 4),
              presetSays = table("pgen", 4), instruments = table("inst", 22),
              zones = table("ibag", 4), says = table("igen", 4),
              samples = table("shdr", 46);
  for (const Table &each :
       {presets, presetZones, presetSays, instruments, zones, says, samples,
        table("pmod", 10), table("imod", 10)})
    if (!each.isWhole())
      return kBroken;
  if (presets.rows() < 2)
    return "it has no sounds";
  if (presets.rows() > 8192 || instruments.rows() < 2 || samples.rows() < 2 ||
      !presets.leadsInto(24, presetZones.rows() - 1) ||
      !presetZones.leadsInto(0, presetSays.rows()) ||
      !instruments.leadsInto(20, zones.rows() - 1) ||
      !zones.leadsInto(0, says.rows()))
    return kBroken;

  constexpr uint16_t kInstrument = 41;
  constexpr uint16_t kSample = 53;
  for (size_t i = 0; i < says.rows(); ++i)
    if (says.half(i, 0) == kSample && says.half(i, 2) >= samples.rows() - 1)
      return kBroken;
  for (size_t i = 0; i + 1 < samples.rows(); ++i)
    if (samples.half(i, 44) & 0x10)
      return "its recordings are compressed (SF3), which is not read: convert "
             "it to SF2";

  // An instrument can be used any number of times: a small file can be a very
  // large one.
  std::vector<uint64_t> lengths(instruments.rows() - 1);
  for (size_t i = 0; i < lengths.size(); ++i)
    lengths[i] = uint64_t{zones.half(instruments.half(i + 1, 20), 0)} -
                 zones.half(instruments.half(i, 20), 0);
  uint64_t whole = 0;
  for (size_t i = 0; i < presetSays.rows(); ++i)
    if (presetSays.half(i, 0) == kInstrument) {
      if (presetSays.half(i, 2) >= lengths.size())
        return kBroken;
      whole += lengths[presetSays.half(i, 2)];
    }
  return whole > 20'000'000 ? "it is too large" : "";
}

// What a region plays stays within the recordings, whatever was added to where
// they begin and end, and its times are ones that can be counted.
void hold(tsf_region &region, unsigned int samples) {
  region.end = std::min(region.end, samples - 1); // reads the one after, too
  region.offset = std::min(region.offset, region.end);
  region.loop_end = std::min(region.loop_end, region.end);
  region.loop_start = std::min(region.loop_start, region.loop_end);
  region.sample_rate = std::clamp(region.sample_rate, 100u, 768000u);
  region.pan = std::clamp(region.pan, -0.5f, 0.5f);
  const auto time = [](float &seconds) {
    seconds =
        std::isfinite(seconds) ? std::clamp(seconds, -12000.0f, 1000.0f) : 0.0f;
  };
  // One that goes by the key is in timecents until a note is played: from key 0
  // to 127, of no key longer than a thousand seconds.
  const auto byKey = [&](float &length, float &each) {
    if (each != 0.0f &&
        length + std::max(each * 60.0f, each * -67.0f) > 12000.0f) {
      length = tsf_timecents2Secsf(std::min(length, 12000.0f));
      each = 0.0f;
    }
    if (each == 0.0f)
      time(length);
  };
  for (tsf_envelope *each : {&region.ampenv, &region.modenv}) {
    time(each->delay);
    time(each->attack);
    time(each->release);
    byKey(each->hold, each->keynumToHold);
    byKey(each->decay, each->keynumToDecay);
  }
  time(region.delayModLFO);
  time(region.delayVibLFO);
}

} // namespace

PhSoundFont::~PhSoundFont() { tsf_close(_font); }

std::shared_ptr<const PhSoundFont>
PhSoundFont::read(std::span<const uint8_t> file, std::string *why) {
  std::string unused;
  std::string &reason = why ? *why : unused;
  if (file.size() > size_t{1} << 31) {
    reason = "it is too large";
    return nullptr;
  }
  reason = refusal(file);
  if (!reason.empty())
    return nullptr;
  std::shared_ptr<PhSoundFont> font(new PhSoundFont());
  font->_font = tsf_load_memory(file.data(), static_cast<int>(file.size()));
  if (!font->_font) {
    reason = kBroken;
    return nullptr;
  }
  const auto parts = chunksOf(file.subspan(12, wordAt(file, 4) - 4));
  const auto sound = chunksOf(parts->find("sdta")->second);
  const auto samples =
      static_cast<unsigned int>(sound->find("smpl")->second.size() / 2);
  font->_bytes = samples * sizeof(float);
  for (int i = 0; i < font->_font->presetNum; ++i) {
    tsf_preset &preset = font->_font->presets[i];
    font->_presets.push_back({preset.bank, preset.preset, preset.presetName});
    font->_bytes += static_cast<size_t>(preset.regionNum) * sizeof(tsf_region);
    for (int r = 0; r < preset.regionNum; ++r)
      hold(preset.regions[r], samples);
  }
  return font;
}

int PhSoundFont::find(int bank, int program) const {
  return tsf_get_presetindex(_font, bank, program);
}

// A player is the font with notes of its own. Not by tsf_copy(), which counts
// them, and not so that several threads may.
PhSoundFontVoices::PhSoundFontVoices(std::shared_ptr<const PhSoundFont> font,
                                     int sampleRate)
    : _font(std::move(font)) {
  _player = static_cast<tsf *>(std::malloc(sizeof(tsf)));
  *_player = *_font->_font;
  _player->voices = nullptr;
  _player->voiceNum = 0;
  _player->channels = nullptr;
  _player->refCount = nullptr;
  tsf_set_output(_player, TSF_STEREO_INTERLEAVED, std::max(sampleRate, 1),
                 0.0f);
  // Room for all there can be, so that none is made while it plays.
  tsf_set_max_voices(_player, kVoices);
  tsf_channel_set_presetindex(_player, kChannels - 1, 0);
}

PhSoundFontVoices::~PhSoundFontVoices() {
  std::free(_player->channels);
  std::free(_player->voices);
  std::free(_player);
}

void PhSoundFontVoices::setPreset(int channel, int preset) {
  tsf_channel_set_presetindex(_player, channel, preset);
}

void PhSoundFontVoices::setBendRange(int channel, float semitones) {
  tsf_channel_set_pitchrange(_player, channel, semitones);
}

void PhSoundFontVoices::noteOn(int channel, int key, float velocity) {
  tsf_channel_note_on(_player, channel, std::clamp(key, 0, 127),
                      std::clamp(velocity, 1.0f / 127.0f, 1.0f));
}

void PhSoundFontVoices::noteOff(int channel, int key) {
  tsf_channel_note_off(_player, channel, std::clamp(key, 0, 127));
}

void PhSoundFontVoices::bend(int channel, float amount) {
  const float held = std::clamp(amount, -1.0f, 1.0f);
  tsf_channel_set_pitchwheel(
      _player, channel,
      std::min(16383, static_cast<int>(std::lround((held + 1.0f) * 8192.0f))));
}

void PhSoundFontVoices::control(int channel, int number, float value) {
  if (number >= 0 && number < 128)
    tsf_channel_midi_control(
        _player, channel, number,
        static_cast<int>(std::lround(std::clamp(value, 0.0f, 1.0f) * 127.0f)));
}

void PhSoundFontVoices::allOff() { tsf_note_off_all(_player); }

void PhSoundFontVoices::render(float *stereo, int frames) {
  tsf_render_float(_player, stereo, frames, 0);
}
