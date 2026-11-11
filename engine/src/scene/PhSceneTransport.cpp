#include "PhSceneTransport.hpp"
#include "PhComponent3d.hpp"
#include "PhLayer.hpp"
#include "PhLayerComponent.hpp"
#include "PhNode3d.hpp"
#include "PhObjectRegistry.hpp"
#include "PhScene.hpp"
#include "PhTransportProvider.hpp"

PhTransport *phFindTransport(PhObject *object) {
  PhTransportProvider *provider = dynamic_cast<PhTransportProvider *>(object);
  if (!provider)
    if (auto *node = dynamic_cast<PhLayer *>(object))
      provider = node->getComponent<PhTransportProvider>();
  if (!provider)
    if (auto *node = dynamic_cast<PhNode3d *>(object))
      provider = node->getComponent<PhTransportProvider>();
  return provider ? provider->transport() : nullptr;
}

PhTransport *phFindTransport(PhScene *scene, const std::string &id) {
  if (id.empty())
    return nullptr;
  if (scene)
    if (PhTransport *transport = phFindTransport(scene->findObjectById(id)))
      return transport;
  return phFindTransport(PhObjectRegistry::resolve(id));
}
