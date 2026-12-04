# PhantomFeetech

Feetech serial bus servos (STS3215 and similar) as a device, one actuator per servo.

## Dependencies

None beyond the engine.

## Build

```sh
cmake -B build -DPH_ENABLE_FEETECH=ON
```

- On by default; `-DPH_ENABLE_FEETECH=OFF` leaves it out.

## Notes

- Also builds `PhFeetechTool` (find servos, set their ids) and `PhFeetechGuard` (stops the servos if the process driving them dies).
