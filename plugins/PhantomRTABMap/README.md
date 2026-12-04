# PhantomRTABMap

RTAB-Map RGB-D SLAM for the SLAM asset: odometry, loop closure and relocalisation.

## Dependencies

- RTAB-Map (BSD-3-Clause)
- GTSAM (BSD-3-Clause)
- OpenCV and PCL (the same builds as PhantomOpenCV and PhantomPCL)

## Build

```sh
cmake -B build -DPH_ENABLE_RTABMAP=ON
```

## Notes

- Everything is built from source; the first build takes a while.
