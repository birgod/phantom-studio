#include "audio/dsp/PhAudioSampler.hpp"

#include "audio/dsp/PhAudioMath.hpp"

#include <algorithm>
#include <cmath>
#include <set>
#include <utility>

namespace {

constexpr float kChoked = 0.006f; // seconds, for one that another ends
constexpr float kSilent = 1e-4f;  // -80 dB: a release is over
constexpr int kPedal = 64;
constexpr int kAllSoundOff = 120;
constexpr int kAllNotesOff = 123;

// What is left each frame of what is to be gone after `seconds`.
float falls(float seconds, int sampleRate) {
  return seconds > 0.0f ? std::exp(std::log(kSilent) /
                                   (seconds * static_cast<float>(sampleRate)))
                        : 0.0f;
}

int asSeven(float value) {
  return std::clamp(static_cast<int>(std::lround(value * 127.0f)), 0, 127);
}

} // namespace

size_t PhSampleMap::bytes() const {
  std::set<const void *> seen;
  size_t bytes = 0;
  for (const PhSampleZone &zone : zones)
    if (zone.clip && zone.clip->samples() &&
        seen.insert(zone.clip->samples().get()).second)
      bytes += zone.clip->samples()->size() * sizeof(float);
  return bytes;
}

void PhAudioSampler::prepare(std::shared_ptr<const PhSampleMap> map,
                             int sampleRate) {
  _maps = {};
  _maps[0] = std::move(map);
  const PhSampleMap *played = _maps[0].get();
  _sampleRate = std::max(1, sampleRate);
  _voices.assign(kMostVoices, {});
  _turns.assign(played ? played->zones.size() : 0, 0);
  _tailFalls = falls(0.004f, _sampleRate);
  _switches.reset();
  _switch = -1;
  _channels = {};
  if (!played)
    return;
  for (const PhSampleZone &zone : played->zones)
    if (zone.switchKey >= 0 && zone.switchKey < 128)
      _switches.set(static_cast<size_t>(zone.switchKey));
  _switch = played->switchKey;
  for (int key = 0; key < 128 && _switch < 0; ++key)
    if (_switches.test(static_cast<size_t>(key)))
      _switch = key;
  for (Channel &channel : _channels)
    channel.controls = played->controls;
}

void PhAudioSampler::takeOver(PhAudioSampler &previous) {
  _tailLeft = previous._tailLeft;
  _tailRight = previous._tailRight;
  _order = previous._order;
  _dice = previous._dice;
  for (size_t i = 0; i < _channels.size(); ++i)
    _channels[i].bend = previous._channels[i].bend;
  _voices.swap(previous._voices);
  const size_t later = previous._maps[0] == _maps[0] ? 0 : 1;
  for (Voice &voice : _voices) {
    if (voice.stage == Stage::Off)
      continue;
    const size_t place = voice.map + later;
    if (place >= _maps.size()) {
      cut(voice);
      continue;
    }
    if (place > 0)
      _maps[place] = previous._maps[voice.map];
    voice.map = static_cast<uint8_t>(place);
  }
  if (later == 0) {
    _turns.swap(previous._turns);
    _switch = previous._switch;
    _channels = previous._channels;
    return;
  }
  // A pedal that is down stays down.
  for (size_t i = 0; i < _channels.size(); ++i)
    _channels[i].controls[kPedal] = previous._channels[i].controls[kPedal];
}

int PhAudioSampler::playing() const {
  return static_cast<int>(std::ranges::count_if(
      _voices, [](const Voice &voice) { return voice.stage != Stage::Off; }));
}

void PhAudioSampler::cut(Voice &voice) {
  if (voice.stage == Stage::Off)
    return;
  _tailLeft += voice.lastLeft;
  _tailRight += voice.lastRight;
  voice.stage = Stage::Off;
}

void PhAudioSampler::letGo(Voice &voice, float seconds) {
  if (voice.stage == Stage::Off)
    return;
  voice.release = voice.stage == Stage::Release
                      ? std::min(voice.release, seconds)
                      : seconds;
  voice.stage = Stage::Release;
  voice.isHeld = voice.isLatched = false;
  if (voice.zone->play == PhSamplePlay::LoopWhileHeld)
    voice.loops = false;
}

float PhAudioSampler::mixOf(const PhSampleZone &zone, int channel) const {
  const auto &controls =
      _channels[static_cast<size_t>(std::clamp(channel - 1, 0, 15))].controls;
  float mix = 1.0f;
  for (const PhSampleZone::Level &level : zone.levels)
    if (level.control >= 0 && level.control < 128)
      mix *= level.depth *
             static_cast<float>(controls[static_cast<size_t>(level.control)]) /
             127.0f;
  return mix;
}

void PhAudioSampler::silence() {
  for (Voice &voice : _voices)
    letGo(voice, kChoked);
}

PhAudioSampler::Voice &PhAudioSampler::room(int most) {
  most = std::clamp(most, 1, kMostVoices);
  Voice *free = nullptr;
  Voice *oldest = nullptr;
  int count = 0;
  for (Voice &voice : _voices) {
    if (voice.stage == Stage::Off) {
      free = free ? free : &voice;
      continue;
    }
    ++count;
    // One that was let go of before one that is held.
    const auto rank = [](const Voice &one) {
      return std::pair(one.stage != Stage::Release, one.order);
    };
    if (!oldest || rank(voice) < rank(*oldest))
      oldest = &voice;
  }
  if (free && count < most)
    return *free;
  cut(*oldest);
  return *oldest;
}

void PhAudioSampler::begin(const PhAudioEvent &event,
                           const Settings &settings) {
  const int key = event.number;
  if (key >= 0 && key < 128 && _switches.test(static_cast<size_t>(key)))
    _switch = key;
  const int velocity = std::max(1, asSeven(event.value));
  const Channel &channel =
      _channels[static_cast<size_t>(std::clamp(event.channel - 1, 0, 15))];
  _dice ^= _dice << 13;
  _dice ^= _dice >> 17;
  _dice ^= _dice << 5;
  const float thrown = static_cast<float>(_dice >> 8) * 0x1p-24f;
  ++_order;

  for (size_t i = 0; i < _maps[0]->zones.size(); ++i) {
    const PhSampleZone &zone = _maps[0]->zones[i];
    if (key < zone.lowKey || key > zone.highKey ||
        velocity < zone.lowVelocity || velocity > zone.highVelocity ||
        (zone.switchKey >= 0 && zone.switchKey != _switch) ||
        thrown < zone.lowChance ||
        (thrown >= zone.highChance && zone.highChance < 1.0f) ||
        !std::ranges::all_of(
            zone.conditions,
            [&](const auto &one) {
              const int at =
                  one.control >= 0 && one.control < 128
                      ? channel.controls[static_cast<size_t>(one.control)]
                      : 0;
              return at >= one.low && at <= one.high;
            }))
      continue;
    if (zone.turns > 1 &&
        static_cast<int>(_turns[i]++ % static_cast<uint32_t>(zone.turns)) !=
            zone.turn - 1)
      continue;
    // Those it ends, and none of its own note.
    if (zone.group != 0)
      for (Voice &voice : _voices)
        if (voice.stage != Stage::Off && voice.order != _order &&
            voice.zone->offBy == zone.group)
          letGo(voice, kChoked);
    // As loud together, half way over, as either is alone.
    float fade = 1.0f;
    if (zone.fadeInTo > zone.fadeInFrom)
      fade *= std::sqrt(
          std::clamp(static_cast<float>(velocity - zone.fadeInFrom) /
                         static_cast<float>(zone.fadeInTo - zone.fadeInFrom),
                     0.0f, 1.0f));
    if (zone.fadeOutTo > zone.fadeOutFrom)
      fade *= std::sqrt(
          std::clamp(static_cast<float>(zone.fadeOutTo - velocity) /
                         static_cast<float>(zone.fadeOutTo - zone.fadeOutFrom),
                     0.0f, 1.0f));
    if (fade <= 0.0f || !zone.clip || !zone.clip->isValid() ||
        zone.clip->frameCount() == 0)
      continue;

    Voice &voice = room(settings.voices);
    voice = {};
    voice.zone = &zone;
    voice.stage = Stage::Attack;
    voice.note = event.note;
    voice.channel = event.channel;
    voice.key = event.number;
    voice.order = _order;
    voice.phase = static_cast<double>(
        std::clamp<int64_t>(zone.start, 0, zone.clip->frameCount() - 1));
    voice.isHeld = true;
    voice.holds = static_cast<int>(std::clamp(zone.hold, 0.0f, 100.0f) *
                                   static_cast<float>(_sampleRate));
    voice.mixed = mixOf(zone, event.channel);
    voice.loops = zone.play == PhSamplePlay::Loop ||
                  zone.play == PhSamplePlay::LoopWhileHeld;
    voice.release = zone.release >= 0.0f ? zone.release : settings.release;
    const float track =
        std::clamp(zone.velocityTrack * settings.velocity, -1.0f, 1.0f);
    const float hard = event.value * event.value;
    const float gain =
        fade * phDecibelsToGain(zone.volume) *
        (track >= 0.0f ? 1.0f - track * (1.0f - hard) : 1.0f + track * hard);
    // As a balance: in the middle both sides are as they were recorded.
    voice.left = gain * std::min(1.0f, 1.0f - zone.pan);
    voice.right = gain * std::min(1.0f, 1.0f + zone.pan);
  }
}

void PhAudioSampler::play(const PhAudioEvent &event, const Settings &settings) {
  if (!_maps[0])
    return;
  Channel &channel =
      _channels[static_cast<size_t>(std::clamp(event.channel - 1, 0, 15))];
  const auto letGoOf = [&](Voice &voice) {
    if (voice.zone->play == PhSamplePlay::ToTheEnd)
      voice.isHeld = voice.isLatched = false;
    else
      letGo(voice, voice.release);
  };
  switch (event.type) {
  case PhAudioEventType::NoteOn:
    begin(event, settings);
    break;
  case PhAudioEventType::NoteOff:
    for (Voice &voice : _voices)
      if (voice.stage != Stage::Off && voice.isHeld &&
          voice.note == event.note && voice.key == event.number &&
          voice.channel == event.channel) {
        if (channel.controls[kPedal] >= 64) {
          voice.isHeld = false;
          voice.isLatched = true;
        } else {
          letGoOf(voice);
        }
      }
    break;
  case PhAudioEventType::Control: {
    if (event.number < 0 || event.number > 127)
      break;
    const int at = asSeven(event.value);
    channel.controls[static_cast<size_t>(event.number)] =
        static_cast<uint8_t>(at);
    const bool lets = (event.number == kPedal && at < 64) ||
                      event.number == kAllNotesOff ||
                      event.number == kAllSoundOff;
    if (lets)
      for (Voice &voice : _voices)
        if (voice.stage != Stage::Off && voice.channel == event.channel) {
          if (event.number == kAllSoundOff)
            letGo(voice, kChoked);
          else if (voice.isLatched ||
                   (event.number == kAllNotesOff && voice.isHeld))
            letGoOf(voice);
        }
    break;
  }
  case PhAudioEventType::PitchBend:
    channel.bend = std::clamp(event.value, -1.0f, 1.0f);
    break;
  case PhAudioEventType::Silence:
    silence();
    break;
  case PhAudioEventType::Pressure:
  case PhAudioEventType::Program:
    break;
  }
}

void PhAudioSampler::run(Voice &voice, float *left, float *right, int frames,
                         const Settings &settings) {
  const PhSampleZone &zone = *voice.zone;
  const PhAudioClip &clip = *zone.clip;
  const float *samples = clip.samples()->data();
  const int channels = clip.channels();
  const int second = channels > 1 ? 1 : 0;
  const int64_t length = clip.frameCount();
  const int64_t end = zone.end > 0 ? std::min(zone.end, length) : length;
  int64_t loopStart = std::max<int64_t>(zone.loopStart, 0);
  int64_t loopEnd = zone.loopEnd > 0 ? std::min(zone.loopEnd, end) : end;
  if (loopStart >= loopEnd) {
    loopStart = std::clamp<int64_t>(zone.start, 0, end - 1);
    loopEnd = end;
  }
  const auto span = loopEnd - loopStart;
  const float bend =
      _channels[static_cast<size_t>(std::clamp(voice.channel - 1, 0, 15))]
          .bend *
      settings.bendRange;
  const double step =
      static_cast<double>(clip.sampleRate()) / _sampleRate *
      std::exp2(
          static_cast<double>(
              zone.tune + settings.pitch + bend +
              zone.keyTrack * static_cast<float>(voice.key - zone.rootKey)) /
          12.0);

  const auto ownOr = [](float own, float all) {
    return own >= 0.0f ? own : all;
  };
  const float attack = ownOr(zone.attack, settings.attack);
  const float rises =
      attack > 0.0f ? 1.0f / (attack * static_cast<float>(_sampleRate)) : 1.0f;
  const float sustain =
      std::clamp(ownOr(zone.sustain, settings.sustain), 0.0f, 1.0f);
  const float decays = falls(ownOr(zone.decay, settings.decay), _sampleRate);
  const float releases = falls(voice.release, _sampleRate);
  // A knob that is turned is heard, and its steps are not.
  const float mixed = mixOf(zone, voice.channel);
  const float follows = static_cast<float>(phApproach(0.005, _sampleRate));

  for (int f = 0; f < frames; ++f) {
    switch (voice.stage) {
    case Stage::Attack:
      // The first frame of one with no attack is as loud as it is.
      voice.level += rises;
      if (voice.level >= 1.0f) {
        voice.level = 1.0f;
        voice.stage = Stage::Hold;
      }
      break;
    case Stage::Hold:
      if (--voice.holds < 0)
        voice.stage = Stage::Decay;
      break;
    case Stage::Decay:
      voice.level = sustain + (voice.level - sustain) * decays;
      if (sustain <= 0.0f && voice.level < kSilent) {
        cut(voice);
        return;
      }
      break;
    case Stage::Release:
      voice.level *= releases;
      if (voice.level < kSilent) {
        cut(voice);
        return;
      }
      break;
    case Stage::Off:
      return;
    }
    if (voice.loops && voice.phase >= static_cast<double>(loopEnd))
      voice.phase = static_cast<double>(loopStart) +
                    std::fmod(voice.phase - static_cast<double>(loopStart),
                              static_cast<double>(span));
    if (voice.phase >= static_cast<double>(end)) {
      cut(voice);
      return;
    }

    const auto whole = static_cast<int64_t>(voice.phase);
    const auto t = static_cast<float>(voice.phase - static_cast<double>(whole));
    const auto at = [&](int64_t frame, int channel) {
      if (voice.loops && frame >= loopEnd)
        frame = loopStart + (frame - loopStart) % span;
      return frame >= 0 && frame < length ? samples[frame * channels + channel]
                                          : 0.0f;
    };
    // Through four of them, as the Clip Player reads one.
    const auto read = [&](int channel) {
      const float b = at(whole, channel);
      if (t == 0.0f)
        return b;
      const float a = at(whole - 1, channel);
      const float c = at(whole + 1, channel);
      const float d = at(whole + 2, channel);
      return b + 0.5f * t *
                     (c - a +
                      t * (2.0f * a - 5.0f * b + 4.0f * c - d +
                           t * (3.0f * (b - c) + d - a)));
    };
    const float first = read(0);
    voice.mixed += (mixed - voice.mixed) * follows;
    const float level = voice.level * voice.mixed;
    voice.lastLeft = first * level * voice.left;
    voice.lastRight = (second ? read(second) : first) * level * voice.right;
    left[f] += voice.lastLeft;
    right[f] += voice.lastRight;
    voice.phase += step;
  }
}

void PhAudioSampler::render(float *left, float *right, int frames,
                            const Settings &settings) {
  std::fill_n(left, frames, 0.0f);
  std::fill_n(right, frames, 0.0f);
  // ⚠️ Before the voices: one that is cut in here leaves its tail to what
  // follows.
  if (_tailLeft != 0.0f || _tailRight != 0.0f)
    for (int f = 0; f < frames; ++f) {
      left[f] += _tailLeft;
      right[f] += _tailRight;
      _tailLeft *= _tailFalls;
      _tailRight *= _tailFalls;
    }
  if (std::abs(_tailLeft) < 1e-7f && std::abs(_tailRight) < 1e-7f)
    _tailLeft = _tailRight = 0.0f;
  for (Voice &voice : _voices)
    if (voice.stage != Stage::Off)
      run(voice, left, right, frames, settings);
}
