#include "boardem.h"

#include "../eda/project.h"
#include "../fdtd/fdtd.h"
#include "../gpufdtd/gpufdtd.h"
#include "../sparsefem/sparsefem.h"
#include "../fem/fem.h"
#include "../agent.h"
#include "pads/pads.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace scadagent::eda {
namespace {

void need(bool condition, const std::string& message)
{
  if (!condition) throw std::invalid_argument(message);
}

double numeric(const Json& object, const char *key, double fallback, bool required = false)
{
  if (!object.contains(key)) {
    if (required) throw std::invalid_argument(std::string("missing numeric field: ") + key);
    return fallback;
  }
  need(object.at(key).is_number(), std::string(key) + " must be numeric");
  const double result = object.at(key).get<double>();
  need(std::isfinite(result) && std::abs(result) <= 1'000'000.0,
       std::string(key) + " must be finite and bounded");
  return result;
}

std::size_t integer(const Json& object, const char *key, std::size_t minimum, std::size_t maximum)
{
  need(object.contains(key) && object.at(key).is_number_integer(),
       std::string(key) + " must be an integer");
  if (object.at(key).is_number_unsigned()) {
    const auto raw = object.at(key).get<std::uint64_t>();
    need(raw >= minimum && raw <= maximum, std::string(key) + " is outside supported limits");
    return static_cast<std::size_t>(raw);
  }
  const auto raw = object.at(key).get<std::int64_t>();
  need(std::cmp_greater_equal(raw, minimum) && std::cmp_less_equal(raw, maximum),
       std::string(key) + " is outside supported limits");
  return static_cast<std::size_t>(raw);
}

std::size_t cellIndex(std::size_t i, std::size_t j, std::size_t k, std::size_t nx, std::size_t ny)
{
  return (k * ny + j) * nx + i;
}

Point xyPoint(const Json& value)
{
  need(value.is_array() && value.size() == 2 && value[0].is_number() && value[1].is_number(),
       "trace point must be [x,y]");
  const Point result{value[0].get<double>(), value[1].get<double>()};
  need(std::isfinite(result[0]) && std::isfinite(result[1]), "trace point must be finite");
  return result;
}

struct Box {
  std::array<int, 3> lo;
  std::array<int, 3> hi;
};

std::vector<Box> boxesFromMask(const std::vector<unsigned char>& mask, int nx, int ny, int nz)
{
  std::vector<unsigned char> remaining = mask;
  const auto occupied = [&](int i, int j, int k) { return remaining[cellIndex(i, j, k, nx, ny)] != 0; };
  std::vector<Box> result;
  for (int k = 0; k < nz; ++k)
    for (int j = 0; j < ny; ++j) {
      int i = 0;
      while (i < nx) {
        while (i < nx && !occupied(i, j, k)) ++i;
        if (i == nx) break;
        const int begin = i;
        while (i < nx && occupied(i, j, k)) ++i;
        int endY = j + 1;
        while (endY < ny) {
          bool full = true;
          for (int x = begin; x < i; ++x) full = full && occupied(x, endY, k);
          if (!full) break;
          ++endY;
        }
        int endZ = k + 1;
        while (endZ < nz) {
          bool full = true;
          for (int y = j; y < endY && full; ++y)
            for (int x = begin; x < i; ++x)
              if (!occupied(x, y, endZ)) {
                full = false;
                break;
              }
          if (!full) break;
          ++endZ;
        }
        for (int z = k; z < endZ; ++z)
          for (int y = j; y < endY; ++y)
            for (int x = begin; x < i; ++x) remaining[cellIndex(x, y, z, nx, ny)] = 0;
        result.push_back({.lo = {begin, j, k}, .hi = {i, endY, endZ}});
      }
    }
  return result;
}

}  // namespace

Json boardem(const Json& args)
{
  need(args.is_object(), "boardem request must be an object");
  for (const auto& [key, unused] : args.items()) {
    (void)unused;
    need(key == "project" || key == "board" || key == "method" || key == "simulation" || key == "er" ||
           key == "sigmaSm" || key == "airCells",
         "boardem request contains unsupported field: " + key);
  }
  need(args.contains("method") && args.at("method").is_string(),
       "method must be fdtd, gpufdtd, fem or sparsefem");
  const std::string method = args.at("method").get<std::string>();
  const bool timeDomain = method == "gpufdtd" || method == "fdtd";
  const bool sparse = method == "sparsefem";
  need(timeDomain || sparse || method == "fem", "method must be fdtd, gpufdtd, fem or sparsefem");
  need(args.contains("simulation") && args.at("simulation").is_object(),
       "simulation must contain raw solver arguments without materials");
  Json board;
  if (args.contains("project")) {
    need(!args.contains("board"), "provide project or board, not both");
    const Json inspected = execute({{"action", "inspect"}, {"project", args.at("project")}});
    need(inspected.contains("report") && inspected.at("report").contains("assembly"),
         "project does not contain an assembled PCB");
    board = scadagent::pcb(inspected.at("report").at("assembly")).at("expanded");
  } else {
    need(args.contains("board") && args.at("board").is_object(), "board or project is required");
    const Json checked = scadagent::pcb(args.at("board"));
    need(checked.at("valid").get<bool>(), "boardem requires a valid PCB board");
    board = checked.value("expanded", args.at("board"));
  }
  need(!args.at("simulation").contains("materials"),
       "simulation must omit materials; boardem derives them from PCB geometry");
  const Json empty = Json::array();
  need(board.value("planes", empty).is_array() && board.value("planes", empty).empty(),
       "boardem currently requires planes to be removed or routed as explicit copper geometry");
  const double width = numeric(board, "width", 0, true), height = numeric(board, "height", 0, true),
               thickness = numeric(board, "thickness", 1.6);
  const double er = numeric(args, "er", 4.2), sigma = numeric(args, "sigmaSm", 0.0);
  need(width > 0 && height > 0 && thickness > 0 && er >= 1 && er <= 100 && sigma >= 0 && sigma <= 1e7,
       "board dimensions or dielectric properties are out of range");

  const Json& raw = args.at("simulation");
  need(!raw.contains("action"), "simulation must not specify action");
  const int axisMax = method == "gpufdtd" ? 512 : 256;
  std::size_t nx = 0, ny = 0, nz = 0;
  if (timeDomain) {
    nx = integer(raw, "nx", 3, axisMax);
    ny = integer(raw, "ny", 3, axisMax);
    nz = integer(raw, "nz", 3, axisMax);
  } else {
    need(raw.contains("mesh") && raw.at("mesh").is_array() && raw.at("mesh").size() == 3,
         "FEM simulation requires mesh:[nx,ny,nz]");
    nx = integer(Json{{"mesh", raw.at("mesh")[0]}}, "mesh", 2, sparse ? 32 : 8);
    ny = integer(Json{{"mesh", raw.at("mesh")[1]}}, "mesh", 2, sparse ? 32 : 8);
    nz = integer(Json{{"mesh", raw.at("mesh")[2]}}, "mesh", 2, sparse ? 32 : 8);
  }
  const std::size_t airCells =
    args.contains("airCells") ? integer(args, "airCells", 0, 16) : (timeDomain ? 1 : 0);
  need(nz > 2 * airCells, "airCells must leave at least one physical board cell in z");
  const std::size_t slabCells = nz - 2 * airCells;
  const double dx = width / static_cast<double>(nx), dy = height / static_cast<double>(ny),
               dz = thickness / static_cast<double>(slabCells);
  const std::size_t cellCount = nx * ny * nz;
  need(cellCount <= (method == "gpufdtd" ? 2'000'000u
                     : timeDomain        ? 250'000u
                     : sparse            ? 2304u
                                         : 512u),
       "boardem grid exceeds solver cell limits");

  const Json& pads = board.value("pads", empty);
  const Json& traces = board.value("traces", empty);
  const Json& vias = board.value("vias", empty);
  need(pads.is_array() && traces.is_array() && vias.is_array(), "expanded PCB geometry must be arrays");
  std::size_t segmentCount = 0;
  for (const auto& trace : traces) {
    need(trace.contains("points") && trace.at("points").is_array() && trace.at("points").size() >= 2,
         "each trace requires at least two points");
    segmentCount += trace.at("points").size() - 1;
  }
  std::size_t geometryCount = pads.size() + vias.size() + segmentCount;
  for (const auto& pad : pads)
    geometryCount += scadagent::pads::shapes(scadagent::pads::outline(pad)).size() - 1;
  const auto unplated = scadagent::pads::unplated(board);
  const std::size_t work = geometryCount + unplated.size();
  need(work <= 2048 && cellCount <= 20'000'000 / std::max<std::size_t>(1, work),
       "boardem voxelization exceeds bounded geometry work");

  std::vector<unsigned char> metal(cellCount, 0);
  const auto zCellForLayer = [&](int layer) {
    const int boardLayers = board.value("layers", 1);
    need(layer >= 1 && layer <= boardLayers, "copper layer is outside board stack");
    const double z = thickness * static_cast<double>(boardLayers - layer) /
                     static_cast<double>(std::max(1, boardLayers - 1));
    const auto offset = std::min(slabCells - 1, static_cast<std::size_t>(std::floor(z / dz)));
    return airCells + offset;
  };
  const auto paintAnnulus = [&](double cx, double cy, double outer, double inner, int firstK,
                                int lastK) {
    const int i0 = std::max(0, static_cast<int>(std::floor((cx - outer) / dx)));
    const int i1 = std::min(static_cast<int>(nx) - 1, static_cast<int>(std::floor((cx + outer) / dx)));
    const int j0 = std::max(0, static_cast<int>(std::floor((cy - outer) / dy)));
    const int j1 = std::min(static_cast<int>(ny) - 1, static_cast<int>(std::floor((cy + outer) / dy)));
    for (int k = firstK; k <= lastK; ++k)
      for (int j = j0; j <= j1; ++j)
        for (int i = i0; i <= i1; ++i) {
          const double x = (static_cast<double>(i) + 0.5) * dx - cx;
          const double y = (static_cast<double>(j) + 0.5) * dy - cy;
          const double d2 = x * x + y * y;
          if (d2 <= outer * outer + 1e-12 && d2 + 1e-12 >= inner * inner)
            metal[cellIndex(i, j, k, nx, ny)] = 1;
        }
  };
  // Every cell whose centre lies on one of the shapes, or strictly inside them for a hole.
  const auto forCells = [&](const std::vector<scadagent::pads::Shape>& copper, int firstK, int lastK,
                            double reach, const auto& mark) {
    double left = width, right = 0, bottom = height, top = 0;
    for (const auto& shape : copper)
      for (const auto& p : shape.points) {
        left = std::min(left, p[0] - shape.radius);
        right = std::max(right, p[0] + shape.radius);
        bottom = std::min(bottom, p[1] - shape.radius);
        top = std::max(top, p[1] + shape.radius);
      }
    const int i0 = std::max(0, static_cast<int>(std::floor(left / dx)));
    const int i1 = std::min(static_cast<int>(nx) - 1, static_cast<int>(std::floor(right / dx)));
    const int j0 = std::max(0, static_cast<int>(std::floor(bottom / dy)));
    const int j1 = std::min(static_cast<int>(ny) - 1, static_cast<int>(std::floor(top / dy)));
    for (int j = j0; j <= j1; ++j)
      for (int i = i0; i <= i1; ++i) {
        const Point center{(i + 0.5) * dx, (j + 0.5) * dy};
        if (scadagent::pads::gap(copper, {{.points = {center}, .radius = 0}}) > reach) continue;
        for (int k = firstK; k <= lastK; ++k) mark(i, j, k);
      }
  };
  for (const auto& pad : pads) {
    const double x = numeric(pad, "x", 0, true), y = numeric(pad, "y", 0, true),
                 diameter = numeric(pad, "diameter", 0, true);
    const double drill = numeric(pad, "drill", 0);
    const bool through = drill > 0;
    const int layer = pad.value("layer", 1);
    const int first = through ? static_cast<int>(airCells) : static_cast<int>(zCellForLayer(layer));
    const int last = through ? static_cast<int>(nz - airCells - 1) : first;
    const auto outline = scadagent::pads::outline(pad);
    const auto hole = scadagent::pads::hole(pad);
    if (outline.round() && !(hole && hole->slot())) {
      paintAnnulus(x, y, diameter / 2, through ? drill / 2 : 0, first, last);
      continue;
    }
    std::vector<unsigned char> bore(nx * ny, 0);
    if (hole)
      forCells({scadagent::pads::bore(*hole)}, 0, 0, -1e-12,
               [&](int i, int j, int) { bore[cellIndex(i, j, 0, nx, ny)] = 1; });
    forCells(scadagent::pads::shapes(outline), first, last, 1e-12, [&](int i, int j, int k) {
      if (!bore[cellIndex(i, j, 0, nx, ny)]) metal[cellIndex(i, j, k, nx, ny)] = 1;
    });
  }
  for (const auto& trace : traces) {
    const double lineWidth = numeric(trace, "width", 0, true);
    const int k = static_cast<int>(zCellForLayer(trace.value("layer", 1)));
    const auto& points = trace.at("points");
    for (std::size_t p = 1; p < points.size(); ++p) {
      const Point a = xyPoint(points[p - 1]);
      const Point b = xyPoint(points[p]);
      const double r = lineWidth / 2;
      const int i0 = std::max(0, static_cast<int>(std::floor((std::min(a[0], b[0]) - r) / dx)));
      const int i1 = std::min(static_cast<int>(nx) - 1,
                              static_cast<int>(std::floor((std::max(a[0], b[0]) + r) / dx)));
      const int j0 = std::max(0, static_cast<int>(std::floor((std::min(a[1], b[1]) - r) / dy)));
      const int j1 = std::min(static_cast<int>(ny) - 1,
                              static_cast<int>(std::floor((std::max(a[1], b[1]) + r) / dy)));
      for (int j = j0; j <= j1; ++j)
        for (int i = i0; i <= i1; ++i) {
          const Point center{(i + 0.5) * dx, (j + 0.5) * dy};
          if (segmentDistance(center, center, a, b) <= r + 1e-12) metal[cellIndex(i, j, k, nx, ny)] = 1;
        }
    }
  }
  for (const auto& via : vias) {
    const double x = numeric(via, "x", 0, true), y = numeric(via, "y", 0, true),
                 diameter = numeric(via, "diameter", 0, true), drill = numeric(via, "drill", 0, true);
    const int from = via.value("fromLayer", 1), to = via.value("toLayer", board.value("layers", 1));
    need(from >= 1 && to >= from && to <= board.value("layers", 1), "via has an invalid layer span");
    const auto top = static_cast<int>(zCellForLayer(from));
    const auto bottom = static_cast<int>(zCellForLayer(to));
    paintAnnulus(x, y, diameter / 2, drill / 2, std::min(top, bottom), std::max(top, bottom));
  }
  // Unplated holes remove the laminate and any copper in it. They stay background air.
  std::vector<unsigned char> open(cellCount, 0);
  for (const auto& hole : unplated)
    forCells({scadagent::pads::bore(hole)}, static_cast<int>(airCells),
             static_cast<int>(nz - airCells - 1), -1e-12, [&](int i, int j, int k) {
               open[cellIndex(i, j, k, nx, ny)] = 1;
               metal[cellIndex(i, j, k, nx, ny)] = 0;
             });
  const std::size_t holeCells =
    static_cast<std::size_t>(std::ranges::count(open, static_cast<unsigned char>(1)));
  const std::size_t metalCells =
    static_cast<std::size_t>(std::ranges::count(metal, static_cast<unsigned char>(1)));
  const auto metalBoxes =
    boxesFromMask(metal, static_cast<int>(nx), static_cast<int>(ny), static_cast<int>(nz));
  const std::size_t maxBoxes = timeDomain ? 64 : 128;
  need(geometryCount == 0 || metalCells > 0, "Grid missed all copper. Refine the mesh before solving.");
  // Split dielectric around copper so the same material assignment is valid
  // for both solvers, including FEM's non-overlap constraint.
  std::vector<unsigned char> substrate(cellCount);
  for (std::size_t i = nx * ny * airCells; i < cellCount - nx * ny * airCells; ++i)
    substrate[i] = static_cast<unsigned char>(metal[i] == 0 && open[i] == 0);
  const auto dielectric =
    boxesFromMask(substrate, static_cast<int>(nx), static_cast<int>(ny), static_cast<int>(nz));
  need(metalBoxes.size() + dielectric.size() <= maxBoxes,
       "Too many material boxes. Simplify geometry or change resolution.");
  Json boxes = Json::array();
  for (const auto& box : dielectric)
    boxes.push_back({{"min", box.lo}, {"max", box.hi}, {"er", er}, {"sigmaSm", sigma}});
  for (const auto& box : metalBoxes)
    boxes.push_back({{"min", box.lo}, {"max", box.hi}, {"er", 1.0}, {"sigmaSm", 0.0}, {"pec", true}});

  Json simulation = raw;
  simulation["materials"] = {{"backgroundEr", 1.0}, {"backgroundSigmaSm", 0.0}, {"boxes", boxes}};
  if (timeDomain) {
    simulation["dxMm"] = dx;
    simulation["dyMm"] = dy;
    simulation["dzMm"] = dz;
  } else {
    simulation["width"] = width;
    simulation["height"] = height;
    simulation["thickness"] = dz * static_cast<double>(nz);
    simulation["mesh"] = Json::array({nx, ny, nz});
    simulation["epsr"] = 1.0;
    simulation["conductivity"] = 0.0;
  }
  Json result = method == "gpufdtd" ? gpufdtd(simulation)
                : sparse            ? sparsefem(simulation)
                : timeDomain        ? fdtd(simulation)
                                    : fem(simulation);
  result["method"] = method;
  result["voxelization"] = {
    {"method", method},
    {"nx", nx},
    {"ny", ny},
    {"nz", nz},
    {"dxMm", dx},
    {"dyMm", dy},
    {"dzMm", dz},
    {"airCells", airCells},
    {"substrateCells", nx * ny * slabCells - metalCells - holeCells},
    {"metalCells", metalCells},
    {"metalBoxes", metalBoxes.size()},
    {"materialBoxes", boxes.size()},
    {"limitations",
     Json::array(
       {"Copper is voxelized at cell centers; sub-cell copper and surface roughness are not modeled.",
        "Rectangular plane pours are not supported by boardem."})}};
  if (!unplated.empty()) result["voxelization"]["holeCells"] = holeCells;
  return result;
}

}  // namespace scadagent::eda
