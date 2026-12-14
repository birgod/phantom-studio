#include "scripting/PhScriptBuildRecord.hpp"

#include "network/PhWebhookSignature.hpp"
#include "os/PhFilePath.hpp"

#include <algorithm>
#include <fstream>
#include <sstream>

namespace fs = std::filesystem;

std::string phScriptSourceRecord(const fs::path &root,
                                 const std::vector<fs::path> &sources) {
  std::vector<std::string> lines;
  lines.reserve(sources.size());
  for (const fs::path &source : sources) {
    std::ifstream in(source, std::ios::binary);
    std::ostringstream contents;
    contents << in.rdbuf();
    std::error_code error;
    const fs::path relative = fs::relative(source, root, error);
    lines.push_back(
        PhFilePath::toUtf8((error ? source : relative).generic_string()) +
        "\t" + phHexEncode(phSha256(contents.str())));
  }
  std::ranges::sort(lines);
  std::string record;
  for (const std::string &line : lines)
    record += line + "\n";
  return record;
}
