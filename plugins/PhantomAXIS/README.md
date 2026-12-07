# PhantomAXIS

AXIS network cameras over VAPIX, with Digest or Basic authentication:

- **AXIS Camera** asset: the picture as a camera device (Motion JPEG over HTTP, or H.264 over RTSP). For a camera with a motorised lens (Optics Control, e.g. P1475-LE), its `zoom` is put back on every connection and an **Autofocus** button searches for the focus; the `Zoom`, `Focus` and `Auto Focus` actuators and the `Lens` sensor are named as a PTZ head's.
- **AXIS Events** graph node: the camera's events over its event WebSocket (`vapix/ws-data-stream?sources=events`), by topic filter: `tns1:VideoSource/tnsaxis:Tampering`, `tns1:Device/tnsaxis:IO/Port`, `tns1:VideoSource//.` for a whole subtree.

Passwords live in the user's AXIS settings under `user@host` (or `host`), never in the project.

## Dependencies

None beyond the engine.

## Build

```sh
cmake -B build -DPH_ENABLE_AXIS=ON
```

## Tests

`PhantomAXISTest` runs against fake cameras. `PhAxisLiveCamera.*` runs against a real one when `PHANTOM_AXIS_LIVE_HOST` names it and `PHANTOM_AXIS_LIVE_PASSWORD` is root's password (it searches for the focus, so the picture blurs a moment).
