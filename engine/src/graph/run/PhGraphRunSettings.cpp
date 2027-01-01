#include "graph/run/PhGraphRunSettings.hpp"

#include "reflection/PhReflection.hpp"
#include "settings/PhSettingsMeta.hpp"

PH_REGISTRATION {
  PhType<PhGraphRunSettings>("GraphRunSettings")
      .module("Graph")
      .base<PhSettings>()
      .constructor<>()
      .typeMeta(PhMeta::SettingsScope, "Project")
      .typeMeta(PhMeta::SettingsDomain, "Runtime")
      .typeMeta(PhMeta::Category, "Project")
      .typeMeta(PhMeta::SettingsTitle, "Workflow Runs")
      .property("concurrentRuns", &PhGraphRunSettings::concurrentRuns)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 256)
      .meta(PhMeta::Description,
            "How many runs of graphs go on at once on their own threads; the "
            "rest wait their turn. "
            "Lower it when what they ask (a local model) answers one at a "
            "time.")
      .property("queueLimit", &PhGraphRunSettings::queueLimit)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Description,
            "How many runs may wait their turn; one more is refused.")
      .property("history", &PhGraphRunSettings::history)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1000)
      .meta(PhMeta::Description,
            "Of how many runs of each graph to keep what every node took and "
            "gave, until the project closes. Large values are cut short.");
}
