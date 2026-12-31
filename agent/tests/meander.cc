#include "../agent.h"
#include "../eda/project.h"
#include "../meander/meander.h"

#include <cassert>
#include <cmath>
#include <cstddef>
#include <exception>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>

namespace {
using scadagent::Json;

Json createProject()
{
  const auto path =
    std::filesystem::path(__FILE__).parent_path().parent_path() / "examples" / "eda-create.json";
  std::ifstream input(path);
  if (!input) throw std::runtime_error("cannot open EDA create fixture");
  return scadagent::eda::execute(Json::parse(input)).at("project");
}

Json request(const Json& project, const std::string& action = "preview")
{
  return {{"action", action}, {"project", project}, {"expectedRevision", 0},
          {"traceId", "t2"},  {"pitch", 3.0},       {"targetLength", 8.0},
          {"side", 1}};
}

double pointDistance(const Json& a, const Json& b)
{
  return std::hypot(b.at(0).get<double>() - a.at(0).get<double>(),
                    b.at(1).get<double>() - a.at(1).get<double>());
}

double traceLength(const Json& trace)
{
  const auto& points = trace.at("points");
  double total = 0;
  for (std::size_t i = 1; i < points.size(); ++i) total += pointDistance(points[i - 1], points[i]);
  return total;
}

const Json& traceById(const Json& traces, const char *id)
{
  for (const auto& trace : traces)
    if (trace.at("id") == id) return trace;
  throw std::runtime_error(std::string("missing trace ") + id);
}

template <typename Function>
bool rejects(Function&& function)
{
  try {
    function();
  } catch (const std::exception&) {
    return true;
  }
  return false;
}
}  // namespace

int main()
{
  using scadagent::eda::meander;
  const Json project = createProject();
  const Json& original = traceById(project.at("origin").at("board").at("traces"), "t2");
  const Json preview = meander(request(project));
  assert(preview.at("valid") == true && preview.at("project") == project);
  assert(preview.at("revision") == 0 && preview.at("meander").at("traceId") == "t2");
  assert(preview.at("changes").size() == 1 && preview.at("changes")[0].at("id") == "t2");
  const Json& changed = preview.at("trace");
  assert(changed.at("points").front() == original.at("points").front());
  assert(changed.at("points").back() == original.at("points").back());
  assert(std::abs(traceLength(changed) - 8.0) <= 1e-6);
  assert(std::abs(preview.at("meander").at("actualLength").get<double>() - 8.0) <= 1e-6);
  assert(preview.at("meander").at("periods") == 2);
  assert(preview.at("meander").at("amplitude").get<double>() > 0);
  assert(preview.at("trace").at("points").size() == 5);
  const auto examplePath =
    std::filesystem::path(__FILE__).parent_path().parent_path() / "examples" / "meander.json";
  std::ifstream exampleInput(examplePath);
  assert(exampleInput);
  const Json exampleResult = meander(Json::parse(exampleInput));
  assert(exampleResult.at("valid") == true &&
         std::abs(exampleResult.at("meander").at("actualLength").get<double>() - 8.0) <= 1e-6);

  auto opposite = request(project);
  opposite["side"] = -1;
  const auto below = meander(opposite).at("trace").at("points");
  assert(below[1].at(1).get<double>() < 15.0);

  auto matched = request(project);
  matched.erase("targetLength");
  matched.erase("side");
  matched["matchTraceId"] = "t1";
  matched["maxAmplitude"] = 5.0;
  const auto matchedResult = meander(matched);
  const double referenceLength =
    traceLength(traceById(project.at("origin").at("board").at("traces"), "t1"));
  assert(matchedResult.at("meander").at("matchedTraceId") == "t1");
  assert(std::abs(matchedResult.at("meander").at("actualLength").get<double>() - referenceLength) <=
         1e-6);

  auto applyRequest = request(project, "apply");
  const auto applied = meander(applyRequest);
  assert(applied.at("revision") == 1 && applied.at("valid") == true);
  assert(applied.at("design").at("board").at("traces").size() == 3);
  assert(std::abs(traceLength(traceById(applied.at("design").at("board").at("traces"), "t2")) - 8.0) <=
         1e-6);

  auto bad = request(project);
  bad["targetLength"] = 4.0;
  assert(rejects([&] { (void)meander(bad); }));
  bad = request(project);
  bad["targetLength"] = 5.0;
  assert(rejects([&] { (void)meander(bad); }));
  bad = request(project);
  bad["maxAmplitude"] = 0.1;
  assert(rejects([&] { (void)meander(bad); }));
  bad = request(project);
  bad["pitch"] = 0;
  assert(rejects([&] { (void)meander(bad); }));
  bad = request(project);
  bad["segment"] = 1;
  assert(rejects([&] { (void)meander(bad); }));
  bad = request(project);
  bad["side"] = 0;
  assert(rejects([&] { (void)meander(bad); }));
  bad = request(project);
  bad["pitch"] = 0.1;
  assert(rejects([&] { (void)meander(bad); }));  // Dense adjacent legs violate self-clearance.
  bad = request(project);
  bad["targetLength"] = 100.0;
  bad["maxAmplitude"] = 100.0;
  assert(rejects([&] { (void)meander(bad); }));  // The meander leaves the board and fails DRC.
  bad = request(project);
  bad["expectedRevision"] = 1;
  assert(rejects([&] { (void)meander(bad); }));
  bad = request(project);
  bad.erase("targetLength");
  assert(rejects([&] { (void)meander(bad); }));
  bad = request(project);
  bad["matchTraceId"] = "t1";
  assert(rejects([&] { (void)meander(bad); }));
  return 0;
}
