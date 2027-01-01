#pragma once

#include "agent.h"

#include <array>
#include <cstddef>
#include <string>
#include <vector>

// Triangle mesh of a library entry, the 3D body of a custom part:
//   "mesh": {"points": [[x,y,z]..], "faces": [[i,j,k]..], "color"?: [r,g,b]}
// mm in the frame of the footprint: board Y up, top view, z = 0 on the board surface.
// Free of OCCT and geometry libraries, so the standalone electrical library can check entries with it.
namespace scadagent::body {

inline constexpr std::size_t maxMeshPoints = 20'000, maxMeshFaces = 40'000;

struct Mesh {
  std::vector<std::array<double, 3>> points;
  std::vector<std::array<std::size_t, 3>> faces;  // counterclockwise seen from outside the material
  std::array<double, 3> color{0.24, 0.26, 0.30};
  double top = 0, bottom = 0;  // z range of the faces
};

// Connected part of a mesh. A cavity inside another shell has a negative volume.
struct Shell {
  std::vector<std::size_t> faces;
  std::array<double, 3> low{}, high{};
  double volume = 0;
};

// Checks limits and indices, that the mesh is closed with all faces in one direction and that no face is
// degenerate. Both directions are accepted, the result always faces outwards. Throws
// std::invalid_argument and names `name`.
Mesh checkMesh(const Json& mesh, const std::string& name);

std::vector<Shell> shells(const Mesh& mesh);

}  // namespace scadagent::body
