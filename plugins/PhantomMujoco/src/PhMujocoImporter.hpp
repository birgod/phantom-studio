#pragma once

#include <string>

class PhNode3d;

// Import a MuJoCo MJCF model as a native Phantom scene subtree built on the
// common physics foundation (rigid bodies, colliders, joints) plus mesh
// visuals. The caller takes ownership of the returned root node. Returns null
// if the file is not an MJCF or fails to load.
//
// Coordinate handling: MuJoCo is Z-up, Phantom is Y-up. The returned root
// carries a single basis-change rotation (Rx(-90)); every descendant uses
// MuJoCo's native local transforms, so the change propagates through the tree.
PhNode3d *importMujocoScene(const std::string &path);
