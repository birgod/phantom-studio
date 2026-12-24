# PhantomOpenImageIO

Picture formats the engine does not read itself, through OpenImageIO: TIFF, Photoshop (`.psd`,
`.psb`), TGA, BMP, WebP, GIF, DDS, JPEG 2000 (`.jp2`, `.j2k`), PNM (`.ppm`, `.pgm`, `.pbm`,
`.pnm`, `.pfm`) and SGI. They are read wherever a picture is: image textures, the Image Load node,
thumbnails. PNG, JPEG, EXR and Radiance HDR stay the engine's.

- Whole numbers come as 8 bits a channel, 16-bit files too, except in an image texture that is
  given a colour space (PhantomOpenColorIO), which has them all. Floats come as linear light, like
  an EXR
- Of a file with several pictures (the frames of a GIF, the pages of a TIFF, the layers of a PSD),
  the first, which for a PSD is all its layers together
- CMYK is turned into RGB by the plain formula, and embedded colour profiles are not applied, so
  colours made for print come out a little different

Pictures are only read, not written.

## Dependencies

- OpenImageIO (Apache-2.0), with OpenColorIO (BSD-3-Clause), libtiff (libtiff), libwebp
  (BSD-3-Clause), OpenJPEG (BSD-2-Clause) and giflib (MIT)

## Build

```sh
cmake -B build -DPH_ENABLE_OPENIMAGEIO=ON
```
