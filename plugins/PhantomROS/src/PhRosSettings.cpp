#include "PhRosSettings.hpp"

#include <reflection/PhReflection.hpp>
#include <settings/PhSettingsMeta.hpp>

PH_REGISTRATION {
  PhType<PhRosSettings>("RosSettings")
      .module("ROS")
      .base<PhSettings>()
      .constructor<>()
      .typeMeta(PhMeta::SettingsScope, "User")
      .typeMeta(PhMeta::SettingsDomain, "Runtime")
      .typeMeta(PhMeta::Category, "Hardware")
      .property("rosRoot", &PhRosSettings::rosRoot)
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathMode, "directory")
      .meta(PhMeta::Description,
            "The ROS 2 installation to use: the folder holding local_setup.bat "
            "(C:\\dev\\ros2_lyrical, /opt/ros/lyrical). Empty looks at the "
            "PH_ROS_ROOT and AMENT_PREFIX_PATH environment variables, then at "
            "the installation the plugin was built against. Read when ROS "
            "first starts; restart to change it.")
      .property("domainId", &PhRosSettings::domainId)
      .meta(PhMeta::Min, -1)
      .meta(PhMeta::Max, 232)
      .meta(PhMeta::Description,
            "ROS_DOMAIN_ID to join. -1 takes it from the environment (0 when "
            "unset).")
      .property("nodeName", &PhRosSettings::nodeName)
      .meta(PhMeta::Description,
            "The name Phantom Studio's own node has in the ROS graph.")
      .property("packagePaths", &PhRosSettings::packagePaths)
      .meta(PhMeta::Description,
            "Folders a URDF's package:// meshes are also looked for in, "
            "separated by ';' (a workspace's src, say). Without them a package "
            "is found beside the URDF or in the ROS installation.");
}
