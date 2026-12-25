#include "resource/3d/PhVolumeMaterialResource.hpp"

#include "asset/PhAssetMeta.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <utility>

PhVolumeMaterialResource::PhVolumeMaterialResource()
    : _look(std::make_shared<const PhVolumeLook>()) {}
PhVolumeMaterialResource::~PhVolumeMaterialResource() = default;

void PhVolumeMaterialResource::setLook(PhVolumeLook look) {
  look.opacity = std::max(look.opacity, 0.0f);
  look.scattering = std::clamp(look.scattering, 0.0f, 1.0f);
  look.flame = std::max(look.flame, 0.0f);
  look.detail = std::clamp(look.detail, 0.0f, 1.0f);
  look.detailSize = std::max(look.detailSize, 0.001f);
  if (look == *_look.get())
    return;
  _look.set(std::make_shared<const PhVolumeLook>(std::move(look)));
  markDirty();
  notifyPropertyChanged();
}

namespace {

// One part of the look, read and written as a property of the asset.
template <auto Member> auto read() {
  return [](const PhVolumeMaterialResource &material) {
    return (*material.look()).*Member;
  };
}
template <auto Member> auto write() {
  return [](PhVolumeMaterialResource &material, const auto &value) {
    PhVolumeLook look = *material.look();
    look.*Member = value;
    material.setLook(std::move(look));
  };
}

} // namespace

PH_REGISTRATION {
  using L = PhVolumeLook;
  PhType<PhVolumeMaterialResource>("VolumeMaterialResource")
      .module("Resource")
      .constructor<>()
      .base<PhResource>()
      .typeMeta(PhMeta::Category, "Effects")
      .typeMeta(PhMeta::Creatable)
      .typeMeta(PhMeta::Extensions, "volumematerial")
      .typeMeta(PhMeta::AssetIcon, "palette")
      .typeMeta(PhMeta::AssetColor, "#c98a6b")
      .typeMeta(PhMeta::Description,
                "What the smoke of a Volume Field looks like: a mist, a cloud, "
                "a fire.")
      .property("opacity", read<&L::opacity>(), write<&L::opacity>())
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Description,
            "How much the smoke hides, times the field's own.")
      .property("tint", read<&L::tint>(), write<&L::tint>())
      .meta(PhMeta::Description, "What multiplies its colour.")
      .property("scattering", read<&L::scattering>(), write<&L::scattering>())
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "How much of the light finds its way on through what is thick: 0 "
            "is dark smoke, 1 a bright cloud.")
      .property("flame", read<&L::flame>(), write<&L::flame>())
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 1)
      .meta(PhMeta::Description,
            "How bright the warm air glows, a metre of it. 0 is no fire. It "
            "lights nothing else.")
      .property("flameColors", read<&L::flameColors>(),
                write<&L::flameColors>())
      .meta(PhMeta::Description,
            "From the faintest flame to the hottest. Alpha is how much of it.")
      .property("flameHeat", read<&L::flameHeat>(), write<&L::flameHeat>())
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "How warm the faintest flame is and how warm the hottest, by the "
            "emitters' Heat. The field's Cooling says how high they reach.")
      .property("detail", read<&L::detail>(), write<&L::detail>())
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "Lumps finer than the field's cells, bitten out of its edges: how "
            "deep. They rise through it and are not carried along.")
      .property("detailSize", read<&L::detailSize>(), write<&L::detailSize>())
      .meta(PhMeta::Min, 0.001)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "How large a lump is.")
      .property("detailSpeed", read<&L::detailSpeed>(),
                write<&L::detailSpeed>())
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Unit, "m/s")
      .meta(PhMeta::Description, "How fast they rise.");
}
