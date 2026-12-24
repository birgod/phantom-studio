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

## Markers and codes

**Find Markers** finds printed markers (ArUco, AprilTag): `markers` has a row for each, with its id, centre, size and how far it is turned, and `appeared` and `disappeared` say when one comes and goes. **Make Marker** makes the pictures to print; both have to be set to the same **Marker Set**. Leave a white edge round a marker, one of its squares wide or more. `ArucoOriginal` is for markers that are already printed: it takes a pattern in the room for a marker far sooner than the other sets do.

For things on a table, wire its `frame` to **Objects Filter** for the zones they are in, or to **Object OSC Send**. The ids are the markers' own, so Track Objects is not needed.

`position` and `rotation` say where a marker is seen from the camera. They need the lens, which is either a Camera Sensor's frame in `camera` or a Lens Calibrator in **Lens**, and the side of the printed black square in **Marker Size**. A marker facing the camera squarely shows little of how it is tilted, so its rotation is the least steady then.

**Find Codes** reads QR codes and the barcodes on goods (EAN, UPC). A QR code's squares have to be about 4 pixels wide in the picture; with **Enlarge** at 2, about 3 are enough, for about 4 times the work. A pattern of stripes can now and then pass for a short barcode, so turn **Barcodes** off where only QR codes are used. **Make QR Code** makes one of a text or an address.

## Notes

- The OpenCV build is shared with PhantomRTABMap and takes several minutes the first time.
