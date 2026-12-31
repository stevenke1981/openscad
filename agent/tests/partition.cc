#include "../partition/partition.h"
#include <cmath>
#include <cstddef>
#include <exception>
#include <iostream>
#include <stdexcept>
#include <string>
#include "agent.h"
namespace {
using scadagent::Json;
void need(bool ok, const char *why)
{
  if (!ok) throw std::runtime_error(why);
}
Json fixture(int slabs)
{
  return {{"backend", "cpu"},  {"nx", 12},
          {"ny", 10},          {"nz", 11},
          {"iterations", 900}, {"tolerance", 1e-6},
          {"slabs", slabs},    {"source", {{"index", {6, 5, 5}}, {"value", 1.0}}}};
}
void cpuSlabs()
{
  const auto one = scadagent::eda::partition(fixture(1)), many = scadagent::eda::partition(fixture(3));
  need(one.at("valid") && many.at("valid"), "CPU solve failed to converge");
  need(many.at("slabs").size() == 3, "virtual slab count missing");
  for (std::size_t z = 0; z < one.at("potential").size(); ++z)
    for (std::size_t y = 0; y < one.at("potential")[z].size(); ++y)
      for (std::size_t x = 0; x < one.at("potential")[z][y].size(); ++x)
        need(std::abs(one.at("potential")[z][y][x].get<double>() -
                      many.at("potential")[z][y][x].get<double>()) < 1e-12,
             "host halo exchange changed CPU solution");
  need(many.at("fieldSlice").at("values").size() == 10, "central XY slice missing");
}
void errors()
{
  auto a = fixture(2);
  a["iterations"] = 1;
  a["tolerance"] = 1e-12;
  need(!scadagent::eda::partition(a).at("valid").get<bool>(), "nonconverged result must be invalid");
  a = fixture(2);
  a["source"]["index"] = {0, 4, 4};
  bool rejected = false;
  try {
    (void)scadagent::eda::partition(a);
  } catch (const std::exception&) {
    rejected = true;
  }
  need(rejected, "boundary source must be rejected");
}
void documentedExampleSize()
{
  Json a = {{"backend", "cpu"},   {"nx", 20},
            {"ny", 16},           {"nz", 18},
            {"iterations", 1200}, {"tolerance", 1e-6},
            {"slabs", 2},         {"source", {{"index", {10, 8, 9}}, {"value", 1.0}}}};
  const auto r = scadagent::eda::partition(a);
  need(r.at("valid"), "documented example settings should converge");
  need(r.at("fieldSlice").at("values").size() == 16, "example slice height is wrong");
}
void gpuIfPresent()
{
  auto a = fixture(1);
  const auto cpu = scadagent::eda::partition(a);
  a["backend"] = "opencl";
  try {
    const auto gpu = scadagent::eda::partition(a);
    need(gpu.at("backend") == "opencl", "OpenCL backend missing");
    for (std::size_t z = 0; z < cpu.at("potential").size(); ++z)
      for (std::size_t y = 0; y < cpu.at("potential")[z].size(); ++y)
        for (std::size_t x = 0; x < cpu.at("potential")[z][y].size(); ++x)
          need(std::abs(cpu.at("potential")[z][y][x].get<double>() -
                        gpu.at("potential")[z][y][x].get<double>()) < 1e-10,
               "GPU result differs from CPU");
  } catch (const std::runtime_error& e) {
    if (std::string(e.what()).find("no FP64 GPU devices") == std::string::npos) throw;
  }
}
}  // namespace
int main()
{
  try {
    cpuSlabs();
    errors();
    documentedExampleSize();
    gpuIfPresent();
    std::cout << "partition tests passed\n";
    return 0;
  } catch (const std::exception& e) {
    std::cerr << "partition test failed: " << e.what() << '\n';
    return 1;
  }
}
