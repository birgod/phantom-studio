#pragma once

#include <memory>
#include <vector>

class PhSensorRecordingCodec;

// How the kinds that say little and often are written to a recording: Pose,
// Range, LensEncoder, Timecode, Tag, Expressions and Skeleton. Those ROS has a
// message for are in its axes, the others are phantom_msgs.
std::vector<std::shared_ptr<const PhSensorRecordingCodec>>
phCommonSensorCodecs();
