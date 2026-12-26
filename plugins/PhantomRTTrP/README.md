# PhantomRTTrP

RTTrPM in: BlackTrax, or another tracking system that speaks it, tells where people and things on stage are.

## Receiving

In the tracking system, add an RTTrPM output to this computer's address. Make an **RTTrPM Receiver** asset: it listens on UDP port 24002, and its status says who is heard and what they follow. When the system sends to a multicast address, put that in **Group**.

| | |
|---|---|
| **RTTrPM Tracker** node | one of them, by name: `position` in metres, `rotation` in degrees, `velocity`, `zones`, and `found` and `lost` as it comes and goes, `entered` and `left` as it goes into a zone and out of it |
| **Object Sensor** node, Sensor component | all of them, from the device's Trackers sensor: a name is its label |
| **Tracked Pose** component | a node follows one that is listed in the asset's **Trackers**. **List All Heard** fills the list |

A beacon's points are there too when they are sent: `Anna:2` is point 2 of Anna. When only points are sent, the beacon is in the middle of them.

One the system does not see, or that is not heard of for a quarter of a second, is not tracked, and stays where it was.

A **Sensor Recorder** writes what is heard to a file, which a **Sensor Playback** plays without the system there: the Trackers sensor, and those that are listed. The RTTrPM Tracker node follows a receiver only.

## Axes and units

The protocol does not say which way the axes go or what a unit is: both are as the system was set. Tell the asset:

- **Axes**: Z Up when z is up and y goes into the depth of the stage, Y Up when y is up and z goes into the depth.
- **Mirror X**, **Mirror Depth**: when who goes right is seen to go left, or who goes upstage to come forward.
- **Scale**: metres in one of its units, 0.001 for millimetres.

For a zero that is elsewhere, put what follows under a node that stands there.

Of three angles, each is taken to be about an axis as the angles before it left it. If something tilts and turns the wrong way at once, have the system send quaternions, which can be read in one way only.

## Not here

- RTTrPL, its sister for lights, and RTTrPM as Protobuf or Thrift: the status says when either is heard.
- Accelerations, and the chapter that BlackTrax is in.
- Zones as versions before 2.4.2 wrote them.

It was written from the [protocol's description](https://rttrp.github.io/RTTrP-Wiki/RTTrPM.html), version 2.4.2.0, and has not been tried with a tracking system.

## Dependencies

None beyond the engine.

## Build

```sh
cmake -B build -DPH_ENABLE_RTTRP=ON
```
