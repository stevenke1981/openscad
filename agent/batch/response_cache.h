#pragma once
#include <cstddef>
#include <list>
#include <string>
#include <utility>
namespace scadagent {
// The caller excludes all requests whose results depend on files or hardware.
class ResponseCache
{
  struct Frame {
    std::string request, response;
  };
  std::list<Frame> frames;
  std::size_t used = 0;

public:
  const std::string *find(const std::string& request)
  {
    for (auto it = frames.begin(); it != frames.end(); ++it) {
      if (it->request != request) continue;
      frames.splice(frames.begin(), frames, it);
      return &frames.front().response;
    }
    return nullptr;
  }
  void remember(const std::string& request, std::string response)
  {
    const auto bytes = request.size() + response.size();
    constexpr auto limit = 8uz * 1024 * 1024;
    if (bytes > limit) return;
    while (frames.size() >= 8 || used > limit - bytes) {
      used -= frames.back().request.size() + frames.back().response.size();
      frames.pop_back();
    }
    frames.push_front({.request = request, .response = std::move(response)});
    used += bytes;
  }
};
}  // namespace scadagent
