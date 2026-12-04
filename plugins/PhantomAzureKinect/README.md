# PhantomAzureKinect

Azure Kinect DK cameras as sensors (depth, colour, infrared, IMU), several cameras synchronised, or replayed from a recording.

## Dependencies

- Azure Kinect Sensor SDK (Microsoft's prebuilt binaries, including the depth engine)

## Build

```sh
cmake -B build -DPH_ENABLE_AZUREKINECT=ON
```

- Windows x64, Linux x64 and Linux arm64 only (what Microsoft built).

## Notes

- The SDK and its depth engine are under Microsoft's licence. It allows the libraries listed in the package's REDIST.txt to be shipped with an application.
