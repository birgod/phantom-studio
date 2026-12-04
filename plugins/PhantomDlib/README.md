# PhantomDlib

dlib face detection and recognition: HOG and CNN detectors, 5 and 68 point landmarks, and the ResNet face descriptor.

## Dependencies

- dlib (BSL-1.0)
- OpenBLAS (BSD-3-Clause)

## Build

```sh
cmake -B build -DPH_ENABLE_DLIB=ON
```

## Notes

- Models are not included; import the `.dat` files into the project as assets.
- `shape_predictor_68_face_landmarks.dat` is trained on iBUG 300-W, whose licence forbids commercial use. The 5 point, ResNet and MMOD models are free to use.
