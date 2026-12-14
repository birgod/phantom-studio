#!/usr/bin/env bash
# Installs ROS 2 Jazzy (the release for Ubuntu 24.04) from ROS's apt
# repository: what the ROS plugin's bridge builds against, and what its tests
# run (the nodes they load and start).
#
#   tools/ci/setup-ros.sh
#
# Only the packages the plugin and its tests use, not ros-base. apt's /opt/ros
# has no rpath: the tests get its lib on LD_LIBRARY_PATH from CTest
# (plugins/PhantomROS/test/CMakeLists.txt), nothing else in the job does.
set -euo pipefail

DISTRO=jazzy
# The key packages.ros.org signs with, so a key swapped on the way fails here.
FINGERPRINT=C1CF6E31E6BADE8868B172B4F42ED6FBAB17C654
KEYRING=/usr/share/keyrings/ros-archive-keyring.gpg
SUDO=""
if [ "$(id -u)" -ne 0 ]; then SUDO=sudo; fi

curl -fsSL https://raw.githubusercontent.com/ros/rosdistro/master/ros.key |
    $SUDO gpg --dearmor --yes -o "$KEYRING"
actual="$(gpg --show-keys --with-colons "$KEYRING" | awk -F: '$1 == "fpr" { print $10; exit }')"
if [ "$actual" != "$FINGERPRINT" ]; then
    echo "::error::ROS's apt key is $actual, not $FINGERPRINT"
    exit 1
fi
codename="$(. /etc/os-release && echo "$UBUNTU_CODENAME")"
echo "deb [arch=$(dpkg --print-architecture) signed-by=$KEYRING] http://packages.ros.org/ros2/ubuntu $codename main" |
    $SUDO tee /etc/apt/sources.list.d/ros2.list > /dev/null

PACKAGES=(
    # The bridge (plugins/PhantomROS/CMakeLists.txt).
    ament-cmake rclcpp rclcpp-components class-loader ament-index-cpp
    sensor-msgs nav-msgs tf2-ros rosidl-typesupport-introspection-cpp
    rmw-fastrtps-cpp
    # The tests: the messages the publisher sends, the nodes they load and
    # start, and `ros2 run` for the Python one.
    vision-msgs visualization-msgs demo-nodes-cpp demo-nodes-py image-tools
    ros2cli ros2run
)
$SUDO apt-get update -q
$SUDO env DEBIAN_FRONTEND=noninteractive apt-get install -y -q \
    --no-install-recommends "${PACKAGES[@]/#/ros-$DISTRO-}"
ls -d "/opt/ros/$DISTRO/share/rclcpp"
