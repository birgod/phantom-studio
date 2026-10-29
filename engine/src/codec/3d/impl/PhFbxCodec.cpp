#include "impl/PhFbxCodec.hpp"
#include "PhCodecs.hpp"
#include "PhFilePath.hpp"
#include <PhReflection.hpp>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <unordered_map>
#include <vector>

#include <ufbx.h>

namespace {

std::string fallbackMeshName(const std::string &filepath) {
  auto name = PhFilePath::toUtf8(PhFilePath::fromUtf8(filepath).stem());
  return name.empty() ? filepath : name;
}

std::string toString(ufbx_string value) {
  if (!value.data || value.length == 0) {
    return {};
  }
  return std::string(value.data, value.length);
}

std::string fallbackTextureName(ufbx_string filename) {
  auto filenameText = toString(filename);
  auto name = PhFilePath::toUtf8(PhFilePath::fromUtf8(filenameText).stem());
  return name.empty() ? filenameText : name;
}

std::string sourceMeshName(const ufbx_node &node, const ufbx_mesh &mesh,
                           const std::string &filepath) {
  auto name = toString(node.name);
  if (!name.empty()) {
    return name;
  }

  name = toString(mesh.name);
  return name.empty() ? fallbackMeshName(filepath) : name;
}

std::string sourceTextureName(const ufbx_texture &texture) {
  auto name = toString(texture.name);
  if (!name.empty()) {
    return name;
  }
  return fallbackTextureName(texture.filename);
}

// Decode an embedded texture into the result's shared table, once per source
// texture. Only embedded content is reachable here -- a texture the file only
// names a path for has no pixels to take.
int takeTexture(const ufbx_material_map &map, Ph3dDecodeResult &out,
                std::unordered_map<const ufbx_texture *, int> &seen) {
  const ufbx_texture *texture = map.texture;
  if (!texture || !map.texture_enabled)
    return -1;
  if (auto it = seen.find(texture); it != seen.end())
    return it->second;

  // Embedded content when the file carries the pixels, the referenced file
  // otherwise. FBX usually points at a texture on disk rather than embedding
  // it, so handling only the embedded case drops the common one.
  std::vector<uint8_t> fileBytes;
  const uint8_t *bytes =
      reinterpret_cast<const uint8_t *>(texture->content.data);
  size_t size = texture->content.size;
  if (size == 0) {
    const std::string path = toString(texture->absolute_filename.length > 0
                                          ? texture->absolute_filename
                                          : texture->filename);
    if (path.empty())
      return -1;
    std::ifstream file(PhFilePath::fromUtf8(path), std::ios::binary);
    if (!file)
      return -1;
    fileBytes.assign(std::istreambuf_iterator<char>(file),
                     std::istreambuf_iterator<char>());
    if (fileBytes.empty())
      return -1;
    bytes = fileBytes.data();
    size = fileBytes.size();
  }

  constexpr size_t headerBytes = 16;
  const auto headerSize = std::min(size, headerBytes);
  auto *codec = PhImageCodecs().findIf([&](const PhImageCodecInterface &c) {
    return c.canDecode(bytes, headerSize, nullptr);
  });
  if (!codec)
    return -1;

  PhImageDecodeResult decoded;
  if (!codec->decode(bytes, size, decoded))
    return -1;

  Ph3dDecodeTexture entry;
  entry.name = sourceTextureName(*texture);
  entry.width = decoded.width;
  entry.height = decoded.height;
  entry.channels = decoded.channels;
  entry.data = std::move(decoded.data);
  entry.wrapU = texture->wrap_u == UFBX_WRAP_CLAMP ? PhTextureWrap::ClampToEdge
                                                   : PhTextureWrap::Repeat;
  entry.wrapV = texture->wrap_v == UFBX_WRAP_CLAMP ? PhTextureWrap::ClampToEdge
                                                   : PhTextureWrap::Repeat;

  const int index = static_cast<int>(out.textures.size());
  out.textures.push_back(std::move(entry));
  seen.emplace(texture, index);
  return index;
}

float mapReal(const ufbx_material_map &map, float fallback) {
  return map.has_value ? static_cast<float>(map.value_real) : fallback;
}

PhColor mapColor(const ufbx_material_map &map, const PhColor &fallback) {
  if (!map.has_value)
    return fallback;
  return PhColor(static_cast<float>(map.value_vec3.x),
                 static_cast<float>(map.value_vec3.y),
                 static_cast<float>(map.value_vec3.z), 1.0f);
}

// ufbx has already done the hard part: whatever the file was authored with --
// Phong, Lambert, Standard Surface, Principled BSDF -- arrives normalised onto
// one PBR parameter set. That set is very nearly OpenPBR's, so this is a
// transcription rather than a conversion.
Ph3dDecodeMaterial
translateMaterial(const ufbx_material &material, Ph3dDecodeResult &out,
                  std::unordered_map<const ufbx_texture *, int> &seen) {
  const ufbx_material_pbr_maps &pbr = material.pbr;
  Ph3dDecodeMaterial result;
  result.name = toString(material.name);

  // base_factor scales the base colour. OpenPBR's base_weight is not
  // implemented, so it is folded in here rather than dropped -- a material
  // authored at half weight should not arrive at full.
  const float baseFactor = mapReal(pbr.base_factor, 1.0f);
  const PhColor base =
      mapColor(pbr.base_color, PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  const float opacity = mapReal(pbr.opacity, 1.0f);
  result.baseColor = PhColor(base.r * baseFactor, base.g * baseFactor,
                             base.b * baseFactor, opacity);

  result.baseMetalness = mapReal(pbr.metalness, 0.0f);
  result.baseDiffuseRoughness = mapReal(pbr.diffuse_roughness, 0.0f);
  result.specularRoughness = mapReal(pbr.roughness, 0.5f);
  result.specularWeight = mapReal(pbr.specular_factor, 1.0f);
  result.specularIor = mapReal(pbr.specular_ior, 1.5f);
  result.specularColor =
      mapColor(pbr.specular_color, PhColor(1.0f, 1.0f, 1.0f, 1.0f));

  result.coatWeight = mapReal(pbr.coat_factor, 0.0f);
  result.coatRoughness = mapReal(pbr.coat_roughness, 0.1f);
  result.coatIor = mapReal(pbr.coat_ior, 1.5f);

  result.emissionColor =
      mapColor(pbr.emission_color, PhColor(0.0f, 0.0f, 0.0f, 1.0f));
  const bool emits = result.emissionColor.r > 0.0f ||
                     result.emissionColor.g > 0.0f ||
                     result.emissionColor.b > 0.0f;
  result.emissionLuminance = emits ? mapReal(pbr.emission_factor, 1.0f) : 0.0f;

  result.geometryOcclusion = mapReal(pbr.ambient_occlusion, 1.0f);

  result.doubleSided = material.features.double_sided.enabled;
  result.transparent = opacity < 1.0f || pbr.opacity.texture != nullptr;

  result.baseColorMap = takeTexture(pbr.base_color, out, seen);
  result.normalMap = takeTexture(pbr.normal_map, out, seen);
  result.geometryOcclusionMap = takeTexture(pbr.ambient_occlusion, out, seen);
  result.emissionColorMap = takeTexture(pbr.emission_color, out, seen);
  // FBX carries metalness and roughness as separate maps; the engine samples
  // one texture with roughness in G and metalness in B (glTF's packing). Only
  // a source that already packs them that way can be used as is, which is the
  // case when both point at the same image.
  if (pbr.metalness.texture && pbr.metalness.texture == pbr.roughness.texture)
    result.metalnessRoughnessMap = takeTexture(pbr.metalness, out, seen);

  return result;
}

} // namespace

const char *PhFbxCodec::name() const { return "fbx"; }

const std::vector<std::string> &PhFbxCodec::extensions() const {
  static const std::vector<std::string> extensions{"fbx", "obj"};
  return extensions;
}

bool PhFbxCodec::decode(const std::string &filepath, Ph3dDecodeResult &out,
                        const Ph3dDecodeParams &params) const {
  ufbx_load_opts opts = {};
  // OBJ keeps its materials in a sidecar .mtl, and ufbx will not open it
  // unless asked. Without this an OBJ's materials arrive named and otherwise
  // empty -- which looks like the importer ignoring the file's materials,
  // because it is. A project's own model files are trusted here, the way its
  // scripts are; a missing sidecar must not fail the whole load.
  opts.load_external_files = true;
  opts.ignore_missing_external_files = true;
  // Whatever axes and units the file was saved in, into right handed, Y up and
  // metres; ph3dMirrorDepth takes it the rest of the way. The rotation lands
  // in the node transforms, which are baked into the vertices below. OBJ says
  // nothing about either, so it is read as already being there unless the
  // caller knows better (Ph3dDecodeParams).
  opts.target_axes = ufbx_axes_right_handed_y_up;
  opts.target_unit_meters = 1.0f;
  opts.space_conversion = UFBX_SPACE_CONVERSION_MODIFY_GEOMETRY;
  opts.obj_axes = ufbx_axes_right_handed_y_up;
  if (const auto it = params.find("upAxis");
      it != params.end() && it->second.toString() == "z")
    opts.obj_axes = ufbx_axes_right_handed_z_up;
  if (const auto it = params.find("unitScale");
      it != params.end() && it->second.toDouble() > 0.0)
    opts.obj_unit_meters = static_cast<ufbx_real>(it->second.toDouble());
  ufbx_error error;
  ufbx_scene *scene = ufbx_load_file(filepath.c_str(), &opts, &error);

  if (!scene)
    return false;

  out.textures.clear();
  out.materials.clear();
  out.primitives.clear();

  // The scene's materials, translated once and shared. A mesh names them; it
  // does not own them.
  std::unordered_map<const ufbx_texture *, int> textureIndices;
  std::unordered_map<const ufbx_material *, int> materialIndices;
  out.materials.reserve(scene->materials.count);
  for (size_t i = 0; i < scene->materials.count; ++i) {
    const ufbx_material *material = scene->materials.data[i];
    if (!material)
      continue;
    materialIndices.emplace(material, static_cast<int>(out.materials.size()));
    out.materials.push_back(translateMaterial(*material, out, textureIndices));
  }

  for (size_t i = 0; i < scene->nodes.count; ++i) {
    ufbx_node *node = scene->nodes.data[i];
    if (!node->mesh) {
      continue;
    }

    ufbx_mesh *fbxMesh = node->mesh;
    const std::string meshName = sourceMeshName(*node, *fbxMesh, filepath);
    const bool needsSmoothNormals = !fbxMesh->vertex_normal.exists;

    // Baked into the vertices: the result has no hierarchy, and without it
    // every part of a model sat at the origin. A mirroring transform turns
    // the winding over, so its triangles are read the other way round.
    const ufbx_matrix &toWorld = node->geometry_to_world;
    const bool mirrored = ufbx_matrix_determinant(&toWorld) < 0.0;
    const ufbx_matrix normalToWorld = ufbx_matrix_for_normals(&toWorld);
    const float normalSign = mirrored ? -1.0f : 1.0f; // undo its flip
    constexpr size_t kForward[3] = {0, 1, 2};
    constexpr size_t kReversed[3] = {0, 2, 1};
    const size_t *corners = mirrored ? kReversed : kForward;

    // One primitive per material. A mesh drawn with three materials is three
    // things to draw, and taking only the first painted the whole model in it.
    // material_parts is defined even when the mesh has no materials at all, so
    // there is no separate path for that.
    for (size_t partIndex = 0; partIndex < fbxMesh->material_parts.count;
         ++partIndex) {
      const ufbx_mesh_part &part = fbxMesh->material_parts.data[partIndex];
      if (part.num_faces == 0)
        continue;

      Ph3dDecodePrimitive primitiveData;
      primitiveData.mesh.name = meshName;
      if (part.index < fbxMesh->materials.count) {
        const ufbx_material *material = fbxMesh->materials.data[part.index];
        if (auto it = materialIndices.find(material);
            it != materialIndices.end())
          primitiveData.material = it->second;
      }

      std::vector<Ph3dDecodeVertex> vertices;
      std::vector<uint32_t> indices;
      std::vector<uint32_t> posIndices;

      for (size_t faceSlot = 0; faceSlot < part.face_indices.count;
           ++faceSlot) {
        ufbx_face face = fbxMesh->faces.data[part.face_indices.data[faceSlot]];
        if (face.num_indices < 3) {
          continue;
        }

        uint32_t maxTris = face.num_indices - 2;
        std::vector<uint32_t> triIndices(maxTris * 3);
        uint32_t numTris = ufbx_triangulate_face(
            triIndices.data(), triIndices.size(), fbxMesh, face);
        if (numTris == 0) {
          continue;
        }

        for (size_t tri = 0; tri < numTris; ++tri) {
          for (size_t vi = 0; vi < 3; ++vi) {
            uint32_t index = triIndices[tri * 3 + corners[vi]];
            Ph3dDecodeVertex v;

            ufbx_vec3 pos = ufbx_transform_position(
                &toWorld, ufbx_get_vertex_vec3(&fbxMesh->vertex_position, index));
            v.position =
                PhVector3f(static_cast<float>(pos.x), static_cast<float>(pos.y),
                           static_cast<float>(pos.z));

            if (!needsSmoothNormals) {
              ufbx_vec3 normal = ufbx_vec3_normalize(ufbx_transform_direction(
                  &normalToWorld,
                  ufbx_get_vertex_vec3(&fbxMesh->vertex_normal, index)));
              v.normal = PhVector3f(static_cast<float>(normal.x),
                                    static_cast<float>(normal.y),
                                    static_cast<float>(normal.z)) *
                         normalSign;
            } else {
              v.normal = PhVector3f(0.0f, 1.0f, 0.0f);
              posIndices.push_back(
                  fbxMesh->vertex_position.indices.data[index]);
            }

            if (fbxMesh->vertex_uv.exists) {
              ufbx_vec2 uv = ufbx_get_vertex_vec2(&fbxMesh->vertex_uv, index);
              // FBX and OBJ count V up from the bottom; the engine, like
              // glTF, down from the top.
              v.texCoord = PhVector2f(static_cast<float>(uv.x),
                                      1.0f - static_cast<float>(uv.y));
            } else {
              v.texCoord = PhVector2f(0.0f, 0.0f);
            }

            if (fbxMesh->vertex_color.exists) {
              ufbx_vec4 color =
                  ufbx_get_vertex_vec4(&fbxMesh->vertex_color, index);
              v.color = PhColor(
                  static_cast<float>(color.x), static_cast<float>(color.y),
                  static_cast<float>(color.z), static_cast<float>(color.w));
            } else {
              // White, not the material's base colour. The shader multiplies
              // vertex colour by the material's, so seeding the vertices with
              // it squared it.
              v.color = PhColor(1.0f, 1.0f, 1.0f, 1.0f);
            }

            indices.push_back(static_cast<uint32_t>(vertices.size()));
            vertices.push_back(v);
          }
        }
      }

      // Compute smooth normals by averaging face normals at shared positions.
      // Only runs when the file has no normal data.
      if (needsSmoothNormals && vertices.size() >= 3) {
        std::unordered_map<uint32_t, std::array<float, 3>> accum;
        for (size_t v = 0; v + 2 < vertices.size(); v += 3) {
          const PhVector3f &p0 = vertices[v].position;
          const PhVector3f &p1 = vertices[v + 1].position;
          const PhVector3f &p2 = vertices[v + 2].position;
          PhVector3f fn = (p1 - p0).cross(p2 - p0);
          float len = fn.length();
          if (len < 1e-7f)
            continue;
          fn = fn / len;
          for (int k = 0; k < 3; ++k) {
            auto &a = accum[posIndices[v + k]];
            a[0] += fn.x();
            a[1] += fn.y();
            a[2] += fn.z();
          }
        }
        for (size_t v = 0; v < vertices.size(); ++v) {
          auto it = accum.find(posIndices[v]);
          if (it == accum.end())
            continue;
          const auto &a = it->second;
          float l = std::sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);
          if (l > 1e-7f)
            vertices[v].normal = PhVector3f(a[0] / l, a[1] / l, a[2] / l);
        }
      }

      if (vertices.empty())
        continue;

      primitiveData.mesh.vertices = std::move(vertices);
      primitiveData.mesh.indices = std::move(indices);
      out.primitives.push_back(std::move(primitiveData));
    }
  }

  ufbx_free_scene(scene);
  ph3dMirrorDepth(out);
  return true;
}

PH_REGISTRATION {
  PhType<PhFbxCodec>("FbxCodec")
      .module("Codec")
      .constructor<>()
      .base_class<Ph3dCodecInterface>();
}
