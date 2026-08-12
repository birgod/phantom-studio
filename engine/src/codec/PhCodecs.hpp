#pragma once

#include "Ph3dCodec.hpp"
#include "PhCodecRegistry.hpp"
#include "PhImageCodec.hpp"
#include "PhPointCloudCodec.hpp"
#include "PhVideoCodec.hpp"
#include <PhApi.hpp>

// Process-wide codec registries, one per domain. Codecs are discovered through
// reflection (see PhCodecRegistry), so these have no registration list to
// maintain: writing a reflected codec class is the whole job.
PH_API PhCodecRegistry<PhImageCodecInterface> &PhImageCodecs();
PH_API PhCodecRegistry<Ph3dCodecInterface> &Ph3dCodecs();
PH_API PhCodecRegistry<PhPointCloudCodecInterface> &PhPointCloudCodecs();
PH_API PhCodecRegistry<PhVideoCodecInterface> &PhVideoCodecs();

// Drop every discovered codec, in all domains, so the next lookup rediscovers.
// Called before a plugin module is unmapped: a discovered codec is an instance
// of a class that lives in that module, so it cannot outlive it -- not even
// until the registries are destroyed at exit.
PH_API void PhRefreshCodecs();
