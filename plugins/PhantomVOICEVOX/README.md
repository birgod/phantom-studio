# PhantomVOICEVOX

Text to speech in VOICEVOX voices: VOICEVOX CORE in process, or a running VOICEVOX engine.

## Dependencies

- VOICEVOX CORE (MIT)
- VOICEVOX ONNX Runtime (VOICEVOX's own terms), CPU build
- Open JTalk dictionary (BSD-3-Clause), bundled

## Build

```sh
cmake -B build -DPH_ENABLE_VOICEVOX=ON
```

## Notes

- The VOICEVOX ONNX Runtime may be redistributed inside an application, on condition of a credit showing VOICEVOX is used, of passing its terms 3 and 4 on to anyone the generated voices are given to, and of no decompiling or reverse engineering.
- Voice models (`.vvm`) are not included: each character has its own terms of use. Credit the voice as its terms ask (for example "VOICEVOX:ずんだもん"), and check them before distributing a project that contains a model.
