#include "glb.h"
#include "agent.h"
#include "mesh.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>

namespace scadagent::draft {
namespace {
void word(std::string& data, std::uint32_t x)
{
  for (unsigned i = 0; i < 32; i += 8) data.push_back(static_cast<char>((x >> i) & 255u));
}
}  // namespace

std::string glb(const std::filesystem::path& stl, double substrateTop)
{
  const auto mesh = loadMesh(stl);
  const auto count = mesh.triangles.size() * 3;
  std::string buffer;
  buffer.reserve(count * 12);
  auto scene = Json::parse(R"({
    "asset":{"version":"2.0","generator":"OpenSCAD Agent preview"},
    "scene":0,"scenes":[{"nodes":[0]}],"nodes":[{"mesh":0,"name":"PCB preview"}],
    "meshes":[{"primitives":[]}],
    "materials":[], "buffers":[{}],"bufferViews":[{"buffer":0,"target":34962}],
    "accessors":[]
  })");
  // Palette bands in the single-sided SCAD adapter only. No electrical
  // property, identity or connectivity is recovered from the preview.
  const std::array<std::array<double, 4>, 3> palette{
    {{0.026, 0.235, 0.152, 1}, {0.97, 0.52, 0.115, 1}, {0.69, 0.78, 0.87, 1}}};
  for (std::size_t band = 0; band < palette.size(); ++band) {
    const auto start = buffer.size();
    std::array<float, 3> lo{1e9F, 1e9F, 1e9F}, hi{-1e9F, -1e9F, -1e9F};
    for (const auto& face : mesh.triangles) {
      const auto top =
        std::max({mesh.points[face[0]].z, mesh.points[face[1]].z, mesh.points[face[2]].z}) +
        mesh.size.z / 2;
      const std::size_t group = substrateTop <= 0 || top <= substrateTop + 1e-5 ? 0
                                : top <= substrateTop + 0.03501                 ? 1
                                                                                : 2;
      if (group != band) continue;
      for (const auto index : face) {
        const auto p = mesh.points.at(index) * 0.001;
        const std::array xyz{static_cast<float>(p.x), static_cast<float>(p.z), static_cast<float>(-p.y)};
        for (std::size_t i = 0; i < 3; ++i) {
          lo[i] = std::min(lo[i], xyz[i]);
          hi[i] = std::max(hi[i], xyz[i]);
          word(buffer, std::bit_cast<std::uint32_t>(xyz[i]));
        }
      }
    }
    if (buffer.size() == start) continue;
    const auto id = scene.at("accessors").size();
    scene["materials"].push_back({{"pbrMetallicRoughness",
                                   {{"baseColorFactor", palette[band]},
                                    {"metallicFactor", band ? 0.32 : 0.0},
                                    {"roughnessFactor", 0.58}}}});
    scene["meshes"][0]["primitives"].push_back({{"attributes", {{"POSITION", id}}}, {"material", id}});
    scene["accessors"].push_back({{"bufferView", 0},
                                  {"componentType", 5126},
                                  {"type", "VEC3"},
                                  {"byteOffset", start},
                                  {"count", (buffer.size() - start) / 12},
                                  {"min", lo},
                                  {"max", hi}});
  }
  scene["buffers"][0]["byteLength"] = buffer.size();
  scene["bufferViews"][0]["byteLength"] = buffer.size();
  scene["bufferViews"][0]["byteStride"] = 12;
  auto json = scene.dump();
  while (json.size() % 4) json += ' ';
  std::string file = "glTF";
  word(file, 2);
  word(file, static_cast<std::uint32_t>(28 + json.size() + buffer.size()));
  word(file, static_cast<std::uint32_t>(json.size()));
  file += "JSON";
  file += json;
  word(file, static_cast<std::uint32_t>(buffer.size()));
  word(file, 0x004e4942);
  file += buffer;
  return file;
}
}  // namespace scadagent::draft
