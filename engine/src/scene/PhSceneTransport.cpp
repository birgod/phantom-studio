#include "scene/PhSceneTransport.hpp"

#include "core/PhObjectRegistry.hpp"
#include "core/PhTransportProvider.hpp"
#include "scene/PhComponent.hpp"
#include "scene/PhScene.hpp"
#include "scene/PhSceneNode.hpp"

PhTransport *phFindTransport(PhObject *object) {
  PhTransportProvider *provider = dynamic_cast<PhTransportProvider *>(object);
  if (const auto *node =
          provider ? nullptr : dynamic_cast<const PhSceneNode *>(object))
    for (PhComponent *component : node->nodeComponents())
      if ((provider = dynamic_cast<PhTransportProvider *>(component)))
        break;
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
