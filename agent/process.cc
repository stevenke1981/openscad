#include "agent.h"
#include "agent_process.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstring>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>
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

void validate_process_paths(const fs::path& executable, const fs::path& source, const fs::path& output)
{
  if (!executable.is_absolute() || !source.is_absolute() || !output.is_absolute()) {
    throw std::runtime_error("process paths must be absolute");
  }

  std::error_code error;
  if (!fs::is_regular_file(executable, error) || error) {
    throw std::runtime_error("process executable is not a regular file: " + executable.string());
  }
  error.clear();
  if (!fs::is_regular_file(source, error) || error) {
    throw std::runtime_error("process input is not a regular file: " + source.string());
  }
  error.clear();
  if (!fs::is_directory(output.parent_path(), error) || error) {
    throw std::runtime_error("process output directory does not exist: " +
                             output.parent_path().string());
  }
  error.clear();
  if (fs::exists(output, error) || error) {
    throw std::runtime_error("process output path must be unique and not already exist: " +
                             output.string());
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

void close_handle(HANDLE& handle)
{
  if (handle && handle != INVALID_HANDLE_VALUE) CloseHandle(handle);
  handle = nullptr;
}

Json run_process(const fs::path& executable, const std::vector<fs::path>& arguments,
                 const fs::path& working_directory, const std::string& process_name)
{
  SECURITY_ATTRIBUTES security{
    .nLength = sizeof(SECURITY_ATTRIBUTES), .lpSecurityDescriptor = nullptr, .bInheritHandle = TRUE};
  HANDLE read_pipe = nullptr;
  HANDLE write_pipe = nullptr;
  HANDLE null_input = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &security,
                                  OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (null_input == INVALID_HANDLE_VALUE || !CreatePipe(&read_pipe, &write_pipe, &security, 0)) {
    close_handle(null_input);
    close_handle(read_pipe);
    close_handle(write_pipe);
    throw std::runtime_error("unable to create " + process_name + " process pipes");
  }
  SetHandleInformation(read_pipe, HANDLE_FLAG_INHERIT, 0);

  SIZE_T attribute_bytes = 0;
  InitializeProcThreadAttributeList(nullptr, 1, 0, &attribute_bytes);
  std::vector<std::byte> attribute_storage(attribute_bytes);
  auto *attribute_list = reinterpret_cast<PPROC_THREAD_ATTRIBUTE_LIST>(attribute_storage.data());
  if (!InitializeProcThreadAttributeList(attribute_list, 1, 0, &attribute_bytes)) {
    close_handle(null_input);
    close_handle(read_pipe);
    close_handle(write_pipe);
    throw std::runtime_error("unable to configure " + process_name + " process handles");
  }

  HANDLE inherited_handles[] = {null_input, write_pipe};
  const BOOL updated = UpdateProcThreadAttribute(attribute_list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                                 static_cast<void *>(inherited_handles),
                                                 sizeof(inherited_handles), nullptr, nullptr);
  if (!updated) {
    DeleteProcThreadAttributeList(attribute_list);
    close_handle(null_input);
    close_handle(read_pipe);
    close_handle(write_pipe);
    throw std::runtime_error("unable to restrict inherited " + process_name + " process handles");
  }

  std::wstring command_line = quote_argument(executable.native());
  for (const fs::path& argument : arguments) {
    command_line.push_back(L' ');
    command_line += quote_argument(argument.native());
  }

  STARTUPINFOEXW startup{};
  startup.StartupInfo.cb = sizeof(startup);
  startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
  startup.StartupInfo.hStdInput = null_input;
  startup.StartupInfo.hStdOutput = write_pipe;
  startup.StartupInfo.hStdError = write_pipe;
  startup.lpAttributeList = attribute_list;
  PROCESS_INFORMATION process{};
  const BOOL started = CreateProcessW(executable.c_str(), command_line.data(), nullptr, nullptr, TRUE,
                                      EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW, nullptr,
                                      working_directory.c_str(), &startup.StartupInfo, &process);
  const DWORD start_error = started ? ERROR_SUCCESS : GetLastError();
  DeleteProcThreadAttributeList(attribute_list);
  close_handle(null_input);
  close_handle(write_pipe);
  if (!started) {
    close_handle(read_pipe);
    throw std::runtime_error("unable to start " + process_name + ": Windows error " +
                             std::to_string(start_error));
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
      const auto bytes_to_read = static_cast<DWORD>(std::min<std::size_t>(buffer.size(), available));
      if (ReadFile(read_pipe, buffer.data(), bytes_to_read, &read, nullptr) && read > 0) {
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
  if (timed_out) {
    throw std::runtime_error(process_name + " process timed out after 60 seconds\n" + diagnostics);
  }
  if (exit_code != 0) {
    throw std::runtime_error(process_name + " exited with code " + std::to_string(exit_code) + "\n" +
                             diagnostics);
  }
  return Json{{"diagnostics", std::move(diagnostics)}};
}

#else

Json run_process(const fs::path& executable, const std::vector<fs::path>& arguments,
                 [[maybe_unused]] const fs::path& working_directory, const std::string& process_name)
{
  int pipe_fds[2];
  if (pipe(pipe_fds) != 0) {
    throw std::runtime_error("unable to create " + process_name + " process pipe");
  }
  const int read_flags = fcntl(pipe_fds[0], F_GETFL, 0);
  if (read_flags < 0 || fcntl(pipe_fds[0], F_SETFL, read_flags | O_NONBLOCK) < 0) {
    close(pipe_fds[0]);
    close(pipe_fds[1]);
    throw std::runtime_error("unable to configure nonblocking " + process_name + " diagnostics");
  }

  const auto executable_name = executable.string();
  std::vector<std::string> argument_storage;
  argument_storage.reserve(arguments.size());
  for (const fs::path& argument : arguments) argument_storage.push_back(argument.string());
  std::vector<char *> argument_vector;
  argument_vector.reserve(argument_storage.size() + 2);
  argument_vector.push_back(const_cast<char *>(executable_name.c_str()));
  for (std::string& argument : argument_storage) argument_vector.push_back(argument.data());
  argument_vector.push_back(nullptr);

  posix_spawn_file_actions_t actions;
  int spawn_error = posix_spawn_file_actions_init(&actions);
  const bool actions_initialized = spawn_error == 0;
  if (spawn_error == 0) {
    spawn_error = posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
  }
  if (spawn_error == 0) {
    spawn_error = posix_spawn_file_actions_adddup2(&actions, pipe_fds[1], STDOUT_FILENO);
  }
  if (spawn_error == 0) {
    spawn_error = posix_spawn_file_actions_adddup2(&actions, pipe_fds[1], STDERR_FILENO);
  }
  if (spawn_error == 0) spawn_error = posix_spawn_file_actions_addclose(&actions, pipe_fds[0]);
  if (spawn_error == 0) spawn_error = posix_spawn_file_actions_addclose(&actions, pipe_fds[1]);

  posix_spawnattr_t attributes;
  int attribute_error = posix_spawnattr_init(&attributes);
  const bool attributes_initialized = attribute_error == 0;
  if (attribute_error == 0) {
    attribute_error = posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETPGROUP);
  }
  if (attribute_error == 0) attribute_error = posix_spawnattr_setpgroup(&attributes, 0);

  pid_t child = -1;
  if (spawn_error == 0 && attribute_error == 0) {
    spawn_error = posix_spawn(&child, executable_name.c_str(), &actions, &attributes,
                              argument_vector.data(), environ);
  } else if (spawn_error == 0) {
    spawn_error = attribute_error;
  }
  if (actions_initialized) posix_spawn_file_actions_destroy(&actions);
  if (attributes_initialized) posix_spawnattr_destroy(&attributes);
  close(pipe_fds[1]);
  if (spawn_error != 0) {
    close(pipe_fds[0]);
    throw std::runtime_error("unable to start " + process_name + ": " +
                             std::string(std::strerror(spawn_error)));
  }

  std::string diagnostics;
  std::array<char, 8192> buffer{};
  const auto deadline = std::chrono::steady_clock::now() + process_timeout;
  bool timed_out = false;
  bool child_exited = false;
  bool pipe_open = true;
  int status = 0;
  while (!child_exited || pipe_open) {
    pollfd descriptor{pipe_fds[0], POLLIN | POLLHUP, 0};
    const int wait_ms = std::chrono::steady_clock::now() >= deadline ? 0 : 10;
    const int polled = poll(&descriptor, 1, wait_ms);
    if (polled > 0 && (descriptor.revents & (POLLIN | POLLHUP))) {
      const auto amount = read(pipe_fds[0], buffer.data(), buffer.size());
      if (amount > 0) append_bounded(diagnostics, buffer.data(), static_cast<std::size_t>(amount));
      if (amount == 0) pipe_open = false;
    }
    if (!child_exited) {
      const pid_t waited = waitpid(child, &status, WNOHANG);
      if (waited < 0 && errno != EINTR) {
        close(pipe_fds[0]);
        throw std::runtime_error("unable to wait for " + process_name);
      }
      child_exited = waited == child;
    }
    if (std::chrono::steady_clock::now() >= deadline && (!child_exited || pipe_open)) {
      timed_out = true;
      kill(-child, SIGKILL);
      kill(child, SIGKILL);
      if (!child_exited) {
        while (waitpid(child, &status, 0) < 0 && errno == EINTR) {
        }
      }
      child_exited = true;
      pipe_open = false;
    }
  }
  close(pipe_fds[0]);
  if (timed_out) {
    throw std::runtime_error(process_name + " process timed out after 60 seconds\n" + diagnostics);
  }
  if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
    throw std::runtime_error(process_name + " process failed\n" + diagnostics);
  }
  return Json{{"diagnostics", std::move(diagnostics)}};
}

#endif

}  // namespace

Json runOpenSCAD(const fs::path& executable, const fs::path& source, const fs::path& output)
{
  validate_process_paths(executable, source, output);
  return run_process(executable, {"-o", output, source}, source.parent_path(), "OpenSCAD");
}

Json runNgspice(const fs::path& executable, const fs::path& source, const fs::path& output)
{
  validate_process_paths(executable, source, output);
  return run_process(executable, {"-n", "-b", "-r", output, source}, source.parent_path(), "ngspice");
}

}  // namespace scadagent
