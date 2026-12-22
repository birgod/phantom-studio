#include "script/PhCodeTokens.hpp"

#include <algorithm>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

using Kind = PhCodeToken::Kind;

// The types of the LSP specification, and those servers add to them:
// basedpyright (selfParameter, clsParameter) and rust-analyzer.
std::optional<Kind> kindOf(const std::string &type) {
  static const std::unordered_map<std::string, Kind> kinds = {
      {"namespace", Kind::Namespace},
      {"type", Kind::Type},
      {"class", Kind::Type},
      {"enum", Kind::Type},
      {"interface", Kind::Type},
      {"struct", Kind::Type},
      {"typeParameter", Kind::Type},
      {"builtinType", Kind::Type},
      {"typeAlias", Kind::Type},
      {"union", Kind::Type},
      {"derive", Kind::Type},
      {"function", Kind::Function},
      {"method", Kind::Function},
      {"macro", Kind::Function},
      {"procMacro", Kind::Function},
      {"decorator", Kind::Function},
      {"variable", Kind::Variable},
      {"parameter", Kind::Variable},
      {"property", Kind::Property},
      {"event", Kind::Property},
      {"enumMember", Kind::Constant},
      {"const", Kind::Constant},
      {"constParameter", Kind::Constant},
      {"static", Kind::Constant},
      // As `this` is in the languages where it is a keyword.
      {"selfParameter", Kind::Keyword},
      {"clsParameter", Kind::Keyword},
  };
  const auto found = kinds.find(type);
  return found == kinds.end() ? std::nullopt : std::optional(found->second);
}

} // namespace

PhCodeTokens PhCodeTokens::fromLsp(const PhArchive &legend,
                                   const PhArchive &data) {
  std::vector<std::optional<Kind>> kinds;
  for (const PhArchive &type : legend["tokenTypes"].elements())
    kinds.push_back(kindOf(type.asString()));
  int64_t readonly = 0, library = 0;
  int64_t bit = 1;
  for (const PhArchive &modifier : legend["tokenModifiers"].elements()) {
    if (modifier.asString() == "readonly")
      readonly = bit;
    else if (modifier.asString() == "defaultLibrary")
      library = bit;
    bit <<= 1;
  }

  PhCodeTokens out;
  const auto &numbers = data.elements();
  // Five to a token: its line and start counted from the token before it
  // (the start only within a line), its length, type and modifiers.
  constexpr size_t kFields = 5;
  int64_t line = 0, start = 0;
  for (size_t i = 0; i + kFields <= numbers.size(); i += kFields) {
    const int64_t lines = numbers[i].asInt();
    line += lines;
    start = numbers[i + 1].asInt() + (lines ? 0 : start);
    const int64_t length = numbers[i + 2].asInt();
    const auto type = static_cast<size_t>(numbers[i + 3].asInt());
    const int64_t modifiers = numbers[i + 4].asInt();
    if (type >= kinds.size() || !kinds[type] || line < 0 || start < 0 ||
        length <= 0)
      continue;
    Kind kind = *kinds[type];
    if (kind == Kind::Variable && (modifiers & readonly)) {
      // Go's nil and true are the language's own words, coloured as such.
      if (modifiers & library)
        continue;
      kind = Kind::Constant;
    }
    if (out.lines.size() <= line)
      out.lines.resize(line + 1);
    out.lines[line].append(
        {static_cast<int>(start), static_cast<int>(length), kind});
  }
  return out;
}
