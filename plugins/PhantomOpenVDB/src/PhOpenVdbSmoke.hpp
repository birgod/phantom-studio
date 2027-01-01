#pragma once

#include <math/PhMatrix.hpp>
#include <render/PhSmokeRecord.hpp>

#include <string>

// Writes one moment of smoke to a .vdb: `density`, `temperature` where it is
// warm and `Cd` where it has colours, as Houdini calls them. Only where there
// is any. `world` is the box's, whose middle is 0. Null for a moment without
// smoke, whose file says so. Any thread, several at once.
//
// What is at `path`, a real one, stays as it is until all of it is written.
// False with the reason in `error`.
bool phWriteSmokeVdb(const std::string &path, const PhSmokeRecord::Cells *smoke,
                     const PhMatrix4f &world, std::string &error);
