# PhantomWebRTC

WebRTC output and input: send a canvas to browsers over WHEP, and receive a stream from a browser or OBS over WHIP.

## Dependencies

- libdatachannel (MPL-2.0)
- Opus (BSD-3-Clause)
- OpenSSL (Apache-2.0)

## Build

```sh
cmake -B build -DPH_ENABLE_WEBRTC=ON
```
