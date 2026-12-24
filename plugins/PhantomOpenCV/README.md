# PhantomOpenCV

OpenCV image processing nodes for the node graph, and camera calibration.

## Dependencies

- OpenCV 5 with opencv_contrib (Apache-2.0), built from source, static

## Build

```sh
cmake -B build -DPH_ENABLE_OPENCV=ON
```

## Things in front of a camera

For a camera that stays where it is, wire its picture through these:

1. **Background Difference** learns what is always there for its **Learn Time**, from the first picture on, and then gives a `mask` of what is new. Keep people out of the picture while it learns, or pulse `learn` once they have gone.
2. **Find Blobs** makes things of the `mask`: `blobs` has a row for each, with its box, centre and area, `outlines` the corners of their outlines (x, y) and `outlineBlobs` which blob each corner is of: `points` and `line` of Draw Line.
3. **Track Objects** gives each an id that it keeps from picture to picture, and says when one comes and goes.
4. **Objects Filter** takes the `frame` of Track Objects, and says which **Tracking Zone** each is in and for how long. Positions are the picture's pixels here, so the zones are laid out in pixels too: x across, z down.

Something new that stays as it is becomes background after **Absorb Time**, 5 minutes unless set. Set it to 0 where people stand still for long; the light may then not change, or `learn` has to be pulsed when it has. **Ignore Shadows** needs a picture in colour.

## Notes

- The OpenCV build is shared with PhantomRTABMap and takes several minutes the first time.
