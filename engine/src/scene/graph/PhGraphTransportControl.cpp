#include "PhGraphTransportControl.hpp"
#include "PhGraphNode.hpp"
#include "PhGraphPort.hpp"
#include "PhTransport.hpp"

void PhGraphTransportControl::addPorts(PhGraphNode &node) {
  node.addExecInput("play");
  node.addExecInput("pause");
  node.addExecInput("stop");
  node.addInput("mute", "bool");
}

void PhGraphTransportControl::apply(PhGraphNode &node, PhTransport &transport) {
  if (auto *p = node.findInput("play")) {
    const uint64_t rev = p->revision();
    if (rev != 0 && rev != _lastPlay) {
      _lastPlay = rev;
      transport.play();
    }
  }
  if (auto *p = node.findInput("pause")) {
    const uint64_t rev = p->revision();
    if (rev != 0 && rev != _lastPause) {
      _lastPause = rev;
      transport.pause();
    }
  }
  if (auto *p = node.findInput("stop")) {
    const uint64_t rev = p->revision();
    if (rev != 0 && rev != _lastStop) {
      _lastStop = rev;
      transport.stop();
    }
  }
  if (auto *m = node.findInput("mute"); m && m->revision() != 0)
    transport.setMute(m->value().toBool());
}
