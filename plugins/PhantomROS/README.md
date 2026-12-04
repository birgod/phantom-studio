# PhantomROS

Runs ROS 2 composable nodes inside Phantom Studio, turns their topics into sensors, and imports URDF robots.

## Dependencies

- ROS 2 (not via Conan: an installation on the build machine)

## Build

```sh
cmake -B build -DPH_ENABLE_ROS=ON
```

- Found from `-DPH_ROS_ROOT=<prefix>` (or the environment variable), a sourced environment's `AMENT_PREFIX_PATH`, then `/opt/ros/*`.
- Without ROS the plugin is still built, without the ROS bridge (URDF import needs no ROS).

## Notes

- Running nodes needs the same ROS 2 installation on the machine at run time.
