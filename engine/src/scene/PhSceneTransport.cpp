#include "scene/PhSceneTransport.hpp"

#include "core/PhObjectRegistry.hpp"
#include "core/PhTransportProvider.hpp"
#include "scene/3d/PhComponent3d.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/PhScene.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhLayerComponent.hpp"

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
  return phFindTransport(PhObjectRegistry::find(id).get());
}
