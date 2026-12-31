#include <utility>
#include <stop_token>
#include "live/live.h"
#include "streams.h"
#include <mutex>
#include <thread>
#include <chrono>
#include "agent.h"
#include <exception>
#include <stdexcept>

#include <cstddef>
#include <cstdint>
#include <istream>
#include <ostream>
#include <set>
#include <string>

namespace scadagent {
namespace {

constexpr std::size_t max_frame_size = 1024uz * 1024;
constexpr const char *scope_uri = "openscad://scope";
constexpr const char *live_uri = "openscad://live";
constexpr const char *session_uri = "openscad://session";
constexpr const char *server_name = "openscad-agent";

Json error_object(int code, const std::string& message)
{
  return Json{{"code", code}, {"message", message}};
}

bool valid_id(const Json& id)
{
  return id.is_string() || id.is_number_integer() || id.is_number_unsigned();
}

std::string read_line(std::istream& input, bool& too_long)
{
  std::string line;
  too_long = false;
  char ch = 0;
  while (input.get(ch)) {
    if (ch == '\n') break;
    if (line.size() < max_frame_size) line.push_back(ch);
    else too_long = true;
  }
  if (!line.empty() && line.back() == '\r') line.pop_back();
  return line;
}

class Server
{
public:
  Server(std::istream& input, std::ostream& output, Session& session)
    : input_(input), output_(output), session_(session), last_revision_(revision())
  {
  }

  int run()
  {
    bool too_long = false;
    while (input_) {
      const std::string line = read_line(input_, too_long);
      if (!input_ && line.empty() && !too_long) break;
      if (too_long) {
        write_error(Json(), -32700, "Frame exceeds 1048576 bytes");
        continue;
      }
      if (line.empty()) continue;
      Json message;
      try {
        message = Json::parse(line, [](int depth, Json::parse_event_t, Json&) {
          if (depth > 64) throw std::invalid_argument("JSON nesting exceeds 64 levels");
          return true;
        });
      } catch (const std::exception&) {
        write_error(Json(), -32700, "Parse error");
        continue;
      }
      if (!message.is_object()) {
        write_error(Json(), -32600, "Invalid Request");
        continue;
      }
      notify_revision_change();
      dispatch(message);
      notify_revision_change();
      const std::scoped_lock guard(streamMutex);
      if (!output_) return 1;
    }
    watcher_ = {};
    scope_watcher_ = {};
    return output_ ? 0 : 1;
  }

private:
  std::istream& input_;
  std::ostream& output_;
  Session& session_;
  bool initialized_ = false;
  bool client_initialized_ = false;
  bool roots_supported_ = false;
  std::uint64_t server_request_id_ = 1;
  Json pending_roots_id_;
  std::size_t roots_count_ = 0;
  std::set<std::string> subscriptions_;
  Json last_revision_;
  std::jthread watcher_;
  std::jthread scope_watcher_;

  Json revision() const
  {
    const Json state = session_.state();
    if (state.is_object() && state.contains("revision")) return state["revision"];
    return {};
  }

  void write(const Json& message)
  {
    const std::scoped_lock guard(streamMutex);
    output_ << message.dump(-1, ' ', false, Json::error_handler_t::replace) << '\n';
    output_.flush();
  }

  void write_error(const Json& id, int code, const std::string& message)
  {
    write(Json{{"jsonrpc", "2.0"}, {"id", id}, {"error", error_object(code, message)}});
  }

  void result(const Json& id, const Json& value)
  {
    write(Json{{"jsonrpc", "2.0"}, {"id", id}, {"result", value}});
  }

  void dispatch(const Json& message)
  {
    const bool request = message.contains("id");
    const Json id = request ? message["id"] : Json();
    if (!message.contains("jsonrpc") || message["jsonrpc"] != "2.0") {
      if (request) write_error(id, -32600, "Invalid Request");
      return;
    }
    // A server-initiated roots/list response has an id and no method.
    if (!message.contains("method") && request && pending_roots_id_ == id &&
        !pending_roots_id_.is_null()) {
      if (message.contains("result") && message["result"].is_object() &&
          message["result"].contains("roots") && message["result"]["roots"].is_array()) {
        roots_count_ = message["result"]["roots"].size();
      }
      pending_roots_id_ = Json();
      return;
    }
    if (!message.contains("method") || !message["method"].is_string() || (request && !valid_id(id))) {
      if (request) write_error(id, -32600, "Invalid Request");
      return;
    }

    const std::string method = message["method"].get<std::string>();
    const Json params = message.value("params", Json::object());
    if (!params.is_object()) {
      if (request) write_error(id, -32602, "Invalid params");
      return;
    }
    if (method == "notifications/initialized") {
      if (!initialized_ || client_initialized_) return;
      client_initialized_ = true;
      if (roots_supported_ && pending_roots_id_.is_null()) request_roots();
      return;
    }
    if (method == "notifications/roots/list_changed") {
      request_roots();
      return;
    }
    if (method == "notifications/cancelled" || method == "notifications/progress") return;

    if (method == "initialize") {
      if (!request) return;
      if (initialized_) {
        write_error(id, -32600, "Already initialized");
        return;
      }
      initialized_ = true;
      roots_supported_ = params.contains("capabilities") && params["capabilities"].is_object() &&
                         params["capabilities"].contains("roots") &&
                         params["capabilities"]["roots"].is_object();
      const std::string protocol = negotiate_protocol(params);
      result(id, Json{{"protocolVersion", protocol},
                      {"capabilities",
                       {{"tools", {{"listChanged", false}}},
                        {"resources", {{"subscribe", true}, {"listChanged", false}}}}},
                      {"serverInfo", {{"name", server_name}, {"version", "1.13.0"}}}});
      return;
    }
    if (!initialized_) {
      if (request) write_error(id, -32002, "Server not initialized");
      return;
    }
    if (method == "ping") {
      if (request) result(id, Json::object());
    } else if (method == "tools/list") {
      if (!request) return;
      Json tools = session_.tools();
      if (!tools.is_array()) {
        write_error(id, -32603, "Session returned an invalid tools list");
        return;
      }
      result(id, Json{{"tools", tools}});
    } else if (method == "tools/call") {
      if (request) call_tool(id, params);
    } else if (method == "resources/list") {
      if (request)
        result(id, Json{{"resources", Json::array({resource_description(),
                                                   Json{{"uri", scope_uri},
                                                        {"name", "EDA waveform and cursor"},
                                                        {"mimeType", "application/json"}},
                                                   Json{{"uri", live_uri},
                                                        {"name", "EDA live project"},
                                                        {"mimeType", "application/json"}}})}});
    } else if (method == "resources/read") {
      if (request) read_resource(id, params);
    } else if (method == "resources/subscribe") {
      if (request) subscribe(id, params, true);
    } else if (method == "resources/unsubscribe") {
      if (request) subscribe(id, params, false);
    } else if (request) {
      write_error(id, -32601, "Method not found");
    }
  }

  std::string negotiate_protocol(const Json& params) const
  {
    static const char *supported[] = {"2025-11-25", "2025-06-18", "2025-03-26", "2024-11-05"};
    if (params.contains("protocolVersion") && params["protocolVersion"].is_string()) {
      const std::string requested = params["protocolVersion"].get<std::string>();
      for (const char *version : supported)
        if (requested == version) return requested;
    }
    return supported[0];
  }

  Json resource_description() const
  {
    return Json{{"uri", session_uri},
                {"name", "OpenSCAD session"},
                {"description", "Current OpenSCAD agent session state"},
                {"mimeType", "application/json"}};
  }

  void request_roots()
  {
    if (!client_initialized_ || !roots_supported_ || !pending_roots_id_.is_null()) return;
    pending_roots_id_ = server_request_id_++;
    write(Json{{"jsonrpc", "2.0"},
               {"id", pending_roots_id_},
               {"method", "roots/list"},
               {"params", Json::object()}});
  }

  void call_tool(const Json& id, const Json& params)
  {
    if (!params.contains("name") || !params["name"].is_string()) {
      write_error(id, -32602, "tools/call requires a string name");
      return;
    }
    const Json arguments = params.value("arguments", Json::object());
    if (!arguments.is_object()) {
      write_error(id, -32602, "Tool arguments must be an object");
      return;
    }
    try {
      const Json value = session_.call(params["name"].get<std::string>(), arguments);
      result(id, Json{{"content", Json::array({Json{{"type", "text"}, {"text", value.dump()}}})},
                      {"structuredContent", value},
                      {"isError", false}});
    } catch (const std::exception& e) {
      result(id, Json{{"content", Json::array({Json{{"type", "text"}, {"text", e.what()}}})},
                      {"isError", true}});
    }
  }

  void read_resource(const Json& id, const Json& params)
  {
    if (!params.contains("uri") || !params["uri"].is_string()) {
      write_error(id, -32602, "resources/read requires a string uri");
      return;
    }
    if (params["uri"] == live_uri || params["uri"] == scope_uri) {
      try {
        const auto project = params["uri"] == live_uri
                               ? live::snapshot(session_.workspace())
                               : live::scope(session_.workspace(), {{"action", "read"}});
        result(id, Json{{"contents", Json::array({Json{{"uri", params["uri"]},
                                                       {"mimeType", "application/json"},
                                                       {"text", project.dump()}}})}});
      } catch (const std::exception& e) {
        write_error(id, -32002, e.what());
      }
      return;
    }
    if (params["uri"] != session_uri) {
      write_error(id, -32002, "Resource not found");
      return;
    }
    Json state = session_.state();
    if (state.is_object() && roots_count_ > 0) state["rootsCount"] = roots_count_;
    result(id, Json{{"contents", Json::array({Json{{"uri", session_uri},
                                                   {"mimeType", "application/json"},
                                                   {"text", state.dump()}}})}});
  }

  void subscribe(const Json& id, const Json& params, bool add)
  {
    if (!params.contains("uri") || !params["uri"].is_string()) {
      write_error(id, -32602, "Resource subscription requires a string uri");
      return;
    }
    const std::string uri = params["uri"].get<std::string>();
    if (uri == live_uri || uri == scope_uri) {
      auto& watcher = uri == live_uri ? watcher_ : scope_watcher_;
      try {
        if (!add) watcher = {};
        else if (!watcher.joinable()) {
          auto const root = session_.workspace();
          const auto fetch = [root, uri] {
            return uri == live_uri ? live::snapshot(root) : live::scope(root, {{"action", "read"}});
          };
          auto previous = fetch();
          watcher = std::jthread(
            [this, uri, fetch, previous = std::move(previous)](const std::stop_token& stop) mutable {
              while (!stop.stop_requested()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
                if (stop.stop_requested()) break;
                try {
                  auto current = fetch();
                  if (current == previous) continue;
                  previous = std::move(current);
                  write(Json{{"jsonrpc", "2.0"},
                             {"method", "notifications/resources/updated"},
                             {"params", {{"uri", uri}}}});
                } catch (const std::exception&) {
                  // Busy or invalid snapshots are retried. resources/read exposes diagnostics.
                  continue;
                }
              }
            });
        }
        result(id, Json::object());
      } catch (const std::exception& e) {
        write_error(id, -32002, e.what());
      }
      return;
    }
    if (uri != session_uri) {
      write_error(id, -32002, "Resource not found");
      return;
    }
    if (add) subscriptions_.insert(uri);
    else subscriptions_.erase(uri);
    result(id, Json::object());
  }

  void notify_revision_change()
  {
    const Json current = revision();
    if (current == last_revision_) return;
    last_revision_ = current;
    for (const auto& uri : subscriptions_) {
      write(Json{
        {"jsonrpc", "2.0"}, {"method", "notifications/resources/updated"}, {"params", {{"uri", uri}}}});
    }
  }
};

}  // namespace

int serve(std::istream& input, std::ostream& output, Session& session)
{
  try {
    return Server(input, output, session).run();
  } catch (const std::exception&) {
    return 1;
  }
}

}  // namespace scadagent
