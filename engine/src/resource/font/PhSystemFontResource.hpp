#pragma once

#include "PhApi.hpp"
#include "PhFontResource.hpp"
#include <string>

// A font referencing an OS-installed face by family/style, resolved through
// PhFontSystem (fontconfig) on the machine the project is opened on. Stores no
// font file in the project — only the selection, serialized as asset instance
// data.
class PH_API PhSystemFontResource : public PhFontResource {
public:
  void setFamily(const std::string &family);
  const std::string &getFamily() const;

  void setStyle(const std::string &style);
  const std::string &getStyle() const;

  // Instance data: the source is the asset's .res TOML written on save.
  bool loadSource(const std::string &path) override;

  // Newline-separated lists for the inspector combos.
  std::string familyOptions() const;
  std::string styleOptions() const;

protected:
  std::string faceFile() const override;

private:
  std::string _family;
  std::string _style;
};
