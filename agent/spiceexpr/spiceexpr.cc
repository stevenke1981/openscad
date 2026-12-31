#include "spiceexpr.h"
#include <charconv>
#include <cmath>
#include <cstddef>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>

namespace scadagent::eda {
namespace {
// Only arithmetic on finite SI values. No simulator commands or function calls.
class Arithmetic
{
public:
  Arithmetic(std::string_view input, const std::map<std::string, double>& params)
    : rest(input), symbols(params)
  {
  }
  double read()
  {
    if (rest.size() > 4096) throw std::invalid_argument("SPICE expression exceeds 4096 bytes");
    double result = 0;
    if (take('{')) {
      result = sum(0);
      if (!take('}')) throw std::invalid_argument("Expected closing brace in SPICE expression");
    } else {
      const double sign = take('-') ? -1 : 1;
      if (sign == 1) take('+');
      result = sign * literal();
    }
    spaces();
    if (!rest.empty()) throw std::invalid_argument("Unexpected SPICE expression suffix");
    return result;
  }

private:
  std::string_view rest;
  const std::map<std::string, double>& symbols;
  void spaces()
  {
    while (!rest.empty() && (rest.front() == ' ' || rest.front() == '\t')) rest.remove_prefix(1);
  }
  bool take(char c)
  {
    spaces();
    if (rest.empty() || rest.front() != c) return false;
    rest.remove_prefix(1);
    return true;
  }
  static double checked(double x)
  {
    if (!std::isfinite(x)) throw std::invalid_argument("Non-finite SPICE expression");
    return x;
  }
  static bool alpha(char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); }
  std::string word(bool digits)
  {
    std::string name;
    while (!rest.empty()) {
      const char c = rest.front();
      if (!alpha(c) && !(digits && (c == '_' || (c >= '0' && c <= '9')))) break;
      name += c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c;
      rest.remove_prefix(1);
    }
    return name;
  }
  double literal()
  {
    if (rest.empty() || (!(rest.front() >= '0' && rest.front() <= '9') && rest.front() != '.'))
      throw std::invalid_argument("Expected SPICE numeric literal");
    double value = 0;
    const auto [end, err] =
      std::from_chars(rest.data(), rest.data() + rest.size(), value, std::chars_format::general);
    if (err != std::errc{}) throw std::invalid_argument("Invalid SPICE number");
    rest.remove_prefix(static_cast<std::size_t>(end - rest.data()));
    const auto suffix = word(false);
    static const std::map<std::string, double> factors{
      {"", 1},     {"T", 1e12}, {"G", 1e9},  {"MEG", 1e6}, {"K", 1e3},
      {"M", 1e-3}, {"U", 1e-6}, {"N", 1e-9}, {"P", 1e-12}, {"F", 1e-15}};
    const auto it = factors.find(suffix);
    if (it == factors.end()) throw std::invalid_argument("Unsupported SPICE scale suffix " + suffix);
    return checked(value * it->second);
  }
  double atom(int depth)
  {
    if (depth > 32) throw std::invalid_argument("SPICE expression nesting exceeds 32 levels");
    if (take('-')) return -atom(depth + 1);
    if (take('+')) return atom(depth + 1);
    if (take('(')) {
      const auto value = sum(depth + 1);
      if (!take(')')) throw std::invalid_argument("Missing closing parenthesis");
      return value;
    }
    if (!rest.empty() && (alpha(rest.front()) || rest.front() == '_')) {
      const auto key = word(true);
      const auto it = symbols.find(key);
      if (it == symbols.end()) throw std::invalid_argument("Undefined SPICE parameter " + key);
      return checked(it->second);
    }
    return literal();
  }
  double product(int depth)
  {
    double x = atom(depth);
    for (;;) {
      if (take('*')) x = checked(x * atom(depth));
      else if (take('/')) {
        const double divisor = atom(depth);
        if (divisor == 0) throw std::invalid_argument("Division by zero in SPICE expression");
        x = checked(x / divisor);
      } else return x;
    }
  }
  double sum(int depth)
  {
    double x = product(depth);
    for (;;) {
      if (take('+')) x = checked(x + product(depth));
      else if (take('-')) x = checked(x - product(depth));
      else return x;
    }
  }
};
}  // namespace
double spiceValue(const std::string& token, const std::map<std::string, double>& parameters)
{
  return Arithmetic(token, parameters).read();
}
}  // namespace scadagent::eda
