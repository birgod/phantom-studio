#include "render/PhSpriteFrames.hpp"

#include "serialization/PhArchive.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <map>
#include <string_view>
#include <utility>

namespace {

constexpr double kLargest = 1 << 20; // pixels to a side
constexpr double kLongest = 3600.0;  // seconds

bool isDigit(char c) { return c >= '0' && c <= '9'; }

float pixels(const PhArchive &number, double least = -kLargest) {
  const double value = number.asDouble();
  return std::isfinite(value)
             ? static_cast<float>(std::clamp(value, least, kLargest))
             : 0.0f;
}

// Name and entry of each, in the order of the file.
std::vector<std::pair<std::string, const PhArchive *>>
entriesOf(const PhArchive &frames) {
  std::vector<std::pair<std::string, const PhArchive *>> entries;
  if (frames.isObject())
    for (const auto &[name, entry] : frames.members())
      entries.emplace_back(name, &entry);
  else if (frames.isArray())
    for (const PhArchive &entry : frames.elements())
      entries.emplace_back(entry.value("filename", ""), &entry);
  return entries;
}

PhSpriteFrames::Frame frameOf(std::string name, const PhArchive &entry) {
  PhSpriteFrames::Frame frame;
  frame.name = std::move(name);
  const PhArchive &place = entry["frame"];
  frame.part = {pixels(place["x"]), pixels(place["y"]), pixels(place["w"], 0.0),
                pixels(place["h"], 0.0)};
  frame.whole = frame.part;
  const PhArchive &trimmed = entry["spriteSourceSize"];
  const PhArchive &source = entry["sourceSize"];
  if (const float width = pixels(source["w"], 0.0),
      height = pixels(source["h"], 0.0);
      width > 0.0f && height > 0.0f)
    frame.whole = {frame.part.x() - pixels(trimmed["x"]),
                   frame.part.y() - pixels(trimmed["y"]), width, height};
  const double seconds = entry["duration"].asDouble() / 1000.0;
  if (seconds > 0.0)
    frame.seconds = std::min(seconds, kLongest);
  return frame;
}

// Aseprite's.
std::vector<PhSpriteFrames::Animation> tagged(const PhArchive &tags,
                                              int count) {
  std::vector<PhSpriteFrames::Animation> animations;
  if (!tags.isArray())
    return animations;
  for (const PhArchive &tag : tags.elements()) {
    PhSpriteFrames::Animation animation;
    animation.name = tag.value("name", "");
    const auto from = std::max<int64_t>(tag.value("from", int64_t(0)), 0);
    const auto to =
        std::min<int64_t>(tag.value("to", int64_t(0)), int64_t(count) - 1);
    for (int64_t i = from; i <= to; ++i)
      animation.frames.push_back(static_cast<int>(i));
    const std::string direction = tag.value("direction", "forward");
    if (direction == "reverse" || direction == "pingpong_reverse")
      std::ranges::reverse(animation.frames);
    // There and back, without either end twice as it goes round.
    if (direction.starts_with("pingpong"))
      for (int i = static_cast<int>(animation.frames.size()) - 2; i > 0; --i)
        animation.frames.push_back(animation.frames[static_cast<size_t>(i)]);
    if (!animation.name.empty() && !animation.frames.empty())
      animations.push_back(std::move(animation));
  }
  return animations;
}

// TexturePacker's for PixiJS: lists of names.
std::vector<PhSpriteFrames::Animation>
listed(const PhArchive &lists,
       const std::vector<PhSpriteFrames::Frame> &frames) {
  std::vector<PhSpriteFrames::Animation> animations;
  if (!lists.isObject())
    return animations;
  std::map<std::string, int> byName;
  for (size_t i = 0; i < frames.size(); ++i)
    byName.emplace(frames[i].name, static_cast<int>(i));
  for (const auto &[name, list] : lists.members()) {
    PhSpriteFrames::Animation animation{name, {}};
    if (list.isArray())
      for (const PhArchive &frame : list.elements())
        if (const auto found = byName.find(frame.asString());
            found != byName.end())
          animation.frames.push_back(found->second);
    if (!name.empty() && !animation.frames.empty())
      animations.push_back(std::move(animation));
  }
  return animations;
}

// By what the pictures are called.
std::vector<PhSpriteFrames::Animation>
numbered(const std::vector<PhSpriteFrames::Frame> &frames) {
  struct Numbered {
    std::string digits; // without the zeros before them
    int frame;
  };
  std::vector<std::pair<std::string, std::vector<Numbered>>> groups;
  std::map<std::string, size_t> byName;
  for (size_t i = 0; i < frames.size(); ++i) {
    std::string_view name = frames[i].name;
    if (const size_t dot = name.rfind('.');
        dot != std::string_view::npos && dot > 0 &&
        !std::ranges::all_of(name.substr(dot + 1), isDigit))
      name = name.substr(0, dot);
    size_t end = name.size();
    while (end > 0 && isDigit(name[end - 1]))
      --end;
    std::string_view digits = name.substr(end);
    if (digits.empty())
      continue;
    digits.remove_prefix(
        std::min(digits.find_first_not_of('0'), digits.size()));
    while (end > 0 && std::string_view(" _-.").find(name[end - 1]) !=
                          std::string_view::npos)
      --end;
    const std::string group(name.substr(0, end));
    const auto [found, isNew] = byName.emplace(group, groups.size());
    if (isNew)
      groups.push_back({group, {}});
    groups[found->second].second.push_back(
        {std::string(digits), static_cast<int>(i)});
  }
  std::vector<PhSpriteFrames::Animation> animations;
  for (auto &[name, members] : groups) {
    if (name.empty() || members.size() < 2)
      continue;
    std::ranges::stable_sort(members, [](const auto &a, const auto &b) {
      return std::pair(a.digits.size(), std::string_view(a.digits)) <
             std::pair(b.digits.size(), std::string_view(b.digits));
    });
    PhSpriteFrames::Animation animation{name, {}};
    for (const Numbered &member : members)
      animation.frames.push_back(member.frame);
    animations.push_back(std::move(animation));
  }
  return animations;
}

} // namespace

const PhSpriteFrames::Animation *
PhSpriteFrames::findAnimation(const std::string &name) const {
  const auto found = std::ranges::find(animations, name, &Animation::name);
  return found != animations.end() ? &*found : nullptr;
}

bool PhSpriteFrames::isOne(const std::string &json) {
  // Without reading all of one that cannot be.
  if (json.find("\"frames\"") == std::string::npos ||
      json.find("\"frame\"") == std::string::npos)
    return false;
  const PhArchive file = PhArchive::fromJson(json);
  const auto entries = entriesOf(file["frames"]);
  return !entries.empty() && (*entries.front().second)["frame"].isObject();
}

std::optional<PhSpriteFrames> PhSpriteFrames::read(const std::string &json,
                                                   std::string &error) {
  bool parsed = false;
  const PhArchive file =
      PhArchive::parse(json, PhArchive::Format::JSON, &parsed, &error);
  if (!parsed)
    return std::nullopt;
  PhSpriteFrames sheet;
  for (const auto &[name, entry] : entriesOf(file["frames"])) {
    if (!(*entry)["frame"].isObject())
      continue;
    if (entry->value("rotated", false)) {
      error = std::format("{} is turned on its side in the sheet, which is not "
                          "read. Pack it again without rotation.",
                          name.empty() ? "A picture" : name);
      return std::nullopt;
    }
    sheet.frames.push_back(frameOf(name, *entry));
  }
  if (sheet.frames.empty()) {
    error = "It has no list of pictures, as Aseprite and TexturePacker write.";
    return std::nullopt;
  }
  const PhArchive &about = file["meta"];
  sheet.size = {pixels(about["size"]["w"], 0.0),
                pixels(about["size"]["h"], 0.0)};
  sheet.animations =
      tagged(about["frameTags"], static_cast<int>(sheet.frames.size()));
  if (sheet.animations.empty())
    sheet.animations = listed(file["animations"], sheet.frames);
  if (sheet.animations.empty())
    sheet.animations = numbered(sheet.frames);
  error.clear();
  return sheet;
}
