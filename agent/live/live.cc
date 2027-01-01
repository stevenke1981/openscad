#include <ios>
#include "live/live.h"
#include "live/scope.h"
#include "agent.h"
#include "boardroute/boardroute.h"
#include "studio/studio.h"
#include "eda/project.h"
#include <chrono>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <thread>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winnt.h>
#include <handleapi.h>
#include <fileapi.h>
#include <errhandlingapi.h>
#include <winerror.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

namespace scadagent::live {
namespace {
constexpr auto document = ".openscad-live.json";

// Use a separate lock inode so replacing the snapshot cannot release the lock.
// The OS releases ownership on process exit, including an interrupted commit.
class WorkspaceLock
{
#ifdef _WIN32
  HANDLE handle = INVALID_HANDLE_VALUE;
#else
  int handle = -1;
#endif
public:
  explicit WorkspaceLock(const fs::path& root)
  {
    const auto path = root / ".openscad-live.lock";
    if (fs::is_symlink(fs::symlink_status(path)))
      throw std::invalid_argument("Unexpected live lock link");
#ifdef _WIN32
    for (int attempt = 0; attempt < 100; ++attempt) {
      handle = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
      if (handle != INVALID_HANDLE_VALUE) return;
      if (GetLastError() != ERROR_SHARING_VIOLATION) break;
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
#else
    handle = ::open(path.c_str(), O_CREAT | O_RDWR | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (handle >= 0) {
      for (int attempt = 0; attempt < 100; ++attempt) {
        if (flock(handle, LOCK_EX | LOCK_NB) == 0) return;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
      }
      ::close(handle);
    }
#endif
    throw std::runtime_error(
      "Live workspace busy or not writable. Retry with an existing writable --root");
  }
  WorkspaceLock(const WorkspaceLock&) = delete;
  WorkspaceLock& operator=(const WorkspaceLock&) = delete;
  ~WorkspaceLock()
  {
#ifdef _WIN32
    CloseHandle(handle);
#else
    ::close(handle);
#endif
  }
};

Json load(const fs::path& root, const char *file = document)
{
  const auto path = root / file;
  const auto status = fs::symlink_status(path);
  if (!fs::exists(status)) return nullptr;
  if (!fs::is_regular_file(status) || fs::hard_link_count(path) != 1 ||
      fs::file_size(path) > 1024uz * 1024)
    throw std::invalid_argument("Expected an unlinked live snapshot under 1 MiB");
  std::ifstream stream(path, std::ios::binary);
  auto result = Json::parse(stream, [](int depth, Json::parse_event_t, Json&) {
    if (depth > 64) throw std::invalid_argument("Live snapshot exceeds 64 levels");
    return true;
  });
  if (!result.is_object() || !result.contains("revision") || !result.at("revision").is_number_unsigned())
    throw std::invalid_argument("Damaged live snapshot. Restore the workspace from a saved project");
  return result;
}

void publish(const fs::path& root, const Json& project, const char *file = document)
{
  const auto path = root / file;
  const auto temp = root / ".openscad-live.pending";
  // Only these fixed names are owned by the live protocol. Never follow links.
  if (fs::exists(fs::symlink_status(temp))) {
    if (!fs::is_regular_file(fs::symlink_status(temp)) || fs::hard_link_count(temp) != 1)
      throw std::runtime_error("Unexpected live staging file");
    fs::remove(temp);
  }
  std::ofstream stream(temp, std::ios::binary);
  stream.exceptions(std::ios::failbit | std::ios::badbit);
  stream << project.dump() << '\n';
  stream.close();
#ifdef _WIN32
  if (!MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
    throw std::runtime_error("Could not publish live project. Previous version preserved");
#else
  fs::rename(temp, path);
#endif
}
}  // namespace

Json scope(const fs::path& root, const Json& args)
{
  constexpr auto wave = ".openscad-scope.json";
  const bool read = args.at("action") == "read";
  if (read && !fs::exists(fs::symlink_status(root / wave))) return nullptr;
  const WorkspaceLock lock(root);
  auto previous = load(root, wave);
  if (read) return previous;
  auto next = updateScope(previous, args);
  publish(root, next, wave);
  return next;
}

Json snapshot(const fs::path& root)
{
  if (!fs::exists(fs::symlink_status(root / document))) return nullptr;
  const WorkspaceLock lock(root);
  return load(root);
}

Json execute(const fs::path& root, const Json& args)
{
  const auto action = args.at("action").get<std::string>();
  const WorkspaceLock lock(root);
  const auto file = load(root);
  if (action == "init" || action == "read") {
    if (action == "init" && !file.is_null())
      throw std::invalid_argument("Workspace already initialized. Use live read or a new root");
    if (args.size() != 1 && !(action == "init" && args.size() == 2 && args.contains("project")))
      throw std::invalid_argument("Only live init accepts an initial project");
    auto state =
      file.is_null() && !args.contains("project")
        ? studio::demo()
        : eda::execute({{"action", "inspect"}, {"project", file.is_null() ? args.at("project") : file}});
    if (file.is_null()) publish(root, state.at("project"));
    return state;
  }
  if (action != "preview" && action != "place" && action != "apply" && action != "undo" &&
      action != "redo")
    throw std::invalid_argument("Use live init, read, preview, place, apply, undo or redo");
  if (file.is_null()) throw std::invalid_argument("Start with live read or init");
  if (args.contains("project"))
    throw std::invalid_argument("Live edits always target the current workspace");
  auto request = args;
  request["project"] = file;
  // place only proposes changes. Publish them with apply.
  if (action == "place") return eda::placeComponent(request);
  auto result = eda::execute(request);
  if (action != "preview") publish(root, result.at("project"));
  return result;
}
}  // namespace scadagent::live
