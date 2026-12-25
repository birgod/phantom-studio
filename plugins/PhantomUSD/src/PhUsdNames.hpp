#pragma once

#include <string>

#include <pxr/usd/sdf/path.h>
#include <pxr/usd/usd/stage.h>

// What a prim can be called for a name of any kind: letters of any script stay,
// and what a path is made of does not.
std::string phUsdNameOf(const std::string &name);

// Where a prim of that name can go under `parent`, with nothing there yet.
pxr::SdfPath phUsdFreePath(const pxr::UsdStageRefPtr &stage,
                           const pxr::SdfPath &parent, const std::string &name);
