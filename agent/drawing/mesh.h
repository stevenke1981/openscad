#pragma once
#include <array>
#include <cstddef>
#include <compare>
#include <filesystem>
#include <vector>

namespace scadagent::draft {
struct Vec {
  double x = 0, y = 0, z = 0;
  constexpr Vec() = default;
  constexpr Vec(double xValue, double yValue, double zValue) : x(xValue), y(yValue), z(zValue) {}
  auto operator<=>(const Vec&) const = default;
  Vec operator-(Vec v) const { return {x - v.x, y - v.y, z - v.z}; }
  Vec operator+(Vec v) const { return {x + v.x, y + v.y, z + v.z}; }
  Vec operator*(double s) const { return {x * s, y * s, z * s}; }
  double dot(Vec v) const { return x * v.x + y * v.y + z * v.z; }
  Vec cross(Vec v) const { return {y * v.z - z * v.y, z * v.x - x * v.z, x * v.y - y * v.x}; }
  Vec unit() const;
};
using Triangle = std::array<std::size_t, 3>;
struct Mesh {
  std::vector<Vec> points;
  std::vector<Triangle> triangles;
  Vec size;
};
struct Segment {
  Vec a, b;
  bool hidden;
};
struct Projection {
  double width = 0, height = 0;
  std::vector<Segment> lines;
};
Mesh loadMesh(const std::filesystem::path& path);
Projection project(const Mesh& mesh, Vec towards, Vec vertical, bool hidden);
}  // namespace scadagent::draft
