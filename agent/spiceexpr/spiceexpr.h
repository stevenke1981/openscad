#pragma once
#include <map>
#include <string>
namespace scadagent::eda {
double spiceValue(const std::string& token, const std::map<std::string, double>& parameters);
}
