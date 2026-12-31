#include "agent.h"
#include "revb.h"
#include "cam/cam.h"
#include <format>
#include <map>
#include <stdexcept>
#include <string>

namespace scadagent::eda::power::revb {
void plate(Json& files, const Json& board)
{
  std::map<double, int> tools;
  std::string header = "M48\nMETRIC,TZ\n", hits;
  for (const auto& p : board.at("pads")) {
    const double x = p.at("x"), y = p.at("y"), bore = p.at("drill");
    const auto [it, added] = tools.try_emplace(bore, static_cast<int>(tools.size()) + 1);
    if (added) header += std::format("T{:02}C{:.4f}\n", it->second, bore);
    hits += std::format("T{:02}\n", it->second);
    if (p.contains("slot")) {
      const double dx = (p.at("slot")[0].get<double>() - bore) / 2,
                   dy = (p.at("slot")[1].get<double>() - bore) / 2;
      hits += std::format("X{:.4f}Y{:.4f}G85X{:.4f}Y{:.4f}\n", x - dx, y - dy, x + dx, y + dy);
    } else hits += std::format("X{:.4f}Y{:.4f}\n", x, y);
  }
  files["PTH.drl"] = header + "%\nG90\nG05\n" + hits + "M30\n";
  // Only the two shell stakes use this aperture. Round contacts use an
  // enlarged 1 mm land for an annular ring at both ends of the 0.8 mm slot.
  for (auto& [name, value] : files.items()) {
    if (!name.ends_with(".gbr") || name == "Edge.gbr" || name == "F_Silk.gbr") continue;
    const bool mask = name.ends_with("Mask.gbr");
    auto& data = value.get_ref<std::string&>();
    const std::string from = mask ? "C,1.200000*%" : "C,1.100000*%";
    const auto pos = data.find(from);
    if (pos == std::string::npos || data.find(from, pos + 1) != std::string::npos)
      throw std::runtime_error("Missing dedicated USB shield aperture");
    data.replace(pos, from.size(), mask ? "O,1.200000X2.200000*%" : "O,1.100000X2.100000*%");
    if (cam({{"gerber", data}}).at("valid") != true) throw std::runtime_error("Obround CAM failure");
  }
}
}  // namespace scadagent::eda::power::revb
