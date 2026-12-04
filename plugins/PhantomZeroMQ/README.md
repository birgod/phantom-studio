# PhantomZeroMQ

ZeroMQ sockets as graph nodes: publish / subscribe, push / pull and request / reply, for bytes to and from other programs.

## Dependencies

- libzmq (MPL-2.0)

## Build

```sh
cmake -B build -DPH_ENABLE_ZEROMQ=ON
```

- On by default; `-DPH_ENABLE_ZEROMQ=OFF` leaves it out.
