#include "codec/3d/impl/PhBvhCodec.hpp"

#include "codec/3d/PhBvh.hpp"
#include "core/PhLog.hpp"
#include "os/PhFilePath.hpp"
#include <reflection/PhReflection.hpp>

#include <fstream>
#include <sstream>

const char *PhBvhCodec::name() const { return "bvh"; }

const std::vector<std::string> &PhBvhCodec::extensions() const {
  static const std::vector<std::string> extensions{"bvh"};
  return extensions;
}

bool PhBvhCodec::decode(const std::string &filepath, Ph3dDecodeResult &out,
                        const Ph3dDecodeParams &params) const {
  out = {};
  std::ifstream in(PhFilePath::fromUtf8(filepath), std::ios::binary);
  if (!in) {
    PH_LOG_ERROR("PhBvhCodec: cannot open '{}'", filepath);
    return false;
  }
  std::stringstream text;
  text << in.rdbuf();

  double unitScale = 0.0;
  if (const auto it = params.find("unitScale"); it != params.end())
    unitScale = it->second.toDouble();
  PhBvhTake take;
  std::string error;
  if (!phDecodeBvh(text.str(), take, unitScale, &error)) {
    PH_LOG_ERROR("PhBvhCodec: '{}' cannot be read: {}", filepath, error);
    return false;
  }

  // Already in the engine's frame (phDecodeBvh mirrors it). The container
  // puts a still node above the skeleton, as it does above every model, so
  // the moving BVH root is not what places the figure.
  for (const PhBvhJoint &joint : take.joints) {
    Ph3dDecodeNode node;
    node.name = joint.name;
    node.parent = joint.parent;
    node.position = joint.offset;
    out.nodes.push_back(std::move(node));
  }
  if (take.frameCount() == 0)
    return true;

  Ph3dDecodeAnimation animation;
  animation.name = PhFilePath::toUtf8(PhFilePath::fromUtf8(filepath).stem());
  std::vector<float> times(take.frameCount());
  for (size_t f = 0; f < times.size(); ++f)
    times[f] = static_cast<float>(static_cast<double>(f) * take.frameTime);
  for (size_t j = 0; j < take.joints.size(); ++j) {
    if (take.joints[j].endSite)
      continue;
    Ph3dDecodeChannel rotation;
    rotation.node = static_cast<int>(j);
    rotation.property = Ph3dDecodeChannel::Property::Rotation;
    rotation.times = times;
    rotation.values.reserve(times.size() * 4);
    for (size_t f = 0; f < times.size(); ++f) {
      const PhQuaternionf &q = take.rotations[f][j];
      rotation.values.insert(rotation.values.end(),
                             {q.x(), q.y(), q.z(), q.w()});
    }
    animation.channels.push_back(std::move(rotation));
    if (!take.joints[j].positions)
      continue;
    Ph3dDecodeChannel position;
    position.node = static_cast<int>(j);
    position.property = Ph3dDecodeChannel::Property::Position;
    position.times = times;
    position.values.reserve(times.size() * 3);
    for (size_t f = 0; f < times.size(); ++f) {
      const PhVector3f &p = take.positions[f][j];
      position.values.insert(position.values.end(), {p.x(), p.y(), p.z()});
    }
    animation.channels.push_back(std::move(position));
  }
  out.animations.push_back(std::move(animation));
  return true;
}

PH_REGISTRATION {
  PhType<PhBvhCodec>("BvhCodec")
      .module("Codec")
      .constructor<>()
      .base_class<Ph3dCodecInterface>();
}
