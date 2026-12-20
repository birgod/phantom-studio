#pragma once

#include "reflection/PhApi.hpp"
#include "scripting/PhScriptClass.hpp"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

class PhArchive;

// What a compiled script library says it declares, in engine terms. The .NET
// and the Rust side write the same JSON, so it is read in one place.
//
// A type is said by name: "bool", "int", "double", "string", "list", "dict",
// the engine's name for one of its own, or an enum -- the engine's or one the
// library declares itself.
struct PH_API PhScriptDescription {
  struct PH_API Class {
    // Its module is for the reader to fill in: the library knows files.
    PhScriptClass declared;
    std::string sourceFile;
    // The object the declared values were read from, where a language keeps one
    // (PhScriptDefaultReader).
    int64_t defaults = 0;
  };

  std::vector<PhScriptEnum> enums;
  std::vector<Class> classes;
};

// The value a member starts as, when JSON could not carry it: the member's name
// on the object the class's values were read from.
using PhScriptDefaultReader =
    std::function<PhVariant(int64_t defaults, const std::string &member)>;

// `module` is what the enums are filed under: a library declares them whole,
// and not by file.
PH_API PhScriptDescription
phReadScriptDescription(const PhArchive &described, const std::string &module,
                        const PhScriptDefaultReader &readDefault = {});
