# PhantomOpenColorIO

Colour management by an [OpenColorIO](https://opencolorio.org/) configuration.

## View Transform

Add a **View Transform** (Rendering) to a 3D scene and it is shown through one of the
configuration's views, ACES 2.0 to begin with, in place of the environment's tone mapping. The
environment's exposure still applies.

- `display`: the display the picture is made for. Empty, it is one for what the scene draws in:
  `Gamma 2.2 Rec.709 - Display` for SDR, `Rec.2100-PQ - Display` for HDR
- `view`: one of that display's views; empty, its first
- `look`: a look of the configuration's, in place of the view's own
- `status` says which view is drawn, or what is wrong with the choice

An SDR display's picture is sent out as the configuration makes it, so choose the display that is
plugged in. An HDR one's is turned into the signal the output is set to. Only the 3D picture goes
through it: 2D layers, text and movies keep their colours.

ACES 2.0 puts mid grey lower than the engine's `ACES` tone mapping does (a signal of 0.35 rather
than 0.55), so a scene lit for that comes out darker until its exposure is raised.

## Pictures

An image texture has a **Color Space**: what the numbers in its file are in, whatever the file says
of itself. ACEScg renders, stills in a camera's log (ARRI LogC, S-Log3, V-Log, Log3G10 and others)
and pictures on wider primaries are turned into the light they stand for as they are read, pixel by
pixel and not through a table, and are drawn from then on as an EXR is. Empty, the default, a
picture is read as before.

- The list is what the configuration says files come in. A script can give any other name it knows,
  an alias included
- PNG and TIFF files of 16 bits a channel keep all of them
- The engine works on BT.709 primaries, so colours outside them may be cut off when the picture is
  shown
- It is for colour: leave normal maps, roughness and other data as they are
- When the plugin is off or the name is unknown, the picture is as its file says, and `status` says
  why
- Thumbnails and the Image Load node show a file as it says it is
- Choosing another configuration has the pictures read again
- Movies and cameras are not converted

## Configuration

One for the project, in the project settings under Rendering:

- **Built-in Configuration**: one of the ACES configurations that come with OpenColorIO. The
  default is `studio-config-v5.0.0_aces-v2.1_ocio-v2.6`, by its full name, so that an update does
  not change the look of a finished show
- **Configuration File**: a configuration of your own (`.ocio`, `.ocioz`). It has to say what its
  colours are, by the `aces_interchange` role or a colour space for linear Rec.709, and an HDR
  display by the `hdr-video` encoding. After an edit to the file, open the project again. The
  `OCIO` environment variable is not looked at

## Lookup tables

Lookup table assets, for colour grading and colour adjust layers, can be `.3dl`, `.csp`, `.cub`,
`.itx`, `.look`, `.lut`, `.m3d`, `.mga`, `.spi1d`, `.spi3d`, `.spimtx`, CLF / CTF (`.clf`, `.ctf`)
and CDL (`.cdl`, `.ccc`, the first correction in it), and 1D `.cube`, beside the 3D `.cube` the
engine reads itself. A file that is not one 3D table is worked out on a grid of 65 entries a side.
They are applied to the picture's signal, from 0 to 1.

## Dependencies

- OpenColorIO (BSD-3-Clause), with Imath (BSD-3-Clause), yaml-cpp (MIT), pystring (BSD-3-Clause),
  expat (MIT), zlib and minizip-ng (Zlib)

## Build

```sh
cmake -B build -DPH_ENABLE_OPENCOLORIO=ON
```
