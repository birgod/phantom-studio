#include "PhDdsIdl.hpp"

#include <os/PhFilePath.hpp>

#include <atomic>
#include <filesystem>
#include <format>
#include <fstream>
#include <random>
#include <regex>
#include <set>
#include <sstream>

#include <fastdds/dds/xtypes/dynamic_types/DynamicTypeBuilder.hpp>
#include <fastdds/dds/xtypes/dynamic_types/DynamicTypeBuilderFactory.hpp>

using namespace eprosima::fastdds::dds;
namespace fs = std::filesystem;

namespace PhDdsIdl {
namespace {

// How far above the file named an include may be looked for: a ROS message
// is share/<package>/msg/<Name>.idl and includes "<package>/msg/<Other>.idl".
constexpr int kLevelsUp = 3;

bool readFile(const fs::path &path, std::string &text) {
  std::ifstream in(path, std::ios::binary);
  if (!in)
    return false;
  std::ostringstream content;
  content << in.rdbuf();
  text = content.str();
  return true;
}

struct Expander {
  std::vector<fs::path> roots;
  std::set<fs::path> seen;
  std::string error;

  bool find(const fs::path &from, const std::string &name, fs::path &found) {
    std::vector<fs::path> places{from.parent_path()};
    places.insert(places.end(), roots.begin(), roots.end());
    for (const fs::path &place : places) {
      std::error_code ec;
      const fs::path candidate = place / PhFilePath::fromUtf8(name);
      if (fs::is_regular_file(candidate, ec)) {
        found = fs::weakly_canonical(candidate, ec);
        return true;
      }
    }
    return false;
  }

  bool expand(const fs::path &file, std::string &out) {
    std::error_code ec;
    const fs::path canonical = fs::weakly_canonical(file, ec);
    if (!seen.insert(canonical).second)
      return true; // each file once, as #pragma once or a guard would
    std::string text;
    if (!readFile(file, text)) {
      error = "cannot read " + PhFilePath::toUtf8(file);
      return false;
    }
    static const std::regex include(R"(^\s*#\s*include\s*[<"]([^>"]+)[>"])");
    std::istringstream lines(text);
    std::string line;
    while (std::getline(lines, line)) {
      std::smatch match;
      if (std::regex_search(line, match, include)) {
        fs::path found;
        if (!find(file, match[1].str(), found)) {
          error = PhFilePath::toUtf8(file.filename()) + " includes " +
                  match[1].str() + ", which is not beside it or above it";
          return false;
        }
        if (!expand(found, out))
          return false;
        out += "\n";
        continue;
      }
      out += line;
      out += "\n";
    }
    return true;
  }
};

} // namespace

bool expand(const std::string &path, std::string &text, std::string &error) {
  const fs::path file = PhFilePath::resolve(path);
  std::error_code ec;
  if (!fs::is_regular_file(file, ec)) {
    error = "no IDL file at " + path;
    return false;
  }
  Expander expander;
  fs::path above = file.parent_path();
  for (int i = 0; i < kLevelsUp && above.has_relative_path(); ++i) {
    above = above.parent_path();
    expander.roots.push_back(above);
  }
  text.clear();
  if (!expander.expand(file, text)) {
    error = expander.error;
    return false;
  }
  return true;
}

bool load(const std::string &path, std::vector<DynamicType::_ref_type> &types,
          std::string &error) {
  types.clear();
  std::string text;
  if (!expand(path, text, error))
    return false;
  // Fast DDS parses files, not text: the expanded one goes where only this
  // call sees it, another process's included.
  static const unsigned process = std::random_device{}();
  static std::atomic<unsigned> serial{0};
  std::error_code ec;
  const fs::path scratch =
      fs::temp_directory_path(ec) /
      std::format("phantom-dds-{:08x}-{}.idl", process, serial++);
  {
    std::ofstream out(scratch, std::ios::binary | std::ios::trunc);
    if (!out) {
      error = "cannot write " + PhFilePath::toUtf8(scratch);
      return false;
    }
    out << text;
  }
  bool parsed = false;
  // No include paths: Fast DDS then runs no preprocessor.
  const ReturnCode_t result =
      DynamicTypeBuilderFactory::get_instance()->for_each_type_w_uri(
          PhFilePath::toUtf8(scratch), {},
          [&](DynamicTypeBuilder::_ref_type builder) {
            parsed = true;
            if (builder && builder->get_kind() == TK_STRUCTURE)
              if (auto type = builder->build())
                types.push_back(type);
            return true;
          });
  fs::remove(scratch, ec);
  if (result != RETCODE_OK || (!parsed && types.empty())) {
    error = "cannot parse " + path + " as IDL";
    return false;
  }
  return true;
}

} // namespace PhDdsIdl
