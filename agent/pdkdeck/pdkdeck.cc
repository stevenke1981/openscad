#include "pdkdeck.h"

#include <cmath>
#include <map>
#include <stdexcept>
#include <string>

namespace scadagent::eda {
std::string applyBinning(std::map<std::string, double>& params, double width, double length)
{
  const auto lookup = [&](const std::string& name, double fallback = 0.) {
    const auto it = params.find(name);
    return it == params.end() ? fallback : it->second;
  };
  const double unit = lookup("BINUNIT", 1.);
  if (unit != 0 && unit != 1 && unit != 2) throw std::invalid_argument("unsupported BINUNIT");
  params.erase("BINUNIT");
  const double scale = unit == 1 ? 1e-6 : 1.;
  const double le = length - 2 * lookup("LINT"), we = width - 2 * lookup("WINT");
  for (const std::string key :
       {"VTH0",  "U0",    "K1",    "K2",    "VSAT",  "UA",    "UB",      "UC",
        "RDSW",  "ETA0",  "PCLM",  "DVT0",  "DVT1",  "DVT2",  "NFACTOR", "VOFF",
        "AGIDL", "BGIDL", "CGIDL", "EGIDL", "AGISL", "BGISL", "CGISL",   "EGISL"}) {
    const std::string lk = "L" + key, wk = "W" + key, pk = "P" + key;
    if (!params.contains(lk) && !params.contains(wk) && !params.contains(pk)) continue;
    if (!params.contains(key) || !(le > 0 && we > 0))
      throw std::invalid_argument("binning needs a base parameter and positive effective geometry for " +
                                  key);
    for (const auto *extra : {"LL", "LW", "LWL", "WL", "WW", "WWL", "XL", "XW"})
      if (lookup(extra) != 0)
        throw std::invalid_argument(std::string("unsupported geometry correction for binning: ") +
                                    extra);
    const double il = scale / le, iw = scale / we;
    const double value = lookup(key) + lookup(lk) * il + lookup(wk) * iw + lookup(pk) * il * iw;
    if (!std::isfinite(value)) throw std::invalid_argument("nonfinite binned parameter " + key);
    params[key] = value;
    params.erase(lk);
    params.erase(wk);
    params.erase(pk);
  }
  return unit == 1 ? "micron" : "metre";
}
}  // namespace scadagent::eda
