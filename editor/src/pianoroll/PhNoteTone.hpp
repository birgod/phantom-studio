#pragma once

#include "common/PhEditorApi.hpp"
#include <audio/device/PhAudioSource.hpp>

// What a note sounds like when it is tried out in the Piano Roll: a plain tone
// that dies away. The instrument it is for may be in no graph yet, or in many.
class PH_EDITOR_API PhNoteTone : public PhAudioSource {
private:
  double _turns; // of it in a frame
  double _phase = 0.0;
  double _sampleRate;
  double _level;
  int _frame = 0;
  int _frames;

public:
  PhNoteTone(int number, double velocity, int sampleRate);

  int read(float *out, int frames, int channels) override;
  bool isFinished() const override { return _frame >= _frames; }
};
