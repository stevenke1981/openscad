#include "../agent.h"
#include <cstddef>

#include <algorithm>
#include <cassert>
#include <chrono>
#include <filesystem>
#include <sstream>
#include <string>
#include <vector>

int main()
{
  using scadagent::Json;
  namespace fs = std::filesystem;
  const auto stamp = std::chrono::high_resolution_clock::now().time_since_epoch().count();
  const fs::path root = fs::temp_directory_path() / ("openscad-agent-mcp-test-" + std::to_string(stamp));
  if (!fs::create_directory(root)) return 1;
  scadagent::Session session(root, fs::current_path() / "openscad.exe");

  std::ostringstream requests;
  requests
    << R"({"jsonrpc":"2.0","id":10,"method":"initialize","params":{"protocolVersion":"2025-11-25","capabilities":{"roots":{"listChanged":true}}}})"
    << '\n';
  requests << R"({"jsonrpc":"2.0","method":"notifications/initialized"})" << '\n';
  requests << R"({"jsonrpc":"2.0","id":1,"result":{"roots":[{"uri":"file:///outside"}]}})" << '\n';
  requests << R"({"jsonrpc":"2.0","id":11,"method":"ping"})" << '\n';
  requests << R"({"jsonrpc":"2.0","id":12,"method":"tools/list"})" << '\n';
  requests << R"({"jsonrpc":"2.0","id":13,"method":"resources/list"})" << '\n';
  requests
    << R"({"jsonrpc":"2.0","id":14,"method":"resources/subscribe","params":{"uri":"openscad://session"}})"
    << '\n';
  requests
    << R"({"jsonrpc":"2.0","id":15,"method":"tools/call","params":{"name":"write","arguments":{"path":"x.scad","scad":"cube();"}}})"
    << '\n';
  requests
    << R"({"jsonrpc":"2.0","id":16,"method":"resources/read","params":{"uri":"openscad://session"}})"
    << '\n';
  requests
    << R"({"jsonrpc":"2.0","id":17,"method":"resources/unsubscribe","params":{"uri":"openscad://session"}})"
    << '\n';
  requests
    << R"({"jsonrpc":"2.0","id":18,"method":"tools/call","params":{"name":"no-such-tool","arguments":{}}})"
    << '\n';
  requests << R"({"jsonrpc":"2.0","id":19,"method":"missing/method"})" << '\n';
  requests << "{bad json}\n";
  requests << std::string(80, '[') << std::string(80, ']') << '\n';
  requests << R"({"jsonrpc":"2.0","id":20,"method":"ping"})" << '\n';
  requests << std::string(1024uz * 1024 + 1, 'x') << '\n';
  requests << R"({"jsonrpc":"2.0","id":21,"method":"ping"})" << '\n';

  requests
    << R"({"jsonrpc":"2.0","id":22,"method":"tools/call","params":{"name":"vendors","arguments":{"id":"NEX_BAT54"}}})"
    << '\n';
  requests
    << R"({"jsonrpc":"2.0","id":23,"method":"tools/call","params":{"name":"waveform","arguments":{"analysis":"tran","samples":[{"time":0,"voltages":{"out":0}},{"time":1,"voltages":{"out":1}}],"output":"plot.html"}}})"
    << '\n';
  std::istringstream input(requests.str());
  std::ostringstream output;
  assert(scadagent::serve(input, output, session) == 0);

  std::vector<Json> messages;
  std::istringstream lines(output.str());
  std::string line;
  while (std::getline(lines, line))
    if (!line.empty()) messages.push_back(Json::parse(line));
  const auto response = [&messages](int id) -> const Json& {
    for (const Json& message : messages) {
      if (message.value("id", Json()) == id) return message;
    }
    assert(false && "missing JSON-RPC response");
    return messages.front();
  };
  const auto has_notification = [&messages](const std::string& method) {
    return std::ranges::any_of(messages, [&method](const Json& message) {
      return message.value("method", std::string()) == method;
    });
  };

  assert(response(10).at("result").at("protocolVersion") == "2025-11-25");
  assert(has_notification("roots/list"));
  assert(response(11).at("result").is_object());
  assert(!response(12).at("result").at("tools").empty());
  assert(response(13).at("result").at("resources").at(0).at("uri") == "openscad://session");
  assert(response(14).at("result").is_object());
  assert(response(15).at("result").at("isError") == false);
  assert(has_notification("notifications/resources/updated"));
  const Json state =
    Json::parse(response(16).at("result").at("contents").at(0).at("text").get<std::string>());
  assert(state.at("revision").get<std::size_t>() == 1);
  assert(state.at("rootsCount").get<std::size_t>() == 1);
  assert(!state.contains("roots"));  // Root paths are not exposed through the resource.
  assert(response(17).at("result").is_object());
  assert(response(18).at("result").at("isError") == true);
  assert(response(19).at("error").at("code") == -32601);
  assert(response(20).at("result").is_object());
  assert(response(21).at("result").is_object());

  assert(response(22).at("result").at("structuredContent").at("models").size() == 1);
  assert(response(23).at("result").at("structuredContent").at("output") == "plot.html");
  assert(fs::file_size(root / "plot.html") > 1000);
  for (const auto *tool : {"vendors", "schematic", "erc", "drc", "waveform", "drawing"}) {
    assert(std::ranges::any_of(response(12).at("result").at("tools"),
                               [&](const Json& entry) { return entry.at("name") == tool; }));
  }

  const auto parse_errors = std::count_if(messages.begin(), messages.end(), [](const Json& message) {
    return message.contains("error") && message.at("error").at("code") == -32700;
  });
  assert(parse_errors == 3);  // Bad JSON, excessive nesting and over-sized frame.
  fs::remove_all(root);
  return 0;
}
