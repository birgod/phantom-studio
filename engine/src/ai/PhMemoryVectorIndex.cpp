#include "ai/PhMemoryVectorIndex.hpp"

#include "os/PhAtomicFile.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <sstream>

namespace {

float cosine(const std::vector<float> &a, const std::vector<float> &b) {
  if (a.size() != b.size() || a.empty())
    return 0.0f;
  double dot = 0.0, na = 0.0, nb = 0.0;
  for (size_t i = 0; i < a.size(); ++i) {
    dot += static_cast<double>(a[i]) * b[i];
    na += static_cast<double>(a[i]) * a[i];
    nb += static_cast<double>(b[i]) * b[i];
  }
  const double denom = std::sqrt(na) * std::sqrt(nb);
  return denom > 0.0 ? static_cast<float>(dot / denom) : 0.0f;
}

// Little-endian POD dump/read. The persisted index is not a portability
// contract across architectures; it is a project-local cache.
template <typename T> void writePod(std::ostream &os, const T &value) {
  os.write(reinterpret_cast<const char *>(&value), sizeof(T));
}

template <typename T> bool readPod(std::istream &is, T &value) {
  return static_cast<bool>(
      is.read(reinterpret_cast<char *>(&value), sizeof(T)));
}

void writeString(std::ostream &os, const std::string &s) {
  writePod<uint32_t>(os, static_cast<uint32_t>(s.size()));
  os.write(s.data(), static_cast<std::streamsize>(s.size()));
}

bool readString(std::istream &is, std::string &s) {
  uint32_t len = 0;
  if (!readPod(is, len))
    return false;
  s.resize(len);
  return len == 0 || static_cast<bool>(
                         is.read(s.data(), static_cast<std::streamsize>(len)));
}

constexpr char kMagic[4] = {'P', 'V', 'I', '1'};

} // namespace

void PhMemoryVectorIndex::reindex() {
  _byId.clear();
  for (size_t i = 0; i < _records.size(); ++i)
    _byId[_records[i].id] = i;
}

void PhMemoryVectorIndex::add(std::string id, std::string text,
                              std::vector<float> vector) {
  if (const auto found = _byId.find(id); found != _byId.end()) {
    _records[found->second] = {std::move(id), std::move(text),
                               std::move(vector)};
    return;
  }
  _byId[id] = _records.size();
  _records.push_back({std::move(id), std::move(text), std::move(vector)});
}

void PhMemoryVectorIndex::removePrefix(std::string_view prefix) {
  if (std::erase_if(_records, [&](const Record &r) {
        return r.id.starts_with(prefix);
      }) > 0)
    reindex();
}

std::vector<std::string> PhMemoryVectorIndex::ids() const {
  std::vector<std::string> ids;
  ids.reserve(_records.size());
  for (const auto &r : _records)
    ids.push_back(r.id);
  return ids;
}

void PhMemoryVectorIndex::clear() {
  _records.clear();
  _byId.clear();
}

std::vector<PhVectorMatch>
PhMemoryVectorIndex::search(const std::vector<float> &query, size_t k) const {
  std::vector<PhVectorMatch> matches;
  if (query.empty() || k == 0)
    return matches;
  matches.reserve(_records.size());
  for (const auto &r : _records) {
    if (r.vector.size() != query.size())
      continue;
    matches.push_back({r.id, r.text, cosine(query, r.vector)});
  }
  const size_t kn = std::min(k, matches.size());
  std::partial_sort(matches.begin(), matches.begin() + kn, matches.end(),
                    [](const PhVectorMatch &a, const PhVectorMatch &b) {
                      return a.score > b.score;
                    });
  matches.resize(kn);
  return matches;
}

bool PhMemoryVectorIndex::save(const std::string &path) const {
  std::ostringstream os(std::ios::binary);
  os.write(kMagic, sizeof(kMagic));
  writePod<uint32_t>(os, static_cast<uint32_t>(_records.size()));
  for (const auto &r : _records) {
    writeString(os, r.id);
    writeString(os, r.text);
    writePod<uint32_t>(os, static_cast<uint32_t>(r.vector.size()));
    if (!r.vector.empty())
      os.write(reinterpret_cast<const char *>(r.vector.data()),
               static_cast<std::streamsize>(r.vector.size() * sizeof(float)));
  }
  return phWriteFileAtomically(path, os.str());
}

bool PhMemoryVectorIndex::load(const std::string &path) {
  std::ifstream is(path, std::ios::binary);
  if (!is)
    return false;
  char magic[4] = {};
  if (!is.read(magic, sizeof(magic)) ||
      !std::equal(std::begin(magic), std::end(magic), std::begin(kMagic)))
    return false;

  uint32_t count = 0;
  if (!readPod(is, count))
    return false;

  // Build into a temporary and swap on success so a corrupt file leaves the
  // current contents intact.
  std::vector<Record> loaded;
  loaded.reserve(count);
  for (uint32_t i = 0; i < count; ++i) {
    Record r;
    if (!readString(is, r.id) || !readString(is, r.text))
      return false;
    uint32_t dim = 0;
    if (!readPod(is, dim))
      return false;
    r.vector.resize(dim);
    if (dim != 0 && !is.read(reinterpret_cast<char *>(r.vector.data()),
                             static_cast<std::streamsize>(dim * sizeof(float))))
      return false;
    loaded.push_back(std::move(r));
  }
  _records = std::move(loaded);
  reindex();
  return true;
}
