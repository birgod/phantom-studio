#include "graph/nodes/signal/PhSpectralNode.hpp"

#include "graph/PhGraphMeta.hpp"
#include "graph/PhSignalChainBuilder.hpp"
#include "graph/nodes/graph/PhGraphInputNode.hpp"
#include "graph/nodes/graph/PhGraphOutputNode.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <bit>

PhSpectralNode::PhSpectralNode() : PhStartableNode("Spectral") {
  // What it starts with; a file's take their place as it is read.
  makeOwnContents();
  for (auto *node : container().nodes())
    if (auto *input = dynamic_cast<PhGraphInputNode *>(node))
      input->setParameters({"in (signal): the sound, as its spectrum in here"});
    else if (auto *output = dynamic_cast<PhGraphOutputNode *>(node))
      output->setResults({"out (signal)"});
  declareOwnContents(PhAbsentPin::Remove);
}

PhSpectralNode::~PhSpectralNode() = default;

void PhSpectralNode::setSize(int frames) {
  frames = static_cast<int>(
      std::bit_ceil(static_cast<unsigned>(std::clamp(frames, 64, 16384))));
  if (_size == frames)
    return;
  _size = frames;
  notifyPropertyChanged("size");
}

void PhSpectralNode::setOverlap(int spectra) {
  spectra = static_cast<int>(
      std::bit_ceil(static_cast<unsigned>(std::clamp(spectra, 2, 16))));
  if (_overlap == spectra)
    return;
  _overlap = spectra;
  notifyPropertyChanged("overlap");
}

void PhSpectralNode::setCompensate(bool compensate) {
  if (_compensate == compensate)
    return;
  _compensate = compensate;
  notifyPropertyChanged("compensate");
}

PhDiagnostic PhSpectralNode::status() const {
  if (const std::string why = phWhyNotSpectral(*this); !why.empty())
    return PhDiagnostic::error(why);
  return ownContentsStatus(false);
}

uint64_t PhSpectralNode::spectralSignature() const {
  return static_cast<uint64_t>(_size) * 64 +
         static_cast<uint64_t>(_overlap) * 2 + (_compensate ? 1 : 0);
}

void PhSpectralNode::rebindInterface() {
  declareOwnContents(PhAbsentPin::Keep);
}
void PhSpectralNode::contentsDeclared() {
  declareOwnContents(PhAbsentPin::KeepWired);
}

PH_REGISTRATION {
  PhType<PhSpectralNode>("SpectralNode")
      .module("Graph")
      .constructor<>()
      .base<PhStartableNode>()
      .typeMeta(PhMeta::Category, "Signal")
      .typeMeta(PhMeta::Label, "Spectral")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "A group that works on the frequencies of a sound: in it, a "
                "signal is a spectrum, one sample a frequency from the lowest "
                "up. Multiply it by what is to be louder or quieter, or take "
                "it apart with Spectrum Split and put it together with "
                "Spectrum Join. With two inputs, one sound can be given the "
                "loudness of another.")
      .property("size", &PhSpectralNode::size, &PhSpectralNode::setSize)
      .meta(PhMeta::Min, 64)
      .meta(PhMeta::Max, 16384)
      .meta(PhMeta::Description,
            "How many frames of sound a spectrum is of, a power of two. More "
            "tell low notes apart, and fewer are quicker to follow: what "
            "comes out is late by as many.")
      .property("overlap", &PhSpectralNode::overlap,
                &PhSpectralNode::setOverlap)
      .meta(PhMeta::Min, 2)
      .meta(PhMeta::Max, 16)
      .meta(PhMeta::Description,
            "How many spectra there are of every moment. More are smoother "
            "when what is in here changes a lot, and cost as much more.")
      .property("compensate", &PhSpectralNode::isCompensated,
                &PhSpectralNode::setCompensate)
      .meta(PhMeta::Description,
            "Whether what is wired around it waits for it, so that both are "
            "heard at once. Off, the rest of the patch is as quick as it can "
            "be.")
      .readOnlyProperty("status", &PhSpectralNode::status)
      .meta(PhMeta::Description, "Whether it can sound as it is.");
}
