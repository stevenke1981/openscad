#include "../agent.h"
#include "drawing/glb.h"
#include <system_error>
#include <exception>

#include <cassert>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>

int main(int argc, char *const *argv)
{
  if (argc != 2) {
    std::cerr << "usage: render-test <absolute-openscad-executable>\n";
    return 2;
  }

  namespace fs = std::filesystem;
  const fs::path executable = fs::absolute(argv[1]);
  if (!fs::is_regular_file(executable)) {
    std::cerr << "OpenSCAD executable not found: " << executable << '\n';
    return 2;
  }
  const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
  const fs::path directory =
    fs::temp_directory_path() / ("openscad-render-test-" + std::to_string(nonce));
  if (!fs::create_directory(directory)) return 1;
  struct Cleanup {
    fs::path path;
    ~Cleanup()
    {
      std::error_code error;
      fs::remove_all(path, error);
    }
  };
  const Cleanup cleanup{directory};

  const fs::path source = directory / "shape.scad";
  const fs::path malformed_source = directory / "malformed.scad";
  {
    std::ofstream file(source);
    file << "square([10, 10]);\n";
  }
  {
    std::ofstream file(malformed_source);
    file << "cube([;\n";
  }

  try {
    for (const std::string extension : {".svg", ".dxf", ".csg"}) {
      const fs::path output = directory / ("render" + extension);
      const auto result = scadagent::render(executable, source, output);
      assert(result.at("output").get<std::string>() == output.string());
      assert(result.at("extension").get<std::string>() == extension);
      assert(result.at("diagnostics").is_string());
      assert(fs::is_regular_file(output));
      assert(fs::file_size(output) > 0);
    }

    std::ifstream design(fs::path(__FILE__).parent_path().parent_path() / "examples" /
                         "multilayer.json");
    const auto board = scadagent::pcb(scadagent::Json::parse(design));
    const auto stack = directory / "stack.scad";
    std::ofstream(stack) << board.at("scad").get<std::string>();
    const auto rendered = scadagent::render(executable, stack, directory / "stack.csg");
    assert(!rendered.at("diagnostics").get<std::string>().contains("WARNING:"));

    scadagent::Session session(directory, executable);
    std::ofstream(directory / "block.scad") << "cube([14,20,7]);";
    const auto meshFile = directory / "mesh.stl";
    scadagent::render(executable, directory / "block.scad", meshFile);
    const auto glb = scadagent::draft::glb(meshFile);
    assert(glb.starts_with("glTF") && glb.substr(16, 4) == "JSON");
    assert(glb == scadagent::draft::glb(meshFile));
    const auto colored = scadagent::draft::glb(meshFile, 1.6);
    assert(colored != glb && colored.contains("byteStride"));
    const auto sheet = session.call("drawing", {{"path", "block.scad"}, {"guides", false}});
    const auto& views = sheet.at("views");
    assert(views.size() == 10);
    assert(views[0].at("visibleSegments") == 4);
    assert(views[6].at("visibleSegments") == 9);
    assert(!sheet.at("svg").get<std::string>().contains("class=\"guide\""));
    assert(sheet.at("size") == scadagent::Json::array({14, 20, 7}));
    assert(session.call("doctor", {{"requireDrawing", true}}).at("drawing").at("ok") == true);

    bool rejected_existing_output = false;
    try {
      (void)scadagent::render(executable, source, directory / "render.svg");
    } catch (const std::runtime_error&) {
      rejected_existing_output = true;
    }
    assert(rejected_existing_output);

    bool rejected_relative_source = false;
    try {
      (void)scadagent::render(executable, fs::path("shape.scad"), directory / "relative.svg");
    } catch (const std::runtime_error&) {
      rejected_relative_source = true;
    }
    assert(rejected_relative_source);

    bool rejected_syntax_error = false;
    try {
      (void)scadagent::render(executable, malformed_source, directory / "broken.csg");
    } catch (const std::runtime_error&) {
      rejected_syntax_error = true;
    }
    assert(rejected_syntax_error);
  } catch (const std::exception& exception) {
    std::cerr << "render test failed: " << exception.what() << '\n';
    return 1;
  }

  std::cout << "render tests passed\n";
  return 0;
}
