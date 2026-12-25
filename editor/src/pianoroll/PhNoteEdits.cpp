#include "pianoroll/PhNoteEdits.hpp"

#include <audio/PhNoteClip.hpp>

#include <algorithm>
#include <cmath>
#include <numeric>
#include <random>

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

// That of the notes that are in the track.
int channelOf(const PhNoteClip &clip, int track) {
  const auto note =
      std::ranges::find(clip.notes, track, &PhNoteClip::Note::track);
  return note == clip.notes.end() ? 1 : note->channel;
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
  const int channel = channelOf(clip, track);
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

bool changeChance(PhNoteClip &clip, const Notes &notes, double by) {
  bool changed = false;
  for (const int note : heldTo(clip, notes)) {
    float &chance = at(clip, note).chance;
    const auto next = static_cast<float>(
        std::clamp(static_cast<double>(chance) + by, 0.0, 1.0));
    changed |= next != chance;
    chance = next;
  }
  return changed;
}

bool changeVelocityRange(PhNoteClip &clip, const Notes &notes, double by) {
  bool changed = false;
  for (const int note : heldTo(clip, notes)) {
    float &range = at(clip, note).velocityRange;
    const auto next = static_cast<float>(
        std::clamp(static_cast<double>(range) + by, -1.0, 1.0));
    changed |= next != range;
    range = next;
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

bool humanize(PhNoteClip &clip, Notes &notes, double quarters, double velocity,
              uint32_t seed) {
  notes = heldTo(clip, std::move(notes));
  if (notes.empty())
    return false;
  // Not std::uniform_real_distribution, which differs from machine to machine.
  std::mt19937 random(seed);
  const auto either = [&] { return random() / 2147483647.5 - 1.0; };
  for (const int note : notes) {
    PhNoteClip::Note &is = at(clip, note);
    is.quarter = std::max(0.0, is.quarter + quarters * either());
    is.velocity = static_cast<float>(
        std::clamp(is.velocity + velocity * either(), 0.01, 1.0));
  }
  settle(clip, notes);
  return true;
}

bool strum(PhNoteClip &clip, Notes &notes, double quarters) {
  notes = heldTo(clip, std::move(notes));
  bool changed = false;
  for (size_t first = 0; first < notes.size();) {
    const double begins = at(clip, notes[first]).quarter;
    size_t last = first + 1;
    while (last < notes.size() && at(clip, notes[last]).quarter - begins < 1e-3)
      ++last;
    Notes chord(notes.begin() + static_cast<std::ptrdiff_t>(first),
                notes.begin() + static_cast<std::ptrdiff_t>(last));
    std::ranges::stable_sort(chord, [&](int a, int b) {
      const int up = at(clip, a).number, on = at(clip, b).number;
      return quarters < 0.0 ? up > on : up < on;
    });
    for (size_t i = 1; i < chord.size(); ++i) {
      PhNoteClip::Note &is = at(clip, chord[i]);
      const double by = std::abs(quarters) * static_cast<double>(i);
      is.quarter += by;
      is.length = std::max(std::min(is.length, kShortest), is.length - by);
      changed |= by > 0.0;
    }
    first = last;
  }
  if (changed)
    settle(clip, notes);
  return changed;
}

bool legato(PhNoteClip &clip, const Notes &notes) {
  const Notes held = heldTo(clip, notes);
  bool changed = false;
  for (size_t i = 0; i < held.size(); ++i) {
    PhNoteClip::Note &is = at(clip, held[i]);
    // The rest of a chord is not the next.
    size_t next = i + 1;
    while (next < held.size() &&
           at(clip, held[next]).quarter - is.quarter < kShortest)
      ++next;
    if (next == held.size())
      break;
    const double length = at(clip, held[next]).quarter - is.quarter;
    changed |= length != is.length;
    is.length = length;
  }
  return changed;
}

bool invert(PhNoteClip &clip, const Notes &notes) {
  const Notes held = heldTo(clip, notes);
  int lowest = 127, highest = 0;
  for (const int note : held) {
    lowest = std::min(lowest, at(clip, note).number);
    highest = std::max(highest, at(clip, note).number);
  }
  if (lowest >= highest)
    return false;
  for (const int note : held)
    at(clip, note).number = lowest + highest - at(clip, note).number;
  return true;
}

bool reverse(PhNoteClip &clip, Notes &notes) {
  notes = heldTo(clip, std::move(notes));
  if (notes.empty())
    return false;
  const double from = at(clip, notes.front()).quarter;
  double to = from;
  for (const int note : notes)
    to = std::max(to, at(clip, note).quarter + at(clip, note).length);
  bool changed = false;
  for (const int note : notes) {
    PhNoteClip::Note &is = at(clip, note);
    const double next = std::max(0.0, from + to - is.quarter - is.length);
    changed |= next != is.quarter;
    is.quarter = next;
  }
  if (changed)
    settle(clip, notes);
  return changed;
}

PhNoteClip copy(const PhNoteClip &clip, const Notes &notes, double step) {
  PhNoteClip copied;
  for (const int note : heldTo(clip, notes))
    copied.notes.push_back(clip.notes[static_cast<size_t>(note)]);
  if (copied.notes.empty())
    return copied;
  step = std::max(step, kShortest);
  const double from =
      std::floor(copied.notes.front().quarter / step + 1e-6) * step;
  for (PhNoteClip::Note &note : copied.notes) {
    note.quarter = std::max(0.0, note.quarter - from);
    note.track = 0;
  }
  return copied;
}

bool paste(PhNoteClip &clip, Notes &notes, const PhNoteClip &from, int track,
           double quarter) {
  if (from.notes.empty())
    return false;
  track = std::max(0, track);
  if (clip.trackNames.size() <= static_cast<size_t>(track))
    clip.trackNames.resize(static_cast<size_t>(track) + 1);
  const int channel = channelOf(clip, track);
  notes.clear();
  for (PhNoteClip::Note note : from.notes) {
    note.quarter += std::max(0.0, quarter);
    note.track = track;
    note.channel = channel;
    notes.push_back(static_cast<int>(clip.notes.size()));
    clip.notes.push_back(note);
  }
  settle(clip, notes);
  return true;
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
