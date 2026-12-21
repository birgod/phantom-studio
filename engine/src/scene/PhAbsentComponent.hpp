#pragma once

#include "serialization/PhArchive.hpp"

#include <cstddef>

// A saved component whose type nothing registers: its plugin is turned off for
// the project, or not installed here. The node keeps what the file said, so
// saving the node writes it back as it was and turning the plugin on again
// brings it back (PhSceneNode::absentComponents).
struct PhAbsentComponent {
  // Where it sat among the node's components, counting these too.
  size_t index = 0;
  // The component as read: __type, id and every value.
  PhArchive archive;
};
