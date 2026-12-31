#include "agent.h"
#include <filesystem>
#include <string>
#include <ios>
#include "live/live.h"
#include "studio/studio.h"
#include <cassert>
#include <chrono>
#include <exception>
#include <fstream>

int main()
{
  using namespace scadagent;
  const auto root =
    fs::temp_directory_path() /
    ("live-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  if (!fs::create_directory(root)) return 1;
  const auto rejects = [&](const Json& request) {
    try {
      live::execute(root, request);
    } catch (const std::exception&) {
      return true;
    }
    return false;
  };
  assert(live::snapshot(root).is_null());
  assert(rejects({{"action", "undo"}, {"expectedRevision", 0}}));
  const auto project = studio::demo().at("project");
  live::execute(root, {{"action", "init"}, {"project", project}});
  assert(live::snapshot(root) == project);
  assert(rejects({{"action", "init"}}));
  const Json patch = {{"collection", "board"}, {"id", "outline"}, {"after", {{"layers", 2}}}};
  Json request{{"action", "preview"}, {"expectedRevision", 0}, {"changes", Json::array({patch})}};
  assert(live::execute(root, request).at("valid") == true);
  assert(live::snapshot(root) == project);
  request["action"] = "apply";
  const auto next = live::execute(root, request).at("project");
  assert(next.at("revision") == 1 && live::snapshot(root) == next);
  assert(rejects(request));
  request["expectedRevision"] = 1;
  request["changes"][0]["after"]["width"] = 1;
  assert(rejects(request));
  assert(live::snapshot(root) == next);
  assert(live::execute(root, {{"action", "undo"}, {"expectedRevision", 1}}).at("revision") == 2);
  assert(live::execute(root, {{"action", "redo"}, {"expectedRevision", 2}}).at("revision") == 3);
  const auto file = root / ".openscad-live.json";
  std::ofstream(file, std::ios::binary) << "broken";
  assert(rejects({{"action", "read"}}));
  assert(fs::file_size(file) == 6);
  fs::remove_all(root);
}
