#pragma once

#include <memory>
#include <optional>
#include <string>

// One command run in the ROS environment as a child process: "ros2 run
// demo_nodes_py talker", "ros2 launch pkg file.launch.py", any program a
// sourced ROS shell would run. For what cannot be loaded into this process as
// a composable node -- Python nodes, plain executables, launch files, tools
// with windows of their own (turtlesim, rviz2) whose Qt is not ours.
//
// The command runs from a script that sets up what a ROS shell has: on Windows
// the installation's pixi environment and local_setup.bat, on Linux its
// setup.sh. `ros2` there is the installation's own CLI run through its Python,
// since the launcher the Windows archive ships points at the machine it was
// built on.
//
// Everything the command starts is one group (PhProcess::setProcessGroup):
// stopping ends the launch file and every node it spawned, and they end with
// Phantom Studio however it exits. What they print goes to the log.
class PhRosProcess {
public:
  PhRosProcess();
  ~PhRosProcess(); // stops it

  PhRosProcess(const PhRosProcess &) = delete;
  PhRosProcess &operator=(const PhRosProcess &) = delete;

  // Starts `command` with the installation at `rosRoot`, joining `domainId`
  // (-1: whatever the environment says). False with the reason in `error`.
  bool start(const std::string &command, const std::string &rosRoot,
             int domainId, std::string &error);
  // Ends it and everything it started. Safe to call again.
  void stop();

  const std::string &command() const;
  // The exit code once it has ended by itself; none while it runs, and none
  // after stop() ended it.
  std::optional<int> exitCode() const;

  // The script start() runs `command` from, for `rosRoot` and with `ros2`
  // resolved through `shimDir`. Exposed for tests.
  static std::string script(const std::string &command,
                            const std::string &rosRoot,
                            const std::string &shimDir);

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
