#pragma once

#include <settings/PhSettings.hpp>

#include <string>

// Where ROS 2 is installed on this machine and how this process joins its
// graph. Personal to the machine: one person's ROS lives somewhere another's
// does not.
class PhRosSettings : public PhSettings {
public:
  // The installation's prefix (the folder holding local_setup.bat). Empty
  // looks at PH_ROS_ROOT, then AMENT_PREFIX_PATH, then the installation the
  // plugin was built against.
  std::string rosRoot;
  // ROS_DOMAIN_ID; -1 leaves it to the environment.
  int domainId = -1;
  // Phantom Studio's own node in the graph.
  std::string nodeName = "phantom_studio";
  // Where else a URDF's package:// names are looked for, ';' between
  // folders: a workspace's src, a folder of description packages.
  std::string packagePaths;
};
