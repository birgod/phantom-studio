#include "cv/PhClassNames.hpp"

#include "core/PhString.hpp"
#include "cv/PhObjectDetection.hpp"
#include "os/PhFilePath.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <filesystem>
#include <fstream>
#include <optional>
#include <regex>
#include <sstream>

#include <nlohmann/json.hpp>

namespace {

namespace fs = std::filesystem;

std::string unquoted(std::string_view text) {
  text = PhString::trim(text);
  if (text.size() >= 2 && (text.front() == '"' || text.front() == '\'') &&
      text.back() == text.front())
    text = text.substr(1, text.size() - 2);
  return std::string(PhString::trim(text));
}

std::optional<int> indexOf(std::string_view text) {
  text = PhString::trim(text);
  int value = 0;
  const auto [end, error] =
      std::from_chars(text.data(), text.data() + text.size(), value);
  if (error != std::errc() || end != text.data() + text.size() || value < 0 ||
      value > 100000)
    return std::nullopt;
  return value;
}

std::vector<std::string>
fromIndexed(const std::map<int, std::string> &byIndex) {
  std::vector<std::string> names;
  if (byIndex.empty())
    return names;
  names.resize(static_cast<size_t>(byIndex.rbegin()->first) + 1);
  for (const auto &[index, name] : byIndex)
    names[static_cast<size_t>(index)] = name;
  return names;
}

std::vector<std::string> fromJson(const nlohmann::json &j) {
  if (j.is_array()) {
    // ["car", "kei"], or COCO's categories.
    std::vector<std::string> names;
    std::map<int, std::string> byId;
    for (const auto &item : j)
      if (item.is_string())
        names.push_back(item.get<std::string>());
      else if (item.is_object() && item.contains("name") &&
               item["name"].is_string() && item.contains("id") &&
               item["id"].is_number_integer() && item["id"].get<int>() >= 0)
        byId[item["id"].get<int>()] = item["name"].get<std::string>();
    return byId.empty() ? names : fromIndexed(byId);
  }
  if (!j.is_object())
    return {};
  for (const char *key :
       {"id2label", "names", "categories", "classes", "labels", "class_names"})
    if (j.contains(key))
      if (auto names = fromJson(j[key]); !names.empty())
        return names;
  // {"0": "car", "1": "kei"}
  std::map<int, std::string> byIndex;
  for (const auto &[key, value] : j.items()) {
    const auto index = indexOf(key);
    if (!index || !value.is_string())
      return {};
    byIndex[*index] = value.get<std::string>();
  }
  return fromIndexed(byIndex);
}

// {0: 'car', 1: "kei"} -- or YAML's {0: car, 1: kei}.
std::vector<std::string> fromDict(std::string_view text) {
  std::map<int, std::string> byIndex;
  std::string body(text.substr(1, text.size() >= 2 ? text.size() - 2 : 0));
  static const std::regex quoted(R"((\d+)\s*:\s*(['"])(.*?)\2)");
  for (std::sregex_iterator it(body.begin(), body.end(), quoted), end;
       it != end; ++it)
    byIndex[std::stoi((*it)[1])] = (*it)[3];
  if (byIndex.empty())
    for (const auto part : PhString::split(body, ',')) {
      const size_t colon = part.find(':');
      if (colon == std::string_view::npos)
        continue;
      if (const auto index = indexOf(part.substr(0, colon)))
        byIndex[*index] = unquoted(part.substr(colon + 1));
    }
  return fromIndexed(byIndex);
}

// ['car', 'kei'] or [car, kei].
std::vector<std::string> fromList(std::string_view text) {
  // An empty one between others keeps its place: the indices are the point.
  std::vector<std::string> names;
  for (const auto part :
       PhString::split(text.substr(1, text.size() >= 2 ? text.size() - 2 : 0),
                       ',', /*keepEmpty=*/true))
    names.push_back(unquoted(part));
  while (!names.empty() && names.back().empty())
    names.pop_back();
  return names;
}

std::vector<std::string> linesOf(std::string_view text) {
  std::vector<std::string> lines;
  std::string line;
  std::istringstream in{std::string(text)};
  while (std::getline(in, line)) {
    if (!line.empty() && line.back() == '\r')
      line.pop_back();
    lines.push_back(line);
  }
  return lines;
}

size_t indentOf(const std::string &line) {
  return line.find_first_not_of(" \t") == std::string::npos
             ? line.size()
             : line.find_first_not_of(" \t");
}

// A YOLO data.yaml's names, inline or one a line.
std::optional<std::vector<std::string>> fromYaml(std::string_view text) {
  const auto lines = linesOf(text);
  for (size_t i = 0; i < lines.size(); ++i) {
    const std::string_view line = PhString::trim(lines[i]);
    if (!line.starts_with("names:"))
      continue;
    const std::string_view rest = PhString::trim(line.substr(6));
    if (rest.starts_with('['))
      return fromList(rest);
    if (rest.starts_with('{'))
      return fromDict(rest);
    const size_t indent = indentOf(lines[i]);
    std::vector<std::string> listed;
    std::map<int, std::string> byIndex;
    for (size_t k = i + 1; k < lines.size(); ++k) {
      const std::string_view item = PhString::trim(lines[k]);
      if (item.empty() || item.starts_with('#'))
        continue;
      if (indentOf(lines[k]) <= indent && !item.starts_with('-'))
        break;
      if (item.starts_with('-')) {
        listed.push_back(unquoted(item.substr(1)));
      } else if (const size_t colon = item.find(':');
                 colon != std::string_view::npos) {
        if (const auto index = indexOf(item.substr(0, colon)))
          byIndex[*index] = unquoted(item.substr(colon + 1));
      }
    }
    return byIndex.empty() ? listed : fromIndexed(byIndex);
  }
  return std::nullopt;
}

std::string readFile(const fs::path &path) {
  std::ifstream in(path, std::ios::binary);
  if (!in)
    return {};
  std::ostringstream text;
  text << in.rdbuf();
  return text.str();
}

} // namespace

std::vector<std::string> phParseClassNames(std::string_view text) {
  // A byte-order mark, as Notepad writes one.
  if (text.starts_with("\xEF\xBB\xBF"))
    text.remove_prefix(3);
  const std::string_view trimmed = PhString::trim(text);
  if (trimmed.empty())
    return {};
  if (trimmed.front() == '[' || trimmed.front() == '{') {
    const auto j = nlohmann::json::parse(trimmed, nullptr, false);
    if (!j.is_discarded())
      return fromJson(j);
    return trimmed.front() == '{' ? fromDict(trimmed) : fromList(trimmed);
  }
  if (auto names = fromYaml(trimmed))
    return *names;

  auto lines = linesOf(trimmed);
  if (lines.size() == 1)
    return fromList("[" + lines.front() + "]");
  std::vector<std::string> names;
  for (const auto &line : lines)
    names.push_back(std::string(PhString::trim(line)));
  while (!names.empty() && names.back().empty())
    names.pop_back();
  return names;
}

std::vector<std::string>
phClassNamesOfMetadata(const std::map<std::string, std::string> &metadata) {
  for (const char *key :
       {"names", "classes", "labels", "class_names", "id2label"})
    if (const auto it = metadata.find(key); it != metadata.end())
      if (auto names = phParseClassNames(it->second); !names.empty())
        return names;
  return {};
}

std::vector<std::string> phClassNamesBeside(const std::string &modelPath) {
  if (modelPath.empty())
    return {};
  const fs::path model =
      PhFilePath::fromUtf8(PhFilePath::resolveString(modelPath));
  const fs::path folder = model.parent_path();
  std::vector<fs::path> candidates;
  for (const char *extension :
       {".names", ".labels", ".classes", ".txt", ".json"})
    candidates.push_back(fs::path(model).replace_extension(extension));
  for (const char *name :
       {"classes.txt", "labels.txt", "names.txt", "data.yaml"})
    candidates.push_back(folder / name);
  std::error_code error;
  for (const fs::path &candidate : candidates)
    if (fs::is_regular_file(candidate, error))
      if (auto names = phParseClassNames(readFile(candidate)); !names.empty())
        return names;
  return {};
}

std::string phClassName(const std::vector<std::string> &names, int label) {
  if (names.empty()) {
    const std::string_view coco = phCocoLabel(label);
    if (!coco.empty())
      return std::string(coco);
  } else if (label >= 0 && label < static_cast<int>(names.size()) &&
             !names[static_cast<size_t>(label)].empty()) {
    return names[static_cast<size_t>(label)];
  }
  return "class " + std::to_string(label);
}

int phClassIndex(const std::vector<std::string> &names, std::string_view name) {
  const std::string wanted = PhString::toLower(PhString::trim(name));
  if (names.empty()) {
    for (int i = 0; !phCocoLabel(i).empty(); ++i)
      if (phCocoLabel(i) == wanted)
        return i;
    return -1;
  }
  for (size_t i = 0; i < names.size(); ++i)
    if (PhString::toLower(PhString::trim(names[i])) == wanted)
      return static_cast<int>(i);
  return -1;
}

std::string phJoinClassNames(const std::vector<std::string> &names) {
  std::string joined;
  for (size_t i = 0; i < names.size(); ++i) {
    if (i)
      joined += ", ";
    joined += names[i];
  }
  return joined;
}
