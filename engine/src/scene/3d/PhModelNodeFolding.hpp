#pragma once

#include "reflection/PhApi.hpp"
#include "resource/3d/PhSceneContainer3dResource.hpp"

#include <vector>

// The nodes of a model without the empty ones a file is wrapped in: a node that
// has nothing of its own and one child is one with it. Everything that is drawn
// stands where it did.
//
// What the skins and the animations name stays as it is, up to the model's
// root: a clip of one file goes on another's model by those names. So does what
// the physics are on, and a node whose place the one below it does not share,
// which is what somebody would turn it about.
PH_API std::vector<PhSceneContainer3dResource::Node>
phFoldedModelNodes(const PhSceneContainer3dResource &model);
