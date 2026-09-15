#pragma once

#include "Ph3dCodec.hpp"
#include "PhCodecRegistry.hpp"
#include "PhImageCodec.hpp"
#include "PhPointCloudCodec.hpp"
#include "PhVideoCodec.hpp"
#include <PhApi.hpp>
#include <string>
#include <string_view>
#include <vector>

// Process-wide codec registries, one per domain. Codecs are discovered through
// reflection (see PhCodecRegistry), so these have no registration list to
// maintain: writing a reflected codec class is the whole job.
PH_API PhCodecRegistry<PhImageCodecInterface> &PhImageCodecs();
PH_API PhCodecRegistry<Ph3dCodecInterface> &Ph3dCodecs();
PH_API PhCodecRegistry<PhPointCloudCodecInterface> &PhPointCloudCodecs();
PH_API PhCodecRegistry<PhVideoCodecInterface> &PhVideoCodecs();

// The 3D codec that opens this extension (with or without the dot, any case),
// or null.
PH_API Ph3dCodecInterface *Ph3dCodecForExtension(std::string_view extension);

// Every extension some codec of a domain opens, sorted and unique. The domain
// is named by its interface's reflected name ("Ph3dCodecInterface"), which is
// how a resource type's PhMeta::CodecExtensions points at it. Empty for a
// domain whose codecs do not declare extensions.
PH_API std::vector<std::string> PhCodecExtensions(std::string_view interfaceName);

// Drop every discovered codec, in all domains, so the next lookup rediscovers.
// Called before a plugin module is unmapped: a discovered codec is an instance
// of a class that lives in that module, so it cannot outlive it -- not even
// until the registries are destroyed at exit.
PH_API void PhRefreshCodecs();
