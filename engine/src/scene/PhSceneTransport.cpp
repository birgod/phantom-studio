#include "PhSceneTransport.hpp"
#include "PhComponent2d.hpp"
#include "PhComponent3d.hpp"
#include "PhNode2d.hpp"
#include "PhNode3d.hpp"
#include "PhTransportProvider.hpp"

PhTransport *phFindTransport(PhObject *object) {
  PhTransportProvider *provider = dynamic_cast<PhTransportProvider *>(object);
  if (!provider)
    if (auto *node = dynamic_cast<PhNode2d *>(object))
      provider = node->getComponent<PhTransportProvider>();
  if (!provider)
    if (auto *node = dynamic_cast<PhNode3d *>(object))
      provider = node->getComponent<PhTransportProvider>();
  return provider ? provider->transport() : nullptr;
}
