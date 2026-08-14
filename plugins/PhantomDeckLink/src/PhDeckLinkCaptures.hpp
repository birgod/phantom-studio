#pragma once

#include <memory>
#include <string>

class PhDeckLinkCapture;

// The one place an input is opened, keyed by the device it captures from.
//
// A capture device is exclusive: opening it twice fails, or takes it from
// whoever had it. Two resources naming one card must therefore share one
// capture, which going through here makes impossible to get wrong -- the same
// arrangement as PhNdiSources and PhWebCamDevices.
//
// Lifetime is the shared_ptr's: the card is released when the last holder lets
// go.
namespace PhDeckLinkCaptures {

// The capture for `deviceName` (empty = the first card with an input), opened
// on the first ask. Null when there is no such device.
std::shared_ptr<PhDeckLinkCapture> acquire(const std::string &deviceName);

// Drop captures nobody holds anymore.
void collect();

} // namespace PhDeckLinkCaptures
