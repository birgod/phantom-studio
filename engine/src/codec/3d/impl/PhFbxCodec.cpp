#include "impl/PhFbxCodec.hpp"
#include "PhImageCodecRegistry.hpp"
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <string>
#include <unordered_map>
#include <vector>

#include <ufbx.h>

namespace {

std::string fallbackMeshName(const std::string &filepath) {
  auto name = std::filesystem::path(filepath).stem().string();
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
  auto name = std::filesystem::path(filenameText).stem().string();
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

} // namespace

const char *PhFbxCodec::name() const { return "fbx"; }

bool PhFbxCodec::canDecode(const char *ext) const {
  if (!ext) {
    return false;
  }
  std::string e(ext);
  return e == "fbx" || e == "obj";
}

bool PhFbxCodec::decode(const std::string &filepath, Ph3dDecodeResult &out,
                        const Ph3dDecodeParams & /*params*/) const {
  ufbx_load_opts opts = {};
  ufbx_error error;
  ufbx_scene *scene = ufbx_load_file(filepath.c_str(), &opts, &error);

  if (!scene) {
    std::cerr << "PhFbxCodec: failed to load: " << filepath << std::endl;
    std::cerr << "  ufbx error: " << error.description.data << std::endl;
    return false;
  }

  out.primitives.clear();

  for (size_t i = 0; i < scene->nodes.count; ++i) {
    ufbx_node *node = scene->nodes.data[i];
    if (!node->mesh) {
      continue;
    }

    ufbx_mesh *fbxMesh = node->mesh;
    Ph3dDecodePrimitive primitiveData;
    primitiveData.mesh.name = sourceMeshName(*node, *fbxMesh, filepath);

    std::vector<Ph3dDecodeVertex> vertices;
    std::vector<uint32_t> indices;

    const bool needsSmoothNormals = !fbxMesh->vertex_normal.exists;
    std::vector<uint32_t> posIndices; // used only when normals are missing

    for (size_t faceIdx = 0; faceIdx < fbxMesh->num_faces; ++faceIdx) {
      ufbx_face face = fbxMesh->faces.data[faceIdx];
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
          uint32_t index = triIndices[tri * 3 + vi];
          Ph3dDecodeVertex v;

          ufbx_vec3 pos =
              ufbx_get_vertex_vec3(&fbxMesh->vertex_position, index);
          v.position =
              PhVector3f(static_cast<float>(pos.x), static_cast<float>(pos.y),
                         static_cast<float>(pos.z));

          if (!needsSmoothNormals) {
            ufbx_vec3 normal =
                ufbx_get_vertex_vec3(&fbxMesh->vertex_normal, index);
            v.normal = PhVector3f(static_cast<float>(normal.x),
                                  static_cast<float>(normal.y),
                                  static_cast<float>(normal.z));
          } else {
            v.normal =
                PhVector3f(0.0f, 1.0f, 0.0f); // placeholder, replaced below
            posIndices.push_back(fbxMesh->vertex_position.indices.data[index]);
          }

          if (fbxMesh->vertex_uv.exists) {
            ufbx_vec2 uv = ufbx_get_vertex_vec2(&fbxMesh->vertex_uv, index);
            v.texCoord =
                PhVector2f(static_cast<float>(uv.x), static_cast<float>(uv.y));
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
            float r = 1.0f, g = 1.0f, b = 1.0f;
            if (fbxMesh->materials.count > 0 && fbxMesh->materials.data[0]) {
              ufbx_vec3 base =
                  fbxMesh->materials.data[0]->pbr.base_color.value_vec3;
              r = static_cast<float>(base.x);
              g = static_cast<float>(base.y);
              b = static_cast<float>(base.z);
            }
            v.color = PhColor(r, g, b, 1.0f);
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
      for (size_t i = 0; i + 2 < vertices.size(); i += 3) {
        const PhVector3f &p0 = vertices[i].position;
        const PhVector3f &p1 = vertices[i + 1].position;
        const PhVector3f &p2 = vertices[i + 2].position;
        PhVector3f fn = (p1 - p0).cross(p2 - p0);
        float len = fn.length();
        if (len < 1e-7f)
          continue;
        fn = fn / len;
        for (int k = 0; k < 3; ++k) {
          auto &a = accum[posIndices[i + k]];
          a[0] += fn.x();
          a[1] += fn.y();
          a[2] += fn.z();
        }
      }
      for (size_t i = 0; i < vertices.size(); ++i) {
        auto it = accum.find(posIndices[i]);
        if (it == accum.end())
          continue;
        const auto &a = it->second;
        float l = std::sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);
        if (l > 1e-7f)
          vertices[i].normal = PhVector3f(a[0] / l, a[1] / l, a[2] / l);
      }
    }

    if (vertices.empty()) {
      std::cerr << "PhFbxCodec: mesh has no vertices, skipping" << std::endl;
      continue;
    }

    primitiveData.mesh.vertices = std::move(vertices);
    primitiveData.mesh.indices = std::move(indices);

    // Load embedded texture
    if (fbxMesh->materials.count > 0 && fbxMesh->materials.data[0]) {
      ufbx_material *mat = fbxMesh->materials.data[0];
      primitiveData.materialName = toString(mat->name);
      ufbx_texture *tex = mat->pbr.base_color.texture;
      if (tex && tex->content.size > 0) {
        auto *codecServer = PhImageCodecRegistry::instance();
        if (codecServer) {
          constexpr size_t headerBytes = 16;
          auto headerSize = std::min(tex->content.size, headerBytes);
          auto *codec = codecServer->findCodec(
              reinterpret_cast<const uint8_t *>(tex->content.data), headerSize,
              nullptr);
          if (codec) {
            PhImageDecodeResult imgResult;
            if (codec->decode(
                    reinterpret_cast<const uint8_t *>(tex->content.data),
                    tex->content.size, imgResult)) {
              primitiveData.hasTexture = true;
              primitiveData.texture.name = sourceTextureName(*tex);
              primitiveData.texture.width = imgResult.width;
              primitiveData.texture.height = imgResult.height;
              primitiveData.texture.channels = imgResult.channels;
              primitiveData.texture.data = std::move(imgResult.data);
            }
          }
        }
      } else if (tex && tex->filename.length > 0) {
        std::cout << "PhFbxCodec: external texture referenced: "
                  << tex->filename.data << std::endl;
      }
    }

    out.primitives.push_back(std::move(primitiveData));
  }

  ufbx_free_scene(scene);

  std::cout << "PhFbxCodec: loaded " << filepath << " ("
            << out.primitives.size() << " primitives)" << std::endl;
  return true;
}
