#include "agent.h"
#include "agent_process.h"

#include <filesystem>
#include <stdexcept>
#include <string>
#include <system_error>

namespace scadagent {
namespace {

void validate_output(const fs::path& output)
{
  if (!output.is_absolute()) throw std::runtime_error("render paths must be absolute");

  const auto extension = output.extension().string();
  if (extension != ".stl" && extension != ".png" && extension != ".csg" && extension != ".svg" &&
      extension != ".dxf" && extension != ".echo") {
    throw std::runtime_error("unsupported OpenSCAD output extension: " + extension);
  }
}

}  // namespace

Json render(const fs::path& executable, const fs::path& source, const fs::path& output)
{
  validate_output(output);
  auto result = runOpenSCAD(executable, source, output);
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
