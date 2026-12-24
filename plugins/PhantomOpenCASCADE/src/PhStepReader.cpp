#include "PhStepReader.hpp"

#include "PhEngine.hpp"
#include "core/PhActivity.hpp"
#include "core/PhCharset.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <exception>
#include <format>
#include <map>
#include <mutex>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

#include <BRepBndLib.hxx>
#include <BRepLib_ToolTriangulatedShape.hxx>
#include <BRepMesh_IncrementalMesh.hxx>
#include <BRep_Tool.hxx>
#include <Bnd_Box.hxx>
#include <DESTEP_Parameters.hxx>
#include <IMeshTools_Parameters.hxx>
#include <Message.hxx>
#include <Message_Messenger.hxx>
#include <Message_ProgressIndicator.hxx>
#include <Message_ProgressScope.hxx>
#include <OSD_ThreadPool.hxx>
#include <Poly_Triangulation.hxx>
#include <Quantity_Color.hxx>
#include <Quantity_ColorRGBA.hxx>
#include <STEPCAFControl_ExternFile.hxx>
#include <STEPCAFControl_Reader.hxx>
#include <TCollection_AsciiString.hxx>
#include <TDF_Label.hxx>
#include <TDF_Tool.hxx>
#include <TDataStd_Name.hxx>
#include <TDocStd_Document.hxx>
#include <TopLoc_Location.hxx>
#include <TopTools_ShapeMapHasher.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Face.hxx>
#include <TopoDS_Iterator.hxx>
#include <TopoDS_Shape.hxx>
#include <XCAFDoc_ColorTool.hxx>
#include <XCAFDoc_DocumentTool.hxx>
#include <XCAFDoc_GraphNode.hxx>
#include <XCAFDoc_ShapeTool.hxx>
#include <gp_Quaternion.hxx>
#include <gp_Trsf.hxx>

namespace {

// Whatever unit a file is in, Open CASCADE hands its shapes over in this one.
constexpr double MetresPerUnit = 0.001;
// How far a normal may turn between two corners of a triangle: 20 degrees.
constexpr double MaxAngle = 0.35;

using Labels = NCollection_Sequence<TDF_Label>;

std::mutex g_mutex; // one read at a time
std::atomic<bool> g_stopped = false;

// Shows how far a read is, and tells Open CASCADE when to give it up.
class Progress : public Message_ProgressIndicator {
public:
  explicit Progress(const std::string &path)
      : _activity("Converting " + path.substr(path.find_last_of("/\\") + 1)) {}

  static bool isStopped() {
    return g_stopped || PhEngine::instance().state() == PhEngineState::Quitting;
  }

protected:
  bool UserBreak() override { return isStopped(); }
  void Show(const Message_ProgressScope &, const bool) override {
    _activity.setPart(GetPosition());
  }

private:
  PhActivity _activity;
};

// Whether every byte reads as Shift_JIS: what CAD in Japan wrote names in, and
// some still does, though STEP asks for \X2\ escapes.
bool isShiftJis(std::string_view bytes) {
  for (size_t i = 0; i < bytes.size(); ++i) {
    const auto lead = static_cast<unsigned char>(bytes[i]);
    if (lead < 0x80 || (lead >= 0xA1 && lead <= 0xDF))
      continue;
    if (!((lead >= 0x81 && lead <= 0x9F) || (lead >= 0xE0 && lead <= 0xFC)) ||
        ++i >= bytes.size())
      return false;
    const auto trail = static_cast<unsigned char>(bytes[i]);
    if (trail < 0x40 || trail == 0x7F || trail > 0xFC)
      return false;
  }
  return true;
}

Resource_FormatType codePageOf(std::string_view bytes) {
  if (phIsValidUtf8(bytes))
    return Resource_FormatType_UTF8;
  return isShiftJis(bytes) ? Resource_FormatType_SJIS
                           : Resource_FormatType_iso8859_1;
}

std::string nameOf(const TDF_Label &label) {
  occ::handle<TDataStd_Name> name;
  if (!label.FindAttribute(TDataStd_Name::GetID(), name))
    return {};
  const TCollection_AsciiString utf8(name->Get());
  std::string text(utf8.ToCString(), static_cast<size_t>(utf8.Length()));
  // What Open CASCADE calls a component the file leaves without a name.
  return text.starts_with("=>") ? std::string() : phValidUtf8(text);
}

std::string entryOf(const TDF_Label &label) {
  TCollection_AsciiString entry;
  TDF_Tool::Entry(label, entry);
  return entry.ToCString();
}

// Linear light, as Open CASCADE holds it and the engine's materials take it.
using Color = std::array<float, 4>;

std::optional<Color> colorOf(const TDF_Label &label) {
  Quantity_ColorRGBA color;
  if (!XCAFDoc_ColorTool::GetColor(label, XCAFDoc_ColorSurf, color) &&
      !XCAFDoc_ColorTool::GetColor(label, XCAFDoc_ColorGen, color))
    return std::nullopt;
  return Color{static_cast<float>(color.GetRGB().Red()),
               static_cast<float>(color.GetRGB().Green()),
               static_cast<float>(color.GetRGB().Blue()), color.Alpha()};
}

class Converter {
public:
  Converter(const PhStepOptions &options, Ph3dDecodeResult &out)
      : _options(options), _out(out) {}

  void convert(const occ::handle<TDocStd_Document> &document,
               const Message_ProgressRange &range) {
    const occ::handle<XCAFDoc_ShapeTool> shapes =
        XCAFDoc_DocumentTool::ShapeTool(document->Main());
    Labels all;
    shapes->GetShapes(all);
    int parts = 0;
    for (const TDF_Label &label : all)
      if (XCAFDoc_ShapeTool::IsSimpleShape(label))
        ++parts;
    Message_ProgressScope progress(range, nullptr, std::max(parts, 1));
    _progress = &progress;

    Labels roots;
    shapes->GetFreeShapes(roots);
    for (const TDF_Label &root : roots)
      addNode(root, -1, std::nullopt);
    _progress = nullptr;
  }

private:
  // The file's axes into right handed, Y up.
  PhVector3f turned(double x, double y, double z) const {
    return _options.zUp
               ? PhVector3f(static_cast<float>(x), static_cast<float>(z),
                            static_cast<float>(-y))
               : PhVector3f(static_cast<float>(x), static_cast<float>(y),
                            static_cast<float>(z));
  }

  // One occurrence: the assembly or part `label` is or refers to, where it is
  // placed. The colour is the closest one said on the way down: the part's over
  // the assembly's, the occurrence's over the part's.
  void addNode(const TDF_Label &label, int parent,
               std::optional<Color> inherited) {
    TDF_Label product = label;
    XCAFDoc_ShapeTool::GetReferredShape(label, product);
    // What the CAD had hidden stays so.
    if (!XCAFDoc_ColorTool::IsVisible(label) ||
        !XCAFDoc_ColorTool::IsVisible(product))
      return;

    if (const auto color = colorOf(product))
      inherited = color;
    const bool isOccurrence = !label.IsEqual(product);
    if (isOccurrence) {
      if (const auto color = colorOf(label))
        inherited = color;
      _path.push_back(label);
      if (const auto color = colorOfPath())
        inherited = color;
    }

    const int index = static_cast<int>(_out.nodes.size());
    {
      Ph3dDecodeNode node;
      node.name = nameOf(product);
      if (node.name.empty())
        node.name = nameOf(label);
      node.parent = parent;
      place(XCAFDoc_ShapeTool::GetLocation(label), node);
      _out.nodes.push_back(std::move(node));
    }

    if (XCAFDoc_ShapeTool::IsAssembly(product)) {
      Labels components;
      XCAFDoc_ShapeTool::GetComponents(product, components);
      for (const TDF_Label &component : components)
        addNode(component, index, inherited);
    } else {
      _out.nodes[index].primitives = primitivesOf(product, inherited);
    }
    if (isOccurrence)
      _path.pop_back();
  }

  // The colour of one occurrence of a part deep in the assembly, said from
  // further up (a SHUO: "this bolt, in the left one of the two hinges"). The
  // whole path to it is the most particular, so it is asked first.
  std::optional<Color> colorOfPath() const {
    for (size_t first = 0; first + 1 < _path.size(); ++first) {
      Labels path;
      for (size_t i = first; i < _path.size(); ++i)
        path.Append(_path[i]);
      occ::handle<XCAFDoc_GraphNode> usage;
      if (XCAFDoc_ShapeTool::FindSHUO(path, usage) && !usage.IsNull())
        if (const auto color = colorOf(usage->Label()))
          return color;
    }
    return std::nullopt;
  }

  void place(const TopLoc_Location &location, Ph3dDecodeNode &node) const {
    if (location.IsIdentity())
      return;
    const gp_Trsf &transform = location.Transformation();
    const gp_XYZ &position = transform.TranslationPart();
    node.position =
        turned(position.X() * MetresPerUnit, position.Y() * MetresPerUnit,
               position.Z() * MetresPerUnit);
    const gp_Quaternion rotation = transform.GetRotation();
    const PhVector3f axis = turned(rotation.X(), rotation.Y(), rotation.Z());
    node.rotation = PhQuaternionf(static_cast<float>(rotation.W()), axis.x(),
                                  axis.y(), axis.z());
    // Negative for a mirrored part.
    const auto scale = static_cast<float>(transform.ScaleFactor());
    node.scale = PhVector3f(scale, scale, scale);
  }

  // A part's meshes, made once for every colour it is seen in.
  std::vector<int> primitivesOf(const TDF_Label &part,
                                const std::optional<Color> &color) {
    const auto key = std::make_pair(entryOf(part), color);
    if (const auto found = _parts.find(key); found != _parts.end())
      return found->second;

    std::vector<int> indices;
    const TopoDS_Shape shape = XCAFDoc_ShapeTool::GetShape(part);
    if (!shape.IsNull()) {
      mesh(shape);
      _colors.Clear();
      Labels subShapes;
      XCAFDoc_ShapeTool::GetSubShapes(part, subShapes);
      for (const TDF_Label &label : subShapes)
        if (const auto own = colorOf(label))
          _colors.Bind(XCAFDoc_ShapeTool::GetShape(label), *own);

      std::vector<Surface> surfaces;
      collect(shape, color, false, surfaces);
      const std::string name = nameOf(part);
      for (Surface &surface : surfaces) {
        surface.mesh.name = name;
        indices.push_back(static_cast<int>(_out.primitives.size()));
        _out.primitives.push_back({std::move(surface.mesh),
                                   materialOf(surface.color, surface.isOpen)});
      }
    }
    _parts.emplace(key, indices);
    return indices;
  }

  void mesh(const TopoDS_Shape &shape) const {
    Bnd_Box bounds;
    BRepBndLib::Add(shape, bounds);
    if (bounds.IsVoid())
      return;
    IMeshTools_Parameters parameters;
    parameters.Deflection =
        _options.maxError > 0.0
            ? _options.maxError / MetresPerUnit
            : std::clamp(std::sqrt(bounds.SquareExtent()) * 0.001, 0.02, 5.0);
    parameters.Angle = MaxAngle;
    parameters.InParallel = true;
    BRepMesh_IncrementalMesh(shape, parameters, _progress->Next());
  }

  // What one material covers of a part.
  struct Surface {
    std::optional<Color> color;
    // Faces that enclose nothing are seen from both sides.
    bool isOpen = false;
    Ph3dDecodeMesh mesh;
  };

  void collect(const TopoDS_Shape &shape, std::optional<Color> color,
               bool inSolid, std::vector<Surface> &surfaces) const {
    if (const Color *own = _colors.Seek(shape))
      color = *own;
    if (shape.ShapeType() == TopAbs_FACE) {
      auto surface = std::ranges::find_if(surfaces, [&](const Surface &each) {
        return each.color == color && each.isOpen == !inSolid;
      });
      if (surface == surfaces.end())
        surface = surfaces.insert(surfaces.end(), Surface{color, !inSolid, {}});
      addFace(TopoDS::Face(shape), surface->mesh);
      if (surface->mesh.indices.empty())
        surfaces.erase(surface);
      return;
    }
    if (shape.ShapeType() > TopAbs_FACE)
      return;
    const bool isSolid = inSolid || shape.ShapeType() == TopAbs_SOLID;
    for (TopoDS_Iterator child(shape); child.More(); child.Next())
      collect(child.Value(), color, isSolid, surfaces);
  }

  // A face's triangles, with the normals of the surface they stand for: two
  // faces that meet smoothly look so, and an edge stays an edge.
  void addFace(const TopoDS_Face &face, Ph3dDecodeMesh &mesh) const {
    TopLoc_Location location;
    const occ::handle<Poly_Triangulation> triangles =
        BRep_Tool::Triangulation(face, location);
    if (triangles.IsNull() || triangles->NbTriangles() == 0)
      return;
    BRepLib_ToolTriangulatedShape::ComputeNormals(face, triangles);

    const gp_Trsf transform = location.Transformation();
    const bool isReversed = face.Orientation() == TopAbs_REVERSED;
    const auto base = static_cast<uint32_t>(mesh.vertices.size());
    for (int i = 1; i <= triangles->NbNodes(); ++i) {
      const gp_Pnt position = triangles->Node(i).Transformed(transform);
      gp_Dir normal = triangles->Normal(i).Transformed(transform);
      if (isReversed)
        normal.Reverse();
      Ph3dDecodeVertex vertex;
      vertex.position =
          turned(position.X() * MetresPerUnit, position.Y() * MetresPerUnit,
                 position.Z() * MetresPerUnit);
      vertex.normal = turned(normal.X(), normal.Y(), normal.Z());
      vertex.color = PhColor(1.0f, 1.0f, 1.0f, 1.0f);
      vertex.texCoord = PhVector2f::Zero();
      mesh.vertices.push_back(vertex);
    }
    const bool isFlipped = isReversed != transform.IsNegative();
    for (int i = 1; i <= triangles->NbTriangles(); ++i) {
      int a = 0, b = 0, c = 0;
      triangles->Triangle(i).Get(a, b, c);
      if (a == b || b == c || c == a)
        continue;
      if (isFlipped)
        std::swap(b, c);
      for (const int corner : {a, b, c})
        mesh.indices.push_back(base + static_cast<uint32_t>(corner - 1));
    }
  }

  int materialOf(const std::optional<Color> &color, bool isOpen) {
    const auto [found, isNew] =
        _materials.try_emplace({color, isOpen}, _out.materials.size());
    if (!isNew)
      return found->second;
    Ph3dDecodeMaterial material;
    material.doubleSided = isOpen;
    if (color) {
      const auto &[r, g, b, a] = *color;
      material.baseColor = PhColor(r, g, b, a);
      material.transparent = a < 1.0f;
      material.name =
          Quantity_Color::ColorToHex(Quantity_Color(r, g, b, Quantity_TOC_RGB))
              .ToCString();
      if (a < 1.0f)
        material.name += std::format(" {:.0f}%", a * 100.0f);
    } else {
      // The grey of a part nobody painted.
      material.baseColor = PhColor(0.6f, 0.6f, 0.6f, 1.0f);
      material.name = "Uncoloured";
    }
    if (isOpen)
      material.name += " (both sides)";
    _out.materials.push_back(std::move(material));
    return found->second;
  }

  const PhStepOptions &_options;
  Ph3dDecodeResult &_out;
  Message_ProgressScope *_progress = nullptr;
  std::vector<TDF_Label> _path; // the occurrences above and including this one
  std::map<std::pair<std::string, std::optional<Color>>, std::vector<int>>
      _parts;
  std::map<std::pair<std::optional<Color>, bool>, int> _materials;
  // The colours the part being read gives to parts of itself.
  NCollection_DataMap<TopoDS_Shape, Color, TopTools_ShapeMapHasher> _colors;
};

} // namespace

bool PhStepReader::read(const std::string &path, const std::string &bytes,
                        const PhStepOptions &options, Ph3dDecodeResult &out,
                        bool &isWhole, std::string &error) {
  const std::lock_guard lock(g_mutex);
  if (Progress::isStopped()) {
    error = "stopped";
    return false;
  }
  // It prints what it is doing to standard output unless told not to.
  Message::DefaultMessenger()->ChangePrinters().Clear();
  try {
    STEPCAFControl_Reader reader;
    reader.SetColorMode(true);
    reader.SetNameMode(true);
    reader.SetSHUOMode(true);
    reader.SetLayerMode(false);
    reader.SetPropsMode(false);
    reader.SetMetaMode(false);
    reader.SetProductMetaMode(false);
    reader.SetGDTMode(false);
    reader.SetMatMode(false);
    reader.SetViewMode(false);

    const occ::handle<Progress> indicator = new Progress(path);
    // About the shares of the time: parsing, making the shapes, meshing.
    Message_ProgressScope progress(indicator->Start(), nullptr, 100);

    // ⚠️ Its shape healing (on by default) is most of the time a file takes,
    // and stays on: without it over a third of the faces of an ordinary
    // assembly give no triangles.
    DESTEP_Parameters parameters;
    parameters.ReadCodePage = codePageOf(bytes);
    if (reader.ReadFile(path.c_str(), parameters) != IFSelect_RetDone) {
      error = "it is not a STEP file";
      return false;
    }
    progress.Next(8);
    const occ::handle<TDocStd_Document> document =
        new TDocStd_Document("XmlXCAF");
    const bool hasShapes = reader.Transfer(document, progress.Next(60));
    if (Progress::isStopped()) {
      error = "stopped";
      return false;
    }
    if (!hasShapes) {
      error = "it has no shapes";
      return false;
    }
    isWhole = reader.ExternFiles().IsEmpty();

    Ph3dDecodeResult result;
    Converter(options, result).convert(document, progress.Next(32));
    if (Progress::isStopped()) {
      error = "stopped";
      return false;
    }
    if (result.primitives.empty()) {
      error = "it has no surfaces";
      return false;
    }
    ph3dMirrorDepth(result); // STEP is right handed
    out = std::move(result);
    return true;
  } catch (const std::exception &failure) {
    // Standard_Failure, Open CASCADE's own, is one too.
    error = failure.what();
    return false;
  }
}

void PhStepReader::stop() {
  g_stopped = true;
  const std::lock_guard lock(g_mutex);
  // Its own thread alone, which is no worker.
  OSD_ThreadPool::DefaultPool(1)->Init(1);
}

void PhStepReader::start() { g_stopped = false; }
