#include "mesh.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <map>
#include <stdexcept>
#include <utility>
#include <vector>

namespace scadagent::draft {
namespace {
// The visibility pass works in model-diagonal units. Positive Z points at the observer.
constexpr double epsilon = 1e-8;
struct Box {
  double left = 2, right = -2, top = 2, bottom = -2, nearZ = -2;
  void include(Vec p)
  {
    left = std::min(left, p.x);
    right = std::max(right, p.x);
    top = std::min(top, p.y);
    bottom = std::max(bottom, p.y);
    nearZ = std::max(nearZ, p.z);
  }
  bool misses(Vec a, Vec b) const
  {
    return left > std::max(a.x, b.x) + epsilon || right < std::min(a.x, b.x) - epsilon ||
           top > std::max(a.y, b.y) + epsilon || bottom < std::min(a.y, b.y) - epsilon ||
           nearZ <= std::min(a.z, b.z) + epsilon;
  }
};
struct Face {
  Vec a, b, c, normal;
};
struct Edge {
  Vec normal;
  bool crease = false, outline = false, boundary = true;
};
using Interval = std::pair<double, double>;

// Clip the edge parameter to all three projected half-planes and to the part
// behind the face. A nearer triangle can hide just the middle of a long line.
void occlude(const Face& f, Vec a, Vec b, std::vector<Interval>& spans)
{
  double start = 0, stop = 1;
  const auto clip = [&](double u, double v) {
    if (u < 0 && v < 0) return false;
    if (u < 0) start = std::max(start, u / (u - v));
    if (v < 0) stop = std::min(stop, u / (u - v));
    return stop - start > epsilon;
  };
  const auto side = [&](Vec p, Vec q) {
    const Vec d = q - p;
    return clip(d.cross(a - p).z + 1e-14, d.cross(b - p).z + 1e-14);
  };
  // Snap touching endpoints to the actual plane. Offsetting the whole plane
  // leaves a tiny false visible segment at each corner on a hidden edge.
  const auto depth = [&](Vec p) {
    const double distance = (f.a - p).dot(f.normal);
    return std::abs(distance) < epsilon ? 0.0 : distance;
  };
  const double u = depth(a), v = depth(b);
  if ((u > 0 || v > 0) && clip(u, v) && side(f.a, f.b) && side(f.b, f.c) && side(f.c, f.a))
    spans.emplace_back(start, stop);
}

struct Node {
  Box bounds;
  std::size_t first = 0, last = 0, left = 0, right = 0;
};
class FaceIndex
{
public:
  std::vector<Face> faces;
  void build()
  {
    if (!faces.empty()) split(0, faces.size());
  }
  void query(Vec a, Vec b, std::vector<Interval>& spans)
  {
    if (!nodes.empty()) visit(nodes.size() - 1, a, b, spans);
  }

private:
  std::vector<Node> nodes;
  std::size_t work = 0;
  std::size_t split(std::size_t first, std::size_t last)
  {
    Node node;
    node.first = first;
    node.last = last;
    for (std::size_t i = first; i < last; ++i) {
      const auto& f = faces[i];
      node.bounds.include(f.a);
      node.bounds.include(f.b);
      node.bounds.include(f.c);
    }
    if (last - first > 8) {
      const auto mid = first + (last - first) / 2;
      const auto& box = node.bounds;
      const bool horizontal = box.right - box.left > box.bottom - box.top;
      std::ranges::nth_element(faces.begin() + first, faces.begin() + mid, faces.begin() + last, {},
                               [horizontal](const Face& f) {
                                 const auto p = f.a + f.b + f.c;
                                 return horizontal ? p.x : p.y;
                               });
      node.left = split(first, mid);
      node.right = split(mid, last);
    }
    nodes.push_back(node);
    return nodes.size() - 1;
  }
  void visit(std::size_t i, Vec a, Vec b, std::vector<Interval>& spans)
  {
    if (++work > 12000000)
      throw std::invalid_argument("Drawing visibility budget exceeded. Reduce mesh detail");
    const auto& node = nodes[i];
    if (node.bounds.misses(a, b)) return;
    if (node.last - node.first <= 8) {
      for (auto j = node.first; j < node.last; ++j) occlude(faces[j], a, b, spans);
    } else {
      visit(node.left, a, b, spans);
      visit(node.right, a, b, spans);
    }
  }
};
}  // namespace

Projection project(const Mesh& mesh, Vec towards, Vec vertical, bool hidden)
{
  const auto z = towards.unit(), x = vertical.cross(z).unit(), y = z.cross(x);
  const double diagonal = std::sqrt(mesh.size.dot(mesh.size));
  if (diagonal < 1e-6) throw std::invalid_argument("Model is too small to project");
  std::vector<Vec> points;
  Box box;
  for (auto const p : mesh.points) {
    const auto q = Vec{p.dot(x), p.dot(y), p.dot(z)} * (1 / diagonal);
    points.push_back(q);
    box.include(q);
  }
  std::map<std::pair<std::size_t, std::size_t>, Edge> edges;
  FaceIndex index;
  for (const auto& t : mesh.triangles) {
    const Vec a = points[t[0]], b = points[t[1]], c = points[t[2]];
    const auto cross = (b - a).cross(c - a);
    if (cross.dot(cross) < 1e-32) continue;
    const auto n = cross.unit();
    if (n.z > epsilon) index.faces.push_back({.a = a, .b = b, .c = c, .normal = n});
    else if (n.z < -epsilon) index.faces.push_back({.a = a, .b = c, .c = b, .normal = n * (-1)});
    for (std::size_t i = 0; i < 3; ++i) {
      const auto key = std::minmax(t[i], t[(i + 1) % 3]);
      auto [it, added] = edges.try_emplace(key, Edge{.normal = n});
      if (added) continue;
      auto& edge = it->second;
      edge.boundary = false;
      // Preserve hard breaks (over 25 degrees) and smooth silhouettes,
      // but never draw the arbitrary diagonals of planar facets.
      if (edge.normal.dot(n) < 0.906307787) edge.crease = true;
      if ((edge.normal.z > epsilon) != (n.z > epsilon)) edge.outline = true;
    }
  }
  index.build();
  Projection result;
  result.width = (box.right - box.left) * diagonal;
  result.height = (box.bottom - box.top) * diagonal;
  std::vector<Interval> spans;
  for (const auto& [key, edge] : edges) {
    if (!(edge.boundary || edge.crease || edge.outline)) continue;
    const auto a = points[key.first], b = points[key.second], d = b - a;
    if (d.x * d.x + d.y * d.y < epsilon * epsilon) continue;
    spans.clear();
    index.query(a, b, spans);
    std::ranges::sort(spans);
    const auto emit = [&](double from, double to, bool covered) {
      if (to - from <= epsilon || (covered && !hidden)) return;
      if (result.lines.size() >= 150000) throw std::invalid_argument("Drawing has too many segments");
      result.lines.push_back(
        {.a = (a + d * from) * diagonal, .b = (a + d * to) * diagonal, .hidden = covered});
    };
    // Union adjacent occlusions before emitting dashes. Otherwise a hidden
    // line restarts its dash pattern at every triangulation boundary.
    double cursor = 0, coverStart = 0;
    for (const auto& [start, stop] : spans) {
      if (stop <= cursor) continue;
      if (start > cursor + epsilon) {
        emit(coverStart, cursor, true);
        emit(cursor, start, false);
        coverStart = start;
      }
      cursor = stop;
      if (cursor >= 1) break;
    }
    emit(coverStart, cursor, true);
    emit(cursor, 1, false);
  }
  return result;
}
}  // namespace scadagent::draft
