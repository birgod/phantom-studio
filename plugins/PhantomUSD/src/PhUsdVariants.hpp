#pragma once

#include "codec/3d/Ph3dCodec.hpp"

#include <map>
#include <string>
#include <vector>

#include <pxr/usd/usd/stage.h>

// Takes these variants on the stage, in its session layer: by the names the
// sets found have as Ph3dDecodeVariantSet::key, each the name of an option.
// Then says what sets there are to choose from, those nearest the root first
// and only so many.
std::vector<Ph3dDecodeVariantSet>
phUsdTakeVariants(const pxr::UsdStageRefPtr &stage,
                  const std::map<std::string, std::string> &picks);
