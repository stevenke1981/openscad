#include "boardem/boardem.h"

#include <cassert>
#include <cstddef>
#include <stdexcept>
#include <string>
#include "agent.h"

namespace {
using scadagent::Json;

Json board()
{
  return {{"width", 8},
          {"height", 8},
          {"thickness", 1.6},
          {"clearance", 0.2},
          {"layers", 4},
          {"pads",
           Json::array(
             {{{"name", "P1"}, {"net", "SIG"}, {"x", 1.5}, {"y", 4}, {"diameter", 1.4}, {"layer", 1}},
              {{"name", "P2"}, {"net", "SIG"}, {"x", 6.5}, {"y", 4}, {"diameter", 1.4}, {"layer", 1}}})},
          {"traces", Json::array({{{"id", "T1"},
                                   {"net", "SIG"},
                                   {"width", 1.2},
                                   {"layer", 1},
                                   {"points", {{1.5, 4}, {6.5, 4}}}}})},
          {"vias", Json::array({{{"id", "V1"},
                                 {"net", "SIG"},
                                 {"x", 6},
                                 {"y", 4},
                                 {"diameter", 0.6},
                                 {"drill", 0.3},
                                 {"kind", "blind"},
                                 {"fromLayer", 1},
                                 {"toLayer", 2}}})}};
}

Json request(const std::string& method)
{
  Json sim;
  if (method == "fdtd") {
    sim = {{"nx", 16},
           {"ny", 16},
           {"nz", 8},
           {"steps", 120},
           {"sampleStride", 4},
           {"cflSafety", 0.9},
           {"source",
            {{"component", "ex"},
             {"index", {3, 3, 4}},
             {"frequencyHz", 1e9},
             {"amplitudeVPerM", 1.0},
             {"pulseWidthCycles", 2}}},
           {"probe", {{"component", "ex"}, {"index", {13, 13, 4}}}},
           {"frequenciesHz", {5e8, 1e9}},
           {"slice", {{"component", "ex"}, {"axis", "z"}, {"index", 4}}}};
  } else {
    sim = {{"mesh", {3, 3, 4}},
           {"epsr", 4.2},
           {"conductivity", 0.01},
           {"frequenciesHz", {5e9, 6e9}},
           {"source", {{"x", 1}, {"y", 1}, {"z", 1.2}, {"axis", "x"}, {"amplitude", 1}}},
           {"slice", {{"z", 1.2}, {"nx", 5}, {"ny", 5}}}};
  }
  return {{"method", method}, {"board", board()}, {"simulation", sim},
          {"er", 4.2},        {"sigmaSm", 0.015}, {"airCells", 1}};
}
}  // namespace

int main()
{
  using scadagent::Json;
  const Json fdtdBase = scadagent::eda::boardem(request("fdtd"));
  assert(fdtdBase.at("method") == "fdtd");
  assert(fdtdBase.at("voxelization").at("metalCells").get<std::size_t>() > 0);
  assert(fdtdBase.at("voxelization").at("materialBoxes").get<std::size_t>() <= 64);
  assert(fdtdBase.at("grid").at("dxMm") == 0.5);

  Json wider = request("fdtd");
  wider["board"]["traces"][0]["width"] = 1.6;
  const Json fdtdWide = scadagent::eda::boardem(wider);
  assert(fdtdWide.at("voxelization").at("metalCells") > fdtdBase.at("voxelization").at("metalCells"));
  assert(fdtdWide.at("samples") != fdtdBase.at("samples"));

  const Json femBase = scadagent::eda::boardem(request("fem"));
  assert(femBase.at("method") == "fem");
  assert(femBase.at("voxelization").at("metalCells").get<std::size_t>() > 0);
  assert(femBase.at("voxelization").at("materialBoxes").get<std::size_t>() <= 128);
  Json femWithBarrel = request("fem");
  femWithBarrel["board"]["vias"].push_back(
    {{"id", "V2"}, {"net", "SIG"}, {"x", 4.22}, {"y", 4.0}, {"diameter", 0.6}, {"drill", 0.3}});
  const Json femChanged = scadagent::eda::boardem(femWithBarrel);
  assert(femChanged.at("voxelization").at("metalCells") > femBase.at("voxelization").at("metalCells"));
  assert(femChanged.at("fieldSlice") != femBase.at("fieldSlice"));

  Json bad = request("fdtd");
  bad["board"]["planes"] = Json::array({{{"net", "GND"}, {"layer", 3}}});
  bool threw = false;
  try {
    (void)scadagent::eda::boardem(bad);
  } catch (const std::invalid_argument&) {
    threw = true;
  }
  assert(threw);
}
