#include "agent.h"
#include "tolerance.h"

#include <algorithm>
#include <cmath>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>

namespace scadagent::eda::tolerance_detail {
namespace {
double nonnegative(const Json& value, const std::string& label)
{
  if (!value.is_number()) throw std::invalid_argument(label + " must be numeric");
  const double result = value.get<double>();
  if (!std::isfinite(result) || result < 0 || result > 1000)
    throw std::invalid_argument(label + " must be finite and between 0 and 1000 mm");
  return result;
}

std::string requiredId(const Json& item)
{
  if (!item.is_object() || !item.contains("id") || !item.at("id").is_string() ||
      item.at("id").get_ref<const std::string&>().empty())
    throw std::invalid_argument("each tolerance contributor requires a non-empty id");
  return item.at("id").get<std::string>();
}
}  // namespace

Json stack(const Json& items)
{
  if (!items.is_array() || items.size() > 128)
    throw std::invalid_argument("toleranceStack must contain at most 128 contributors");
  std::set<std::string> ids;
  Json contributors = Json::array();
  double plusTotal = 0, minusTotal = 0;
  for (const auto& item : items) {
    const std::string id = requiredId(item);
    if (!ids.insert(id).second) throw std::invalid_argument("tolerance contributor ids must be unique");
    if (!item.contains("kind") || !item.at("kind").is_string())
      throw std::invalid_argument("tolerance contributor kind is required");
    const std::string kind = item.at("kind").get<std::string>();
    double plus = 0, minus = 0, allowance = 0;
    if (kind == "bilateral") {
      if (!item.contains("plusMm") || !item.contains("minusMm"))
        throw std::invalid_argument("bilateral tolerance requires plusMm and minusMm");
      plus = nonnegative(item.at("plusMm"), "plusMm");
      minus = nonnegative(item.at("minusMm"), "minusMm");
      allowance = std::max(plus, minus);
    } else if (kind == "geometric") {
      if (!item.contains("toleranceMm"))
        throw std::invalid_argument("geometric tolerance requires toleranceMm");
      allowance = nonnegative(item.at("toleranceMm"), "toleranceMm");
      plus = minus = allowance;
    } else if (kind == "position") {
      if (!item.contains("zoneDiameterMm"))
        throw std::invalid_argument("position tolerance requires zoneDiameterMm");
      allowance = nonnegative(item.at("zoneDiameterMm"), "zoneDiameterMm") / 2;
      plus = minus = allowance;
    } else throw std::invalid_argument("tolerance kind must be bilateral, geometric or position");
    for (const auto& [key, value] : item.items()) {
      (void)value;
      if (key != "id" && key != "kind" && key != "plusMm" && key != "minusMm" && key != "toleranceMm" &&
          key != "zoneDiameterMm")
        throw std::invalid_argument("unsupported tolerance contributor field: " + key);
    }
    plusTotal += plus;
    minusTotal += minus;
    contributors.push_back(
      {{"id", id}, {"kind", kind}, {"allowanceMm", allowance}, {"plusMm", plus}, {"minusMm", minus}});
  }
  const double worstCase = std::max(plusTotal, minusTotal);
  return {{"contributors", std::move(contributors)},
          {"plusStackMm", plusTotal},
          {"minusStackMm", minusTotal},
          {"worstCaseMm", worstCase},
          {"method", "algebraic worst-case; no RSS reduction"}};
}
}  // namespace scadagent::eda::tolerance_detail
