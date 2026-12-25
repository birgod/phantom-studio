#pragma once

#include "reflection/PhApi.hpp"
#include "resource/font/PhFontResource.hpp"

#include <string>

// A font referencing an OS-installed face by family/style, resolved through
// PhFontSystem (fontconfig) on the machine the project is opened on. Stores no
// font file in the project — only the selection, serialized as asset instance
// data.
class PH_API PhSystemFontResource : public PhFontResource {
public:
  void setFamily(const std::string &family);
  const std::string &family() const;

  void setStyle(const std::string &style);
  const std::string &style() const;

  // Newline-separated lists for the inspector combos.
  std::string familyOptions() const;
  std::string styleOptions() const;

protected:
  std::string faceFile() const override;
  int faceIndex() const override;

private:
  std::string _family;
  std::string _style;
};
