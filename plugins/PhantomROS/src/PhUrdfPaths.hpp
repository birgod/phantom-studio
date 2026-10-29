#pragma once

#include <map>
#include <string>
#include <vector>

// Turns the file names a URDF writes -- package://pkg/meshes/arm.stl,
// file:///opt/meshes/arm.stl, meshes/arm.stl -- into files on this machine.
//
// A package is a folder whose package.xml names it. It is looked for around
// the URDF first (the package it is in, its siblings in a workspace, an
// install space's share), then in the folders the ROS settings add, then in
// ROS's own prefixes (AMENT_PREFIX_PATH, ROS_PACKAGE_PATH, the installation).
// A URDF copied out with its meshes but without its package.xml still finds
// them: the path after the package name is tried against the URDF's folders.
class PhUrdfPaths {
public:
  explicit PhUrdfPaths(const std::string &urdfPath);

  // Folders searched after the URDF's own, before ROS's prefixes. Taken from
  // the ROS settings when not set.
  void setSearchPaths(std::vector<std::string> paths);

  // The file, UTF-8; empty when it is not on this machine.
  std::string resolve(const std::string &uri) const;

  // The package's folder, UTF-8; empty when it is not found.
  std::string findPackage(const std::string &name) const;

private:
  std::string _urdfDirectory;
  std::vector<std::string> _searchPaths;
  bool _searchPathsSet = false;
  mutable std::map<std::string, std::string> _packages;
};
