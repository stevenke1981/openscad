#include "agent.h"
#include "batch/stream.h"
#include <cassert>
#include <filesystem>
#include <sstream>
#include <string>
int main()
{
  using scadagent::Json;
  scadagent::Session session(std::filesystem::current_path(), {});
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
