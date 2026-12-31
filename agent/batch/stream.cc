#include "stream.h"
#include "agent.h"
#include <cstddef>
#include <exception>
#include <istream>
#include <ostream>
#include <stdexcept>
#include <string>
namespace scadagent {
int streamBatches(std::istream const& in, std::ostream& out, Session& session)
{
  // One bounded line and one response at a time. Discard an oversized frame
  // through its delimiter so that the next request stays synchronized.
  std::string line;
  constexpr std::size_t limit = 1024uz * 1024;
  std::size_t sequence = 0;
  for (;;) {
    line.clear();
    bool oversized = false;
    const auto end = std::char_traits<char>::eof();
    auto *buffer = in.rdbuf();
    int ch = 0;
    while ((ch = buffer->sbumpc()) != end && ch != '\n') {
      if (line.size() < limit) line.push_back(static_cast<char>(ch));
      else oversized = true;
    }
    if (in.bad()) return 1;
    if (ch == end && line.empty()) break;
    Json frame{{"sequence", ++sequence}};
    try {
      if (oversized) throw std::invalid_argument("Frame exceeds 1 MiB");
      const auto args = Json::parse(line, [](int depth, Json::parse_event_t, Json&) {
        if (depth > 64) throw std::invalid_argument("Frame nesting exceeds 64 levels");
        return true;
      });
      frame["result"] = session.call("batch", args);
    } catch (const std::exception& e) {
      frame["error"] = e.what();
    }
    out << frame.dump(-1, ' ', false, Json::error_handler_t::replace) << '\n' << std::flush;
    if (!out) return 1;
    if (ch == end) break;
  }
  return 0;
}
}  // namespace scadagent
