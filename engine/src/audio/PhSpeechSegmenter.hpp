#pragma once

#include "audio/PhResample.hpp"
#include "audio/PhVoiceDetector.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

// How speech becomes utterances: when one starts, how much before that is
// kept, and what ends it.
struct PhSpeechSegmenterParams {
  float threshold = 0.5f;  // detector probability that counts as speech
  double minSpeech = 0.25; // seconds of speech below which it was a noise
  double silence = 0.6;    // seconds of quiet that end an utterance
  double preRoll = 0.3;    // seconds kept from before it was heard
  double maxSeconds = 30;  // an utterance is cut at this length
};

// Splits a stream of audio into utterances with a PhVoiceDetector: what
// a speech-to-text service is sent, one sentence at a time rather than a
// fixed slice that cuts words in half.
//
// The detector listens at its own rate (a resampled copy); the utterances
// come out at the stream's rate, so nothing that is sent on has been through
// the detector's resampling. Each starts `preRoll` before the detector heard
// it -- a detector is late to the first consonant -- and keeps a little of the
// quiet that ended it.
class PH_API PhSpeechSegmenter {
public:
  struct Utterance {
    std::vector<float> samples; // mono
    int sampleRate = 0;
  };

  // Null is the energy detector.
  explicit PhSpeechSegmenter(std::unique_ptr<PhVoiceDetector> detector = {});

  void setParams(const PhSpeechSegmenterParams &params) { _params = params; }
  const PhSpeechSegmenterParams &params() const { return _params; }

  // A block of mono audio. Returns what it finished (usually nothing). A new
  // rate starts the stream over.
  std::vector<Utterance> push(const float *samples, size_t frames,
                              int sampleRate);
  // Ends what is being heard as an utterance, if it is long enough to be one.
  std::optional<Utterance> flush();
  void reset();

  bool speaking() const { return _speaking; }
  float probability() const { return _probability; }

private:
  std::optional<Utterance> take(int64_t from, int64_t to);
  void trim();

  std::unique_ptr<PhVoiceDetector> _detector;
  PhSpeechSegmenterParams _params;
  int _rate = 0;
  std::unique_ptr<PhStreamResampler> _resampler;
  std::vector<float> _detectorInput; // resampled, not yet a whole frame
  int64_t _detectorFrames = 0;       // decided so far

  // Recent audio at the stream's rate; _audio[0] is sample _audioStart.
  std::vector<float> _audio;
  int64_t _audioStart = 0;

  bool _speaking = false;
  float _probability = 0;
  int64_t _speechStart = 0; // stream sample the utterance begins at
  int64_t _speechFrames = 0;
  int64_t _quietFrames = 0;
};
