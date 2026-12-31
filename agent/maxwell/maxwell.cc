#include "maxwell.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstddef>
#include <numbers>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
#include "agent.h"

namespace scadagent::eda {
namespace {

constexpr double kC0 = 299792458.0;
constexpr double kMu0 = 1.25663706212e-6;
constexpr double kEps0 = 1.0 / (kMu0 * kC0 * kC0);
constexpr double kEta0 = kMu0 * kC0;
constexpr double kPi = std::numbers::pi;
constexpr std::size_t kMaxSamples = 4096;
using Complex = std::complex<double>;

double positive_number(const Json& args, const char *key)
{
  if (!args.contains(key) || !args.at(key).is_number()) {
    throw std::invalid_argument(std::string("missing numeric field '") + key + "'");
  }
  const double value = args.at(key).get<double>();
  if (!(value > 0.0) || !std::isfinite(value)) {
    throw std::invalid_argument(std::string(key) + " must be positive and finite");
  }
  return value;
}

double nonnegative_number(const Json& args, const char *key)
{
  if (!args.contains(key) || !args.at(key).is_number()) {
    throw std::invalid_argument(std::string("missing numeric field '") + key + "'");
  }
  const double value = args.at(key).get<double>();
  if (!(value >= 0.0) || !std::isfinite(value)) {
    throw std::invalid_argument(std::string(key) + " must be nonnegative and finite");
  }
  return value;
}

Json complex_json(Complex value)
{
  const double magnitude = std::abs(value);
  if (!std::isfinite(value.real()) || !std::isfinite(value.imag()) || !std::isfinite(magnitude)) {
    throw std::runtime_error("Maxwell calculation produced a non-finite complex value");
  }
  const double db = 20.0 * std::log10(std::max(magnitude, 1e-300));
  const double phase = std::arg(value) * 180.0 / kPi;
  return Json{{"real", value.real()},
              {"imag", value.imag()},
              {"magnitude", magnitude},
              {"db", db},
              {"phaseDeg", phase}};
}

Complex positive_root(Complex value)
{
  Complex root = std::sqrt(value);
  if (root.real() < 0.0 || (root.real() == 0.0 && root.imag() < 0.0)) root = -root;
  return root;
}

struct Port {
  Complex gamma;
  Complex impedance;
  double cutoff = 0.0;
};

Port port(double frequency, const std::string& mode, double width_m, double height_m,
          Complex relative_epsilon)
{
  const double omega = 2.0 * kPi * frequency;
  const double k0 = omega / kC0;
  if (mode == "tem") {
    const Complex refractive_index = positive_root(relative_epsilon);
    const Complex gamma = Complex(0.0, k0) * refractive_index;
    const Complex impedance = kEta0 * (height_m / width_m) / refractive_index;
    return Port{.gamma = gamma, .impedance = impedance, .cutoff = 0.0};
  }
  const double kc = kPi / width_m;
  const double cutoff = kC0 * kc / (2.0 * kPi);
  const Complex gamma = positive_root(Complex(kc * kc, 0.0) - (k0 * k0) * relative_epsilon);
  if (std::abs(gamma) < 1e-30) throw std::invalid_argument("frequency is too close to TE10 cutoff");
  const Complex impedance = Complex(0.0, omega * kMu0) / gamma;
  return Port{.gamma = gamma, .impedance = impedance, .cutoff = cutoff};
}

}  // namespace

Json maxwell(const Json& args)
{
  if (!args.is_object()) throw std::invalid_argument("maxwell arguments must be an object");
  const std::string mode = args.value("mode", std::string("te10"));
  if (mode != "te10" && mode != "tem") throw std::invalid_argument("mode must be te10 or tem");
  const double a_mm = positive_number(args, "aMm");
  const double b_mm = positive_number(args, "bMm");
  const double length_mm = nonnegative_number(args, "lengthMm");
  const double er_inf = positive_number(args, "erInf");
  const double delta_er = nonnegative_number(args, "deltaEr");
  const double tau_ps = nonnegative_number(args, "tauPs");
  const double conductivity = nonnegative_number(args, "conductivitySm");
  if (a_mm < 0.001 || b_mm < 0.001 || er_inf < 1.0 || er_inf > 100.0 || delta_er > 100.0 ||
      tau_ps > 1e9 || conductivity > 1e9 || a_mm > 10000.0 || b_mm > 10000.0 || length_mm > 1e7) {
    throw std::invalid_argument("material and geometry values exceed physical input limits");
  }
  if (!args.contains("frequenciesHz") || !args.at("frequenciesHz").is_array() ||
      args.at("frequenciesHz").empty() || args.at("frequenciesHz").size() > kMaxSamples) {
    throw std::invalid_argument("frequenciesHz must contain 1 to 4096 frequencies");
  }
  const double width = a_mm * 1e-3;
  const double height = b_mm * 1e-3;
  const double length = length_mm * 1e-3;
  const double tau = tau_ps * 1e-12;
  std::vector<double> frequencies;
  frequencies.reserve(args.at("frequenciesHz").size());
  for (const auto& item : args.at("frequenciesHz")) {
    if (!item.is_number()) throw std::invalid_argument("frequenciesHz entries must be numeric");
    const double frequency = item.get<double>();
    if (!(frequency >= 1.0 && frequency <= 1e15) || !std::isfinite(frequency)) {
      throw std::invalid_argument("frequenciesHz entries must be in [1, 1e15] Hz");
    }
    if (!frequencies.empty() && frequency <= frequencies.back()) {
      throw std::invalid_argument("frequenciesHz must be strictly increasing");
    }
    frequencies.push_back(frequency);
  }

  Json samples = Json::array();
  for (const double frequency : frequencies) {
    const double omega = 2.0 * kPi * frequency;
    const double omega_tau = omega * tau;
    const Complex epsilon =
      er_inf + delta_er / Complex(1.0, omega_tau) - Complex(0.0, conductivity / (omega * kEps0));
    const Port air = port(frequency, mode, width, height, Complex(1.0, 0.0));
    if (mode == "te10" && frequency <= air.cutoff) {
      throw std::invalid_argument("all TE10 port frequencies must be above the air-filled cutoff");
    }
    const Port dielectric = port(frequency, mode, width, height, epsilon);
    const Complex reflection =
      (dielectric.impedance - air.impedance) / (dielectric.impedance + air.impedance);
    const Complex propagation = std::exp(-dielectric.gamma * length);
    const Complex round_trip = propagation * propagation;
    const Complex denominator = Complex(1.0, 0.0) - reflection * reflection * round_trip;
    if (std::abs(denominator) < 1e-14)
      throw std::runtime_error("singular slab resonance in Maxwell solution");
    const Complex s11 = reflection * (Complex(1.0, 0.0) - round_trip) / denominator;
    const Complex s21 = (Complex(1.0, 0.0) - reflection * reflection) * propagation / denominator;
    samples.push_back(
      Json{{"frequencyHz", frequency},
           {"cutoffHz", air.cutoff},
           {"epsilonComplex", Json{{"real", epsilon.real()}, {"imag", epsilon.imag()}}},
           {"gammaPerM", Json{{"alpha", dielectric.gamma.real()}, {"beta", dielectric.gamma.imag()}}},
           {"impedanceOhm",
            Json{{"real", dielectric.impedance.real()}, {"imag", dielectric.impedance.imag()}}},
           {"s11", complex_json(s11)},
           {"s21", complex_json(s21)}});
  }
  const Json first = samples.front();
  const Json last = samples.back();
  return Json{{"valid", true},
              {"mode", mode},
              {"summary", Json{{"aMm", a_mm},
                               {"bMm", b_mm},
                               {"lengthMm", length_mm},
                               {"erInf", er_inf},
                               {"deltaEr", delta_er},
                               {"erStatic", er_inf + delta_er},
                               {"tauPs", tau_ps},
                               {"conductivitySm", conductivity},
                               {"cutoffHz", first.at("cutoffHz")},
                               {"frequencyStartHz", frequencies.front()},
                               {"frequencyStopHz", frequencies.back()},
                               {"sampleCount", frequencies.size()}}},
              {"samples", std::move(samples)},
              {"crossCheck", Json{{"zeroLengthIdentityApplicable", length_mm == 0.0},
                                  {"firstSampleS21Db", first.at("s21").at("db")},
                                  {"lastSampleS21Db", last.at("s21").at("db")}}}};
}

}  // namespace scadagent::eda
