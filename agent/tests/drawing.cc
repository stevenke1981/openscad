#include "agent.h"
#include "drawing/mesh.h"

#include <algorithm>
#include <bit>
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <fstream>
#include <ios>
#include <string>
#include <vector>

int main()
{
  using namespace scadagent;
  using draft::Vec;
  // An edge along X spans [-3,3]. The nearer square obscures [-1,1].
  const draft::Mesh scene{
    .points = {{-3, 0, 0}, {3, 0, 0}, {0, 0, -1}, {-1, -1, -1}, {1, -1, -1}, {1, -1, 1}, {-1, -1, 1}},
    .triangles = {{0, 1, 2}, {3, 4, 5}, {5, 6, 3}},
    .size = {6, 1, 2}};
  const Vec front{0, -1, 0}, up{0, 0, 1};
  const auto projection = draft::project(scene, front, up, true);
  int visible = 0, hidden = 0;
  for (const auto& line : projection.lines) {
    if (line.a.y == 0 && line.b.y == 0) {
      assert(std::abs(line.b.x - line.a.x - 2) < 1e-6);
      if (line.hidden) {
        ++hidden;
        assert(std::abs(line.a.x + 1) < 1e-6);
      } else ++visible;
    }
  }
  assert(visible == 2 && hidden == 1);
  const auto rear = draft::project(scene, {0, 1, 0}, up, false);
  assert(std::ranges::any_of(rear.lines, [](const auto& line) {
    return std::abs(line.a.x - 3) < 1e-8 && std::abs(line.b.x + 3) < 1e-8;
  }));
  const auto root =
    fs::temp_directory_path() /
    ("drawing-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  if (!fs::create_directory(root)) return 1;
  Session session(root, {});
  const auto rejects = [&](const Json& args) {
    try {
      session.call("drawing", args);
    } catch (const std::exception&) {
      return true;
    }
    return false;
  };
  std::ofstream(root / "invalid.stl") << "solid bad\nfacet normal 1 2 3\n";
  assert(rejects({{"path", "invalid.stl"}}));
  assert(rejects({{"path", "../example.stl"}}));
  assert(rejects({{"path", "no.scad"}}));

  // Binary STL with a misleading ASCII prefix and a rectangular face.
  std::ofstream file(root / "face.stl", std::ios::binary);
  auto const word = [&](std::uint32_t n) {
    for (unsigned i = 0; i < 4; ++i) file.put(static_cast<char>((n >> (8u * i)) & 255u));
  };
  file << "solid" << std::string(75, ' ');
  word(2);
  for (const auto& t :
       std::vector<std::vector<float>>{{0, 0, 0, 4, 0, 0, 4, 0, 3}, {0, 0, 0, 4, 0, 3, 0, 0, 3}}) {
    word(0);
    word(0);
    word(0);
    for (float const v : t) word(std::bit_cast<std::uint32_t>(v));
    file.write("\0\0", 2);
  }
  file.close();
  Json args{{"path", "face.stl"}, {"view", "front"}, {"title", "接頭 <A> & B"}, {"scale", 1}};
  auto result = session.call("drawing", args);
  assert(result.at("views").size() == 1);
  assert(result.at("views")[0].at("visibleSegments") == 4);
  assert(result.at("size") == Json::array({4, 0, 3}));
  assert(result.at("svg").get<std::string>().contains("接頭 &lt;A&gt; &amp; B"));
  assert(session.call("drawing", args) == result);
  std::ofstream(root / "ordered.stl")
    << "solid part\n"
       "facet normal 0 -1 0 outer loop vertex 4 0 3 vertex 0 0 3 vertex 0 0 0 endloop endfacet\n"
       "facet normal 0 -1 0 outer loop vertex 4 0 0 vertex 4 0 3 vertex 0 0 0 endloop "
       "endfacet\nendsolid\n";
  auto swapped = args;
  swapped["path"] = "ordered.stl";
  assert(session.call("drawing", swapped) == result);
  swapped["paper"] = "A4";
  const auto small = session.call("drawing", swapped);
  assert(small.at("svg").get<std::string>().contains("width='297mm' height='210mm'"));
  assert(small.at("paper") == "A4" && small.at("scale") == 1);
  swapped["paper"] = "A0";
  assert(rejects(swapped));
  assert(rejects({{"path", "face.stl"}, {"view", "missing"}}));
  assert(rejects({{"path", "face.stl"}, {"view", "front"}, {"scale", 500}}));
  assert(rejects({{"path", "face.stl"}, {"output", "x.png"}}));
  assert(session.state().at("revision") == 0);
  assert(rejects({{"path", "face.stl"}, {"view", "front"}, {"scale", true}}));
  args["output"] = "face.svg";
  const auto saved = session.call("drawing", args);
  assert(!saved.contains("svg") && fs::file_size(root / "face.svg") > 500);
  assert(rejects(args));
  assert(session.state().at("revision") == 1);
  fs::remove_all(root);
}
