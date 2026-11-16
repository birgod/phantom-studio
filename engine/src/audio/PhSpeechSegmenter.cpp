#include "audio/PhSpeechSegmenter.hpp"

#include <algorithm>
#include <cmath>

namespace {
// Of the quiet that ended an utterance, this much stays at its end: the last
// syllable trails off below the threshold before it is over.
constexpr double kTail = 0.2;
} // namespace

PhSpeechSegmenter::PhSpeechSegmenter(std::unique_ptr<PhVoiceDetector> detector)
    : _detector(detector ? std::move(detector)
                         : phCreateEnergyVoiceDetector()) {}

void PhSpeechSegmenter::reset() {
  _detector->reset();
  _rate = 0;
  _resampler.reset();
  _detectorInput.clear();
  _detectorFrames = 0;
  _audio.clear();
  _audioStart = 0;
  _speaking = false;
  _probability = 0;
  _speechStart = 0;
  _speechFrames = 0;
  _quietFrames = 0;
}

std::optional<PhSpeechSegmenter::Utterance>
PhSpeechSegmenter::take(int64_t from, int64_t to) {
  from = std::max(from, _audioStart);
  to = std::min(to, _audioStart + int64_t(_audio.size()));
  if (to <= from)
    return std::nullopt;
  Utterance utterance;
  utterance.sampleRate = _rate;
  utterance.samples.assign(_audio.begin() + (from - _audioStart),
                           _audio.begin() + (to - _audioStart));
  return utterance;
}

void PhSpeechSegmenter::trim() {
  // While quiet only the pre-roll is worth keeping; while speaking, the
  // utterance so far.
  const int64_t end = _audioStart + int64_t(_audio.size());
  const int64_t keepFrom =
      _speaking ? _speechStart
                : end - int64_t(std::ceil((_params.preRoll + 0.1) * _rate));
  if (keepFrom > _audioStart) {
    const int64_t drop =
        std::min(keepFrom - _audioStart, int64_t(_audio.size()));
    _audio.erase(_audio.begin(), _audio.begin() + drop);
    _audioStart += drop;
  }
}

std::vector<PhSpeechSegmenter::Utterance>
PhSpeechSegmenter::push(const float *samples, size_t frames, int sampleRate) {
  std::vector<Utterance> finished;
  if (!samples || frames == 0 || sampleRate <= 0)
    return finished;
  if (sampleRate != _rate) {
    reset();
    _rate = sampleRate;
    _resampler =
        std::make_unique<PhStreamResampler>(_rate, _detector->sampleRate());
  }
  _audio.insert(_audio.end(), samples, samples + frames);
  _resampler->push(samples, frames, _detectorInput);

  const size_t frameSize = _detector->frameSize();
  const size_t whole = _detectorInput.size() / frameSize;
  if (whole == 0) {
    trim();
    return finished;
  }
  std::vector<float> probabilities;
  _detector->process(_detectorInput.data(), whole, probabilities);
  _detectorInput.erase(_detectorInput.begin(),
                       _detectorInput.begin() + whole * frameSize);

  // Detector sample d is stream sample d * rate / detectorRate.
  const double scale = double(_rate) / _detector->sampleRate();
  const double frameSeconds = double(frameSize) / _detector->sampleRate();
  const auto streamAt = [&](int64_t frame) {
    return int64_t(std::llround(double(frame) * frameSize * scale));
  };
  for (const float p : probabilities) {
    const int64_t frame = _detectorFrames++;
    _probability = p;
    const bool speech = p >= _params.threshold;
    if (!_speaking) {
      if (!speech)
        continue;
      _speaking = true;
      _speechStart = std::max(
          _audioStart,
          streamAt(frame) - int64_t(std::llround(_params.preRoll * _rate)));
      _speechFrames = 1;
      _quietFrames = 0;
      continue;
    }
    if (speech) {
      ++_speechFrames;
      _quietFrames = 0;
    } else {
      ++_quietFrames;
    }
    const int64_t end = streamAt(frame + 1);
    if (_quietFrames * frameSeconds >= _params.silence) {
      _speaking = false;
      if (_speechFrames * frameSeconds >= _params.minSpeech) {
        const double trailing =
            std::max(0.0, _quietFrames * frameSeconds - kTail);
        if (auto utterance = take(
                _speechStart, end - int64_t(std::llround(trailing * _rate))))
          finished.push_back(std::move(*utterance));
      }
    } else if (double(end - _speechStart) / _rate >= _params.maxSeconds) {
      // Cut where it stands and go on hearing: no pre-roll for the rest.
      if (auto utterance = take(_speechStart, end))
        finished.push_back(std::move(*utterance));
      _speechStart = end;
      _speechFrames = 0;
    }
  }
  trim();
  return finished;
}

std::optional<PhSpeechSegmenter::Utterance> PhSpeechSegmenter::flush() {
  if (!_speaking)
    return std::nullopt;
  _speaking = false;
  const double frameSeconds =
      double(_detector->frameSize()) / _detector->sampleRate();
  std::optional<Utterance> utterance;
  if (_speechFrames * frameSeconds >= _params.minSpeech)
    utterance = take(_speechStart, _audioStart + int64_t(_audio.size()));
  trim();
  return utterance;
}
