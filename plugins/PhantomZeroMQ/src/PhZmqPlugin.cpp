#include "PhZmqPlugin.hpp"

#include <reflection/PhReflection.hpp>
#include "PhZmq.hpp"

bool PhZmqPlugin::initialize() {
  if (_initialized)
    return false;
  // The nodes are reflected types: the graph's menu offers them as soon as
  // this module is loaded.
  _initialized = true;
  return true;
}

void PhZmqPlugin::finalize() {
  if (!_initialized)
    return;
  // libzmq's I/O thread runs this module's code, which is unmapped next: the
  // context ends it, once every socket in it is closed.
  PhZmqSocket::closeAll();
  _initialized = false;
}

PH_REGISTRATION {
  PhType<PhZmqPlugin>("ZmqPlugin")
      .module("ZeroMQ")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhZmqPlugin::initialize)
      .method("finalize", &PhZmqPlugin::finalize);
}
