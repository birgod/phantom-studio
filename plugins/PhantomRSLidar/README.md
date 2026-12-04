# PhantomRSLidar

RoboSense LiDARs (Airy, Helios, Bpearl, Ruby, M1/M2/M3, E1, ...) as point cloud and IMU sensors, live or replayed from a packet capture.

## Dependencies

- rs_driver (BSD-3-Clause), headers only
- libpcap (BSD-3-Clause)

## Build

```sh
cmake -B build -DPH_ENABLE_RSLIDAR=ON
```
