#include "pianoroll/PhNoteEdits.hpp"

#include <audio/PhNoteClip.hpp>

#include <algorithm>
#include <cmath>
#include <numeric>

namespace {

using PhNoteEdits::Notes;

// Those there are, each once and in order.
Notes heldTo(const PhNoteClip &clip, Notes notes) {
  std::erase_if(notes, [&](int note) {
    return note < 0 || note >= static_cast<int>(clip.notes.size());
  });
  std::ranges::sort(notes);
  notes.erase(std::ranges::unique(notes).begin(), notes.end());
  return notes;
}

PhNoteClip::Note &at(PhNoteClip &clip, int note) {
  return clip.notes[static_cast<size_t>(note)];
}

// The notes in the order of time again, `notes` where they went, and the clip
// at least as long as they are.
void settle(PhNoteClip &clip, Notes &notes) {
  std::vector<int> order(clip.notes.size());
  std::iota(order.begin(), order.end(), 0);
  std::ranges::stable_sort(order, [&](int a, int b) {
    return at(clip, a).quarter < at(clip, b).quarter;
  });
  std::vector<PhNoteClip::Note> sorted;
  std::vector<int> place(order.size());
  sorted.reserve(order.size());
  for (const int from : order) {
    place[static_cast<size_t>(from)] = static_cast<int>(sorted.size());
    sorted.push_back(at(clip, from));
  }
  clip.notes = std::move(sorted);
  for (int &note : notes) {
    note = place[static_cast<size_t>(note)];
    const PhNoteClip::Note &is = at(clip, note);
    // One that begins in the last bar and rings past it does not make another.
    if (is.quarter >= clip.wholeBars())
      clip.length = is.quarter + is.length;
  }
  std::ranges::sort(notes);
}

} // namespace

namespace PhNoteEdits {

Notes add(PhNoteClip &clip, int track, double quarter, double length,
          int number, double velocity) {
  track = std::max(0, track);
  if (clip.trackNames.size() <= static_cast<size_t>(track))
    clip.trackNames.resize(static_cast<size_t>(track) + 1);
  int channel = 1;
  for (const PhNoteClip::Note &other : clip.notes)
    if (other.track == track) {
      channel = other.channel;
      break;
    }
  clip.notes.push_back({std::max(0.0, quarter), std::max(kShortest, length),
                        std::clamp(number, 0, 127),
                        static_cast<float>(std::clamp(velocity, 0.01, 1.0)),
                        channel, track});
  Notes notes{static_cast<int>(clip.notes.size()) - 1};
  settle(clip, notes);
  return notes;
}

bool remove(PhNoteClip &clip, Notes &notes) {
  notes = heldTo(clip, std::move(notes));
  if (notes.empty())
    return false;
  for (auto note = notes.rbegin(); note != notes.rend(); ++note)
    clip.notes.erase(clip.notes.begin() + *note);
  notes.clear();
  return true;
}

bool move(PhNoteClip &clip, Notes &notes, double quarters, int semitones) {
  notes = heldTo(clip, std::move(notes));
  if (notes.empty())
    return false;
  // They are in the order of time: the first is the one to reach the start.
  quarters = std::max(quarters, -at(clip, notes.front()).quarter);
  int lowest = 127, highest = 0;
  for (const int note : notes) {
    lowest = std::min(lowest, at(clip, note).number);
    highest = std::max(highest, at(clip, note).number);
  }
  semitones = std::clamp(semitones, -lowest, 127 - highest);
  if (quarters == 0.0 && semitones == 0)
    return false;
  for (const int note : notes) {
    at(clip, note).quarter = std::max(0.0, at(clip, note).quarter + quarters);
    at(clip, note).number += semitones;
  }
  settle(clip, notes);
  return true;
}

bool stretch(PhNoteClip &clip, const Notes &notes, double quarters) {
  bool changed = false;
  for (const int note : heldTo(clip, notes)) {
    double &length = at(clip, note).length;
    // One that is shorter already is left so.
    const double next =
        std::max(std::min(length, kShortest), length + quarters);
    changed |= next != length;
    length = next;
  }
  return changed;
}

bool changeVelocity(PhNoteClip &clip, const Notes &notes, double by) {
  bool changed = false;
  for (const int note : heldTo(clip, notes)) {
    float &velocity = at(clip, note).velocity;
    // Not down to nothing, which in MIDI is the end of a note.
    const auto next = static_cast<float>(
        std::clamp(static_cast<double>(velocity) + by, 0.01, 1.0));
    changed |= next != velocity;
    velocity = next;
  }
  return changed;
}

bool duplicate(PhNoteClip &clip, Notes &notes, double step) {
  notes = heldTo(clip, std::move(notes));
  if (notes.empty())
    return false;
  const double from = at(clip, notes.front()).quarter;
  double to = from;
  for (const int note : notes)
    to = std::max(to, at(clip, note).quarter + at(clip, note).length);
  step = std::max(step, kShortest);
  // A last note a hair too long is not a step more.
  const double on = std::max(1.0, std::ceil((to - from) / step - 0.02)) * step;
  Notes copies;
  for (const int note : notes) {
    PhNoteClip::Note copy = at(clip, note);
    copy.quarter += on;
    copies.push_back(static_cast<int>(clip.notes.size()));
    clip.notes.push_back(copy);
  }
  notes = std::move(copies);
  settle(clip, notes);
  return true;
}

bool quantize(PhNoteClip &clip, Notes &notes, double step) {
  notes = heldTo(clip, std::move(notes));
  if (step <= 0.0)
    return false;
  bool changed = false;
  for (const int note : notes) {
    double &quarter = at(clip, note).quarter;
    const double next = std::round(quarter / step) * step;
    changed |= next != quarter;
    quarter = next;
  }
  if (changed)
    settle(clip, notes);
  return changed;
}

bool setLength(PhNoteClip &clip, double quarters) {
  quarters = std::max(0.0, quarters);
  if (clip.length == quarters)
    return false;
  clip.length = quarters;
  return true;
}

bool setTimeSignature(PhNoteClip &clip, int beatsPerBar, int beatUnit) {
  beatsPerBar = std::clamp(beatsPerBar, 1, 64);
  if (clip.beatsPerBar == beatsPerBar && clip.beatUnit == beatUnit)
    return false;
  clip.beatsPerBar = beatsPerBar;
  clip.beatUnit = beatUnit;
  return true;
}

bool setTempo(PhNoteClip &clip, double tempo) {
  tempo = std::clamp(tempo, 1.0, 999.0);
  if (!clip.tempos.empty() && clip.tempos.front().quarter <= 0.0) {
    if (clip.tempos.front().tempo == tempo)
      return false;
    clip.tempos.front().tempo = tempo;
    return true;
  }
  if (clip.tempoAt(0.0) == tempo)
    return false;
  clip.tempos.insert(clip.tempos.begin(), {0.0, tempo});
  return true;
}

int addTrack(PhNoteClip &clip) {
  // Drawing in a clip with no track makes the first.
  clip.trackNames.resize(std::max<size_t>(1, clip.trackNames.size()) + 1);
  return static_cast<int>(clip.trackNames.size()) - 1;
}

} // namespace PhNoteEdits
