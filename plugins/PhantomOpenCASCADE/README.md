# PhantomOpenCASCADE

STEP files (`.step`, `.stp`) from CAD as 3D models, through Open CASCADE Technology.

The assembly becomes nodes, each part is meshed once however often it is placed, and names and
colours are kept, a face's own included. Lengths are in the unit the file states; Z is up.
Dimensions and tolerances (PMI), and curves that bound no face, are not read.

A large file can take a minute to convert. The result is kept in the project's `.phantom/step/`,
so it is converted once, and again only when the file changes. The folder can be deleted at any
time.

## Dependencies

- Open CASCADE Technology (LGPL-2.1 with the Open CASCADE exception), shared

The library is LGPL, so it is linked dynamically and shipped beside the module, where a user can
replace it. Only the parts that read STEP and mesh it are built, by the recipe in `conan/recipes/`.

## Build

```sh
cmake -B build -DPH_ENABLE_OPENCASCADE=ON
```
