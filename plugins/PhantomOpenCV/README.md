# PhantomOpenCV

OpenCV image processing nodes for the node graph, and camera calibration.

## Dependencies

- OpenCV 5 with opencv_contrib (Apache-2.0), built from source, static

## Build

```sh
cmake -B build -DPH_ENABLE_OPENCV=ON
```

## Notes

- The OpenCV build is shared with PhantomRTABMap and takes several minutes the first time.
