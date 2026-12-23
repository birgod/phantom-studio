#include "PhDmxGdtf.hpp"

#include <os/PhZipFile.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <format>
#include <map>
#include <optional>
#include <set>
#include <string_view>

#include <pugixml.hpp>

namespace {

constexpr int kMostBytes = 4;
constexpr int kUniverse = 512;
// Far above what a light has: a file that refers to itself ends here.
constexpr size_t kMostParts = 4096;
constexpr size_t kMostChannels = 4096;
constexpr int kDeepest = 32;
constexpr size_t kMostXml = size_t{64} << 20;

std::string_view trimmed(std::string_view text) {
  constexpr std::string_view kSpaces = " \t\r\n";
  const size_t first = text.find_first_not_of(kSpaces);
  if (first == std::string_view::npos)
    return {};
  return text.substr(first, text.find_last_not_of(kSpaces) - first + 1);
}

template <typename T> std::optional<T> number(std::string_view text) {
  text = trimmed(text);
  T value{};
  const char *end = text.data() + text.size();
  const auto [at, error] = std::from_chars(text.data(), end, value);
  if (error != std::errc() || at != end || text.empty())
    return std::nullopt;
  return value;
}

uint64_t mostOf(int bytes) { return (uint64_t{1} << (8 * bytes)) - 1; }

// "255/1" is a value of one byte, said of a channel of `bytes`: its bytes are
// repeated (65535), or with an s after it filled up with zeros (65280).
std::optional<double> levelOf(std::string_view text, int bytes) {
  text = trimmed(text);
  const bool shifts = text.ends_with('s');
  if (shifts)
    text.remove_suffix(1);
  const size_t slash = text.find('/');
  const auto value = number<uint64_t>(text.substr(0, slash));
  const auto of = slash == std::string_view::npos
                      ? std::optional(bytes)
                      : number<int>(text.substr(slash + 1));
  if (!value || !of || *of < 1 || *of > kMostBytes || *value > mostOf(*of))
    return std::nullopt;
  uint64_t out = 0;
  for (int i = 0; i < bytes; ++i) {
    const int from = shifts ? i : i % *of;
    const uint64_t byte =
        from < *of ? *value >> (8 * (*of - 1 - from)) & 0xFF : 0;
    out = out << 8 | byte;
  }
  return static_cast<double>(out) / static_cast<double>(mostOf(bytes));
}

// A slash parts a fixture from its channel.
std::string plain(std::string name) {
  std::ranges::replace(name, '/', '_');
  return name;
}

// ── Parts ──────────────────────────────────────────────────────────────────

// Where channels of a break lie, for a part that is there by reference: a
// pixel is described once, and stands at another offset each time.
struct Offsets {
  std::map<int, int> ofBreak;                   // none: 0
  std::optional<std::pair<int, int>> overwrite; // a break and its offset

  int at(int number) const {
    const auto found = ofBreak.find(number);
    return found == ofBreak.end() ? 0 : found->second;
  }
};
struct Part {
  std::string label;
  Offsets offsets;
};

// "Universe.Address" or an address, from 1.
int offsetOf(std::string_view text) {
  const size_t dot = text.find('.');
  const int address =
      number<int>(dot == std::string_view::npos ? text : text.substr(dot + 1))
          .value_or(1);
  const int universe = dot == std::string_view::npos
                           ? 1
                           : number<int>(text.substr(0, dot)).value_or(1);
  return std::clamp(universe - 1, 0, 1000) * kUniverse +
         std::clamp(address - 1, 0, 1000 * kUniverse);
}

class Parts {
public:
  explicit Parts(pugi::xml_node geometries) : _geometries(geometries) {}

  void walk(pugi::xml_node part, const std::string &within,
            const Offsets &offsets, int depth) {
    if (_count >= kMostParts || depth > kDeepest)
      return;
    const std::string name = part.attribute("Name").as_string();
    if (std::string_view(part.name()) == "GeometryReference") {
      const auto target = _geometries.find_child_by_attribute(
          "Name", part.attribute("Geometry").as_string());
      if (!target)
        return;
      Offsets there = offsets;
      for (const auto each : part.children("Break")) {
        const int number = each.attribute("DMXBreak").as_int(1);
        const int offset = offsets.at(number) +
                           offsetOf(each.attribute("DMXOffset").as_string("1"));
        there.ofBreak[number] = offset;
        // The last is what "Overwrite" stands for. The standard does not say
        // which one when the part has numbered breaks as well; it names them
        // in this order.
        there.overwrite = {number, offset};
      }
      const std::string label = joined(within, name);
      add(target.attribute("Name").as_string(), label, there);
      for (const auto child : target.children())
        walk(child, label, there, depth + 1);
      return;
    }
    if (name.empty())
      return; // no part: what a laser or a wire has
    add(name, joined(within, name), offsets);
    for (const auto child : part.children())
      walk(child, within, offsets, depth + 1);
  }

  const std::vector<Part> &of(const std::string &geometry) const {
    static const std::vector<Part> kNone;
    const auto found = _parts.find(geometry);
    return found == _parts.end() ? kNone : found->second;
  }

private:
  static std::string joined(const std::string &within,
                            const std::string &name) {
    return within.empty() ? name : within + "_" + name;
  }
  void add(const std::string &geometry, const std::string &label,
           const Offsets &offsets) {
    ++_count;
    _parts[geometry].push_back({label, offsets});
  }

  pugi::xml_node _geometries;
  std::map<std::string, std::vector<Part>> _parts;
  size_t _count = 0;
};

// ── A mode ─────────────────────────────────────────────────────────────────

struct Function {
  std::string name;
  pugi::xml_node node;
  double from = 0.0;
};

std::vector<Function> functionsOf(pugi::xml_node channel, int bytes) {
  std::vector<Function> functions;
  for (const auto logical : channel.children("LogicalChannel")) {
    int count = 0;
    for (const auto node : logical.children("ChannelFunction")) {
      ++count;
      Function function;
      function.node = node;
      function.name = node.attribute("Name").as_string();
      if (function.name.empty())
        function.name = std::format(
            "{} {}", node.attribute("Attribute").as_string(), count);
      function.from = levelOf(node.attribute("DMXFrom").as_string("0/1"), bytes)
                          .value_or(0.0);
      functions.push_back(std::move(function));
    }
  }
  return functions;
}

// The default of the function it begins with; that of the channel in files
// from before it was the function's.
double idleOf(pugi::xml_node channel, const std::vector<Function> &functions,
              int bytes) {
  const std::string initial = channel.attribute("InitialFunction").as_string();
  const std::string wanted = initial.substr(initial.rfind('.') + 1);
  const auto found = std::ranges::find(functions, wanted, &Function::name);
  const auto first = found != functions.end() ? found : functions.begin();
  if (first != functions.end())
    if (const auto level =
            levelOf(first->node.attribute("Default").as_string(), bytes))
      return *level;
  return levelOf(channel.attribute("Default").as_string(), bytes).value_or(0.0);
}

std::vector<PhGdtfRange> rangesOf(const std::vector<Function> &functions,
                                  int bytes) {
  std::vector<PhGdtfRange> ranges;
  for (const Function &function : functions) {
    const size_t before = ranges.size();
    for (const auto set : function.node.children("ChannelSet"))
      if (const std::string name{trimmed(set.attribute("Name").as_string())};
          !name.empty())
        ranges.push_back(
            {name, levelOf(set.attribute("DMXFrom").as_string("0/1"), bytes)
                       .value_or(0.0)});
    if (ranges.size() == before && functions.size() > 1)
      ranges.push_back({function.name, function.from});
  }
  std::ranges::stable_sort(ranges, {}, &PhGdtfRange::from);
  return ranges;
}

// A channel where it stands in one part, before it has its name.
struct Placed {
  int dmxBreak = 1;
  std::string part;
  std::string attribute;
  PhGdtfChannel channel;
};

std::vector<Placed> placedOf(pugi::xml_node channel, const Parts &parts) {
  std::vector<int> bytes;
  std::string_view offsets = channel.attribute("Offset").as_string();
  while (!offsets.empty() && bytes.size() < kMostBytes) {
    const size_t comma = offsets.find(',');
    const auto offset = number<int>(offsets.substr(0, comma));
    if (!offset || *offset < 1 || *offset > 1000 * kUniverse)
      return {}; // "None": it is worked out inside, with no address
    bytes.push_back(*offset - 1);
    offsets = comma == std::string_view::npos ? std::string_view()
                                              : offsets.substr(comma + 1);
  }
  if (bytes.empty())
    return {};

  const int count = static_cast<int>(bytes.size());
  const auto functions = functionsOf(channel, count);
  PhGdtfChannel described;
  described.idle = idleOf(channel, functions, count);
  described.ranges = rangesOf(functions, count);
  std::string attribute =
      channel.child("LogicalChannel").attribute("Attribute").as_string();
  if (attribute == "NoFeature")
    attribute.clear();

  const std::string ofBreak = channel.attribute("DMXBreak").as_string("1");
  const std::string geometry = channel.attribute("Geometry").as_string();
  std::vector<Part> where = parts.of(geometry);
  if (where.empty())
    where.push_back({geometry, {}}); // none of this mode's: as it stands
  std::vector<Placed> placed;
  for (const Part &part : where) {
    Placed one{1, part.label, attribute, described};
    int offset = 0;
    if (ofBreak == "Overwrite" && part.offsets.overwrite) {
      one.dmxBreak = part.offsets.overwrite->first;
      offset = part.offsets.overwrite->second;
    } else {
      one.dmxBreak = number<int>(ofBreak).value_or(1);
      offset = part.offsets.at(one.dmxBreak);
    }
    for (const int byte : bytes)
      one.channel.bytes.push_back(byte + offset);
    placed.push_back(std::move(one));
  }
  return placed;
}

PhGdtfMode modeOf(pugi::xml_node node, pugi::xml_node geometries) {
  PhGdtfMode mode;
  mode.name = node.attribute("Name").as_string();
  auto root = geometries.find_child_by_attribute(
      "Name", node.attribute("Geometry").as_string());
  if (!root)
    root = geometries.first_child();
  Parts parts(geometries);
  parts.walk(root, {}, {}, 0);

  std::vector<Placed> all;
  for (const auto channel : node.child("DMXChannels").children("DMXChannel"))
    for (Placed &placed : placedOf(channel, parts))
      if (all.size() < kMostChannels)
        all.push_back(std::move(placed));
  if (all.empty())
    return mode;

  // One address each: that of the first break.
  const int first =
      std::ranges::min_element(all, {}, &Placed::dmxBreak)->dmxBreak;
  mode.elsewhere = static_cast<int>(std::erase_if(
      all, [&](const Placed &each) { return each.dmxBreak != first; }));
  std::ranges::stable_sort(
      all, {}, [](const Placed &each) { return each.channel.bytes.front(); });

  std::map<std::string, int> howMany;
  for (const Placed &each : all)
    ++howMany[each.attribute];
  std::set<std::string> names;
  std::set<int> taken;
  for (Placed &each : all) {
    // Two over each other cannot both be followed.
    if (std::ranges::any_of(each.channel.bytes,
                            [&](int byte) { return taken.contains(byte); }))
      continue;
    taken.insert(each.channel.bytes.begin(), each.channel.bytes.end());
    mode.footprint = std::max(
        mode.footprint, *std::ranges::max_element(each.channel.bytes) + 1);
    if (!each.attribute.empty()) {
      const std::string name =
          plain(howMany[each.attribute] == 1 || each.part.empty()
                    ? each.attribute
                    : each.part + "_" + each.attribute);
      each.channel.name = name;
      for (int n = 2; !names.insert(each.channel.name).second; ++n)
        each.channel.name = std::format("{} {}", name, n);
    }
    mode.channels.push_back(std::move(each.channel));
  }
  return mode;
}

} // namespace

const PhGdtfMode *PhGdtfFixture::find(const std::string &mode) const {
  const auto found = std::ranges::find(modes, mode, &PhGdtfMode::name);
  return found == modes.end() ? nullptr : &*found;
}

bool phReadGdtfDescription(const std::string &xml, PhGdtfFixture &fixture,
                           std::string &why) {
  pugi::xml_document document;
  if (const auto read = document.load_buffer(xml.data(), xml.size()); !read) {
    why = std::format("its description is no XML: {}", read.description());
    return false;
  }
  const auto type = document.child("GDTF").child("FixtureType");
  if (!type) {
    why = "its description names no fixture type";
    return false;
  }
  fixture = {};
  fixture.name = type.attribute("Name").as_string();
  fixture.manufacturer = type.attribute("Manufacturer").as_string();
  for (const auto mode : type.child("DMXModes").children("DMXMode"))
    fixture.modes.push_back(modeOf(mode, type.child("Geometries")));
  if (fixture.modes.empty()) {
    why = "it has no DMX modes";
    return false;
  }
  return true;
}

bool phReadGdtf(const std::string &path, PhGdtfFixture &fixture,
                std::string &why) {
  const auto xml = phReadFromZip(path, "description.xml", kMostXml);
  if (!xml) {
    why = "there is no archive with a description.xml in it";
    return false;
  }
  return phReadGdtfDescription(*xml, fixture, why);
}

std::string phGdtfInWords(const PhGdtfMode &mode) {
  std::string text =
      std::format("{}: {} channels\n", mode.name, mode.footprint);
  for (const PhGdtfChannel &channel : mode.channels) {
    std::string where;
    for (const int byte : channel.bytes)
      where += (where.empty() ? "" : ",") + std::to_string(byte + 1);
    text += std::format("  {} {}", where,
                        channel.name.empty() ? "_" : channel.name);
    // Up to the next step it can be told apart by, so that a level typed from
    // here is inside its range.
    const double steps = channel.bytes.size() > 1 ? 100000.0 : 1000.0;
    std::string separator = ": ";
    for (const PhGdtfRange &range : channel.ranges) {
      text += std::format(
          "{}{} {}", separator, range.name,
          std::clamp(std::ceil(range.from * steps - 1e-6) / steps + 0.0, 0.0,
                     1.0));
      separator = ", ";
    }
    text += "\n";
  }
  if (mode.elsewhere > 0)
    text += std::format("  {} more at a second address, which are left out\n",
                        mode.elsewhere);
  return text;
}
