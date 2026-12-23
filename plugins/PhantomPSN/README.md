# PhantomPSN

PosiStageNet (PSN, version 2) in and out: a tracking system tells where people and things on stage are, and what moves in a scene here is told to lighting desks, sound systems and media servers.

## Receiving

Make a **PSN Receiver** asset. It listens to 236.10.10.10 on port 56565, where PSN is sent unless it was set otherwise; its status says who is heard and which trackers there are. On a computer with several networks, put its own address on the tracking one in **Local Address**.

| | |
|---|---|
| **PSN Tracker** node | one tracker, by number or name: `position` in metres, `rotation` in degrees, `velocity`, and `found` and `lost` as it comes and goes |
| **Object Sensor** node, Sensor component | all of them, from the device's Trackers sensor: a tracker's number is its id, its name its label |
| **Tracked Pose** component | a node follows a tracker listed in the asset's **Trackers**. **List All Heard** fills the list |

A tracker the system does not see, or that is not heard of for a quarter of a second, is not tracked, and stays where it was.

One system is followed: the first heard, or the one named in **Server**.

## Sending

Make a **PSN Sender** asset, and give it what to send:

| | |
|---|---|
| **PSN Tracker** component | the node it is on, as it is at the end of every step |
| **PSN Send** node | a position worked out in a graph |

Each needs a number of its own. Positions, speeds, orientations and times go out together at **Rate**, names once a second.

PSN has no password: whoever is on the network hears it, and a receiver believes whoever sends.

## Axes

Metres, x right, y up and z into the depth of the stage, which are a scene's own: a position is taken as it is. For a system whose zero is elsewhere, put what follows it under a node that stands there, or choose that node as the component's **Origin**.

## Not here

Version 1 of the protocol, which its status says when it is heard; a tracker's acceleration and the target it is on its way to.

## Dependencies

None beyond the engine.

## Build

```sh
cmake -B build -DPH_ENABLE_PSN=ON
```
