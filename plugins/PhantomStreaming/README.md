# PhantomStreaming

Streaming protocols: serve a canvas over low-latency HLS and RTSP, publish it over RTMP, record it to a movie file, and receive RTMP streams (for example from OBS).

## Recording

Make a **Movie File Output** asset, choose it on an Output of a canvas and enable that Output: it records until the Output is disabled. Each take is a new MP4 (H.264 and AAC, or HEVC Main 10 when the output is HDR) in the project's `recordings` folder.

The MP4 is fragmented: it is written about a second at a time, so a take cut off by a crash still plays up to that point. Stopping the recording adds an index and makes it an ordinary MP4.

Recording is in real time. Frames the machine cannot keep up with are dropped, and the asset's status counts them.

## Dependencies

None beyond the engine.

## Build

```sh
cmake -B build -DPH_ENABLE_STREAMING=ON
```
