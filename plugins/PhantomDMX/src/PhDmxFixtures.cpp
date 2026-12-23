#include "PhDmxFixtures.hpp"

#include "PhDmxPackets.hpp"

#include <algorithm>
#include <charconv>
#include <format>
#include <map>
#include <set>
#include <sstream>

namespace {

constexpr const char *kSpaces = " \t\r";
constexpr int kMostUniverse = 63999;

std::string trimmed(const std::string &text) {
  const size_t first = text.find_first_not_of(kSpaces);
  if (first == std::string::npos)
    return {};
  return text.substr(first, text.find_last_not_of(kSpaces) - first + 1);
}

// "Spot #1" is a name; "Spot # the left one" ends in a comment.
std::string withoutComment(const std::string &line) {
  const auto isSpace = [&](size_t i) {
    return i >= line.size() ||
           std::string_view(kSpaces).find(line[i]) != std::string_view::npos;
  };
  for (size_t at = line.find('#'); at != std::string::npos;
       at = line.find('#', at + 1))
    if (line.find_first_not_of(kSpaces) == at ||
        (isSpace(at - 1) && isSpace(at + 1)))
      return line.substr(0, at);
  return line;
}

template <typename T> bool parse(std::string_view text, T &value) {
  const char *end = text.data() + text.size();
  const auto [at, error] = std::from_chars(text.data(), end, value);
  return error == std::errc() && at == end;
}

// "Pan:16=0.5". Says why not in `why`.
bool parseChannel(const std::string &word, PhDmxChannel &channel, int &size,
                  std::string &why) {
  std::string rest = word;
  if (const size_t equals = rest.find('='); equals != std::string::npos) {
    if (!parse(std::string_view(rest).substr(equals + 1), channel.idle) ||
        !(channel.idle >= 0.0 && channel.idle <= 1.0)) {
      why = std::format("'{}': after '=' comes a number from 0 to 1", word);
      return false;
    }
    rest.resize(equals);
  }
  if (const size_t colon = rest.find(':'); colon != std::string::npos) {
    const std::string kind = rest.substr(colon + 1);
    if (kind == "16") {
      size = 2;
    } else if (kind == "switch") {
      channel.isSwitch = true;
    } else {
      why = std::format("'{}': after ':' comes 16 or switch", word);
      return false;
    }
    rest.resize(colon);
  }
  if (rest.empty()) {
    why = std::format("'{}' has no name", word);
    return false;
  }
  if (rest.find('/') != std::string::npos) {
    why = std::format("'{}': a channel's name has no '/'", word);
    return false;
  }
  if (rest != "_")
    channel.name = rest;
  return true;
}

// "Dimmer Pan:16=0.5 _": the channels one after another.
bool parseChannels(const std::string &text, PhDmxFixture &fixture,
                   std::string &why) {
  std::set<std::string> names;
  std::istringstream words(text);
  for (std::string word; words >> word;) {
    PhDmxChannel channel;
    int size = 1;
    if (!parseChannel(word, channel, size, why))
      return false;
    if (!channel.name.empty() && !names.insert(channel.name).second) {
      why = std::format("two channels are called '{}'", channel.name);
      return false;
    }
    for (int i = 0; i < size; ++i)
      channel.bytes.push_back(fixture.footprint++);
    if (!channel.name.empty())
      fixture.channels.push_back(std::move(channel));
  }
  return true;
}

// "Par x8" -> "Par", 8.
int takeCount(std::string &name) {
  const size_t space = name.find_last_of(kSpaces);
  int count = 0;
  if (space == std::string::npos || space + 2 >= name.size() ||
      name[space + 1] != 'x' ||
      !parse(std::string_view(name).substr(space + 2), count) || count < 1)
    return 0;
  name = trimmed(name.substr(0, space));
  return count;
}

} // namespace

std::vector<PhDmxFixture> phDmxParseFixtures(const std::string &text,
                                             std::vector<std::string> *problems,
                                             const PhDmxFixtureTypes &types) {
  std::vector<PhDmxFixture> fixtures;
  std::set<std::string> names;
  // Whose each channel is, to tell when two lie over each other.
  std::map<int, std::array<int, kPhDmxChannels>> owners;

  std::istringstream lines(text);
  int number = 0;
  for (std::string line; std::getline(lines, line);) {
    ++number;
    line = trimmed(withoutComment(line));
    if (line.empty())
      continue;
    const auto fail = [&](const std::string &why) {
      if (problems)
        problems->push_back(std::format("line {}: {}", number, why));
    };

    PhDmxFixture fixture;
    const std::string where = line.substr(0, line.find_first_of(kSpaces));
    const size_t dot = where.find('.');
    if (dot == std::string::npos ||
        !parse(std::string_view(where).substr(0, dot), fixture.universe) ||
        !parse(std::string_view(where).substr(dot + 1), fixture.address) ||
        fixture.universe < 0 || fixture.universe > kMostUniverse ||
        fixture.address < 1 || fixture.address > kPhDmxChannels) {
      fail(std::format("'{}' is not <universe>.<address>, as in 1.101", where));
      continue;
    }
    const size_t colon = line.find(':', where.size());
    if (colon == std::string::npos) {
      fail("no ':' between the fixture's name and its channels");
      continue;
    }
    fixture.name = trimmed(line.substr(where.size(), colon - where.size()));
    const int count = takeCount(fixture.name);
    if (fixture.name.empty()) {
      fail("the fixture has no name");
      continue;
    }

    std::string why;
    const std::string channels = trimmed(line.substr(colon + 1));
    if (channels.starts_with('@')) {
      const std::string type = trimmed(channels.substr(1));
      why = "no such fixture type";
      auto found = types ? types(type, why) : std::nullopt;
      if (!found) {
        fail(std::format("'@{}': {}", type, why));
        continue;
      }
      fixture.footprint = found->footprint;
      fixture.channels = std::move(found->channels);
    } else if (!parseChannels(channels, fixture, why)) {
      fail(why);
      continue;
    }
    if (fixture.channels.empty()) {
      fail(std::format("'{}' has no channels", fixture.name));
      continue;
    }

    for (int i = 0; i < std::max(count, 1); ++i) {
      PhDmxFixture one = fixture;
      if (count > 0)
        one.name = std::format("{} {}", fixture.name, i + 1);
      one.address = fixture.address + i * fixture.footprint;
      const int end = one.address + one.footprint - 1;
      if (end > kPhDmxChannels) {
        fail(std::format("'{}' would reach channel {} of universe {}, which "
                         "ends at 512",
                         one.name, end, one.universe));
        break; // so would the ones after it
      }
      if (names.contains(one.name)) {
        fail(std::format("'{}' is listed already", one.name));
        continue;
      }
      auto &owner = owners[one.universe]; // 0: nobody
      const auto from = owner.begin() + (one.address - 1);
      const auto taken = std::find_if(from, from + one.footprint,
                                      [](int index) { return index != 0; });
      if (taken != from + one.footprint) {
        fail(std::format("'{}' lies over '{}' at {}.{}", one.name,
                         fixtures[*taken - 1].name, one.universe,
                         taken - owner.begin() + 1));
        continue;
      }
      names.insert(one.name);
      fixtures.push_back(std::move(one));
      std::fill_n(from, fixtures.back().footprint,
                  static_cast<int>(fixtures.size()));
    }
  }
  return fixtures;
}
