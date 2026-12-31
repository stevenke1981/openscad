#include "stream.h"
#include "batch.h"
#include "response_cache.h"
#include <algorithm>
#include "agent.h"
#include <cstddef>
#include <exception>
#include <istream>
#include <ostream>
#include <stdexcept>
#include <string>
#include <utility>
namespace scadagent {
int streamBatches(std::istream const& in, std::ostream& out, Session& session)
{
  // One bounded line and one response at a time. Discard an oversized frame
  // through its delimiter so that the next request stays synchronized.
  std::string line;
  ResponseCache cache(32);
  // Reuse only byte-identical inline frames and always issue a fresh sequence.
  const auto emit = [&](std::size_t id, const std::string& encoded) {
    out << "{\"result\":" << encoded << ",\"sequence\":" << std::to_string(id) << "}\n" << std::flush;
  };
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
    ++sequence;
    if (const auto *found = oversized ? nullptr : cache.find(line)) {
      emit(sequence, *found);
      if (!out) return 1;
      if (ch == end) break;
      continue;
    }
    std::string encoded;
    Json frame{{"sequence", sequence}};
    try {
      if (oversized) throw std::invalid_argument("Frame exceeds 1 MiB");
      const auto args = Json::parse(line, [](int depth, Json::parse_event_t, Json&) {
        if (depth > 64) throw std::invalid_argument("Frame nesting exceeds 64 levels");
        return true;
      });
      auto result = session.call("batch", args);
      if (result.value("valid", false) && std::ranges::all_of(args.at("requests"), repeatableAnalysis)) {
        encoded = result.dump(-1, ' ', false, Json::error_handler_t::replace);
      } else frame["result"] = std::move(result);
    } catch (const std::exception& e) {
      frame["error"] = e.what();
    }
    if (!encoded.empty()) {
      emit(sequence, encoded);
      cache.remember(line, std::move(encoded));
    } else out << frame.dump(-1, ' ', false, Json::error_handler_t::replace) << '\n' << std::flush;
    if (!out) return 1;
    if (ch == end) break;
  }
  return 0;
}
}  // namespace scadagent
