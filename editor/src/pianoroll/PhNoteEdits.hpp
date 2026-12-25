#pragma once

#include <cstdint>
#include <vector>

struct PhNoteClip;

// The Piano Roll's edits, on a clip and nothing else, so they can be tested
// without an asset. PhPianoRollModel applies them to a copy of the asset's clip
// and hands the result to the command system for undo.
//
// Which notes are meant is said by their places in the clip, in rising order.
// The clip keeps its notes in the order of time, so an edit may put them
// elsewhere: `notes` is then where they are. Every edit answers whether it
// changed anything. Those that were moved stay together: when one of them can
// go no further, none does.
namespace PhNoteEdits {

using Notes = std::vector<int>;

// The shortest a note can be made, in quarter notes.
inline constexpr double kShortest = 1.0 / 64.0;

// Of `track`, on the channel its other notes are on.
Notes add(PhNoteClip &clip, int track, double quarter, double length,
          int number, double velocity);
bool remove(PhNoteClip &clip, Notes &notes);
bool move(PhNoteClip &clip, Notes &notes, double quarters, int semitones);
// Longer by `quarters`, or shorter; each at least `kShortest`.
bool stretch(PhNoteClip &clip, const Notes &notes, double quarters);
// Louder by `by`, or softer.
bool changeVelocity(PhNoteClip &clip, const Notes &notes, double by);
// Likelier to be played by `by`, or less so.
bool changeChance(PhNoteClip &clip, const Notes &notes, double by);
// How much louder it may be each time, or softer below 0.
bool changeVelocityRange(PhNoteClip &clip, const Notes &notes, double by);
// Copies right after them: as far on as they are long, in whole `step`s. It is
// the copies that are meant then.
bool duplicate(PhNoteClip &clip, Notes &notes, double step);
// Each begins at the nearest `step`.
bool quantize(PhNoteClip &clip, Notes &notes, double step);
// Each a little early or late, by up to `quarters`, and louder or softer by up
// to `velocity`: as `seed` has it.
bool humanize(PhNoteClip &clip, Notes &notes, double quarters, double velocity,
              uint32_t seed);
// Those that begin together one after the other, `quarters` apart: from the
// lowest up, or from the highest down when it is less than 0. They still end
// where they did.
bool strum(PhNoteClip &clip, Notes &notes, double quarters);
// Each lasts until the next of them begins; the last stays as long as it is.
bool legato(PhNoteClip &clip, const Notes &notes);
// Upside down: the highest is as low as the lowest was.
bool invert(PhNoteClip &clip, const Notes &notes);
// From the end to the start.
bool reverse(PhNoteClip &clip, Notes &notes);

// They alone, for paste(): the first within the first `step`, as far into it
// as it is.
PhNoteClip copy(const PhNoteClip &clip, const Notes &notes, double step);
// Those of `from` in `track`, `quarter` on. It is these that are meant then.
bool paste(PhNoteClip &clip, Notes &notes, const PhNoteClip &from, int track,
           double quarter);

// How long it is when it goes round, in quarter notes: whole bars.
bool setLength(PhNoteClip &clip, double quarters);
bool setTimeSignature(PhNoteClip &clip, int beatsPerBar, int beatUnit);
// The tempo it begins with.
bool setTempo(PhNoteClip &clip, double tempo);
// At the end, and which one it is.
int addTrack(PhNoteClip &clip);

} // namespace PhNoteEdits
