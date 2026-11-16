#include "PhVoicevoxStream.hpp"

#include <algorithm>

namespace {
// Rendering slows when the machine is busy: pieces are assumed to take this
// much longer than they have.
constexpr double kMargin = 1.3;
} // namespace

PhVoicevoxStream::PhVoicevoxStream(double seconds, double firstPiece,
                                   double piece)
    : _seconds(seconds), _firstPiece(firstPiece), _piece(piece) {}

double PhVoicevoxStream::nextEnd() const {
  return std::min(_made + (_made == 0.0 ? _firstPiece : _piece), _seconds);
}

bool PhVoicevoxStream::rendered(double renderSeconds) {
  _made = nextEnd();
  _spent += renderSeconds;
  if (_flowing || done())
    return _flowing = true;
  // Playing from now, the piece [a, b) is due at a and arrives after
  // rate * (b - made).
  const double rate = kMargin * _spent / _made;
  _flowing = true;
  for (double a = _made; a < _seconds; a += _piece)
    if (rate * (std::min(a + _piece, _seconds) - _made) > a) {
      _flowing = false;
      break;
    }
  return _flowing;
}
