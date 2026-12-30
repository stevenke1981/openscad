#include "agent.h"
#include <filesystem>
#include <utility>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstring>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <basetsd.h>
#include <errhandlingapi.h>
#include <fileapi.h>
#include <handleapi.h>
#include <minwinbase.h>
#include <minwindef.h>
#include <namedpipeapi.h>
#include <processthreadsapi.h>
#include <synchapi.h>
#include <winbase.h>
#include <winerror.h>
#include <winnt.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;
#endif

namespace scadagent {
namespace {

constexpr std::size_t max_diagnostics = 1024uz * 1024;
constexpr auto process_timeout = std::chrono::seconds(60);

void append_bounded(std::string& destination, const char *data, std::size_t size)
{
  const auto remaining = max_diagnostics - destination.size();
  destination.append(data, std::min(remaining, size));
}

void validate(const fs::path& executable, const fs::path& source, const fs::path& output)
{
  if (!executable.is_absolute() || !source.is_absolute() || !output.is_absolute()) {
    throw std::runtime_error("render paths must be absolute");
  }
  std::error_code error;
  if (!fs::is_regular_file(executable, error) || error) {
    throw std::runtime_error("OpenSCAD executable is not a regular file: " + executable.string());
  }
  error.clear();
  if (!fs::is_regular_file(source, error) || error) {
    throw std::runtime_error("SCAD source is not a regular file: " + source.string());
  }
  const auto extension = output.extension().string();
  if (extension != ".stl" && extension != ".png" && extension != ".csg" && extension != ".svg" &&
      extension != ".dxf" && extension != ".echo") {
    throw std::runtime_error("unsupported OpenSCAD output extension: " + extension);
  }
  error.clear();
  if (!fs::is_directory(output.parent_path(), error) || error) {
    throw std::runtime_error("output directory does not exist: " + output.parent_path().string());
  }
  error.clear();
  if (fs::exists(output, error) || error) {
    throw std::runtime_error("output path must be unique and not already exist: " + output.string());
  }
}

#ifdef _WIN32

std::wstring quote_argument(const std::wstring& argument)
{
  std::wstring result = L"\"";
  std::size_t slashes = 0;
  for (const wchar_t character : argument) {
    if (character == L'\\') {
      ++slashes;
    } else if (character == L'"') {
      result.append(slashes * 2 + 1, L'\\');
      result.push_back(L'"');
      slashes = 0;
    } else {
      result.append(slashes, L'\\');
      result.push_back(character);
      slashes = 0;
    }
  }
  result.append(slashes * 2, L'\\');
  result.push_back(L'"');
  return result;
}

std::wstring build_command_line(const fs::path& executable, const fs::path& source,
                                const fs::path& output)
{
  return quote_argument(executable.native()) + L" -o " + quote_argument(output.native()) + L" " +
         quote_argument(source.native());
}

void close_handle(HANDLE& handle)
{
  if (handle && handle != INVALID_HANDLE_VALUE) CloseHandle(handle);
  handle = nullptr;
}

Json run_process(const fs::path& executable, const fs::path& source, const fs::path& output)
{
  SECURITY_ATTRIBUTES security{
    .nLength = sizeof(SECURITY_ATTRIBUTES), .lpSecurityDescriptor = nullptr, .bInheritHandle = TRUE};
  HANDLE read_pipe = nullptr;
  HANDLE write_pipe = nullptr;
  HANDLE null_input = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &security,
                                  OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (null_input == INVALID_HANDLE_VALUE || !CreatePipe(&read_pipe, &write_pipe, &security, 0)) {
    close_handle(null_input);
    throw std::runtime_error("unable to create OpenSCAD process pipes");
  }
  SetHandleInformation(read_pipe, HANDLE_FLAG_INHERIT, 0);

  SIZE_T attribute_bytes = 0;
  InitializeProcThreadAttributeList(nullptr, 1, 0, &attribute_bytes);
  std::vector<std::byte> attributes(attribute_bytes);
  auto *attribute_list = reinterpret_cast<PPROC_THREAD_ATTRIBUTE_LIST>(attributes.data());
  if (!InitializeProcThreadAttributeList(attribute_list, 1, 0, &attribute_bytes)) {
    close_handle(null_input);
    close_handle(read_pipe);
    close_handle(write_pipe);
    throw std::runtime_error("unable to configure OpenSCAD process handles");
  }
  HANDLE inherited[] = {null_input, write_pipe};
  const BOOL updated =
    UpdateProcThreadAttribute(attribute_list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                              static_cast<void *>(inherited), sizeof(inherited), nullptr, nullptr);
  if (!updated) {
    DeleteProcThreadAttributeList(attribute_list);
    close_handle(null_input);
    close_handle(read_pipe);
    close_handle(write_pipe);
    throw std::runtime_error("unable to restrict inherited OpenSCAD process handles");
  }

  STARTUPINFOEXW startup{};
  startup.StartupInfo.cb = sizeof(startup);
  startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
  startup.StartupInfo.hStdInput = null_input;
  startup.StartupInfo.hStdOutput = write_pipe;
  startup.StartupInfo.hStdError = write_pipe;
  startup.lpAttributeList = attribute_list;
  PROCESS_INFORMATION process{};
  auto command_line = build_command_line(executable, source, output);
  const BOOL started = CreateProcessW(executable.c_str(), command_line.data(), nullptr, nullptr, TRUE,
                                      EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW, nullptr,
                                      source.parent_path().c_str(), &startup.StartupInfo, &process);
  const DWORD start_error = started ? ERROR_SUCCESS : GetLastError();
  DeleteProcThreadAttributeList(attribute_list);
  close_handle(null_input);
  close_handle(write_pipe);
  if (!started) {
    close_handle(read_pipe);
    throw std::runtime_error("unable to start OpenSCAD: Windows error " + std::to_string(start_error));
  }

  std::string diagnostics;
  std::array<char, 8192> buffer{};
  const auto deadline = std::chrono::steady_clock::now() + process_timeout;
  bool timed_out = false;
  bool pipe_open = true;
  DWORD exit_code = STILL_ACTIVE;
  while (pipe_open || exit_code == STILL_ACTIVE) {
    DWORD available = 0;
    if (pipe_open && !PeekNamedPipe(read_pipe, nullptr, 0, nullptr, &available, nullptr)) {
      pipe_open = false;
      close_handle(read_pipe);
    } else if (available > 0) {
      DWORD read = 0;
      if (ReadFile(read_pipe, buffer.data(),
                   static_cast<DWORD>(std::min<std::size_t>(buffer.size(), available)), &read,
                   nullptr) &&
          read > 0) {
        append_bounded(diagnostics, buffer.data(), read);
      }
    }
    if (GetExitCodeProcess(process.hProcess, &exit_code) && exit_code != STILL_ACTIVE && !pipe_open)
      break;
    if (std::chrono::steady_clock::now() >= deadline && (exit_code == STILL_ACTIVE || pipe_open)) {
      timed_out = true;
      if (exit_code == STILL_ACTIVE) {
        TerminateProcess(process.hProcess, 1);
        WaitForSingleObject(process.hProcess, INFINITE);
        GetExitCodeProcess(process.hProcess, &exit_code);
      }
      close_handle(read_pipe);
      pipe_open = false;
    }
    if (pipe_open || exit_code == STILL_ACTIVE) Sleep(10);
    if (timed_out && !pipe_open) break;
  }
  close_handle(read_pipe);
  CloseHandle(process.hThread);
  CloseHandle(process.hProcess);
  if (timed_out) throw std::runtime_error("OpenSCAD render timed out after 60 seconds\n" + diagnostics);
  if (exit_code != 0)
    throw std::runtime_error("OpenSCAD exited with code " + std::to_string(exit_code) + "\n" +
                             diagnostics);
  return Json{{"diagnostics", std::move(diagnostics)}};
}

#else

Json run_process(const fs::path& executable, const fs::path& source, const fs::path& output)
{
  int pipe_fds[2];
  if (pipe(pipe_fds) != 0) throw std::runtime_error("unable to create OpenSCAD process pipe");
  const int read_flags = fcntl(pipe_fds[0], F_GETFL, 0);
  if (read_flags < 0 || fcntl(pipe_fds[0], F_SETFL, read_flags | O_NONBLOCK) < 0) {
    close(pipe_fds[0]);
    close(pipe_fds[1]);
    throw std::runtime_error("Cannot configure nonblocking OpenSCAD diagnostics");
  }

  const auto executable_name = executable.string();
  const auto output_name = output.string();
  const auto source_name = source.string();
  char *const arguments[] = {const_cast<char *>(executable_name.c_str()), const_cast<char *>("-o"),
                             const_cast<char *>(output_name.c_str()),
                             const_cast<char *>(source_name.c_str()), nullptr};
  posix_spawn_file_actions_t actions;
  int spawn_error = posix_spawn_file_actions_init(&actions);
  const bool actions_initialized = spawn_error == 0;
  if (spawn_error == 0)
    spawn_error = posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
  if (spawn_error == 0)
    spawn_error = posix_spawn_file_actions_adddup2(&actions, pipe_fds[1], STDOUT_FILENO);
  if (spawn_error == 0)
    spawn_error = posix_spawn_file_actions_adddup2(&actions, pipe_fds[1], STDERR_FILENO);
  if (spawn_error == 0) spawn_error = posix_spawn_file_actions_addclose(&actions, pipe_fds[0]);
  if (spawn_error == 0) spawn_error = posix_spawn_file_actions_addclose(&actions, pipe_fds[1]);
  pid_t child = -1;
  if (spawn_error == 0) {
    spawn_error = posix_spawn(&child, executable_name.c_str(), &actions, nullptr, arguments, environ);
  }
  if (actions_initialized) posix_spawn_file_actions_destroy(&actions);
  close(pipe_fds[1]);
  if (spawn_error != 0) {
    close(pipe_fds[0]);
    throw std::runtime_error("unable to start OpenSCAD: " + std::string(std::strerror(spawn_error)));
  }

  std::string diagnostics;
  std::array<char, 8192> buffer{};
  const auto deadline = std::chrono::steady_clock::now() + process_timeout;
  bool timed_out = false;
  bool child_exited = false;
  int status = 0;
  while (!child_exited) {
    pollfd descriptor{pipe_fds[0], POLLIN | POLLHUP, 0};
    const int wait_ms = std::chrono::steady_clock::now() >= deadline ? 0 : 10;
    const int polled = poll(&descriptor, 1, wait_ms);
    if (polled > 0 && (descriptor.revents & (POLLIN | POLLHUP))) {
      const auto amount = read(pipe_fds[0], buffer.data(), buffer.size());
      if (amount > 0) append_bounded(diagnostics, buffer.data(), static_cast<std::size_t>(amount));
    }
    const pid_t waited = waitpid(child, &status, WNOHANG);
    if (waited < 0 && errno != EINTR) {
      close(pipe_fds[0]);
      throw std::runtime_error("Cannot wait for OpenSCAD");
    }
    child_exited = waited == child;
    if (std::chrono::steady_clock::now() >= deadline && !child_exited) {
      timed_out = true;
      kill(child, SIGKILL);
      while (waitpid(child, &status, 0) < 0 && errno == EINTR) {
      }
      child_exited = true;
    }
  }
  while (true) {
    const auto amount = read(pipe_fds[0], buffer.data(), buffer.size());
    if (amount <= 0) break;
    append_bounded(diagnostics, buffer.data(), static_cast<std::size_t>(amount));
  }
  close(pipe_fds[0]);
  if (timed_out) throw std::runtime_error("OpenSCAD render timed out after 60 seconds\n" + diagnostics);
  if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
    throw std::runtime_error("OpenSCAD process failed\n" + diagnostics);
  }
  return Json{{"diagnostics", std::move(diagnostics)}};
}

#endif

}  // namespace

Json render(const fs::path& executable, const fs::path& source, const fs::path& output)
{
  validate(executable, source, output);
  auto result = run_process(executable, source, output);
  std::error_code error;
  if (!fs::is_regular_file(output, error) || error) {
    throw std::runtime_error("OpenSCAD completed without creating output: " + output.string() + "\n" +
                             result.at("diagnostics").get<std::string>());
  }
  const auto diagnostics = result.at("diagnostics").get<std::string>();
  if (diagnostics.find("ERROR:") != std::string::npos) {
    throw std::runtime_error("OpenSCAD reported an error\n" + diagnostics);
  }
  if (output.extension() != ".echo" && fs::file_size(output, error) == 0) {
    throw std::runtime_error("OpenSCAD created an empty output: " + output.string() + "\n" +
                             diagnostics);
  }
  result["output"] = output.string();
  result["extension"] = output.extension().string();
  return result;
}

}  // namespace scadagent
