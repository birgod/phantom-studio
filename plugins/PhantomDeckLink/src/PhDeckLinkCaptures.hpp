#pragma once

#include <memory>
#include <string>

class PhDeckLinkCapture;

// The one place an input is opened, keyed by the device it captures from.
//
// A capture device is exclusive: opening it twice fails, or takes it from
// whoever had it. Two resources naming one card must therefore share one
// capture, which going through here makes impossible to get wrong -- the same
// arrangement as PhNdiSources and PhWebCameraDevices.
//
// Lifetime is the shared_ptr's: the card is released when the last holder lets
// go.
namespace PhDeckLinkCaptures {

// The capture for one device, opened on the first ask. Media consumers may keep
// it alive after a resource property changes, so a different format request
// reconfigures that same object instead of opening the exclusive card twice.
std::shared_ptr<PhDeckLinkCapture>
acquire(const std::string &deviceName, const std::string &inputFormat = "Auto",
        const std::string &pixelFormat = "Auto",
        const std::string &inputConnection = "Auto");

// Drop captures nobody holds anymore.
void collect();

} // namespace PhDeckLinkCaptures
