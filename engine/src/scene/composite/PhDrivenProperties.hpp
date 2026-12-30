#pragma once

#include "reflection/PhApi.hpp"

#include <string_view>
#include <vector>

class PhObject;

// Whether something of a composite scene gives `object` that property, now or
// as it plays: a timeline, an animation or an expression, also where it is one
// number of it. `all` is what is in the scene (PhScene::collectObjects).
PH_API bool phIsDriven(const PhObject &object, std::string_view property,
                       const std::vector<PhObject *> &all);
