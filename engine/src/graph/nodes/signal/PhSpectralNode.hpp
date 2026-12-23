#pragma once

#include "core/PhDiagnostic.hpp"
#include "graph/PhStartableNode.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>

// A group that works on the frequencies of a sound rather than on the sound.
// Its pins are what the Graph Input and Output in it declare, `in (signal)` and
// `out (signal)` to begin with; inside, what is on them is a spectrum: a sample
// is what the sound has of one frequency, from the lowest up, and the whole
// runs anew some hundred times a second (PhAudioSpectralProcessor).
//
// A spectrum can be made louder or quieter by whatever is multiplied with it,
// and added to another. To do more, Spectrum Split gives how loud each
// frequency is and where in its round it is, and Spectrum Join puts the two
// together again.
class PH_API PhSpectralNode : public PhStartableNode {
private:
  int _size = 2048;
  int _overlap = 4;
  bool _compensate = true;

public:
  PhSpectralNode();
  ~PhSpectralNode() override;

  // The frames of a spectrum, a power of two, and how many of them are there
  // of every moment.
  int size() const { return _size; }
  void setSize(int frames);
  int overlap() const { return _overlap; }
  void setOverlap(int spectra);
  // Whether what is wired around it waits for it.
  bool isCompensated() const { return _compensate; }
  void setCompensate(bool compensate);

  // Why it could not sound as it is.
  PhDiagnostic status() const;

  // For the chain builder: what changes this is built anew.
  uint64_t spectralSignature() const;

  const PhGraphSignature &signature() const override { return ownSignature(); }
  void process() override {}
  void rebindInterface() override;
  void contentsDeclared() override;

protected:
  bool playsDriven() const override { return true; }
  std::vector<std::string_view> runInputs() const override { return {}; }
  std::vector<std::string_view> runOutputs() const override { return {}; }
};
