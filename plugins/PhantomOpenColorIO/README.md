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

## Movies

A movie has a **Color Space** too, for one shot in a camera's log: ARRI LogC3 and LogC4, S-Log3,
V-Log, Canon Log 2 and 3, Log3G10, D-Log, Apple Log, Blackmagic Film, DaVinci Intermediate and
others. It is set on the movie itself, so everything that plays it shows it so, and may be changed
while it plays. The pictures become the light they stand for, as an HDR movie's do.

- It is worked out on the GPU, exactly rather than through a 3D table: a curve for each channel and
  a matrix, which is what a camera's log is. `status` says so when a colour space is of another
  kind (film scans, HLG as a display shows it); the movie is then as its file says
- **Levels** says which codes the pictures use. Files are often wrong about it for a log: S-Log3 is
  recorded on all codes, but a ProRes of it says video range. Blacks that are lost and too much
  contrast mean `Full`
- 10-bit movies keep their ten bits. An 8-bit log has few steps to begin with, and shows it
- What reads a movie's pixels (the Video Frame node, matting, optical flow) gets the picture an SDR
  output shows. A change of either setting reaches these a few frames later, and while paused only
  when the movie moves
- Thumbnails show a file as it says it is

## Live inputs

Inputs that send video as another machine made it have the same two settings: DeckLink, AJA, NDI,
RTMP and WebRTC inputs and webcams. Nothing on an SDI cable says that a camera is sending its log,
so it is said here, on the input. It is followed while the picture runs, by everything that shows
it: a Media Player, a Media Texture, the Video Frame node, matting, optical flow. `colorStatus` says
what came of it. Two inputs on one card or stream may be told different things.

- **Levels**: a camera that puts its log on all codes (S-Log3) needs `Full`, since a signal is taken
  for video range
- A card's YUV formats are best for a log: 10-bit YUV 4:2:2 keeps its ten bits. RGB formats come
  down to eight
- NDI and webcams hand over RGB already made from video range. `Full` undoes that, but what the
  camera put above or below video range is gone, and colours come out a little less saturated
- What reads a device's sensor (the Camera Sensor node, tracking, calibration) gets a webcam's
  picture as it came
- Depth cameras, network cameras, still cameras and screen captures have no colour space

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
