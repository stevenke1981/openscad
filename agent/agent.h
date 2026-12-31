#pragma once
#include <string_view>
#include <cstddef>

#include <array>
#include <filesystem>
#include <iosfwd>
#include <string>
#if __has_include(<nlohmann/json.hpp>)
#include <nlohmann/json.hpp>
#else
#include <json.hpp>
#endif

namespace scadagent {
using Json = nlohmann::json;
namespace fs = std::filesystem;
using Point = std::array<double, 2>;

double segmentDistance(Point a, Point b, Point c, Point d);
std::string_view geometryBackend();
Json diagnoseElectronics();
Json pcb(const Json& args);
Json fabricate(const Json& args);
Json simulate(const Json& args);
Json render(const fs::path& executable, const fs::path& source, const fs::path& output);

class Session
{
public:
  Session(const fs::path& root, const fs::path& executable, const fs::path& ngspice = {});
  Json tools() const;
  Json call(const std::string& name, const Json& args);
  Json state() const;
  const fs::path& workspace() const { return root; }

private:
  fs::path root;
  fs::path executable;
  fs::path ngspice;
  std::size_t revision = 0;
  std::string lastFile;
};

int serve(std::istream& input, std::ostream& output, Session& session);
}  // namespace scadagent
