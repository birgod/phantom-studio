#include "PhUsdCodec.hpp"

#include "reflection/PhReflection.hpp"
#include "PhUsdReader.hpp"

#include <map>
#include <string>

const char *PhUsdCodec::name() const { return "usd"; }

const std::vector<std::string> &PhUsdCodec::extensions() const {
  static const std::vector<std::string> extensions{"usd", "usda", "usdc",
                                                   "usdz"};
  return extensions;
}

bool PhUsdCodec::decode(const std::string &filepath, Ph3dDecodeResult &out,
                        const Ph3dDecodeParams &params) const {
  PhUsdReadOptions options;
  if (const auto it = params.find("upAxis"); it != params.end())
    options.zUp = it->second.toString() == "z";
  if (const auto it = params.find("unitScale");
      it != params.end() && it->second.toDouble() > 0.0)
    options.metersPerUnit = it->second.toDouble();
  if (const auto it = params.find("variants"); it != params.end())
    if (const auto picks = it->second.getAs<std::map<std::string, PhVariant>>())
      for (const auto &[set, pick] : *picks)
        if (pick.isString() && !pick.toString().empty())
          options.variants[set] = pick.toString();
  return phUsdRead(filepath, options, out);
}

PH_REGISTRATION {
  PhType<PhUsdCodec>("UsdCodec")
      .module("USD")
      .constructor<>()
      .base<Ph3dCodecInterface>();
}
