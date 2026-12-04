# PhantomPcap

Records network traffic and graph messages to packet captures, and plays captures back at their recorded pace, as UDP or as frames onto a network interface.

## Dependencies

- libpcap (BSD-3-Clause), static

## Build

```sh
cmake -B build -DPH_ENABLE_PCAP=ON
```

## Notes

- On Windows the build only reads and writes files. Capturing and sending on a network interface needs Npcap, which may not be redistributed: users install it themselves.
