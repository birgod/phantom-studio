#pragma once

#include "core/PhImage.hpp"
#include "cv/PhStructureFromMotion.hpp"
#include "reflection/PhApi.hpp"

#include <functional>
#include <memory>
#include <string>
#include <vector>

// COLMAP's sparse model, as text: cameras.txt, images.txt and points3D.txt in
// one folder (a "sparse/0"). It is what Gaussian splatting trainers (3DGS,
// gsplat, nerfstudio) read next to an "images" folder, and what COLMAP and
// OpenMVG exchange.
//
// COLMAP's world is right handed, its cameras optical (y down), and a pixel's
// centre is at +0.5: the engine's scene axes are its world with y mirrored,
// and the engine's pixel centres are whole. Both are converted here, in and
// out. Lenses go as PINHOLE, OPENCV, FULL_OPENCV or OPENCV_FISHEYE; reading
// takes the simple and radial ones too.

// Writes `reconstruction` with each view's photo named `names[photo]` (as it
// is in the images folder). Views not placed are left out. False with
// `error` on a lens COLMAP has no model for, or a file it cannot write.
PH_API bool phWriteColmapModel(const std::string &folder,
                               const PhSfmReconstruction &reconstruction,
                               const std::vector<std::string> &names,
                               std::string &error);

// Reads a model: one view a registered image, every one placed, `names` its
// image's name. Views come in image id order, lenses in camera id order.
PH_API bool phReadColmapModel(const std::string &folder,
                              PhSfmReconstruction &reconstruction,
                              std::vector<std::string> &names,
                              std::string &error);

// For a Gaussian splatting trainer, which wants straight pictures: every
// placed photo straightened into `folder`/images (as PNG, its name with that
// extension) and the model in `folder`/sparse/0 with PINHOLE lenses and the
// observations moved to match. `picture` reads a photo by index, in the size
// its lens is in.
PH_API bool phWriteColmapForSplats(
    const std::string &folder, const PhSfmReconstruction &reconstruction,
    const std::vector<std::string> &names,
    const std::function<std::shared_ptr<const PhImage>(int photo)> &picture,
    std::string &error);
