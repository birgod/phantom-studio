#pragma once

#include <functional>
#include <memory>
#include <string>

#include <pxr/usd/usdShade/material.h>

class PhPbrMaterial3dResource;
class PhTextureResource;

// Whether it is more than a UsdPreviewSurface has places for.
bool phUsdNeedsMaterialX(const PhPbrMaterial3dResource &from);

// Says it beside the UsdPreviewSurface of `to`, for the programs that know
// MaterialX, as an OpenPBR surface. That has no place for occlusion, which the
// other keeps. `fileOf` is what the stage calls a picture's file, empty for
// none; with `colored` its colour is its mesh's displayColor.
void phUsdWriteMaterialX(
    const pxr::UsdShadeMaterial &to, const PhPbrMaterial3dResource &from,
    bool colored,
    const std::function<std::string(const std::shared_ptr<PhTextureResource> &)>
        &fileOf);
