#pragma once

#include "animation/PhTimelinePlayer.hpp"
#include "reflection/PhApi.hpp"

#include <optional>
#include <string>

class PhSensorSourceResource;

// Where a timecode device's code puts a timeline whose beginning is the label
// `offset` ("01:00:00:00"), on the mix clock: what a timeline component chasing
// that device gives its player (PhTimelinePlayer::setChase). Empty before the
// device has heard any code, or when it has no Timecode sensor.
PH_API std::optional<PhTimelinePlayer::Chase>
phTimecodeChase(PhSensorSourceResource *device, const std::string &offset);
