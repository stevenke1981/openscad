#include "model.h"

#include "../component/sexpr.h"
#include "../footprints/mesh.h"
#include "agent.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <numbers>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <utility>
#include <vector>

#ifdef SCADAGENT_OCCT_AVAILABLE
#include "streams.h"

#include <BRepBndLib.hxx>
#include <BRepMesh_IncrementalMesh.hxx>
#include <BRepTools.hxx>
#include <BRep_Tool.hxx>
#include <Bnd_Box.hxx>
#include <IFSelect_ReturnStatus.hxx>
#include <Poly_Triangulation.hxx>
#include <STEPControl_Reader.hxx>
#include <TopAbs_Orientation.hxx>
#include <TopAbs_ShapeEnum.hxx>
#include <TopExp_Explorer.hxx>
#include <TopLoc_Location.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Shape.hxx>
#include <gp_Pnt.hxx>

#include <iostream>
#include <mutex>
#include <sstream>
#endif

namespace scadagent::eda {
namespace {
using Vector = std::array<double, 3>;
// Faces that STEP tessellation aims for, so that a few parts still fit into a project file.
[[maybe_unused]] constexpr std::size_t aimedFaces = 6000;

void require(bool ok, const std::string& what)
{
  if (!ok) throw std::invalid_argument(what);
}

// Triangles with shared points. Points closer than 0.00001 mm become one.
struct Surface {
  std::vector<Vector> points;
  std::vector<std::array<std::size_t, 3>> faces;

  std::size_t point(const Vector& p)
  {
    // Far beyond every scale and offset that can end within the limit of a mesh, and small enough for
    // the integer cells below.
    require(std::ranges::all_of(p, [](double value) { return std::abs(value) <= 1e7; }),
            "The model has a point more than 10000000 mm from its origin. Check its units");
    const auto cell = [](double value) { return static_cast<std::int64_t>(std::floor(value * 1e3)); };
    const auto key = [](std::int64_t x, std::int64_t y, std::int64_t z) {
      return static_cast<std::uint64_t>(x * 73856093) ^ static_cast<std::uint64_t>(y * 19349663) ^
             static_cast<std::uint64_t>(z * 83492791);
    };
    const auto x = cell(p[0]), y = cell(p[1]), z = cell(p[2]);
    for (std::int64_t dx = -1; dx <= 1; ++dx)
      for (std::int64_t dy = -1; dy <= 1; ++dy)
        for (std::int64_t dz = -1; dz <= 1; ++dz)
          for (auto [found, end] = cells.equal_range(key(x + dx, y + dy, z + dz)); found != end;
               ++found) {
            const auto& q = points[found->second];
            if (std::hypot(p[0] - q[0], p[1] - q[1], p[2] - q[2]) < 1e-5) return found->second;
          }
    cells.emplace(key(x, y, z), points.size());
    points.push_back(p);
    return points.size() - 1;
  }
  void triangle(const Vector& a, const Vector& b, const Vector& c)
  {
    const std::array<std::size_t, 3> face{point(a), point(b), point(c)};
    // A collapsed triangle has no area and its edges cancel.
    if (face[0] != face[1] && face[1] != face[2] && face[2] != face[0]) faces.push_back(face);
    if (faces.size() > body::maxMeshFaces)
      throw std::invalid_argument("The model has more than " + std::to_string(body::maxMeshFaces) +
                                  " triangles. Simplify it or raise tolerance");
  }

private:
  std::unordered_multimap<std::uint64_t, std::size_t> cells;
};

Json meshOf(const Surface& surface)
{
  Json points = Json::array(), faces = Json::array();
  const auto grid = [](double value) { return std::round(value * 1e6) / 1e6 + 0.0; };
  for (const auto& p : surface.points) points.push_back({grid(p[0]), grid(p[1]), grid(p[2])});
  for (const auto& f : surface.faces) faces.push_back({f[0], f[1], f[2]});
  return {{"points", std::move(points)}, {"faces", std::move(faces)}};
}

Surface readStl(std::string_view file)
{
  Surface result;
  std::uint32_t count = 0;
  if (file.size() >= 84) std::memcpy(&count, file.data() + 80, 4);
  if (file.size() >= 84 && file.size() == 84 + 50ULL * count) {
    // Binary STL: normal and three points as little-endian floats, then two bytes.
    for (std::size_t i = 0; i < count; ++i) {
      std::array<float, 9> values{};
      std::memcpy(values.data(), file.data() + 84 + 50 * i + 12, sizeof(values));
      for (const float value : values)
        require(std::isfinite(value), "The STL file has a point that is not finite");
      result.triangle({values[0], values[1], values[2]}, {values[3], values[4], values[5]},
                      {values[6], values[7], values[8]});
    }
    return result;
  }
  std::size_t at = 0;
  const auto word = [&]() -> std::string_view {
    while (at < file.size() && std::isspace(static_cast<unsigned char>(file[at]))) ++at;
    const auto start = at;
    while (at < file.size() && !std::isspace(static_cast<unsigned char>(file[at]))) ++at;
    return file.substr(start, at - start);
  };
  require(word() == "solid", "The file is neither a binary nor an ASCII STL");
  std::vector<Vector> corners;
  for (auto token = word(); !token.empty(); token = word()) {
    if (token != "vertex") continue;
    Vector p{};
    for (auto& value : p) {
      const auto number = word();
      const auto read = std::from_chars(number.data(), number.data() + number.size(), value);
      require(
        read.ec == std::errc{} && read.ptr == number.data() + number.size() && std::isfinite(value),
        "The STL file has a vertex without three numbers");
    }
    corners.push_back(p);
    if (corners.size() == 3) {
      result.triangle(corners[0], corners[1], corners[2]);
      corners.clear();
    }
  }
  require(corners.empty() && !result.faces.empty(), "The STL file ends inside a triangle or has none");
  return result;
}

#ifdef SCADAGENT_OCCT_AVAILABLE
// Box of a solid whose triangles do not close.
Surface boxOf(const TopoDS_Shape& shape)
{
  Bnd_Box box;
  BRepBndLib::Add(shape, box, false);
  const gp_Pnt low = box.CornerMin(), high = box.CornerMax();
  const auto at = [&](int i) {
    return Vector{i & 1 ? high.X() : low.X(), i & 2 ? high.Y() : low.Y(), i & 4 ? high.Z() : low.Z()};
  };
  Surface result;
  constexpr std::array<std::array<int, 4>, 6> sides{
    {{0, 2, 3, 1}, {4, 5, 7, 6}, {0, 1, 5, 4}, {2, 6, 7, 3}, {0, 4, 6, 2}, {1, 3, 7, 5}}};
  for (const auto& s : sides) {
    result.triangle(at(s[0]), at(s[1]), at(s[2]));
    result.triangle(at(s[0]), at(s[2]), at(s[3]));
  }
  return result;
}

Surface triangles(const TopoDS_Shape& shape)
{
  Surface result;
  for (TopExp_Explorer it(shape, TopAbs_FACE); it.More(); it.Next()) {
    const auto face = TopoDS::Face(it.Current());
    TopLoc_Location location;
    const auto mesh = BRep_Tool::Triangulation(face, location);
    if (mesh.IsNull()) continue;
    const auto transform = location.Transformation();
    const auto at = [&](int node) {
      const gp_Pnt p = mesh->Node(node).Transformed(transform);
      return Vector{p.X(), p.Y(), p.Z()};
    };
    for (int i = 1; i <= mesh->NbTriangles(); ++i) {
      int a = 0, b = 0, c = 0;
      mesh->Triangle(i).Get(a, b, c);
      if (face.Orientation() == TopAbs_REVERSED) std::swap(b, c);
      result.triangle(at(a), at(b), at(c));
    }
  }
  return result;
}

std::size_t triangleCount(const TopoDS_Shape& shape)
{
  std::size_t count = 0;
  for (TopExp_Explorer it(shape, TopAbs_FACE); it.More(); it.Next()) {
    TopLoc_Location location;
    const auto mesh = BRep_Tool::Triangulation(TopoDS::Face(it.Current()), location);
    if (!mesh.IsNull()) count += static_cast<std::size_t>(mesh->NbTriangles());
  }
  return count;
}

Surface readStep(std::string_view file, double tolerance, Json& warnings)
{
  // The reader reports through the process-wide streams, like the writer.
  const std::scoped_lock lock(streamMutex);
  const struct QuietOutput {
    std::ostringstream sink;
    std::streambuf *const out = std::cout.rdbuf(sink.rdbuf());
    std::streambuf *const err = std::cerr.rdbuf(sink.rdbuf());
    ~QuietOutput()
    {
      std::cout.rdbuf(out);
      std::cerr.rdbuf(err);
    }
  } quiet;
  std::istringstream input{std::string(file)};
  STEPControl_Reader reader;
  require(reader.ReadStream("model.step", input) == IFSelect_RetDone && reader.TransferRoots() > 0,
          "OpenCASCADE cannot read the STEP file");
  const TopoDS_Shape shape = reader.OneShape();
  require(!shape.IsNull(), "The STEP file has no shape");
  // Solids one by one, so that touching solids stay separate closed surfaces.
  std::vector<TopoDS_Shape> pieces;
  for (TopExp_Explorer it(shape, TopAbs_SOLID); it.More(); it.Next()) pieces.push_back(it.Current());
  for (TopExp_Explorer it(shape, TopAbs_SHELL, TopAbs_SOLID); it.More(); it.Next())
    pieces.push_back(it.Current());
  require(!pieces.empty() && pieces.size() <= 1024,
          "The STEP file needs 1 to 1024 solids. Export the part as solids");

  Bnd_Box box;
  BRepBndLib::Add(shape, box, false);
  const double size = box.CornerMin().Distance(box.CornerMax());
  double deflection = tolerance > 0 ? tolerance : std::clamp(size / 1000, 0.005, 0.05), angle = 0.5;
  for (int attempt = 0;; ++attempt) {
    BRepTools::Clean(shape);
    const BRepMesh_IncrementalMesh mesher(shape, deflection, false, angle, false);
    if (tolerance > 0 || attempt == 5 || triangleCount(shape) <= aimedFaces) break;
    deflection *= 2;
    angle = std::min(angle * 1.4, 1.2);
  }

  Surface result;
  for (std::size_t i = 0; i < pieces.size(); ++i) {
    Surface piece = triangles(pieces[i]);
    try {
      body::checkMesh(meshOf(piece), "solid " + std::to_string(i + 1));
    } catch (const std::invalid_argument&) {
      piece = boxOf(pieces[i]);
      warnings.push_back("Solid " + std::to_string(i + 1) +
                         " of the model does not give a closed surface. Its bounding box replaces it");
    }
    const auto first = result.points.size();
    result.points.insert(result.points.end(), piece.points.begin(), piece.points.end());
    for (auto face : piece.faces) {
      for (auto& corner : face) corner += first;
      result.faces.push_back(face);
    }
  }
  return result;
}
#endif

Vector triple(const Json& value, const char *field)
{
  require(value.is_array() && value.size() == 3, std::string(field) + " must be [x,y,z]");
  Vector result{};
  for (const std::size_t i : {0uz, 1uz, 2uz}) {
    require(value[i].is_number() && std::isfinite(value[i].get<double>()) &&
              std::abs(value[i].get<double>()) <= 1000,
            std::string(field) + " needs finite numbers within 1000");
    result.at(i) = value[i].get<double>();
  }
  return result;
}

struct Transform {
  Vector offset{0, 0, 0}, rotation{0, 0, 0}, scale{1, 1, 1};
};

std::string stem(std::string_view path)
{
  const auto slash = path.find_last_of("/\\");
  auto name = std::string(slash == std::string_view::npos ? path : path.substr(slash + 1));
  name = name.substr(0, name.rfind('.'));
  for (auto& c : name) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return name;
}

// The (model ...) entry of the footprint: the one for this file name, else the first one.
Transform footprintModel(const Json& component, const std::string& file)
{
  require(component.is_object() && component.contains("land") && component.at("land").is_object(),
          "component must be a component document");
  const auto extra = component.at("land").value("extra", Json::array());
  std::string chosen;
  for (const auto& entry : extra) {
    const auto text = entry.get<std::string>();
    if (!text.starts_with("(model")) continue;
    if (stem(component::parse(text).atom(1)) == stem(file)) {
      chosen = text;
      break;
    }
    if (chosen.empty()) chosen = text;
  }
  Transform result;
  if (chosen.empty()) return result;
  const auto model = component::parse(chosen);
  const auto read = [&](std::string_view head, Vector& target, double factor) {
    const auto *node = model.find(head);
    const auto *xyz = node ? node->find("xyz") : nullptr;
    if (!xyz) return;
    for (const std::size_t i : {0uz, 1uz, 2uz}) target.at(i) = xyz->number(i + 1) * factor;
  };
  read("at", result.offset, 25.4);  // KiCad 5 and older wrote the offset in inches
  read("offset", result.offset, 1);
  read("scale", result.scale, 1);
  read("rotate", result.rotation, 1);
  return result;
}

// As KiCad places a model: scale, then turn about X, Y and Z, each clockwise, then move.
Vector placed(const Vector& p, const Transform& transform)
{
  Vector result{p[0] * transform.scale[0], p[1] * transform.scale[1], p[2] * transform.scale[2]};
  for (const std::size_t axis : {0uz, 1uz, 2uz}) {
    const double angle = -transform.rotation.at(axis) * std::numbers::pi / 180;
    const double c = std::cos(angle), s = std::sin(angle);
    const std::size_t u = (axis + 1) % 3, v = (axis + 2) % 3;
    const double a = result.at(u), b = result.at(v);
    result.at(u) = c * a - s * b;
    result.at(v) = s * a + c * b;
  }
  for (const std::size_t axis : {0uz, 1uz, 2uz}) result.at(axis) += transform.offset.at(axis);
  return result;
}
}  // namespace

Json modelMesh(const Json& request, std::string_view file)
{
  require(request.is_object(), "body needs a JSON object");
  for (const auto& [key, value] : request.items()) {
    (void)value;
    require(key == "action" || key == "modelPath" || key == "offset" || key == "rotation" ||
              key == "scale" || key == "color" || key == "tolerance" || key == "component",
            "Unknown field of body: " + key);
  }
  require(request.contains("modelPath") && request.at("modelPath").is_string(), "body needs modelPath");
  const auto path = request.at("modelPath").get<std::string>();
  auto extension = fs::path(path).extension().string();
  for (auto& c : extension) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  require(extension != ".wrl" && extension != ".vrml",
          "VRML is not read. Use the .step file of the same model, KiCad ships both");
  require(extension == ".step" || extension == ".stp" || extension == ".stl",
          "modelPath must end in .step, .stp or .stl");

  Transform transform;
  if (request.contains("component")) transform = footprintModel(request.at("component"), path);
  if (request.contains("offset")) transform.offset = triple(request.at("offset"), "offset");
  if (request.contains("rotation")) transform.rotation = triple(request.at("rotation"), "rotation");
  if (request.contains("scale")) transform.scale = triple(request.at("scale"), "scale");
  for (const double factor : transform.scale)
    require(std::abs(factor) >= 0.001 && std::abs(factor) <= 1000, "scale must be 0.001 to 1000");
  double tolerance = 0;
  if (request.contains("tolerance")) {
    const auto& value = request.at("tolerance");
    require(value.is_number() && value >= 0.001 && value <= 1, "tolerance must be 0.001 to 1 mm");
    tolerance = value.get<double>();
  }

  Json warnings = Json::array();
  Surface surface;
  if (extension == ".stl") {
    surface = readStl(file);
  } else {
#ifdef SCADAGENT_OCCT_AVAILABLE
    surface = readStep(file, tolerance, warnings);
#else
    (void)tolerance;
    throw std::invalid_argument(
      "Reading STEP needs an agent built with OpenCASCADE. Build with it or convert the model to STL");
#endif
  }
  for (auto& p : surface.points) p = placed(p, transform);
  Json mesh = meshOf(surface);
  if (request.contains("color")) mesh["color"] = request.at("color");
  const auto checked = body::checkMesh(mesh, path);
  // Faces turned outwards, which a mirrored or inside out source does not have.
  mesh["faces"] = checked.faces;

  Vector low{}, high{};
  low.fill(std::numeric_limits<double>::infinity());
  high.fill(-std::numeric_limits<double>::infinity());
  for (const auto& p : mesh.at("points"))
    for (const std::size_t axis : {0uz, 1uz, 2uz}) {
      low.at(axis) = std::min(low.at(axis), p[axis].get<double>());
      high.at(axis) = std::max(high.at(axis), p[axis].get<double>());
    }
  Json result{
    {"valid", true},
    {"mesh", std::move(mesh)},
    {"bounds", {{"min", low}, {"max", high}}},
    {"faces", checked.faces.size()},
    {"points", checked.points.size()},
    {"transform",
     {{"offset", transform.offset}, {"rotation", transform.rotation}, {"scale", transform.scale}}},
    {"warnings", std::move(warnings)}};
  if (checked.top > 0) result["height"] = checked.top;
  return result;
}

}  // namespace scadagent::eda
