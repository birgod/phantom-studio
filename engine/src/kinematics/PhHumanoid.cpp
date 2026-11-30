#include "kinematics/PhHumanoid.hpp"

#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cctype>
#include <functional>

#include <Eigen/Geometry>

namespace {

using Bone = PhHumanoidBone;
using Vec3 = Eigen::Vector3d;
using Quat = Eigen::Quaterniond;

constexpr std::array<std::string_view, kPhHumanoidBoneCount> kNames = {
    "hips",
    "spine",
    "chest",
    "upperChest",
    "neck",
    "head",
    "leftEye",
    "rightEye",
    "jaw",
    "leftUpperLeg",
    "leftLowerLeg",
    "leftFoot",
    "leftToes",
    "rightUpperLeg",
    "rightLowerLeg",
    "rightFoot",
    "rightToes",
    "leftShoulder",
    "leftUpperArm",
    "leftLowerArm",
    "leftHand",
    "rightShoulder",
    "rightUpperArm",
    "rightLowerArm",
    "rightHand",
    "leftThumbMetacarpal",
    "leftThumbProximal",
    "leftThumbDistal",
    "leftIndexProximal",
    "leftIndexIntermediate",
    "leftIndexDistal",
    "leftMiddleProximal",
    "leftMiddleIntermediate",
    "leftMiddleDistal",
    "leftRingProximal",
    "leftRingIntermediate",
    "leftRingDistal",
    "leftLittleProximal",
    "leftLittleIntermediate",
    "leftLittleDistal",
    "rightThumbMetacarpal",
    "rightThumbProximal",
    "rightThumbDistal",
    "rightIndexProximal",
    "rightIndexIntermediate",
    "rightIndexDistal",
    "rightMiddleProximal",
    "rightMiddleIntermediate",
    "rightMiddleDistal",
    "rightRingProximal",
    "rightRingIntermediate",
    "rightRingDistal",
    "rightLittleProximal",
    "rightLittleIntermediate",
    "rightLittleDistal",
};

Bone bone(size_t index) { return static_cast<Bone>(index); }
size_t index(Bone b) { return static_cast<size_t>(b); }

// Left -> right by adding this many bones, for the bones that come in pairs.
Bone mirrored(Bone left, bool right) {
  if (!right)
    return left;
  const size_t i = index(left);
  if (left == Bone::LeftEye)
    return Bone::RightEye;
  if (i >= index(Bone::LeftUpperLeg) && i <= index(Bone::LeftToes))
    return bone(i + 4);
  if (i >= index(Bone::LeftShoulder) && i <= index(Bone::LeftHand))
    return bone(i + 4);
  if (i >= index(Bone::LeftThumbMetacarpal) &&
      i <= index(Bone::LeftLittleDistal))
    return bone(i + 15);
  return left;
}

// The bones a bone points at, nearest first: what gives it a direction.
std::vector<Bone> pointsAt(Bone b) {
  const size_t i = index(b);
  if (b == Bone::Hips)
    return {Bone::Spine, Bone::Chest, Bone::UpperChest, Bone::Neck, Bone::Head};
  if (b == Bone::Spine)
    return {Bone::Chest, Bone::UpperChest, Bone::Neck, Bone::Head};
  if (b == Bone::Chest)
    return {Bone::UpperChest, Bone::Neck, Bone::Head};
  if (b == Bone::UpperChest)
    return {Bone::Neck, Bone::Head};
  if (b == Bone::Neck)
    return {Bone::Head};
  for (bool right : {false, true}) {
    const auto m = [&](Bone left) { return mirrored(left, right); };
    if (b == m(Bone::LeftUpperLeg))
      return {m(Bone::LeftLowerLeg), m(Bone::LeftFoot)};
    if (b == m(Bone::LeftLowerLeg))
      return {m(Bone::LeftFoot)};
    if (b == m(Bone::LeftFoot))
      return {m(Bone::LeftToes)};
    if (b == m(Bone::LeftShoulder))
      return {m(Bone::LeftUpperArm)};
    if (b == m(Bone::LeftUpperArm))
      return {m(Bone::LeftLowerArm), m(Bone::LeftHand)};
    if (b == m(Bone::LeftLowerArm))
      return {m(Bone::LeftHand)};
    if (b == m(Bone::LeftHand))
      return {m(Bone::LeftMiddleProximal), m(Bone::LeftIndexProximal),
              m(Bone::LeftRingProximal), m(Bone::LeftLittleProximal)};
  }
  // A finger's bone points at the next of its finger.
  const size_t firstFinger = index(Bone::LeftThumbMetacarpal);
  if (i >= firstFinger) {
    const size_t inHand = (i - firstFinger) % 15;
    if (inHand % 3 != 2)
      return {bone(i + 1)};
  }
  return {};
}

// ── Recognising names ──────────────────────────────────────────────────────

struct Words {
  std::vector<std::string> words;
  int side = 0; // -1 left, 1 right
  int number = -1;
  bool excluded = false;

  bool has(std::string_view word) const {
    return std::find(words.begin(), words.end(), word) != words.end();
  }
  template <typename... W> bool any(W... w) const { return (has(w) || ...); }
};

// "mixamorig:LeftUpLeg" -> left, up, leg; "J_Bip_L_UpperArm" -> left, upper,
// arm; "thumb_01_r" -> right, thumb, 1.
Words wordsOf(std::string_view name) {
  if (const size_t cut = name.find_last_of(":|"); cut != std::string_view::npos)
    name = name.substr(cut + 1);
  std::vector<std::string> raw;
  std::string current;
  const auto flush = [&] {
    if (!current.empty())
      raw.push_back(std::move(current));
    current.clear();
  };
  for (size_t i = 0; i < name.size(); ++i) {
    const unsigned char c = static_cast<unsigned char>(name[i]);
    if (!std::isalnum(c)) {
      flush();
      continue;
    }
    if (!current.empty()) {
      const unsigned char last = static_cast<unsigned char>(current.back());
      const bool next = i + 1 < name.size() &&
                        std::islower(static_cast<unsigned char>(name[i + 1]));
      if ((std::isdigit(c) != 0) != (std::isdigit(last) != 0) ||
          (std::isupper(c) && std::islower(last)) ||
          (std::isupper(c) && std::isupper(last) && next))
        flush();
    }
    current.push_back(static_cast<char>(c));
  }
  flush();

  // Words some rigs run together.
  static const std::vector<
      std::pair<std::string_view, std::vector<std::string>>>
      kCompounds = {
          {"upperarm", {"upper", "arm"}},
          {"lowerarm", {"lower", "arm"}},
          {"forearm", {"fore", "arm"}},
          {"uparm", {"upper", "arm"}},
          {"upleg", {"upper", "leg"}},
          {"upperleg", {"upper", "leg"}},
          {"lowerleg", {"lower", "leg"}},
          {"lowleg", {"lower", "leg"}},
          {"toebase", {"toe"}},
          {"upperchest", {"upper", "chest"}},
          {"lowerback", {"lower", "back"}},
          {"headtop", {"head", "top"}},
          {"lefthand", {"left", "hand"}},
          {"righthand", {"right", "hand"}},
  };
  static const std::vector<std::string_view> kIgnored = {
      "j", "bip", "def", "org", "mch",   "mixamorig", "jnt", "bone",
      "b", "c",   "sk",  "bn",  "joint", "base",      "node"};
  static const std::vector<std::string_view> kExcluded = {
      "end",   "top",  "nub",    "site",   "tip",    "twist",      "roll",
      "ik",    "pole", "target", "ctrl",   "helper", "corrective", "adjust",
      "share", "null", "dummy",  "socket", "attach", "weapon",     "prop"};

  Words out;
  for (std::string word : raw) {
    std::transform(word.begin(), word.end(), word.begin(),
                   [](unsigned char c) { return std::tolower(c); });
    if (std::isdigit(static_cast<unsigned char>(word.front()))) {
      out.number = std::stoi(word);
      continue;
    }
    if (word == "left" || word == "l" || word == "lft") {
      out.side = -1;
      continue;
    }
    if (word == "right" || word == "r" || word == "rgt") {
      out.side = 1;
      continue;
    }
    if (std::find(kExcluded.begin(), kExcluded.end(), word) != kExcluded.end())
      out.excluded = true;
    if (std::find(kIgnored.begin(), kIgnored.end(), word) != kIgnored.end())
      continue;
    bool split = false;
    for (const auto &[compound, parts] : kCompounds)
      if (word == compound) {
        for (const auto &part : parts) {
          if (part == "left")
            out.side = -1;
          else if (part == "right")
            out.side = 1;
          else
            out.words.push_back(part);
        }
        split = true;
        break;
      }
    if (!split)
      out.words.push_back(std::move(word));
  }
  return out;
}

enum class Spineish { No, Generic, Chest, UpperChest };

struct Reading {
  std::optional<Bone> bone;
  Spineish spine = Spineish::No;
};

Reading read(const Words &w) {
  Reading r;
  if (w.excluded || w.words.empty())
    return r;
  const bool sided = w.side != 0;
  const bool right = w.side > 0;
  const auto m = [&](Bone left) { return mirrored(left, right); };

  // Fingers, before the hand they are named after ("LeftHandIndex1").
  struct Finger {
    std::string_view a, b;
    Bone first;
  };
  static const Finger kFingers[] = {
      {"thumb", "thumb", Bone::LeftThumbMetacarpal},
      {"index", "pointer", Bone::LeftIndexProximal},
      {"middle", "mid", Bone::LeftMiddleProximal},
      {"ring", "ring", Bone::LeftRingProximal},
      {"pinky", "little", Bone::LeftLittleProximal},
  };
  for (const Finger &finger : kFingers) {
    if (!w.any(finger.a, finger.b) &&
        !(finger.first == Bone::LeftLittleProximal && w.has("pinkie")))
      continue;
    if (!sided)
      return r;
    int segment = w.number < 0 ? 1 : w.number;
    if (w.has("metacarpal"))
      segment = finger.first == Bone::LeftThumbMetacarpal ? 1 : 0;
    else if (w.has("proximal"))
      segment = finger.first == Bone::LeftThumbMetacarpal ? 2 : 1;
    else if (w.has("intermediate"))
      segment = 2;
    else if (w.has("distal"))
      segment = 3;
    if (segment < 1 || segment > 3)
      return r;
    r.bone = m(bone(index(finger.first) + segment - 1));
    return r;
  }
  if (w.has("finger"))
    return r; // CMU's LeftFingerBase: a palm, not a finger

  if (w.has("eye"))
    return sided ? Reading{m(Bone::LeftEye)} : r;
  if (w.has("jaw"))
    return Reading{Bone::Jaw};
  if (w.has("head"))
    return sided ? r : Reading{Bone::Head};
  if (w.has("neck"))
    return sided ? r : Reading{Bone::Neck};

  if (sided) {
    if (w.any("shoulder", "clavicle", "clav", "collar"))
      return Reading{m(Bone::LeftShoulder)};
    if (w.any("shldr", "humerus") ||
        (w.has("arm") && !w.any("fore", "lower", "low")))
      return Reading{m(Bone::LeftUpperArm)};
    if (w.has("arm") || w.any("elbow", "radius", "ulna"))
      return Reading{m(Bone::LeftLowerArm)};
    if (w.any("hand", "wrist", "palm"))
      return Reading{m(Bone::LeftHand)};
    if (w.any("toe", "toes", "ball"))
      return Reading{m(Bone::LeftToes)};
    if (w.any("foot", "ankle"))
      return Reading{m(Bone::LeftFoot)};
    if (w.any("thigh", "femur") || (w.has("leg") && w.any("upper", "up")))
      return Reading{m(Bone::LeftUpperLeg)};
    if (w.any("calf", "shin", "knee", "crus") || w.has("leg"))
      return Reading{m(Bone::LeftLowerLeg)};
    return r; // CMU's LHipJoint and the like
  }

  if (w.any("hips", "hip", "pelvis"))
    return Reading{Bone::Hips};
  if (w.has("chest"))
    return {std::nullopt,
            w.has("upper") ? Spineish::UpperChest : Spineish::Chest};
  if (w.any("spine", "abdomen", "abdomen2", "torso", "back", "waist", "belly",
            "ribs", "ribcage"))
    return {std::nullopt, Spineish::Generic};
  return r;
}

} // namespace

std::string_view phHumanoidBoneName(PhHumanoidBone b) {
  return index(b) < kNames.size() ? kNames[index(b)] : std::string_view{};
}

namespace {

bool sameName(std::string_view a, std::string_view b) {
  return a.size() == b.size() &&
         std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
           return std::tolower(static_cast<unsigned char>(x)) ==
                  std::tolower(static_cast<unsigned char>(y));
         });
}

} // namespace

std::optional<PhHumanoidBone> phHumanoidBoneFromName(std::string_view name) {
  for (size_t i = 0; i < kNames.size(); ++i)
    if (sameName(kNames[i], name))
      return bone(i);
  return std::nullopt;
}

std::optional<PhHumanoidBone>
phHumanoidBoneFromUnityName(std::string_view name) {
  const auto is = [&](std::string_view known) { return sameName(known, name); };
  if (is("leftThumbMetacarpal") || is("rightThumbMetacarpal"))
    return std::nullopt; // Unity has no such bone
  if (is("leftThumbProximal"))
    return Bone::LeftThumbMetacarpal;
  if (is("rightThumbProximal"))
    return Bone::RightThumbMetacarpal;
  if (is("leftThumbIntermediate"))
    return Bone::LeftThumbProximal;
  if (is("rightThumbIntermediate"))
    return Bone::RightThumbProximal;
  return phHumanoidBoneFromName(name);
}

PhHumanoidBone phHumanoidParent(PhHumanoidBone b) {
  if (b == Bone::Hips || index(b) >= kPhHumanoidBoneCount)
    return Bone::Count;
  for (size_t i = 0; i < kPhHumanoidBoneCount; ++i)
    for (Bone child : pointsAt(bone(i)))
      if (child == b && pointsAt(bone(i)).front() == b)
        return bone(i);
  switch (b) {
  case Bone::LeftEye:
  case Bone::RightEye:
  case Bone::Jaw:
    return Bone::Head;
  case Bone::LeftUpperLeg:
  case Bone::RightUpperLeg:
    return Bone::Hips;
  case Bone::LeftShoulder:
  case Bone::RightShoulder:
    return Bone::UpperChest;
  default:
    break;
  }
  // A finger's first bone hangs from the hand.
  const size_t first = index(Bone::LeftThumbMetacarpal);
  if (index(b) >= first)
    return (index(b) - first) / 15 == 0 ? Bone::LeftHand : Bone::RightHand;
  return Bone::Count;
}

std::array<int, kPhHumanoidBoneCount>
phGuessHumanoidBones(std::span<const PhHumanoidJointName> joints) {
  std::array<int, kPhHumanoidBoneCount> found;
  found.fill(-1);
  const int count = static_cast<int>(joints.size());
  const auto parentOf = [&](int j) {
    const int p = joints[j].parent;
    return p >= 0 && p < count && p != j ? p : -1;
  };
  std::vector<int> depth(count, 0);
  for (int j = 0; j < count; ++j) {
    int d = 0;
    for (int p = parentOf(j); p >= 0 && d <= count; p = parentOf(p))
      ++d;
    depth[j] = d;
  }
  const auto below = [&](int j, int ancestor) {
    if (ancestor < 0)
      return true;
    int guard = 0;
    for (int p = parentOf(j); p >= 0 && guard++ <= count; p = parentOf(p))
      if (p == ancestor)
        return true;
    return false;
  };

  std::vector<Reading> readings(count);
  for (int j = 0; j < count; ++j)
    readings[j] = read(wordsOf(joints[j].name));

  // The nearest bone above `b` that has been found, to look below.
  const auto anchorOf = [&](Bone b) {
    for (Bone p = phHumanoidParent(b); p != Bone::Count;
         p = phHumanoidParent(p))
      if (found[index(p)] >= 0)
        return found[index(p)];
    return -1;
  };
  const auto take = [&](Bone b) {
    const int anchor = anchorOf(b);
    int best = -1;
    for (int j = 0; j < count; ++j)
      if (readings[j].bone == b && below(j, anchor) &&
          (best < 0 || depth[j] < depth[best]))
        best = j;
    found[index(b)] = best;
  };

  take(Bone::Hips);
  if (found[index(Bone::Hips)] < 0) {
    // Unnamed hips: where the legs meet.
    int left = -1, right = -1;
    for (int j = 0; j < count; ++j) {
      if (readings[j].bone == Bone::LeftUpperLeg &&
          (left < 0 || depth[j] < depth[left]))
        left = j;
      if (readings[j].bone == Bone::RightUpperLeg &&
          (right < 0 || depth[j] < depth[right]))
        right = j;
    }
    for (int p = left >= 0 ? parentOf(left) : -1; p >= 0; p = parentOf(p))
      if (right >= 0 && below(right, p)) {
        found[index(Bone::Hips)] = p;
        break;
      }
  }
  const int hips = found[index(Bone::Hips)];

  // The spine: what lies between the hips and the neck (or the head, or where
  // the arms meet).
  for (Bone b : {Bone::Neck, Bone::Head}) {
    int best = -1;
    for (int j = 0; j < count; ++j)
      if (readings[j].bone == b && below(j, hips) &&
          (best < 0 || depth[j] < depth[best]))
        best = j;
    if (best >= 0 && b == Bone::Neck) {
      found[index(Bone::Neck)] = best;
      break;
    }
    if (best >= 0)
      found[index(Bone::Neck)] = -2 - best; // the head, as a top only
  }
  int top = found[index(Bone::Neck)];
  if (top <= -2) {
    top = -2 - top;
    found[index(Bone::Neck)] = -1;
  }
  if (top >= 0) {
    std::vector<int> chain; // bottom to top
    for (int p = parentOf(top); p >= 0 && p != hips; p = parentOf(p))
      chain.insert(chain.begin(), p);
    std::vector<int> generic;
    for (int j : chain) {
      switch (readings[j].spine) {
      case Spineish::Chest:
        if (found[index(Bone::Chest)] < 0)
          found[index(Bone::Chest)] = j;
        break;
      case Spineish::UpperChest:
        if (found[index(Bone::UpperChest)] < 0)
          found[index(Bone::UpperChest)] = j;
        break;
      case Spineish::Generic:
        generic.push_back(j);
        break;
      case Spineish::No:
        break;
      }
    }
    // Generic bones below a named chest are the spine; above it, nothing.
    if (found[index(Bone::Chest)] >= 0)
      std::erase_if(generic,
                    [&](int j) { return below(j, found[index(Bone::Chest)]); });
    if (!generic.empty())
      found[index(Bone::Spine)] = generic.front();
    if (found[index(Bone::Chest)] < 0 && generic.size() >= 2)
      found[index(Bone::Chest)] = generic[1];
    if (found[index(Bone::UpperChest)] < 0 && generic.size() >= 3)
      found[index(Bone::UpperChest)] = generic.back();
  }

  // The rest, each below the bone it hangs from.
  for (size_t i = 0; i < kPhHumanoidBoneCount; ++i) {
    const Bone b = bone(i);
    if (b == Bone::Hips || b == Bone::Spine || b == Bone::Chest ||
        b == Bone::UpperChest || found[i] >= 0)
      continue;
    take(b);
  }
  return found;
}

void phHumanoidSwingFromPositions(PhHumanoidPose &pose) {
  // The pair across a bone, for the ones a point's direction alone does not
  // turn about their length: the hips (by the legs) and the trunk (by the
  // arms) -- or a figure turning round would not turn -- the head (by the
  // eyes) and the hands (by the knuckles of the index and little fingers).
  const auto across = [](Bone b) -> std::vector<std::pair<Bone, Bone>> {
    if (b == Bone::Hips)
      return {{Bone::LeftUpperLeg, Bone::RightUpperLeg}};
    if (b == Bone::Spine || b == Bone::Chest || b == Bone::UpperChest ||
        b == Bone::Neck)
      return {{Bone::LeftUpperArm, Bone::RightUpperArm},
              {Bone::LeftShoulder, Bone::RightShoulder}};
    if (b == Bone::Head)
      return {{Bone::LeftEye, Bone::RightEye}};
    for (bool right : {false, true})
      if (b == mirrored(Bone::LeftHand, right))
        return {{mirrored(Bone::LeftIndexProximal, right),
                 mirrored(Bone::LeftLittleProximal, right)}};
    return {};
  };
  // What a bone points at: as for retargeting, and the head at an eye -- not
  // along its length, but where it looks is what turns it.
  const auto aimedAt = [](Bone b) {
    return b == Bone::Head ? std::vector<Bone>{Bone::LeftEye, Bone::RightEye}
                           : pointsAt(b);
  };
  // Columns: along, across, and the third.
  const auto frameOf = [](const Vec3 &along,
                          const Vec3 &side) -> std::optional<Eigen::Matrix3d> {
    if (along.squaredNorm() < 1e-12)
      return std::nullopt;
    const Vec3 y = along.normalized();
    Vec3 x = side - side.dot(y) * y;
    if (x.squaredNorm() < 1e-12)
      return std::nullopt;
    x.normalize();
    Eigen::Matrix3d m;
    m.col(0) = x;
    m.col(1) = y;
    m.col(2) = x.cross(y);
    return m;
  };
  for (size_t i = 0; i < kPhHumanoidBoneCount; ++i) {
    PhHumanoidBonePose &b = pose.bones[i];
    if (!b.present || b.hasRotation)
      continue;
    const Quat rest = b.rest.rotation.toEigen();
    std::optional<Quat> swing;
    bool aimable = false; // some child to aim at is in the skeleton
    for (Bone child : aimedAt(bone(i))) {
      const PhHumanoidBonePose &c = pose[child];
      aimable = aimable || c.present;
      // From where it is to where its child is: its own point lost, neither.
      if (!c.present || c.confidence <= 0.0f || b.confidence <= 0.0f)
        continue;
      const Vec3 from = c.rest.position.toEigen() - b.rest.position.toEigen();
      const Vec3 to = c.now.position.toEigen() - b.now.position.toEigen();
      if (from.squaredNorm() > 1e-12 && to.squaredNorm() > 1e-12) {
        swing = Quat::FromTwoVectors(from, to);
        for (auto [l, r] : across(bone(i))) {
          if (!pose.has(l) || !pose.has(r) || pose[l].confidence <= 0.0f ||
              pose[r].confidence <= 0.0f)
            continue;
          const auto restFrame =
              frameOf(from, pose[r].rest.position.toEigen() -
                                pose[l].rest.position.toEigen());
          const auto nowFrame = frameOf(to, pose[r].now.position.toEigen() -
                                                pose[l].now.position.toEigen());
          if (restFrame && nowFrame)
            swing = Quat(Eigen::Matrix3d(*nowFrame * restFrame->transpose()));
          break;
        }
      }
      break;
    }
    if (!swing && aimable) {
      // Where it points is not known; the pair across it may still say how
      // it turned about the rest (a trunk whose hips are out of view, the
      // shoulders in it: it turns and tips with them, but does not lean).
      for (auto [l, r] : across(bone(i))) {
        if (!pose.has(l) || !pose.has(r) || pose[l].confidence <= 0.0f ||
            pose[r].confidence <= 0.0f)
          continue;
        const Vec3 from =
            pose[r].rest.position.toEigen() - pose[l].rest.position.toEigen();
        const Vec3 to =
            pose[r].now.position.toEigen() - pose[l].now.position.toEigen();
        if (from.squaredNorm() > 1e-12 && to.squaredNorm() > 1e-12) {
          swing = Quat::FromTwoVectors(from, to);
          b.confidence = std::min(pose[l].confidence, pose[r].confidence);
        }
        break;
      }
      // Otherwise it is lost too (a forearm whose wrist went out of view),
      // not turned as its parent is.
      if (!swing)
        b.confidence = 0.0f;
    }
    if (!swing) {
      swing = Quat::Identity();
      for (Bone p = phHumanoidParent(bone(i)); p != Bone::Count;
           p = phHumanoidParent(p))
        if (pose.has(p)) {
          swing = pose[p].now.rotation.toEigen() *
                  pose[p].rest.rotation.toEigen().inverse();
          break;
        }
    }
    b.now.rotation = PhQuaterniond((*swing * rest).normalized());
    b.hasRotation = true;
  }
}

namespace {

// Which way a figure stands at rest: right (from its left limbs to its right),
// up (hips to head) and forward, as columns. Nullopt when its limbs do not say.
std::optional<Eigen::Matrix3d> standing(const PhHumanoidPose &pose) {
  const auto at = [&](Bone b) { return pose[b].rest.position.toEigen(); };
  std::optional<Vec3> right;
  for (auto [l, r] : {std::pair{Bone::LeftUpperLeg, Bone::RightUpperLeg},
                      std::pair{Bone::LeftUpperArm, Bone::RightUpperArm},
                      std::pair{Bone::LeftShoulder, Bone::RightShoulder}})
    if (pose.has(l) && pose.has(r) && (at(r) - at(l)).squaredNorm() > 1e-12) {
      right = (at(r) - at(l)).normalized();
      break;
    }
  if (!right || !pose.has(Bone::Hips))
    return std::nullopt;
  Vec3 up = Vec3::UnitY();
  for (Bone b :
       {Bone::Head, Bone::Neck, Bone::UpperChest, Bone::Chest, Bone::Spine})
    if (pose.has(b) && (at(b) - at(Bone::Hips)).squaredNorm() > 1e-12) {
      up = at(b) - at(Bone::Hips);
      break;
    }
  up -= right->dot(up) * *right;
  if (up.squaredNorm() < 1e-12)
    return std::nullopt;
  up.normalize();
  Eigen::Matrix3d frame;
  frame.col(0) = *right;
  frame.col(1) = up;
  frame.col(2) = right->cross(up);
  return frame;
}

// From the hips down to the lowest foot along `up`, at rest; else from the
// hips up to the head.
double legLength(const PhHumanoidPose &pose, const Vec3 &up) {
  if (!pose.has(Bone::Hips))
    return 0.0;
  const Vec3 hips = pose[Bone::Hips].rest.position.toEigen();
  double length = 0.0;
  for (Bone b : {Bone::LeftFoot, Bone::RightFoot, Bone::LeftToes,
                 Bone::RightToes, Bone::LeftLowerLeg, Bone::RightLowerLeg})
    if (pose.has(b))
      length = std::max(length, up.dot(hips - pose[b].rest.position.toEigen()));
  if (length > 1e-9)
    return length;
  for (Bone b : {Bone::Head, Bone::Neck})
    if (pose.has(b))
      return up.dot(pose[b].rest.position.toEigen() - hips);
  return 0.0;
}

constexpr std::array<std::array<Bone, 3>, 2> kArms = {
    std::array{Bone::LeftUpperArm, Bone::LeftLowerArm, Bone::LeftHand},
    std::array{Bone::RightUpperArm, Bone::RightLowerArm, Bone::RightHand}};

// From the middle of the shoulders to a hand held out, at rest: half the
// shoulders' width and an arm, the two sides' average. 0 when it has no arms.
double armReach(const PhHumanoidPose &pose) {
  if (!pose.has(Bone::LeftUpperArm) || !pose.has(Bone::RightUpperArm))
    return 0.0;
  const auto at = [&](Bone b) { return pose[b].rest.position.toEigen(); };
  const Vec3 middle = 0.5 * (at(Bone::LeftUpperArm) + at(Bone::RightUpperArm));
  double sum = 0.0;
  int sides = 0;
  for (const auto &[upper, lower, hand] : kArms)
    if (pose.has(lower) && pose.has(hand)) {
      sum += (at(upper) - middle).norm() + (at(lower) - at(upper)).norm() +
             (at(hand) - at(lower)).norm();
      ++sides;
    }
  return sides ? sum / sides : 0.0;
}

// The angle `q` turns about `axis` (unit), its swing about others left out.
double twistAbout(Quat q, const Vec3 &axis) {
  if (q.w() < 0.0)
    q.coeffs() = -q.coeffs();
  return 2.0 * std::atan2(q.vec().dot(axis), q.w());
}

} // namespace

PhHumanoidRetarget
phRetargetHumanoid(const PhHumanoidPose &sourceIn, const PhHumanoidPose &target,
                   const PhHumanoidRetargetOptions &options) {
  PhHumanoidPose source = sourceIn;
  phHumanoidSwingFromPositions(source);

  // The source turned to stand as the target stands.
  const auto sourceFrame = standing(source);
  const auto targetFrame = standing(target);
  const Eigen::Matrix3d m =
      sourceFrame && targetFrame
          ? Eigen::Matrix3d(*targetFrame * sourceFrame->transpose())
          : Eigen::Matrix3d::Identity();
  const Quat turn(m);
  const Vec3 sourceUp = sourceFrame ? Vec3(sourceFrame->col(1)) : Vec3::UnitY();
  const Vec3 targetUp = targetFrame ? Vec3(targetFrame->col(1)) : Vec3::UnitY();

  const auto sourceRest = [&](Bone b) {
    return Quat(turn * source[b].rest.rotation.toEigen());
  };
  const auto sourceNow = [&](Bone b) {
    return Quat(turn * source[b].now.rotation.toEigen());
  };

  PhHumanoidRetarget out;
  // What turns a target bone to point where the source's points at rest.
  std::array<Quat, kPhHumanoidBoneCount> align;
  for (size_t i = 0; i < kPhHumanoidBoneCount; ++i) {
    const Bone b = bone(i);
    align[i] = Quat::Identity();
    bool own = false;
    if (target.has(b) && source.has(b))
      for (Bone child : pointsAt(b)) {
        if (!target.has(child) || !source.has(child))
          continue;
        const Vec3 t = target[child].rest.position.toEigen() -
                       target[b].rest.position.toEigen();
        const Vec3 s = turn * (source[child].rest.position.toEigen() -
                               source[b].rest.position.toEigen());
        if (t.squaredNorm() > 1e-12 && s.squaredNorm() > 1e-12) {
          align[i] = Quat::FromTwoVectors(t, s);
          own = true;
        }
        break;
      }
    if (!own)
      for (Bone p = phHumanoidParent(b); p != Bone::Count;
           p = phHumanoidParent(p))
        if (target.has(p) && source.has(p)) {
          align[i] = align[index(p)];
          break;
        }

    if (!target.has(b) || !source.has(b) || source[b].confidence <= 0.0f)
      continue;
    const Quat rotation = sourceNow(b) * sourceRest(b).inverse() * align[i] *
                          target[b].rest.rotation.toEigen();
    out.rotations[i] = PhQuaterniond(rotation.normalized());
  }

  // The forearm takes its share of the whole roll about its length; turning
  // about its own length it leaves the hand where it was, and the hand keeps
  // its turn. Turns from rest, so the axis is the forearm's at rest.
  const double share = std::clamp(options.forearmTwist, 0.0, 1.0);
  const auto turnOf = [&](Bone b) {
    const Quat now = out.rotations[index(b)]
                         ? out.rotations[index(b)]->toEigen()
                         : target[b].now.rotation.toEigen();
    return Quat(now * target[b].rest.rotation.toEigen().inverse());
  };
  for (const auto &[upper, lower, hand] : kArms) {
    if (!out.rotations[index(lower)] || !out.rotations[index(hand)] ||
        !target.has(upper))
      continue;
    const Vec3 along = target[hand].rest.position.toEigen() -
                       target[lower].rest.position.toEigen();
    if (along.squaredNorm() < 1e-12)
      continue;
    const Vec3 axis = along.normalized();
    const Quat upperTurn = turnOf(upper);
    const Quat lowerTurn = turnOf(lower);
    const double forearm = twistAbout(upperTurn.inverse() * lowerTurn, axis);
    const double wrist = twistAbout(lowerTurn.inverse() * turnOf(hand), axis);
    const Quat shared =
        lowerTurn *
        Quat(Eigen::AngleAxisd(share * (forearm + wrist) - forearm, axis));
    out.rotations[index(lower)] = PhQuaterniond(
        Quat(shared * target[lower].rest.rotation.toEigen()).normalized());
  }

  out.up = PhVector3d(targetUp);
  if (options.translateHips && target.has(Bone::Hips) &&
      source.has(Bone::Hips)) {
    const double sourceLegs = legLength(source, sourceUp);
    const double targetLegs = legLength(target, targetUp);
    out.scale =
        sourceLegs > 1e-9 && targetLegs > 1e-9 ? targetLegs / sourceLegs : 1.0;
    const Vec3 targetRest = target[Bone::Hips].rest.position.toEigen();
    const Vec3 restAcross = targetRest - targetUp.dot(targetRest) * targetUp;
    // Across the floor, as far from where a point stood at rest.
    const auto acrossFrom = [&](const Vec3 &now, const Vec3 &rest) {
      const Vec3 moved =
          turn * (now - rest) * (options.scaleTravel ? out.scale : 1.0);
      return Vec3(restAcross + moved - targetUp.dot(moved) * targetUp);
    };
    // Height above the frame's floor as the source has it, scaled.
    if (source[Bone::Hips].confidence > 0.0f) {
      const Vec3 now = source[Bone::Hips].now.position.toEigen();
      out.hipsPosition = PhVector3d(
          Vec3(acrossFrom(now, source[Bone::Hips].rest.position.toEigen()) +
               targetUp * (out.scale * sourceUp.dot(now))));
    }
    // Where the points are, as measured (a neck whose head is lost is still
    // where it is).
    const auto seen = [&](Bone b) {
      return sourceIn.has(b) && sourceIn[b].confidence > 0.0f;
    };
    if (seen(Bone::Neck))
      out.hipsFromNeck =
          PhVector3d(acrossFrom(source[Bone::Neck].now.position.toEigen(),
                                source[Bone::Neck].rest.position.toEigen()));
    else if (seen(Bone::LeftUpperArm) && seen(Bone::RightUpperArm)) {
      const auto middle = [&](PhKinematicPose PhHumanoidBonePose::*when) {
        return Vec3(0.5 *
                    ((source[Bone::LeftUpperArm].*when).position.toEigen() +
                     (source[Bone::RightUpperArm].*when).position.toEigen()));
      };
      out.hipsFromNeck = PhVector3d(acrossFrom(
          middle(&PhHumanoidBonePose::now), middle(&PhHumanoidBonePose::rest)));
    }
  }

  const double sourceReach = armReach(source);
  const double targetReach = armReach(target);
  // Where the points are, as measured: a hand whose turn is not known (its
  // knuckles lost) is still where it is.
  const auto tracked = [&](Bone b) {
    return sourceIn.has(b) && sourceIn[b].confidence > 0.0f;
  };
  if (sourceReach > 1e-9 && targetReach > 1e-9 && tracked(Bone::LeftUpperArm) &&
      tracked(Bone::RightUpperArm)) {
    const Vec3 middle =
        0.5 * (source[Bone::LeftUpperArm].now.position.toEigen() +
               source[Bone::RightUpperArm].now.position.toEigen());
    for (size_t side = 0; side < kArms.size(); ++side) {
      const auto &[upper, lower, hand] = kArms[side];
      // The elbow need not be seen: the hand says where the arm reaches.
      if (!tracked(hand) || !target.has(upper) || !target.has(lower) ||
          !target.has(hand))
        continue;
      out.handReach[side] = PhVector3d(
          Vec3(turn * (source[hand].now.position.toEigen() - middle) *
               (targetReach / sourceReach)));
    }
  }
  return out;
}

PH_REGISTRATION {
  auto bones = PhEnum<PhHumanoidBone>("HumanoidBone").module("Kinematics");
  for (size_t i = 0; i < kPhHumanoidBoneCount; ++i) {
    std::string name(kNames[i]);
    name.front() = static_cast<char>(std::toupper(name.front()));
    bones.value(name, bone(i));
  }
}
