#include "audio/PhNoteClip.hpp"

#include "core/PhString.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <deque>
#include <format>
#include <utility>

namespace {

constexpr int kTicks = 960; // a quarter note, written
constexpr double kTempo = 120.0;

// Reads on until there is no more, and then only zeros.
class Reader {
private:
  const uint8_t *_at;
  const uint8_t *_end;
  bool _good = true;

public:
  Reader(const uint8_t *begin, size_t size) : _at(begin), _end(begin + size) {}

  bool isGood() const { return _good; }
  size_t left() const { return static_cast<size_t>(_end - _at); }
  uint8_t peek() const { return _at < _end ? *_at : 0; }
  uint8_t byte() {
    if (_at == _end) {
      _good = false;
      return 0;
    }
    return *_at++;
  }
  uint32_t number(int bytes) {
    uint32_t value = 0;
    while (bytes-- > 0)
      value = value << 8 | byte();
    return value;
  }
  // Seven bits a byte, four of them at most.
  uint32_t variable() {
    uint32_t value = 0;
    for (int i = 0; i < 4; ++i) {
      const uint8_t next = byte();
      value = value << 7 | (next & 0x7Fu);
      if (next < 0x80)
        return value;
    }
    _good = false;
    return value;
  }
  // The next `size`, or as many as there are.
  Reader part(size_t size) {
    if (size > left()) {
      _good = false;
      size = left();
    }
    Reader inner(_at, size);
    _at += size;
    return inner;
  }
  std::string text() {
    std::string text(_at, _end);
    _at = _end;
    return text;
  }
};

class TrackReader {
private:
  Reader _in;
  PhNoteClip &_clip;
  int _track;
  double _perTick;
  // The keys that are down, those struck again before they were let go behind
  // each other: which note of the clip each is.
  std::array<std::deque<size_t>, 16 * 128> _down;

  void message(int status, double at) {
    const int kind = status >> 4;
    const int channel = (status & 15) + 1;
    const int first = _in.byte() & 0x7F;
    const int second = kind == 0xC || kind == 0xD ? 0 : _in.byte() & 0x7F;
    if (!_in.isGood())
      return;
    const auto key = static_cast<size_t>((channel - 1) * 128 + first);
    PhNoteClip::Change change{at,      PhAudioEventType::Control,
                              first,   static_cast<float>(second) / 127.0f,
                              channel, _track};
    switch (kind) {
    case 0x9:
      if (second > 0) {
        _down[key].push_back(_clip.notes.size());
        _clip.notes.push_back({at, 0.0, first,
                               static_cast<float>(second) / 127.0f, channel,
                               _track});
        return;
      }
      [[fallthrough]];
    case 0x8:
      if (!_down[key].empty()) {
        PhNoteClip::Note &note = _clip.notes[_down[key].front()];
        note.length = at - note.quarter;
        _down[key].pop_front();
      }
      return;
    case 0xB:
      break;
    case 0xC:
      change.type = PhAudioEventType::Program;
      change.value = 0.0f;
      break;
    case 0xD:
      change.type = PhAudioEventType::Pressure;
      change.number = 0;
      change.value = static_cast<float>(first) / 127.0f;
      break;
    case 0xE: {
      const int bend = (first | second << 7) - 8192;
      change.type = PhAudioEventType::PitchBend;
      change.number = 0;
      change.value = static_cast<float>(bend) / (bend < 0 ? 8192.0f : 8191.0f);
      break;
    }
    default: // of one key: which note it is of is not kept
      return;
    }
    _clip.changes.push_back(change);
  }

  void meta(int kind, Reader data, double at) {
    if (kind == 0x03) {
      _clip.trackNames[static_cast<size_t>(_track)] = data.text();
    } else if (kind == 0x51 && data.left() >= 3) {
      if (const uint32_t micros = data.number(3); micros > 0)
        _clip.tempos.push_back({at, 60e6 / micros});
    } else if (kind == 0x58 && data.left() >= 2 && at == 0.0) {
      const int beats = data.byte();
      const int unit = data.byte();
      if (beats > 0 && unit < 7) {
        _clip.beatsPerBar = beats;
        _clip.beatUnit = 1 << unit;
      }
    }
  }

public:
  TrackReader(Reader in, PhNoteClip &clip, int track, double perTick)
      : _in(in), _clip(clip), _track(track), _perTick(perTick) {}

  void read() {
    double at = 0.0;
    uint64_t ticks = 0;
    int running = 0;
    while (_in.left() > 0 && _in.isGood()) {
      ticks += _in.variable();
      if (!_in.isGood())
        break;
      at = static_cast<double>(ticks) * _perTick;
      const int status = _in.peek() >= 0x80 ? _in.byte() : running;
      if (status == 0)
        break; // no status there ever was
      if (status < 0xF0) {
        running = status;
        message(status, at);
      } else if (status == 0xFF) {
        const int kind = _in.byte();
        meta(kind, _in.part(_in.variable()), at);
        if (kind == 0x2F)
          break;
      } else { // F0 and F7
        _in.part(_in.variable());
      }
    }
    for (const auto &waiting : _down)
      for (const size_t note : waiting)
        _clip.notes[note].length = at - _clip.notes[note].quarter;
    _clip.length = std::max(_clip.length, at);
  }
};

void put(std::vector<uint8_t> &out, uint32_t value, int bytes) {
  while (bytes-- > 0)
    out.push_back(static_cast<uint8_t>(value >> (8 * bytes)));
}

void putVariable(std::vector<uint8_t> &out, uint32_t value) {
  value = std::min(value, 0x0FFFFFFFu);
  for (int shift = 21; shift > 0; shift -= 7)
    if (value >> shift)
      out.push_back(static_cast<uint8_t>(0x80 | (value >> shift & 0x7F)));
  out.push_back(static_cast<uint8_t>(value & 0x7F));
}

int sevenBits(float value) {
  return static_cast<int>(std::lround(std::clamp(value, 0.0f, 1.0f) * 127.0f));
}

} // namespace

double PhNoteClip::tempoAt(double quarter) const {
  double tempo = tempos.empty() ? kTempo : tempos.front().tempo;
  for (const Tempo &each : tempos)
    if (each.quarter <= quarter + 1e-9)
      tempo = each.tempo;
  return tempo;
}

double PhNoteClip::wholeBars() const {
  const double bar = 4.0 * std::max(1, beatsPerBar) / std::max(1, beatUnit);
  // A last note let go a little late is still of its bar.
  return std::max(1.0, std::ceil(length / bar - 0.02)) * bar;
}

std::optional<PhNoteClip> phReadMidiFile(const std::vector<uint8_t> &bytes,
                                         std::string *why) {
  const auto fail = [&](const char *reason) {
    if (why)
      *why = reason;
    return std::nullopt;
  };
  Reader in(bytes.data(), bytes.size());
  if (in.number(4) != 0x4D546864) // MThd
    return fail("It is not a MIDI file.");
  Reader header = in.part(in.number(4));
  const uint32_t format = header.number(2);
  header.number(2); // how many tracks: there are as many as follow
  const uint32_t division = header.number(2);
  if (!header.isGood() || division == 0)
    return fail("The MIDI file is damaged: it says no time.");
  double perTick = 1.0 / division;
  // Of a second, in frames of a picture: quarters as at the usual tempo.
  const bool inSeconds = (division & 0x8000) != 0;
  if (inSeconds) {
    const int fps = 256 - static_cast<int>(division >> 8);
    const int ticks = std::max(1, static_cast<int>(division & 0xFF));
    perTick = kTempo / 60.0 / ((fps == 29 ? 30.0 / 1.001 : fps) * ticks);
  }

  PhNoteClip clip;
  while (in.left() >= 8) {
    const uint32_t kind = in.number(4);
    Reader part = in.part(in.number(4));
    if (kind != 0x4D54726B) // MTrk
      continue;
    const auto track = static_cast<int>(clip.trackNames.size());
    clip.trackNames.emplace_back();
    PhNoteClip alone;
    PhNoteClip &into = format == 2 ? alone : clip;
    if (format == 2)
      alone.trackNames.resize(clip.trackNames.size());
    TrackReader(part, into, track, perTick).read();
    if (format != 2)
      continue;
    // Pieces of their own, which are played one after the other.
    const double from = clip.length;
    for (PhNoteClip::Note note : alone.notes) {
      note.quarter += from;
      clip.notes.push_back(note);
    }
    for (PhNoteClip::Change change : alone.changes) {
      change.quarter += from;
      clip.changes.push_back(change);
    }
    for (PhNoteClip::Tempo tempo : alone.tempos) {
      tempo.quarter += from;
      clip.tempos.push_back(tempo);
    }
    clip.trackNames.back() = alone.trackNames.back();
    clip.length += alone.length;
  }
  if (clip.trackNames.empty())
    return fail("The MIDI file has no track.");
  if (inSeconds)
    clip.tempos.clear();
  const auto byPlace = [](const auto &a, const auto &b) {
    return a.quarter < b.quarter;
  };
  std::ranges::stable_sort(clip.notes, byPlace);
  std::ranges::stable_sort(clip.changes, byPlace);
  std::ranges::stable_sort(clip.tempos, byPlace);
  return clip;
}

std::vector<uint8_t> phWriteMidiFile(const PhNoteClip &clip) {
  struct Event {
    uint32_t tick = 0;
    int order = 0; // of those at one tick: ends, what changes, beginnings
    std::vector<uint8_t> bytes;
  };
  const auto tickOf = [](double quarter) {
    return static_cast<uint32_t>(std::llround(
        std::clamp(quarter, 0.0, static_cast<double>(0x0FFFFFFF) / kTicks) *
        kTicks));
  };
  int tracks = std::max<int>(1, static_cast<int>(clip.trackNames.size()));
  for (const auto &note : clip.notes)
    tracks = std::max(tracks, note.track + 1);
  for (const auto &change : clip.changes)
    tracks = std::max(tracks, change.track + 1);
  tracks = std::min(tracks, 0xFFFF);

  std::vector<uint8_t> out;
  put(out, 0x4D546864, 4);
  put(out, 6, 4);
  put(out, tracks > 1 ? 1 : 0, 2);
  put(out, static_cast<uint32_t>(tracks), 2);
  put(out, kTicks, 2);

  std::vector<std::vector<Event>> all(static_cast<size_t>(tracks));
  const auto into = [&](int track) -> std::vector<Event> & {
    return all[static_cast<size_t>(std::clamp(track, 0, tracks - 1))];
  };
  const auto status = [](int kind, int channel) {
    return static_cast<uint8_t>(kind << 4 | (std::clamp(channel, 1, 16) - 1));
  };
  const auto seven = [](int value) {
    return static_cast<uint8_t>(std::clamp(value, 0, 127));
  };

  std::vector<PhNoteClip::Tempo> tempos = clip.tempos;
  if (tempos.empty())
    tempos.push_back({0.0, kTempo});
  for (const PhNoteClip::Tempo &tempo : tempos) {
    Event event{tickOf(tempo.quarter), 1, {0xFF, 0x51, 3}};
    put(event.bytes,
        static_cast<uint32_t>(std::clamp(
            std::round(60e6 / std::max(1.0, tempo.tempo)), 1.0, 16777215.0)),
        3);
    into(0).push_back(std::move(event));
  }
  int unit = 0;
  while (unit < 6 && (1 << unit) < clip.beatUnit)
    ++unit;
  into(0).push_back(
      {0,
       0,
       {0xFF, 0x58, 4,
        static_cast<uint8_t>(std::clamp(clip.beatsPerBar, 1, 255)),
        static_cast<uint8_t>(unit), 24, 8}});
  for (size_t t = 0;
       t < clip.trackNames.size() && t < static_cast<size_t>(tracks); ++t) {
    if (clip.trackNames[t].empty())
      continue;
    Event name{0, 0, {0xFF, 0x03}};
    putVariable(name.bytes, static_cast<uint32_t>(clip.trackNames[t].size()));
    name.bytes.insert(name.bytes.end(), clip.trackNames[t].begin(),
                      clip.trackNames[t].end());
    into(static_cast<int>(t)).push_back(std::move(name));
  }
  for (const PhNoteClip::Note &note : clip.notes) {
    const uint32_t begin = tickOf(note.quarter);
    const uint32_t end =
        std::max(begin + 1, tickOf(note.quarter + std::max(0.0, note.length)));
    into(note.track)
        .push_back({begin,
                    3,
                    {status(0x9, note.channel), seven(note.number),
                     seven(std::max(1, sevenBits(note.velocity)))}});
    into(note.track)
        .push_back(
            {end, 1, {status(0x8, note.channel), seven(note.number), 0}});
  }
  for (const PhNoteClip::Change &change : clip.changes) {
    Event event{tickOf(change.quarter), 2, {}};
    switch (change.type) {
    case PhAudioEventType::Control:
      event.bytes = {status(0xB, change.channel), seven(change.number),
                     seven(sevenBits(change.value))};
      break;
    case PhAudioEventType::Program:
      event.bytes = {status(0xC, change.channel), seven(change.number)};
      break;
    case PhAudioEventType::Pressure:
      event.bytes = {status(0xD, change.channel),
                     seven(sevenBits(change.value))};
      break;
    case PhAudioEventType::PitchBend: {
      const float value = std::clamp(change.value, -1.0f, 1.0f);
      const int bend = 8192 + static_cast<int>(std::lround(
                                  value * (value < 0.0f ? 8192.0f : 8191.0f)));
      event.bytes = {status(0xE, change.channel),
                     static_cast<uint8_t>(bend & 0x7F),
                     static_cast<uint8_t>(bend >> 7)};
      break;
    }
    default:
      continue;
    }
    into(change.track).push_back(std::move(event));
  }

  const uint32_t end = tickOf(clip.length);
  for (auto &events : all) {
    std::ranges::stable_sort(events, [](const Event &a, const Event &b) {
      return a.tick != b.tick ? a.tick < b.tick : a.order < b.order;
    });
    std::vector<uint8_t> body;
    uint32_t at = 0;
    for (const Event &event : events) {
      putVariable(body, event.tick - at);
      body.insert(body.end(), event.bytes.begin(), event.bytes.end());
      at = event.tick;
    }
    putVariable(body, end > at ? end - at : 0);
    put(body, 0xFF2F00, 3);
    put(out, 0x4D54726B, 4);
    put(out, static_cast<uint32_t>(body.size()), 4);
    out.insert(out.end(), body.begin(), body.end());
  }
  return out;
}

// ── Text ───────────────────────────────────────────────────────────────────

namespace {

constexpr std::array<std::pair<PhAudioEventType, std::string_view>, 4>
    kChangeWords = {{{PhAudioEventType::Control, "control"},
                     {PhAudioEventType::Program, "program"},
                     {PhAudioEventType::Pressure, "pressure"},
                     {PhAudioEventType::PitchBend, "bend"}}};

// Up to and without the next `end`, which is taken away with it.
std::string_view takeUntil(std::string_view &rest, char end) {
  const size_t at = rest.find(end);
  const std::string_view part = rest.substr(0, at);
  rest =
      at == std::string_view::npos ? std::string_view{} : rest.substr(at + 1);
  return part;
}

// The numbers a line has; none when one of them is something else.
std::vector<double> numbersIn(std::string_view line) {
  std::vector<double> numbers;
  while (!line.empty()) {
    const std::string_view word = takeUntil(line, ' ');
    if (word.empty())
      continue;
    double value = 0.0;
    if (PhString::parseDouble(word, value) != word.size() ||
        !std::isfinite(value))
      return {};
    numbers.push_back(value);
  }
  return numbers;
}

int within(double value, int low, int high) {
  return static_cast<int>(
      std::clamp(std::round(value), double(low), double(high)));
}

} // namespace

std::string phWriteNoteText(const PhNoteClip &clip) {
  std::string text = std::format("time {} {}\nlength {}\n", clip.beatsPerBar,
                                 clip.beatUnit, clip.length);
  for (const PhNoteClip::Tempo &tempo : clip.tempos)
    text += std::format("tempo {} {}\n", tempo.quarter, tempo.tempo);
  for (std::string name : clip.trackNames) {
    std::ranges::replace_if(
        name, [](char c) { return c == '\n' || c == '\r'; }, ' ');
    text += std::format("track {}\n", name);
  }
  for (const PhNoteClip::Note &note : clip.notes) {
    text +=
        std::format("note {} {} {} {} {} {}", note.quarter, note.length,
                    note.number, note.velocity, note.channel, note.track + 1);
    if (note.chance != 1.0f || note.velocityRange != 0.0f)
      text += std::format(" {} {}", note.chance, note.velocityRange);
    text += '\n';
  }
  for (const PhNoteClip::Change &change : clip.changes)
    for (const auto &[type, word] : kChangeWords)
      if (type == change.type)
        text += std::format("{} {} {} {} {} {}\n", word, change.quarter,
                            change.number, change.value, change.channel,
                            change.track + 1);
  return text;
}

PhNoteClip phReadNoteText(std::string_view text) {
  PhNoteClip clip;
  while (!text.empty()) {
    std::string_view line = takeUntil(text, '\n');
    if (line.ends_with('\r'))
      line.remove_suffix(1);
    const std::string_view word = takeUntil(line, ' ');
    if (word == "track") {
      clip.trackNames.emplace_back(line);
      continue;
    }
    const std::vector<double> n = numbersIn(line);
    if (word == "time" && n.size() == 2) {
      clip.beatsPerBar = within(n[0], 1, 64);
      const int unit = within(n[1], 1, 64);
      clip.beatUnit =
          std::has_single_bit(static_cast<unsigned>(unit)) ? unit : 4;
    } else if (word == "length" && n.size() == 1) {
      clip.length = std::max(0.0, n[0]);
    } else if (word == "tempo" && n.size() == 2 && n[1] > 0.0) {
      clip.tempos.push_back({std::max(0.0, n[0]), n[1]});
    } else if (word == "note" && (n.size() == 6 || n.size() == 8)) {
      clip.notes.push_back({std::max(0.0, n[0]), std::max(0.0, n[1]),
                            within(n[2], 0, 127),
                            static_cast<float>(std::clamp(n[3], 0.0, 1.0)),
                            within(n[4], 1, 16), within(n[5], 1, 0xFFFF) - 1});
      if (n.size() == 8) {
        PhNoteClip::Note &note = clip.notes.back();
        note.chance = static_cast<float>(std::clamp(n[6], 0.0, 1.0));
        note.velocityRange = static_cast<float>(std::clamp(n[7], -1.0, 1.0));
      }
    } else if (n.size() == 5) {
      for (const auto &[type, name] : kChangeWords)
        if (name == word)
          clip.changes.push_back(
              {std::max(0.0, n[0]), type, within(n[1], 0, 0x3FFF),
               static_cast<float>(std::clamp(n[2], -1.0, 1.0)),
               within(n[3], 1, 16), within(n[4], 1, 0xFFFF) - 1});
    }
  }
  const auto byPlace = [](const auto &a, const auto &b) {
    return a.quarter < b.quarter;
  };
  std::ranges::stable_sort(clip.notes, byPlace);
  std::ranges::stable_sort(clip.changes, byPlace);
  std::ranges::stable_sort(clip.tempos, byPlace);
  return clip;
}
