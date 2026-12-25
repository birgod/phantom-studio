#include "PhUsdNames.hpp"

#include "core/PhString.hpp"

#include <cctype>

#include <pxr/base/tf/stringUtils.h>
#include <pxr/usd/usd/prim.h>

using namespace pxr;

std::string phUsdNameOf(const std::string &name) {
  std::string made;
  for (const char c : name) {
    const bool isAscii = static_cast<unsigned char>(c) < 0x80;
    made += !isAscii || PhString::isAsciiAlnum(c) ? c : '_';
  }
  if (made.empty())
    return "Unnamed";
  if (std::isdigit(static_cast<unsigned char>(made[0])))
    made.insert(0, "_");
  return SdfPath::IsValidIdentifier(made) ? made : TfMakeValidIdentifier(made);
}

SdfPath phUsdFreePath(const UsdStageRefPtr &stage, const SdfPath &parent,
                      const std::string &name) {
  const std::string base = phUsdNameOf(name);
  SdfPath path = parent.AppendChild(TfToken(base));
  for (int n = 1; stage->GetPrimAtPath(path); ++n)
    path = parent.AppendChild(TfToken(base + "_" + std::to_string(n)));
  return path;
}
