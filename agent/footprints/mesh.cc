#include "footprints/mesh.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numeric>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>
#include "agent.h"

namespace scadagent::body {
namespace {
using Vector = std::array<double, 3>;

Vector minus(const Vector& a, const Vector& b)
{
  return {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
}

Vector cross(const Vector& a, const Vector& b)
{
  return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}

// Six times the signed volume of the tetrahedron between the origin and one face.
double wedge(const Mesh& mesh, std::size_t face)
{
  const auto& [a, b, c] = mesh.faces[face];
  const auto normal = cross(mesh.points[b], mesh.points[c]);
  const auto& p = mesh.points[a];
  return p[0] * normal[0] + p[1] * normal[1] + p[2] * normal[2];
}

void turn(Mesh& mesh, Shell& shell)
{
  for (const auto face : shell.faces) std::swap(mesh.faces[face][1], mesh.faces[face][2]);
  shell.volume = -shell.volume;
}

bool contains(const Shell& outer, const Shell& inner)
{
  for (const std::size_t axis : {0uz, 1uz, 2uz})
    if (outer.low.at(axis) > inner.low.at(axis) || outer.high.at(axis) < inner.high.at(axis))
      return false;
  return true;
}
}  // namespace

std::vector<Shell> shells(const Mesh& mesh)
{
  std::vector<std::size_t> parent(mesh.points.size());
  std::iota(parent.begin(), parent.end(), 0uz);
  const auto root = [&](std::size_t i) {
    while (parent[i] != i) i = parent[i] = parent[parent[i]];
    return i;
  };
  for (const auto& face : mesh.faces)
    for (const std::size_t corner : {1uz, 2uz}) parent[root(face.at(corner))] = root(face[0]);
  std::vector<Shell> result;
  std::unordered_map<std::size_t, std::size_t> numbers;
  for (std::size_t i = 0; i < mesh.faces.size(); ++i) {
    const auto [found, added] = numbers.try_emplace(root(mesh.faces[i][0]), result.size());
    if (added) {
      result.emplace_back();
      result.back().low = result.back().high = mesh.points[mesh.faces[i][0]];
    }
    auto& shell = result[found->second];
    shell.faces.push_back(i);
    shell.volume += wedge(mesh, i) / 6;
    for (const auto point : mesh.faces[i])
      for (const std::size_t axis : {0uz, 1uz, 2uz}) {
        shell.low.at(axis) = std::min(shell.low.at(axis), mesh.points[point].at(axis));
        shell.high.at(axis) = std::max(shell.high.at(axis), mesh.points[point].at(axis));
      }
  }
  return result;
}

Mesh checkMesh(const Json& source, const std::string& name)
{
  const auto require = [&](bool ok, const auto& what) {
    if (!ok) throw std::invalid_argument("Mesh of " + name + " " + std::string(what()));
  };
  require(source.is_object(), [] { return "must be an object with points and faces"; });
  for (const auto& [key, value] : source.items()) {
    (void)value;
    require(key == "points" || key == "faces" || key == "color",
            [&] { return "has the unknown field " + key; });
  }
  const auto list = [&](const char *key, std::size_t limit) -> const Json& {
    require(source.contains(key) && source.at(key).is_array() && source.at(key).size() >= 4 &&
              source.at(key).size() <= limit,
            [&] { return "needs 4 to " + std::to_string(limit) + " " + key + ". Simplify the model"; });
    return source.at(key);
  };
  Mesh mesh;
  const auto& points = list("points", maxMeshPoints);
  mesh.points.reserve(points.size());
  for (std::size_t i = 0; i < points.size(); ++i) {
    const auto& item = points[i];
    require(item.is_array() && item.size() == 3,
            [&] { return "points[" + std::to_string(i) + "] must be [x,y,z]"; });
    Vector point{};
    for (const std::size_t axis : {0uz, 1uz, 2uz}) {
      require(item[axis].is_number() && std::isfinite(item[axis].get<double>()) &&
                std::abs(item[axis].get<double>()) <= 1000,
              [&] { return "points[" + std::to_string(i) + "] needs finite numbers within 1000 mm"; });
      point.at(axis) = item[axis].get<double>();
    }
    mesh.points.push_back(point);
  }
  const auto& faces = list("faces", maxMeshFaces);
  mesh.faces.reserve(faces.size());
  std::unordered_map<std::uint64_t, int> edges;
  edges.reserve(3 * faces.size());
  const auto key = [](std::size_t from, std::size_t to) {
    return (static_cast<std::uint64_t>(from) << 32) | static_cast<std::uint64_t>(to);
  };
  mesh.bottom = std::numeric_limits<double>::infinity();
  mesh.top = -mesh.bottom;
  for (std::size_t i = 0; i < faces.size(); ++i) {
    const auto& item = faces[i];
    const auto where = [&](const char *what) { return "faces[" + std::to_string(i) + "] " + what; };
    require(item.is_array() && item.size() == 3, [&] { return where("must be a triangle [i,j,k]"); });
    std::array<std::size_t, 3> face{};
    for (const std::size_t corner : {0uz, 1uz, 2uz}) {
      require(item[corner].is_number_integer() && item[corner] >= 0 && item[corner] < mesh.points.size(),
              [&] { return where("names a point that does not exist"); });
      face.at(corner) = item[corner].get<std::size_t>();
    }
    const auto normal = cross(minus(mesh.points[face[1]], mesh.points[face[0]]),
                              minus(mesh.points[face[2]], mesh.points[face[0]]));
    require(face[0] != face[1] && face[1] != face[2] && face[2] != face[0] &&
              std::hypot(normal[0], normal[1], normal[2]) > 1e-10,
            [&] { return where("is degenerate: its three points lie on one line"); });
    for (const std::size_t corner : {0uz, 1uz, 2uz}) {
      ++edges[key(face.at(corner), face.at((corner + 1) % 3))];
      mesh.bottom = std::min(mesh.bottom, mesh.points[face.at(corner)][2]);
      mesh.top = std::max(mesh.top, mesh.points[face.at(corner)][2]);
    }
    mesh.faces.push_back(face);
  }
  for (const auto& face : mesh.faces)
    for (const std::size_t corner : {0uz, 1uz, 2uz}) {
      const std::size_t a = face.at(corner), b = face.at((corner + 1) % 3);
      const auto back = edges.find(key(b, a));
      const int same = edges.at(key(a, b)), other = back == edges.end() ? 0 : back->second;
      const auto edge = [&] {
        return "between points " + std::to_string(a) + " and " + std::to_string(b);
      };
      require(same + other == 2, [&] {
        return "is not closed: the edge " + edge() + " belongs to " + std::to_string(same + other) +
               " faces, every edge needs exactly 2. Weld the points and close the holes";
      });
      require(same == 1, [&] {
        return "has faces in different directions at the edge " + edge() +
               ". List the points of every face in the same direction";
      });
    }
  if (source.contains("color")) {
    const auto& color = source.at("color");
    require(color.is_array() && color.size() == 3, [] { return "color must be [r,g,b]"; });
    for (const std::size_t i : {0uz, 1uz, 2uz}) {
      require(color[i].is_number() && color[i] >= 0 && color[i] <= 1,
              [] { return "color needs numbers from 0 to 1"; });
      mesh.color.at(i) = color[i].get<double>();
    }
  }
  // Shells in the other direction are turned. A shell inside another one is a cavity and stays.
  auto parts = shells(mesh);
  double total = 0;
  for (const auto& shell : parts) total += shell.volume;
  if (total < 0)
    for (auto& shell : parts) turn(mesh, shell);
  for (auto& shell : parts) {
    require(std::abs(shell.volume) > 1e-9, [] { return "has a shell without volume"; });
    if (shell.volume < 0 &&
        std::ranges::none_of(
          parts, [&](const Shell& other) { return other.volume > 0 && contains(other, shell); }))
      turn(mesh, shell);
  }
  return mesh;
}

}  // namespace scadagent::body
