#pragma once

#include "reflection/PhApi.hpp"
#include "resource/font/PhFontResource.hpp"

#include <string>

class PhResourceServer;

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

  // Opens the face its names mean now, if that is another than the open one:
  // it had to be stood in for until it was installed. True if it did.
  bool followInstalled();

protected:
  std::string faceFile() const override;
  int faceIndex() const override;

private:
  std::string _family;
  std::string _style;
};

// After PhFontSystem::refresh() found other fonts: followInstalled() of all
// that are in use. What shows them hears of it at the engine's next update.
PH_API void phFollowInstalledFonts(PhResourceServer &resources);
