#pragma once

#include "reflection/PhApi.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Which things are at each point of a picture, as compositing programs pick
// them by: Cryptomatte 1.2. Its channels are of pairs, a thing's id and the
// share of the point it has, two pairs to a layer.

// MurmurHash3_x86_32, seed 0.
PH_API uint32_t phMurmurHash(std::string_view bytes);

// The id of a thing of this name: its hash as a float that is a number.
PH_API float phCryptomatteId(std::string_view name);

// The channel of the id at `rank`, the largest share being 0, or of its share.
PH_API std::string phCryptomatteChannel(int rank, bool isShare);

// What the file says of them (PhExrPicture::texts), with all the names.
PH_API std::vector<std::pair<std::string, std::string>>
phCryptomatteTexts(const std::vector<std::string> &names);
