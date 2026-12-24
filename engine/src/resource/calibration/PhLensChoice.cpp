#include "resource/calibration/PhLensChoice.hpp"

#include "PhEngine.hpp"
#include "asset/PhAsset.hpp"
#include "asset/PhAssetServer.hpp"
#include "resource/calibration/PhLensCalibratorResource.hpp"
#include "resource/calibration/PhLensResource.hpp"

std::string phLensOptions() {
  auto *assets = PhEngine::instance().findSubsystem<PhAssetServer>();
  if (!assets)
    return {};
  std::string choices;
  for (const PhAsset *asset : assets->allAssets()) {
    if (!asset || !asset->isValid() ||
        (asset->typeName != "LensCalibratorResource" &&
         asset->typeName != "LensResource"))
      continue;
    if (!choices.empty())
      choices += '\n';
    choices += asset->id + '\t' +
               (asset->originalName.empty() ? asset->id : asset->originalName);
  }
  return choices;
}

bool phLensReadsRings(const PhResource *lens) {
  return dynamic_cast<const PhLensResource *>(lens) != nullptr;
}

PhCameraIntrinsics phChosenLens(const PhResource *lens, float zoom, float focus,
                                std::string &error) {
  PhCameraIntrinsics chosen;
  error.clear();
  if (const auto *calibrator =
          dynamic_cast<const PhLensCalibratorResource *>(lens)) {
    chosen = calibrator->intrinsics();
    if (!chosen.isValid())
      error = "This Lens Calibrator has not solved yet.";
  } else if (const auto *table = dynamic_cast<const PhLensResource *>(lens)) {
    chosen = table->intrinsicsAt(zoom, focus);
    if (!chosen.isValid())
      error = "This Lens has nothing measured yet.";
  } else {
    error = "Choose a Lens Calibrator or a Lens.";
  }
  return chosen;
}
