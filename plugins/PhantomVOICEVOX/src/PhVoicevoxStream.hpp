#pragma once

// When the sound of a sentence being rendered may start to play. Played as
// soon as its first piece is made, a sentence that renders barely faster than
// it plays (VOICEVOX CORE on a busy CPU) runs dry between pieces and stutters.
// So it is held back until, at the rate pieces have taken so far (with room
// to spare), every piece still to come arrives before it is due; from then on
// each piece is handed on as it is made. A fast machine starts on the first
// piece; the slower the rendering, the more of the sentence is held first.
class PhVoicevoxStream {
private:
  double _seconds;
  double _firstPiece;
  double _piece;
  double _made = 0.0;
  double _spent = 0.0;
  bool _flowing = false;

public:
  // A sentence `seconds` long, rendered `firstPiece` then `piece` seconds at
  // a time.
  PhVoicevoxStream(double seconds, double firstPiece, double piece);

  // Where the next piece ends, in seconds into the sentence.
  double nextEnd() const;
  bool done() const { return _made >= _seconds; }

  // The next piece is made, having taken `renderSeconds`. True once what is
  // held may be handed on (and stays true).
  bool rendered(double renderSeconds);
};
