#pragma once

#include <memory>
#include <string>

class PhAjaCapture;

namespace PhAjaCaptures {

std::shared_ptr<PhAjaCapture> acquire(const std::string &deviceReference,
                                      int channel,
                                      const std::string &inputSource = "Auto",
                                      const std::string &videoFormat = "Auto",
                                      const std::string &pixelFormat = "Auto");
void collect();

} // namespace PhAjaCaptures
