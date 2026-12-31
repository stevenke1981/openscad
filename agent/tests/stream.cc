#include "agent.h"
#include "batch/stream.h"
#include "batch/response_cache.h"
#include "batch/batch.h"
#include <cassert>
#include <filesystem>
#include <sstream>
#include <string>
int main()
{
  using scadagent::Json;
  scadagent::Session session(std::filesystem::current_path(), {});
  scadagent::ResponseCache cache;
  for (int i = 0; i < 8; ++i) cache.remember(std::to_string(i), std::to_string(i));
  assert(*cache.find("0") == "0");
  cache.remember("8", "8");
  assert(!cache.find("1") && *cache.find("0") == "0");
  cache.remember("big", std::string(8uz * 1024 * 1024, 'b'));
  assert(!cache.find("big"));
  assert(!scadagent::repeatableAnalysis({{"name", "sparsefem"}, {"arguments", {{"backend", "auto"}}}}));
  scadagent::ResponseCache workingSet(32);
  for (int i = 0; i < 32; ++i) workingSet.remember(std::to_string(i), "ok");
  assert(workingSet.find("0") && workingSet.find("9"));
  workingSet.remember("33", "new");
  assert(!workingSet.find("1") && workingSet.find("0"));
  assert(!scadagent::repeatableAnalysis({{"name", "partition"}, {"arguments", {{"backend", "auto"}}}}));
  const auto initial = session.state();
  const std::string good =
    R"({"requests":[{"name":"impedance","arguments":{"action":"analyze","width":0.25,"height":0.18,"er":4.2,"thickness":0.035}}]})";
  std::istringstream const in(good + "\r\n" + good + "\r\n{\n" + std::string(1048577, 'a') + "\n" +
                              R"({"requests":[{"name":"write","arguments":{}}]})" + "\n" + good);
  std::ostringstream out;
  assert(streamBatches(in, out, session) == 0);
  std::istringstream frames(out.str());
  std::string line;
  for (int i = 1; i <= 6; i++) {
    assert(std::getline(frames, line));
    const auto frame = Json::parse(line);
    assert(frame.at("sequence") == i);
    if (i <= 2 || i == 6) assert(frame.at("result") == session.call("batch", Json::parse(good)));
    else assert(frame.contains("error") && !frame.contains("result"));
  }
  assert(!std::getline(frames, line) && session.state() == initial);
}
