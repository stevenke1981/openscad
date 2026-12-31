#include "mesh.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <cstdio>
#include <fstream>
#include <ios>
#include <locale>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace scadagent::draft {
namespace {
constexpr std::size_t maxFaces = 100000;
std::uint32_t word(const char *data)
{
  std::uint32_t n = 0;
  for (unsigned i = 0; i < 4; ++i)
    n |= static_cast<std::uint32_t>(static_cast<unsigned char>(data[i])) << (i * 8u);
  return n;
}
}  // namespace
Vec Vec::unit() const
{
  const double length = std::sqrt(dot(*this));
  if (length == 0) throw std::invalid_argument("Degenerate drawing direction");
  return *this * (1 / length);
}

Mesh loadMesh(const std::filesystem::path& path)
{
  namespace fs = std::filesystem;
  if (!fs::is_regular_file(fs::symlink_status(path)) || fs::hard_link_count(path) != 1)
    throw std::invalid_argument("Expected an unlinked regular STL file");
  const auto size = fs::file_size(path);
  if (size > 32uz * 1024 * 1024) throw std::invalid_argument("Drawing STL exceeds 32 MiB");
  std::ifstream file(path, std::ios::binary);
  std::string data(size, '\0');
  if (!file.read(data.data(), static_cast<std::streamsize>(size)) || file.peek() != EOF)
    throw std::runtime_error("Cannot read STL");
  Mesh result;
  std::map<Vec, std::size_t> index;
  Vec lo{1e9, 1e9, 1e9}, hi{-1e9, -1e9, -1e9};
  const auto facet = [&](const std::array<Vec, 3>& vertices) {
    const auto normal = (vertices[1] - vertices[0]).cross(vertices[2] - vertices[0]);
    if (normal.dot(normal) == 0) return;
    Triangle tri{};
    for (std::size_t i = 0; i < 3; ++i) {
      const auto p = vertices[i];
      if (!(std::abs(p.x) <= 1e9 && std::abs(p.y) <= 1e9 && std::abs(p.z) <= 1e9))
        throw std::invalid_argument("Non-finite or oversized STL coordinates");
      const auto [it, added] = index.emplace(p, index.size());
      if (added) result.points.push_back(p);
      tri[i] = it->second;
      lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
      hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
    }
    result.triangles.push_back(tri);
  };
  // Some binary writers also start their header with "solid".
  const std::size_t count = size >= 84 ? word(data.data() + 80) : 0;
  if (size >= 84 && count <= (size - 84) / 50 && size == 84 + count * 50) {
    if (count > maxFaces) throw std::invalid_argument("Drawing exceeds 100000 facets");
    for (std::size_t i = 0; i < count; ++i) {
      std::array<Vec, 3> vertices{};
      const char *pos = data.data() + 84 + i * 50 + 12;
      const auto coord = [&]() {
        const auto f = std::bit_cast<float>(word(pos));
        pos += 4;
        return f;
      };
      for (auto& p : vertices) p = {coord(), coord(), coord()};
      facet(vertices);
    }
  } else {
    std::istringstream input(std::move(data));
    input.imbue(std::locale::classic());
    std::string token;
    const auto expect = [&](const char *key) {
      if (!(input >> token) || token != key)
        throw std::invalid_argument(std::string("Malformed ASCII STL, expected ") + key);
    };
    const auto point = [&]() {
      Vec p{};
      if (!(input >> p.x >> p.y >> p.z)) throw std::invalid_argument("Malformed STL coordinate");
      return p;
    };
    std::size_t faces = 0;
    while (input >> token) {
      if (token != "solid") throw std::invalid_argument("Expected ASCII or binary STL");
      std::getline(input, token);
      while (true) {
        if (!(input >> token)) throw std::invalid_argument("Incomplete STL solid");
        if (token == "endsolid") {
          std::getline(input, token);
          break;
        }
        if (token != "facet" || ++faces > maxFaces)
          throw std::invalid_argument("Invalid STL facet or more than 100000 facets");
        expect("normal");
        (void)point();
        expect("outer");
        expect("loop");
        std::array<Vec, 3> vertices{};
        for (auto& p : vertices) {
          expect("vertex");
          p = point();
        }
        expect("endloop");
        expect("endfacet");
        facet(vertices);
      }
    }
  }
  if (result.triangles.empty()) throw std::invalid_argument("STL has no nondegenerate faces");
  result.size = hi - lo;
  const auto center = (hi + lo) * 0.5;
  // OpenSCAD may traverse the same solids in different orders. Number by
  // position, and rotate (never reverse) faces to preserve their winding.
  std::vector<std::size_t> remap(index.size());
  std::size_t next = 0;
  for (const auto& [p, old] : index) {
    result.points[next] = p - center;
    remap[old] = next++;
  }
  for (auto& triangle : result.triangles) {
    for (auto& id : triangle) id = remap[id];
    std::ranges::rotate(triangle, std::ranges::min_element(triangle));
  }
  std::ranges::sort(result.triangles);
  return result;
}
}  // namespace scadagent::draft
