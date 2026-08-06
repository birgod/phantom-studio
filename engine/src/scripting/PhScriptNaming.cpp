#include "PhScriptNaming.hpp"

#include <cctype>

namespace PhScriptNaming {

std::string snakeCase(std::string_view name) {
  std::string out;
  out.reserve(name.size() + 4);
  for (size_t i = 0; i < name.size(); ++i) {
    const unsigned char ch = static_cast<unsigned char>(name[i]);
    if (std::isupper(ch) && !out.empty()) {
      const unsigned char previous = static_cast<unsigned char>(name[i - 1]);
      const bool endsAWord = std::islower(previous) || std::isdigit(previous);
      const bool startsAWord =
          i + 1 < name.size() &&
          std::islower(static_cast<unsigned char>(name[i + 1]));
      if (endsAWord || startsAWord)
        out.push_back('_');
    }
    out.push_back(static_cast<char>(std::tolower(ch)));
  }
  return out;
}

std::string pascalCase(std::string_view name) {
  std::string out;
  out.reserve(name.size());
  bool capitalize = true;
  for (const char ch : name) {
    if (ch == '_') {
      capitalize = true;
      continue;
    }
    out.push_back(capitalize ? static_cast<char>(
                                   std::toupper(static_cast<unsigned char>(ch)))
                             : ch);
    capitalize = false;
  }
  return out;
}

std::string classIdentifier(std::string_view name) {
  // A name arrives as a person would write it ("New Script", "my-node"), and a
  // class name is an identifier: the words run together, capitalised, with
  // everything a language would refuse dropped.
  std::string out;
  bool capitalize = true;
  for (const char ch : name) {
    if (std::isalnum(static_cast<unsigned char>(ch))) {
      out +=
          capitalize ? char(std::toupper(static_cast<unsigned char>(ch))) : ch;
      capitalize = false;
    } else {
      capitalize = true; // a space or a dash starts the next word
    }
  }
  // No language lets a name start with a digit, and an empty one is not a name.
  if (out.empty() || std::isdigit(static_cast<unsigned char>(out.front())))
    out.insert(out.begin(), '_');
  return out;
}

} // namespace PhScriptNaming
