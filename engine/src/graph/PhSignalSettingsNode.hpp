#pragma once

#include "graph/PhSignalGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <cstddef>
#include <initializer_list>
#include <memory>
#include <string>

/**
 * @brief A signal node whose settings are numbers
 *
 * Most of them are: a time, a frequency, a threshold. Each is one number of the
 * block the processor reads (PhAudioParameters), so changing one is heard at
 * once and builds nothing. The node says how many there are and what they start
 * at, and gives each a getter and a setter.
 */
class PH_API PhSignalSettingsNode : public PhSignalGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  ~PhSignalSettingsNode() override;

  std::shared_ptr<const PhAudioParameters> parameters() const override;

protected:
  PhSignalSettingsNode(const std::string &name,
                       std::initializer_list<float> settings);

  float setting(size_t index) const;
  // Held within the two ends; what is no number is left out.
  void setSetting(size_t index, float value, float least, float most,
                  const char *property);
};
