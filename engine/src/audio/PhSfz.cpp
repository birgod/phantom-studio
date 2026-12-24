#include "audio/PhSfz.hpp"

#include "audio/PhMusicalText.hpp"
#include "core/PhString.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <map>
#include <utility>

namespace {

constexpr size_t kMostRegions = 20000;
constexpr int kDeepest = 16; // files that name files

using Opcodes = std::map<std::string, std::string, std::less<>>;

// Without its comments, each as long as a space.
std::string withoutComments(std::string_view text) {
  std::string plain;
  plain.reserve(text.size());
  for (size_t i = 0; i < text.size(); ++i) {
    if (text[i] == '/' && i + 1 < text.size() && text[i + 1] == '/') {
      while (i < text.size() && text[i] != '\n')
        ++i;
      plain += '\n';
    } else if (text[i] == '/' && i + 1 < text.size() && text[i + 1] == '*') {
      const size_t end = text.find("*/", i + 2);
      plain += ' ';
      i = end == std::string_view::npos ? text.size() : end + 1;
    } else {
      plain += text[i];
    }
  }
  return plain;
}

bool isNamed(char c) { return PhString::isAsciiAlnum(c) || c == '_'; }

// Where an opcode begins from `from` on, with a space before it: "volume=".
size_t nextOpcode(std::string_view line, size_t from) {
  for (size_t i = from; i < line.size(); ++i) {
    if (!PhString::isAsciiSpace(line[i]))
      continue;
    size_t at = i + 1;
    while (at < line.size() && isNamed(line[at]))
      ++at;
    if (at > i + 1 && at < line.size() && line[at] == '=')
      return i;
  }
  return line.size();
}

struct Reader {
  PhSfz &sfz;
  const PhSfz::Include &include;
  Opcodes control, global, master, group, region;
  Opcodes *into = nullptr; // null: a part that says nothing of a sound
  std::map<std::string, std::string, std::less<>> defines;
  std::string folder; // default_path

  void fail(std::string why) {
    if (sfz.why.empty())
      sfz.why = std::move(why);
  }

  std::string replaced(std::string_view line) const {
    std::string text;
    for (size_t i = 0; i < line.size();) {
      if (line[i] == '$') {
        // The longest that fits: $KEY and $KEYS may both be there.
        const std::pair<const std::string, std::string> *best = nullptr;
        for (const auto &define : defines)
          if (line.substr(i).starts_with(define.first) &&
              (!best || define.first.size() > best->first.size()))
            best = &define;
        if (best) {
          text += best->second;
          i += best->first.size();
          continue;
        }
      }
      text += line[i++];
    }
    return text;
  }

  void finish() {
    if (into == &region)
      add();
    region.clear();
  }

  void header(std::string_view name) {
    finish();
    if (name == "region") {
      into = &region;
    } else if (name == "group") {
      group.clear();
      into = &group;
    } else if (name == "master") {
      master.clear();
      group.clear();
      into = &master;
    } else if (name == "global") {
      global.clear();
      master.clear();
      group.clear();
      into = &global;
    } else if (name == "control") {
      into = &control;
    } else {
      into = nullptr;
    }
  }

  void put(std::string name, std::string value) {
    if (!into)
      return;
    if (into == &control) {
      if (name == "default_path") {
        folder = value;
        std::ranges::replace(folder, '\\', '/');
        return;
      }
      double number = 0.0;
      int which = 0;
      const bool isPart = name.starts_with("set_hdcc"); // of 1
      if ((isPart || name.starts_with("set_cc")) &&
          whole(name.substr(isPart ? 8 : 6), which) && which < 128 &&
          PhString::parseDouble(value, number) > 0)
        sfz.controls[static_cast<size_t>(which)] =
            static_cast<uint8_t>(std::clamp(
                std::round(isPart ? number * 127.0 : number), 0.0, 127.0));
    }
    // `key` says three things, any of which may be said again after it.
    if (name == "key") {
      (*into)["lokey"] = value;
      (*into)["hikey"] = value;
      name = "pitch_keycenter";
    }
    // Where the folder is counts where the file is named.
    if (name == "sample" && !value.starts_with('*')) {
      std::ranges::replace(value, '\\', '/');
      value = folder + value;
    }
    (*into)[std::move(name)] = std::move(value);
  }

  static bool whole(std::string_view text, int &value) {
    if (text.empty() || text.size() > 6 ||
        !std::ranges::all_of(text, PhString::isAsciiDigit))
      return false;
    value = 0;
    for (const char c : text)
      value = value * 10 + (c - '0');
    return true;
  }

  const std::string *find(std::string_view name) const {
    for (const Opcodes *level : {&region, &group, &master, &global})
      if (const auto at = level->find(name); at != level->end())
        return &at->second;
    return nullptr;
  }
  // By the first of its names that is there.
  const std::string *find(std::initializer_list<std::string_view> names) const {
    for (const std::string_view name : names)
      if (const std::string *value = find(name))
        return value;
    return nullptr;
  }
  std::optional<double>
  number(std::initializer_list<std::string_view> names) const {
    double value = 0.0;
    if (const std::string *text = find(names)) {
      const std::string_view given =
          text->starts_with('+') ? std::string_view(*text).substr(1) : *text;
      if (PhString::parseDouble(given, value) > 0 && std::isfinite(value))
        return value;
    }
    return std::nullopt;
  }
  float real(std::initializer_list<std::string_view> names, float otherwise,
             float least, float most) const {
    const auto value = number(names);
    return value ? static_cast<float>(std::clamp(*value,
                                                 static_cast<double>(least),
                                                 static_cast<double>(most)))
                 : otherwise;
  }
  int64_t count(std::initializer_list<std::string_view> names,
                int64_t otherwise) const {
    const auto value = number(names);
    return value ? static_cast<int64_t>(std::clamp(*value, -1e15, 1e15))
                 : otherwise;
  }
  // A key by its name or number, moved as the file moves them. -1 is none.
  std::optional<int> key(std::initializer_list<std::string_view> names) const {
    const std::string *text = find(names);
    if (!text)
      return std::nullopt;
    int note = -1;
    if (const auto named = phParseNote(*text)) {
      note = *named;
    } else {
      const auto given = number(names);
      if (!given)
        return std::nullopt;
      note = static_cast<int>(std::clamp(*given, -1.0, 127.0));
    }
    if (note < 0)
      return -1;
    const auto by = [&](const char *name) {
      const auto at = control.find(name);
      double value = 0.0;
      if (at != control.end())
        PhString::parseDouble(at->second, value);
      return static_cast<int>(std::clamp(value, -127.0, 127.0));
    };
    return std::clamp(note + by("note_offset") + 12 * by("octave_offset"), 0,
                      127);
  }

  void add() {
    if (sfz.regions.size() >= kMostRegions) {
      fail(std::format("it has more than {} regions", kMostRegions));
      return;
    }
    if (const auto first = key({"sw_default"}); first && sfz.switchKey < 0)
      sfz.switchKey = *first;

    PhSfzRegion made;
    PhSampleZone &zone = made.zone;
    // For a key that is pressed, and no other time.
    const std::string *trigger = find("trigger");
    if (trigger && *trigger != "attack" && *trigger != "first") {
      ++sfz.leftOut;
      return;
    }
    std::map<int, PhSampleZone::Condition> conditions;
    std::map<int, float> levels;
    for (const Opcodes *level : {&global, &master, &group, &region})
      for (const auto &[name, value] : *level) {
        const std::string_view all = name;
        if (all.starts_with("on_locc") || all.starts_with("on_hicc") ||
            all.starts_with("start_locc") || all.starts_with("start_hicc")) {
          ++sfz.leftOut;
          return;
        }
        int which = 0;
        double at = 0.0;
        for (const std::string_view level : {"amplitude_oncc", "amplitude_cc"})
          if (all.starts_with(level) &&
              whole(all.substr(level.size()), which) && which < 128 &&
              PhString::parseDouble(value, at) > 0)
            levels[which] =
                static_cast<float>(std::clamp(at, 0.0, 1e4) / 100.0);
        const bool isLow = all.starts_with("locc");
        if ((!isLow && !all.starts_with("hicc")) ||
            !whole(all.substr(4), which) || which > 127)
          continue;
        if (PhString::parseDouble(value, at) == 0)
          continue;
        auto &condition = conditions[which];
        condition.control = which;
        (isLow ? condition.low : condition.high) =
            static_cast<int>(std::clamp(at, 0.0, 127.0));
      }
    for (const auto &[which, condition] : conditions)
      if (condition.low > 0 || condition.high < 127)
        zone.conditions.push_back(condition);
    for (const auto &[which, depth] : levels)
      zone.levels.push_back({which, depth});

    zone.lowKey = key({"lokey"}).value_or(0);
    zone.highKey = key({"hikey"}).value_or(127);
    if (zone.lowKey < 0 || zone.highKey < 0) { // no key plays it
      ++sfz.leftOut;
      return;
    }
    const std::string *sample = find("sample");
    if (!sample || sample->empty())
      return;
    if (sample->starts_with('*')) {
      if (*sample != "*silence") {
        ++sfz.leftOut;
        return;
      }
    } else {
      made.sample = *sample;
    }

    if (const auto root = key({"pitch_keycenter"}); root && *root >= 0) {
      zone.rootKey = *root;
      made.isRootSaid = true;
    }
    zone.keyTrack =
        real({"pitch_keytrack"}, 100.0f, -1200.0f, 1200.0f) / 100.0f;
    zone.tune = real({"transpose"}, 0.0f, -127.0f, 127.0f) +
                real({"tune", "pitch"}, 0.0f, -9600.0f, 9600.0f) / 100.0f;
    zone.lowVelocity = static_cast<int>(real({"lovel"}, 0.0f, 0.0f, 127.0f));
    zone.highVelocity = static_cast<int>(real({"hivel"}, 127.0f, 0.0f, 127.0f));
    const auto seven = [&](std::string_view name, float otherwise) {
      return static_cast<int>(real({name}, otherwise, 0.0f, 127.0f));
    };
    zone.fadeInFrom = seven("xfin_lovel", 0.0f);
    zone.fadeInTo = seven("xfin_hivel", 0.0f);
    zone.fadeOutFrom = seven("xfout_lovel", 127.0f);
    zone.fadeOutTo = seven("xfout_hivel", 127.0f);
    zone.velocityTrack =
        real({"amp_veltrack"}, 100.0f, -100.0f, 100.0f) / 100.0f;
    zone.volume = real({"volume", "gain"}, 0.0f, -144.0f, 48.0f) +
                  real({"group_volume"}, 0.0f, -144.0f, 48.0f) +
                  real({"master_volume"}, 0.0f, -144.0f, 48.0f) +
                  real({"global_volume"}, 0.0f, -144.0f, 48.0f);
    if (const auto amplitude = number({"amplitude"}))
      zone.volume +=
          *amplitude > 0.0
              ? static_cast<float>(
                    20.0 * std::log10(std::min(*amplitude, 1e4) / 100.0))
              : -144.0f;
    zone.pan = real({"pan"}, 0.0f, -100.0f, 100.0f) / 100.0f;

    zone.play = PhSamplePlay::WhileHeld;
    if (const std::string *mode = find({"loop_mode", "loopmode"})) {
      made.isPlaySaid = true;
      if (*mode == "one_shot")
        zone.play = PhSamplePlay::ToTheEnd;
      else if (*mode == "loop_continuous")
        zone.play = PhSamplePlay::Loop;
      else if (*mode == "loop_sustain")
        zone.play = PhSamplePlay::LoopWhileHeld;
      else if (*mode != "no_loop")
        made.isPlaySaid = false;
    }
    zone.start = std::max<int64_t>(count({"offset"}, 0), 0);
    // The last frame that is played, so one before where it ends.
    if (const auto end = number({"end"})) {
      if (*end <= 0.0)
        return;
      zone.end = count({"end"}, 0) + 1;
    }
    if (const int64_t end = count({"loop_end", "loopend"}, -1); end > 0) {
      zone.loopStart =
          std::max<int64_t>(count({"loop_start", "loopstart"}, 0), 0);
      zone.loopEnd = end + 1;
      made.isLoopSaid = true;
    }

    zone.attack = real({"ampeg_attack"}, -1.0f, 0.0f, 100.0f);
    zone.hold = real({"ampeg_hold"}, 0.0f, 0.0f, 100.0f);
    zone.decay = real({"ampeg_decay"}, -1.0f, 0.0f, 100.0f);
    zone.sustain = real({"ampeg_sustain"}, -100.0f, 0.0f, 100.0f) / 100.0f;
    zone.release = real({"ampeg_release"}, -1.0f, 0.0f, 100.0f);
    zone.group = static_cast<int>(count({"group", "polyphony_group"}, 0));
    zone.offBy = static_cast<int>(count({"off_by", "offby"}, 0));
    zone.turns = static_cast<int>(real({"seq_length"}, 1.0f, 1.0f, 100.0f));
    zone.turn = static_cast<int>(real({"seq_position"}, 1.0f, 1.0f, 100.0f));
    zone.lowChance = real({"lorand"}, 0.0f, 0.0f, 1.0f);
    zone.highChance = real({"hirand"}, 1.0f, 0.0f, 1.0f);
    zone.switchKey = key({"sw_last"}).value_or(-1);
    sfz.regions.push_back(std::move(made));
  }

  void opcodes(std::string_view line) {
    while (!line.empty()) {
      line = PhString::trim(line);
      if (line.starts_with('<')) {
        const size_t end = line.find('>');
        if (end == std::string_view::npos)
          return;
        header(line.substr(1, end - 1));
        line.remove_prefix(end + 1);
        continue;
      }
      const size_t equals = line.find('=');
      const size_t nextHeader = line.find('<');
      if (equals == std::string_view::npos || nextHeader < equals) {
        if (nextHeader == std::string_view::npos)
          return;
        line.remove_prefix(nextHeader); // what is before it says nothing
        continue;
      }
      // Up to the next one: the name of a file may have spaces in it.
      const size_t end = std::min(nextOpcode(line, equals), nextHeader);
      const std::string_view before = PhString::trim(line.substr(0, equals));
      const size_t space = before.find_last_of(PhString::kWhitespace);
      put(std::string(space == std::string_view::npos
                          ? before
                          : before.substr(space + 1)),
          std::string(
              PhString::trim(line.substr(equals + 1, end - equals - 1))));
      line.remove_prefix(end);
    }
  }
  // Where one is that is a word of its own: "027-D#1.wav" has none.
  static size_t directive(std::string_view line, std::string_view name) {
    for (size_t at = line.find(name); at != std::string_view::npos;
         at = line.find(name, at + 1))
      if (at == 0 || PhString::isAsciiSpace(line[at - 1]) ||
          line[at - 1] == '>')
        return at;
    return line.size();
  }
  // The next one, taken off.
  static std::string_view word(std::string_view &line) {
    line = PhString::ltrim(line);
    const std::string_view taken =
        line.substr(0, line.find_first_of(PhString::kWhitespace));
    line.remove_prefix(taken.size());
    return taken;
  }

  void read(std::string_view given, int depth) {
    if (given.starts_with("\xEF\xBB\xBF"))
      given.remove_prefix(3);
    const std::string text = withoutComments(given);
    size_t at = 0;
    while (at < text.size()) {
      size_t end = text.find_first_of("\r\n", at);
      if (end == std::string::npos)
        end = text.size();
      std::string_view line = std::string_view(text).substr(at, end - at);
      at = end + 1;
      // Either may be anywhere in a line: "<group> #include "loud.txt" key=1".
      while (!line.empty()) {
        const size_t define = directive(line, "#define");
        const size_t other = directive(line, "#include");
        const size_t next = std::min(define, other);
        opcodes(replaced(line.substr(0, next)));
        line.remove_prefix(next);
        if (line.empty())
          break;
        if (define < other) {
          line.remove_prefix(7);
          const std::string_view name = word(line);
          const std::string value = replaced(word(line));
          if (name.size() > 1 && name.starts_with('$'))
            defines[std::string(name)] = value;
          continue;
        }
        const size_t open = line.find('"');
        const size_t close =
            open == std::string_view::npos ? open : line.find('"', open + 1);
        if (close == std::string_view::npos)
          break;
        std::string path = replaced(line.substr(open + 1, close - open - 1));
        line.remove_prefix(close + 1);
        std::ranges::replace(path, '\\', '/');
        // ⚠️ One that names itself ends here, and so does one that would be
        // without end by naming itself twice.
        if (depth >= kDeepest || ++included > 1000) {
          fail("its files name each other without end");
          return;
        }
        if (const auto held = include ? include(path) : std::nullopt)
          read(*held, depth + 1);
        else
          fail(std::format("\"{}\", which it includes, cannot be read", path));
      }
    }
  }
  int included = 0;
};

} // namespace

PhSfz PhSfz::read(std::string_view text, const Include &include) {
  PhSfz sfz;
  // As they are where nobody has said: volume, pan and expression.
  sfz.controls[7] = 100;
  sfz.controls[10] = 64;
  sfz.controls[11] = 127;
  Reader reader{sfz, include};
  reader.read(text, 0);
  reader.finish();
  return sfz;
}
