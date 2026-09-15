#include "PhCodecs.hpp"
#include <algorithm>
#include <cctype>

PhCodecRegistry<PhImageCodecInterface> &PhImageCodecs() {
  static PhCodecRegistry<PhImageCodecInterface> registry("ImageCodecInterface");
  return registry;
}

PhCodecRegistry<Ph3dCodecInterface> &Ph3dCodecs() {
  static PhCodecRegistry<Ph3dCodecInterface> registry("Ph3dCodecInterface");
  return registry;
}

PhCodecRegistry<PhPointCloudCodecInterface> &PhPointCloudCodecs() {
  static PhCodecRegistry<PhPointCloudCodecInterface> registry(
      "PointCloudCodecInterface");
  return registry;
}

PhCodecRegistry<PhVideoCodecInterface> &PhVideoCodecs() {
  static PhCodecRegistry<PhVideoCodecInterface> registry("VideoCodecInterface");
  return registry;
}

Ph3dCodecInterface *Ph3dCodecForExtension(std::string_view extension) {
  if (extension.starts_with('.'))
    extension.remove_prefix(1);
  std::string key(extension);
  std::ranges::transform(key, key.begin(),
                         [](unsigned char c) { return std::tolower(c); });
  return Ph3dCodecs().findIf([&key](const Ph3dCodecInterface &codec) {
    return std::ranges::find(codec.extensions(), key) !=
           codec.extensions().end();
  });
}

std::vector<std::string> PhCodecExtensions(std::string_view interfaceName) {
  std::vector<std::string> extensions;
  if (interfaceName == "Ph3dCodecInterface")
    for (const auto &codec : Ph3dCodecs().all())
      extensions.insert(extensions.end(), codec->extensions().begin(),
                        codec->extensions().end());
  std::ranges::sort(extensions);
  const auto [first, last] = std::ranges::unique(extensions);
  extensions.erase(first, last);
  return extensions;
}

void PhRefreshCodecs() {
  PhImageCodecs().refresh();
  Ph3dCodecs().refresh();
  PhPointCloudCodecs().refresh();
  PhVideoCodecs().refresh();
}
