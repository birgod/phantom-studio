# PhantomOpenMVG

Structure from motion for the Photo Reconstruction asset through OpenMVG: camera positions, lenses and shared points from photos.

## Dependencies

- OpenMVG (MPL-2.0)
- Ceres Solver (BSD-3-Clause)
- cereal (BSD-3-Clause)

## Build

```sh
cmake -B build -DPH_ENABLE_OPENMVG=ON
```
