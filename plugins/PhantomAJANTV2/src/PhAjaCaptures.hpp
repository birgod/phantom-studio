#pragma once

#include <memory>
#include <string>

class PhAjaCapture;

namespace PhAjaCaptures {

std::shared_ptr<PhAjaCapture> acquire(const std::string &deviceReference,
                                      int channel);
void collect();

} // namespace PhAjaCaptures
