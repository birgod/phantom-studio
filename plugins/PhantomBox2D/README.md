# PhantomBox2D

Box2D as the physics backend of 2D scenes (`box2d`): bodies, colliders, joints, contacts and ray casts.

## Dependencies

- Box2D (MIT)

## Build

```sh
cmake -B build -DPH_ENABLE_BOX2D=ON
```

- On by default; `-DPH_ENABLE_BOX2D=OFF` leaves it out.
