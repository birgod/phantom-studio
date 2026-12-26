#pragma once

#include <memory>
#include <vector>

class PhSensorRecordingCodec;

// How the kinds that say much at a time are written to a recording: Camera and
// PointCloud. Both are ROS's messages, which other programs show as they are.
std::vector<std::shared_ptr<const PhSensorRecordingCodec>>
phPictureSensorCodecs();
