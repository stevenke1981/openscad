#pragma once

#include "../agent.h"

#include <string_view>

namespace scadagent::eda {
// Component action "body": turns the contents of a 3D model file into the "mesh" of a library entry.
//   {"action":"body", "modelPath": name, "offset"?: [x,y,z] mm, "rotation"?: [x,y,z] degrees,
//    "scale"?: [x,y,z], "color"?: [r,g,b], "tolerance"?: mm, "component"?: document}
// .step and .stp need OpenCASCADE, .stl does not. The transform is the one of a (model ...) entry in a
// KiCad footprint. "component" supplies it from its footprint, explicit fields win.
//   -> {"valid", "mesh", "height"?, "bounds", "transform", "warnings"}
Json modelMesh(const Json& request, std::string_view file);
}  // namespace scadagent::eda
