# PhantomStreaming

Streaming protocols: serve a canvas over low-latency HLS and RTSP, publish it over RTMP, and receive RTMP streams (for example from OBS).

## Dependencies

None beyond the engine.

## Build

```sh
cmake -B build -DPH_ENABLE_STREAMING=ON
```
