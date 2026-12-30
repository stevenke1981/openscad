#include "../vendor/vendor.h"

#include <iostream>
#include <stdexcept>
#include <string>
#include "agent.h"

namespace {
void require(bool value, const std::string& message)
{
  if (!value) throw std::runtime_error(message);
}
template <class Fn>
void mustThrow(Fn&& fn, const std::string& message)
{
  try {
    fn();
  } catch (const std::invalid_argument& error) {
    require(std::string(error.what()).find(message) != std::string::npos,
            "unexpected diagnostic: " + std::string(error.what()));
    return;
  }
  throw std::runtime_error("expected rejection: " + message);
}
}  // namespace

int main()
{
  using scadagent::Json;
  using scadagent::parseVendor;
  using scadagent::vendorModel;
  using scadagent::vendorModels;

  const Json all = vendorModels(Json::object());
  require(all["models"].size() >= 5, "catalog entry count");
  for (const Json& item : all["models"]) {
    require(item["type"] == "D" || item["type"] == "Q" || item["type"] == "M", "device type");
    require(item.contains("manufacturer") && item.contains("part") && item.contains("source") &&
              item.contains("provenance") && item.contains("limitations"),
            "traceable metadata");
    const Json card = parseVendor(item["definition"].get<std::string>());
    require(card["id"] == item["id"] && card["type"] == item["type"] && card["definition"].is_string(),
            "catalog definition parses through the strict local parser");
  }
  require(vendorModels(Json{{"id", "NEX_BAT54"}})["models"].size() == 1, "id filter");
  require(vendorModels(Json{{"manufacturer", "onsemi"}})["models"].size() == 2, "manufacturer filter");
  require(vendorModel("AOS_AO3400A")["type"] == "M", "single model type");
  mustThrow([] { vendorModels(Json{{"id", "NO_SUCH_PART"}}); }, "unknown vendor model id");
  mustThrow([] { vendorModels(Json{{"manufacturer", "Unknown Devices"}}); },
            "unknown vendor manufacturer");

  const Json parsed = parseVendor(".model my_test NPN(IS=6.7f CJC=4p BF=100)");
  require(parsed["id"] == "MY_TEST" && parsed["type"] == "Q" && parsed["spiceType"] == "NPN",
          "normalized model identity");
  require(parsed["definition"] == ".model MY_TEST NPN(BF=100 CJC=4e-12 IS=6.700000000000001e-15)",
          "normalized definition");
  require(parseVendor(".model X D(N=1.2 IS=1u)")["type"] == "D", "diode model type");
  require(parseVendor(".model Y PMOS(VTO=-0.9 KP=9.6)")["type"] == "M", "MOS model type");

  mustThrow([] { parseVendor(".include evil\n.model X D(IS=1u)"); }, "control characters");
  mustThrow([] { parseVendor(".model X D(IS=1u) ; .include evil"); }, "parentheses");
  mustThrow([] { parseVendor(".model X D(IS=1u IS=2u)"); }, "duplicate model parameter");
  mustThrow([] { parseVendor(".model X D(VTO=1)"); }, "unsupported parameter");
  mustThrow([] { parseVendor(".model X D(N=100)"); }, "outside the accepted range");
  mustThrow([] { parseVendor(".model X Q(BF=100)"); }, "model type must be");
  mustThrow([] { parseVendor(".model 9BAD D(IS=1u)"); }, "model id must");
  mustThrow([] { parseVendor(".model X D(IS=nan)"); }, "finite number");
  mustThrow([] { parseVendor(std::string(".model X D(IS=1u)\x01")); }, "control characters");
  mustThrow([] { parseVendor(std::string(4097, 'x')); }, "4096 bytes");

  std::cout << "vendor catalog tests passed\n";
  return 0;
}
