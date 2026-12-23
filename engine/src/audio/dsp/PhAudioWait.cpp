#include "audio/dsp/PhAudioWait.hpp"

#include <algorithm>
#include <utility>

void PhAudioWait::prepare(int frames, int channels) {
  _frames = static_cast<size_t>(std::max(frames, 0));
  _held.assign(static_cast<size_t>(std::max(channels, 0)),
               std::vector<float>(_frames, 0.0f));
  _at = 0;
}

void PhAudioWait::reset() {
  for (std::vector<float> &held : _held)
    std::ranges::fill(held, 0.0f);
  _at = 0;
}

void PhAudioWait::takeOver(PhAudioWait &previous) {
  if (previous._frames != _frames || previous._held.size() != _held.size())
    return;
  _held.swap(previous._held);
  std::swap(_at, previous._at);
}

void PhAudioWait::process(const float *const *input, float *const *output,
                          int frames) {
  if (_frames == 0) {
    for (size_t c = 0; c < _held.size(); ++c)
      if (!input[c])
        std::fill_n(output[c], frames, 0.0f);
      else if (input[c] != output[c])
        std::copy_n(input[c], frames, output[c]);
    return;
  }
  for (size_t c = 0; c < _held.size(); ++c) {
    float *held = _held[c].data();
    size_t at = _at;
    for (int f = 0; f < frames; ++f) {
      const float in = input[c] ? input[c][f] : 0.0f;
      output[c][f] = std::exchange(held[at], in);
      at = at + 1 < _frames ? at + 1 : 0;
    }
  }
  _at = (_at + static_cast<size_t>(std::max(frames, 0))) % _frames;
}

void PhAudioEventWait::prepare(int frames) {
  _frames = std::max(frames, 0);
  _held.assign(kRoom, {});
  reset();
}

void PhAudioEventWait::reset() {
  _first = 0;
  _count = 0;
  _now = 0;
}

void PhAudioEventWait::takeOver(PhAudioEventWait &previous) {
  if (previous._frames != _frames || previous._held.size() != _held.size())
    return;
  _held.swap(previous._held);
  std::swap(_first, previous._first);
  std::swap(_count, previous._count);
  std::swap(_now, previous._now);
}

void PhAudioEventWait::process(const PhAudioEventList &input,
                               PhAudioEventList &output, int frames) {
  for (const PhAudioEvent &event : input) {
    const bool isEnd = event.type == PhAudioEventType::NoteOff ||
                       event.type == PhAudioEventType::Silence;
    if (_count >= (isEnd ? kRoom : kRoom - PhAudioEventList::kRoom))
      continue;
    _held[(_first + _count) % kRoom] = {event, _now + event.offset + _frames};
    ++_count;
  }
  for (; _count > 0 && _held[_first].due < _now + frames; --_count) {
    Held &next = _held[_first];
    next.event.offset = static_cast<int>(next.due - _now);
    output.append(next.event);
    _first = (_first + 1) % kRoom;
  }
  _now += frames;
}

void PhAudioWaitProcessor::prepare(const PhAudioProcessSetup &setup) {
  _sound.prepare(_frames, setup.outputChannels);
  _events.prepare(_frames);
}

void PhAudioWaitProcessor::process(const PhAudioProcessBlock &block) {
  if (block.outputChannels > 0 && block.inputChannels >= block.outputChannels)
    _sound.process(block.input, block.output, block.frames);
  if (PhAudioEventList *out = block.eventsOut())
    _events.process(block.eventsIn(), *out, block.frames);
}

void PhAudioWaitProcessor::reset() {
  _sound.reset();
  _events.reset();
}

void PhAudioWaitProcessor::takeOver(PhAudioProcessor &previous) {
  if (auto *from = dynamic_cast<PhAudioWaitProcessor *>(&previous)) {
    _sound.takeOver(from->_sound);
    _events.takeOver(from->_events);
  }
}
