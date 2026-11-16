#include <codec/3d/Ph3dCodec.hpp>
#include <codec/PhCodecRegistry.hpp>
#include <codec/PhCodecs.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>

#include <Eigen/Dense>
#include <gtest/gtest.h>

// Model files are right handed; the engine is left handed (Y up, Z forward,
// X right). A file read without converting comes in as its mirror image, which
// still looks like a model -- so these tests read back what arrives: one
// triangle that faces the authoring tool's front view, textured upright.
namespace {

namespace fs = std::filesystem;

class FileFixture {
public:
  FileFixture()
      : _dir(fs::temp_directory_path() /
             ("ph-model-handedness-" +
              std::to_string(std::chrono::steady_clock::now()
                                 .time_since_epoch()
                                 .count()))) {
    fs::create_directories(_dir);
  }
  ~FileFixture() {
    std::error_code ec;
    fs::remove_all(_dir, ec);
  }

  FileFixture(const FileFixture &) = delete;
  FileFixture &operator=(const FileFixture &) = delete;

  std::string write(const std::string &name, const std::string &contents) {
    const fs::path path = _dir / name;
    std::ofstream out(path, std::ios::binary);
    out << contents;
    return path.string();
  }

private:
  fs::path _dir;
};

// (0,0,1) (1,0,1) (0,1,1), normals +Z, UVs with the picture upright as seen
// from +Z: a right-handed tool's front view. No indices, as glTF allows.
constexpr const char *kGltfTriangle = R"({
  "asset": {"version": "2.0"},
  "scene": 0,
  "scenes": [{"nodes": [0]}],
  "nodes": [{"mesh": 0}],
  "meshes": [{"primitives": [{"attributes":
    {"POSITION": 0, "NORMAL": 1, "TEXCOORD_0": 2}}]}],
  "accessors": [
    {"bufferView": 0, "byteOffset": 0, "componentType": 5126, "count": 3,
     "type": "VEC3", "min": [0,0,1], "max": [1,1,1]},
    {"bufferView": 0, "byteOffset": 36, "componentType": 5126, "count": 3,
     "type": "VEC3"},
    {"bufferView": 0, "byteOffset": 72, "componentType": 5126, "count": 3,
     "type": "VEC2"}
  ],
  "bufferViews": [{"buffer": 0, "byteOffset": 0, "byteLength": 96}],
  "buffers": [{
    "byteLength": 96,
    "uri": "data:application/octet-stream;base64,AAAAAAAAAAAAAIA/AACAPwAAAAAAAIA/AAAAAAAAgD8AAIA/AAAAAAAAAAAAAIA/AAAAAAAAAAAAAIA/AAAAAAAAAAAAAIA/AAAAAAAAgD8AAIA/AACAPwAAAAAAAAAA"
  }]
}
)";

// The same triangle placed by the scene: a parent 2 m up, and the mesh used
// twice -- as is, and mirrored by a negative scale 3 m along X.
const std::string kGltfPlacedTriangles = [] {
  std::string text = kGltfTriangle;
  const std::string from = R"("nodes": [{"mesh": 0}])";
  text.replace(text.find(from), from.size(),
               R"("nodes": [{"translation": [0, 2, 0], "children": [1, 2]},
                            {"mesh": 0},
                            {"mesh": 0, "translation": [3, 0, 0],
                             "scale": [-1, 1, 1]}])");
  return text;
}();

// The same triangle in OBJ, whose V counts up from the bottom.
constexpr const char *kObjTriangle = R"(v 0 0 1
v 1 0 1
v 0 1 1
vt 0 0
vt 1 0
vt 0 1
vn 0 0 1
f 1/1/1 2/2/1 3/3/1
)";

// The same triangle saved the way 3ds Max saves: Z up, the front facing -Y,
// in centimetres, placed by its node 2 m up. Read through the file's axes,
// units and node transform, it lands where the others do, lifted by 2 m.
constexpr const char *kFbxTriangleZUp = R"(; FBX 7.4.0 project file
FBXHeaderExtension:  {
	FBXHeaderVersion: 1003
	FBXVersion: 7400
}
GlobalSettings:  {
	Version: 1000
	Properties70:  {
		P: "UpAxis", "int", "Integer", "",2
		P: "UpAxisSign", "int", "Integer", "",1
		P: "FrontAxis", "int", "Integer", "",1
		P: "FrontAxisSign", "int", "Integer", "",-1
		P: "CoordAxis", "int", "Integer", "",0
		P: "CoordAxisSign", "int", "Integer", "",1
		P: "UnitScaleFactor", "double", "Number", "",1
	}
}
Objects:  {
	Geometry: 1000, "Geometry::Tri", "Mesh" {
		Vertices: *9 {
			a: 0,-100,0,100,-100,0,0,-100,100
		}
		PolygonVertexIndex: *3 {
			a: 0,1,-3
		}
		LayerElementUV: 0 {
			Version: 101
			Name: "UVMap"
			MappingInformationType: "ByPolygonVertex"
			ReferenceInformationType: "Direct"
			UV: *6 {
				a: 0,0,1,0,0,1
			}
		}
		Layer: 0 {
			Version: 100
			LayerElement:  {
				Type: "LayerElementUV"
				TypedIndex: 0
			}
		}
	}
	Model: 2000, "Model::Tri", "Mesh" {
		Version: 232
		Properties70:  {
			P: "Lcl Translation", "Lcl Translation", "", "A",0,0,200
		}
	}
}
Connections:  {
	C: "OO",2000,0
	C: "OO",1000,2000
}
)";

// Toward the Front view, which looks from -Z (the side it faced in the tool),
// lifted by `lift`, and wound to face out: front faces are clockwise, which in
// a left-handed frame is (b - a) x (c - a) along the normal.
// A primitive moved to where a node of the hierarchy puts it, as the scene
// will draw it: through every node up to the root. A mirroring node turns the
// winding over, as the renderer does by culling the other faces.
Ph3dDecodeMesh placedBy(const Ph3dDecodeResult &result, int node) {
  Eigen::Matrix4f world = Eigen::Matrix4f::Identity();
  for (int at = node; at >= 0; at = result.nodes[at].parent) {
    const Ph3dDecodeNode &n = result.nodes[at];
    Eigen::Matrix4f local = Eigen::Matrix4f::Identity();
    local.topLeftCorner<3, 3>() = n.rotation.toEigen().toRotationMatrix() *
                                  n.scale.toEigen().asDiagonal();
    local.topRightCorner<3, 1>() = n.position.toEigen();
    world = local * world;
  }
  Ph3dDecodeMesh mesh =
      result.primitives.at(result.nodes[node].primitives.at(0)).mesh;
  const Eigen::Matrix3f normals =
      world.topLeftCorner<3, 3>().inverse().transpose();
  for (auto &vertex : mesh.vertices) {
    const Eigen::Vector4f p =
        world * Eigen::Vector4f(vertex.position.x(), vertex.position.y(),
                                vertex.position.z(), 1.0f);
    vertex.position = PhVector3f(p.x(), p.y(), p.z());
    vertex.normal = PhVector3f(
        Eigen::Vector3f((normals * vertex.normal.toEigen()).normalized()));
  }
  if (world.topLeftCorner<3, 3>().determinant() < 0.0f)
    ph3dRewind(mesh);
  return mesh;
}

void expectFacesFrontAndOut(const Ph3dDecodeMesh &mesh, float lift) {
  ASSERT_EQ(mesh.indices.empty() ? mesh.vertices.size() : mesh.indices.size(),
            3u);
  const auto vertex = [&](size_t i) -> const Ph3dDecodeVertex & {
    return mesh.vertices[mesh.indices.empty() ? i : mesh.indices[i]];
  };
  for (size_t i = 0; i < 3; ++i) {
    EXPECT_NEAR(vertex(i).position.z(), -1.0f, 1e-5f);
    EXPECT_NEAR(vertex(i).normal.z(), -1.0f, 1e-5f);
    EXPECT_GE(vertex(i).position.y(), lift - 1e-5f);
    EXPECT_LE(vertex(i).position.y(), lift + 1.0f + 1e-5f);
  }
  const PhVector3f e1 = vertex(1).position - vertex(0).position;
  const PhVector3f e2 = vertex(2).position - vertex(0).position;
  EXPECT_GT(e1.cross(e2).dot(vertex(0).normal), 0.0f) << "wound inward";
}

void expectFacesTheFrontView(const Ph3dDecodeResult &result,
                             float lift = 0.0f) {
  // With a hierarchy, where its node puts it.
  for (size_t node = 0; node < result.nodes.size(); ++node)
    if (!result.nodes[node].primitives.empty()) {
      Ph3dDecodeResult placed;
      placed.primitives.push_back(
          {placedBy(result, static_cast<int>(node)),
           result.primitives[result.nodes[node].primitives[0]].material});
      return expectFacesTheFrontView(placed, lift);
    }
  ASSERT_EQ(result.primitives.size(), 1u);
  const Ph3dDecodeMesh &mesh = result.primitives.front().mesh;
  expectFacesFrontAndOut(mesh, lift);
  // Without indices the vertices are the triangle list.
  const auto vertex = [&](size_t i) -> const Ph3dDecodeVertex & {
    return mesh.vertices[mesh.indices.empty() ? i : mesh.indices[i]];
  };
  const auto &a = vertex(0);
  const auto &b = vertex(1);
  const auto &c = vertex(2);
  const PhVector3f e1 = b.position - a.position;
  const PhVector3f e2 = c.position - a.position;

  // Not mirrored: with V down, U across and V down make the normal.
  const float du1 = b.texCoord.x() - a.texCoord.x();
  const float dv1 = b.texCoord.y() - a.texCoord.y();
  const float du2 = c.texCoord.x() - a.texCoord.x();
  const float dv2 = c.texCoord.y() - a.texCoord.y();
  const float det = du1 * dv2 - du2 * dv1;
  ASSERT_GT(std::abs(det), 1e-6f);
  const PhVector3f dPdu = (e1 * dv2 - e2 * dv1) / det;
  const PhVector3f dPdv = (e2 * du1 - e1 * du2) / det;
  EXPECT_GT(dPdu.cross(dPdv).dot(a.normal), 0.0f) << "texture mirrored";
  // And upright: down the picture is down the screen.
  EXPECT_LT(dPdv.y(), 0.0f) << "texture upside down";
}

bool decode(const std::string &path, const char *ext, Ph3dDecodeResult &out) {
  auto *codec = Ph3dCodecForExtension(ext);
  return codec && codec->decode(path, out);
}

} // namespace

TEST(PhModelHandedness, GltfComesInFacingTheFrontViewUnmirrored) {
  FileFixture fixture;
  Ph3dDecodeResult result;
  ASSERT_TRUE(decode(fixture.write("tri.gltf", kGltfTriangle), "gltf", result));
  expectFacesTheFrontView(result);
}

TEST(PhModelHandedness, ObjComesInFacingTheFrontViewUnmirrored) {
  FileFixture fixture;
  Ph3dDecodeResult result;
  ASSERT_TRUE(decode(fixture.write("tri.obj", kObjTriangle), "obj", result));
  expectFacesTheFrontView(result);
}

TEST(PhModelHandedness, FbxIsReadInItsOwnAxesUnitsAndPlacement) {
  FileFixture fixture;
  Ph3dDecodeResult result;
  ASSERT_TRUE(decode(fixture.write("tri.fbx", kFbxTriangleZUp), "fbx", result));
  expectFacesTheFrontView(result, 2.0f);
}

// The hierarchy comes in as it is: one primitive, drawn by two nodes under a
// parent 2 m up, the second mirrored about x = 3. Placed where they put it,
// both face the Front view and are wound out.
TEST(PhModelHandedness, GltfIsPlacedByItsNodes) {
  FileFixture fixture;
  Ph3dDecodeResult result;
  ASSERT_TRUE(decode(fixture.write("placed.gltf", kGltfPlacedTriangles), "gltf",
                     result));
  ASSERT_EQ(result.primitives.size(), 1u); // shared, not copied per node
  ASSERT_EQ(result.nodes.size(), 3u);
  EXPECT_EQ(result.nodes[1].primitives, result.nodes[2].primitives);

  // As authored, 2 m up: the same as the unplaced triangle, lifted.
  expectFacesFrontAndOut(placedBy(result, 1), 2.0f);

  // Mirrored about x = 3: still facing the Front view and wound out.
  const Ph3dDecodeMesh mirrored = placedBy(result, 2);
  expectFacesFrontAndOut(mirrored, 2.0f);
  for (const auto &vertex : mirrored.vertices) {
    EXPECT_GE(vertex.position.x(), 2.0f - 1e-5f);
    EXPECT_LE(vertex.position.x(), 3.0f + 1e-5f);
  }
}

// Flattened for a reader that wants meshes only: one copy per node that draws
// it, in model space, each still facing the Front view and wound out.
TEST(PhModelHandedness, AFlattenedHierarchyKeepsWhereItsNodesPutIt) {
  FileFixture fixture;
  Ph3dDecodeResult result;
  ASSERT_TRUE(decode(fixture.write("placed.gltf", kGltfPlacedTriangles), "gltf",
                     result));
  ph3dFlatten(result);
  EXPECT_TRUE(result.nodes.empty());
  ASSERT_EQ(result.primitives.size(), 2u);
  expectFacesFrontAndOut(result.primitives[0].mesh, 2.0f);
  expectFacesFrontAndOut(result.primitives[1].mesh, 2.0f);
  for (const auto &vertex : result.primitives[1].mesh.vertices)
    EXPECT_GE(vertex.position.x(), 2.0f - 1e-5f);
}
