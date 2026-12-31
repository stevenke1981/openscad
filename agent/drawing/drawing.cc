#include "drawing.h"
#include "agent.h"
#include "mesh.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <cstddef>
#include <iomanip>
#include <ios>
#include <locale>
#include <ostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace scadagent {
namespace {
using draft::Vec;
struct View {
  const char *name, *label;
  int column, row;
  Vec eye, up;
};
constexpr Vec up{0, 0, 1};
constexpr std::array<View, 10> views{
  {{.name = "front", .label = "前視圖", .column = 2, .row = 1, .eye = {0, -1, 0}, .up = up},
   {.name = "right", .label = "右側視圖", .column = 3, .row = 1, .eye = {1, 0, 0}, .up = up},
   {.name = "top", .label = "上視圖", .column = 2, .row = 0, .eye = {0, 0, 1}, .up = {0, 1, 0}},
   {.name = "left", .label = "左側視圖", .column = 1, .row = 1, .eye = {-1, 0, 0}, .up = up},
   {.name = "rear", .label = "後視圖", .column = 0, .row = 1, .eye = {0, 1, 0}, .up = up},
   {.name = "bottom", .label = "下視圖", .column = 2, .row = 2, .eye = {0, 0, -1}, .up = {0, -1, 0}},
   {.name = "isoLeft", .label = "左上等角圖", .column = 1, .row = 0, .eye = {-1, -1, 1}, .up = up},
   {.name = "isoRight", .label = "右上等角圖", .column = 3, .row = 0, .eye = {1, -1, 1}, .up = up},
   {.name = "isoBelowLeft", .label = "左下等角圖", .column = 1, .row = 2, .eye = {-1, -1, -1}, .up = up},
   {.name = "isoBelowRight",
    .label = "右下等角圖",
    .column = 3,
    .row = 2,
    .eye = {1, -1, -1},
    .up = up}}};

std::string escaped(std::string_view value)
{
  std::string s;
  for (unsigned char const c : value) {
    if (c < 32) throw std::invalid_argument("Control character in drawing title");
    if (c == '<') s += "&lt;";
    else if (c == '>') s += "&gt;";
    else if (c == '&') s += "&amp;";
    else s += static_cast<char>(c);
  }
  return s;
}

std::string number(double v)
{
  std::ostringstream out;
  out.imbue(std::locale::classic());
  out << std::setprecision(6) << v;
  return out.str();
}

void label(std::ostream& out, double x, double y, const std::string& text, const char *style = "caption",
           const char *align = "start")
{
  out << "<text x='" << x << "' y='" << y << "' class='" << style << "' text-anchor='" << align << "'>"
      << escaped(text) << "</text>\n";
}
void frame(std::ostream& out, const std::string& title, double scale, bool all, bool guides, Vec size,
           bool hidden, const std::string& paper, double layoutScale)
{
  out << R"SVG(<style>
text { font-family:"Microsoft JhengHei","Noto Sans CJK TC",sans-serif; fill:#15292f;font-size:4px }
.caption { font-size:3.3px;fill:#41585e }
.kicker {font: bold 3px Arial,sans-serif;letter-spacing:.45px;fill:#006c73}
.heading {font-size:5.4px;font-weight:bold}
.view {font-size:4.2px;font-weight:bold;letter-spacing:.32px}
.visible,.hidden,.guide,.frame {fill:none;stroke-linejoin:round;stroke-linecap:round}
.visible {stroke:#101e24;stroke-width:.32}
.hidden {stroke:#637982;stroke-width:.18;stroke-dasharray:1.2 .85}
.guide {stroke:#b87a55;stroke-width:.19;stroke-dasharray:5 1.7 .6 1.7}
.frame {stroke:#233d44;stroke-width:.35}
</style>
<rect width="420" height="297" fill="white"/>
<path class="frame" d="M8 8H412V289H8ZM8 264H412M174 264V289M255 264V289M332 264V289"/>
)SVG";
  label(out, 14, 272, "OPENSCAD   /   MECHANICAL DRAWING", "kicker");
  label(out, 14, 282, title, "heading");
  label(out, 180, 272, "PROJECTION", "kicker");
  label(out, 180, 282, "第三角法   /   Third angle", "view");
  label(out, 261, 272, "SCALE   /   比例", "kicker");
  label(out, 261, 282,
        scale < 1 && std::abs(1 / scale - std::round(1 / scale)) < 1e-9 ? "1 : " + number(1 / scale)
                                                                        : number(scale) + " : 1",
        "view");
  label(out, 338, 272, "SHEET   /   UNITS", "kicker");
  label(out, 338, 282, paper + "    /    mm    /    01", "view");
  if (!all) return;
  label(out, 19, 27, "01    /    PROJECTIONS", "kicker");
  label(out, 19, 40, "正投影與等角視圖", "heading");
  out << "<path d='M19 47H89' stroke='#006c73' stroke-width='.5'/>";
  label(out, 19, 56, "六面視圖    /    四向等角圖");
  label(out, 19, 64, hidden ? "實線為可見邊，虛線為隱藏邊" : "可見輪廓與特徵邊");
  label(out, 19, 204, "EXTENTS   /   外形尺寸", "kicker");
  label(out, 19, 216, "X    寬度");
  label(out, 19, 225, "Y    深度");
  label(out, 19, 234, "Z    高度");
  label(out, 89, 216, number(size.x) + " mm", "view", "end");
  label(out, 89, 225, number(size.y) + " mm", "view", "end");
  label(out, 89, 234, number(size.z) + " mm", "view", "end");
  if (guides) {
    const double a = size.x * layoutScale / 2 + 3, b = size.y * layoutScale / 2 + 3,
                 c = size.z * layoutScale / 2 + 3;
    out << R"(<path class="guide" d="M)" << 56 + a << " 132H" << 156 - b << "M" << 156 + b << " 132H"
        << 256 - a << "M" << 256 + a << " 132H" << 356 - b << "M256 89V" << 132 - c << "M256 173V"
        << 215 - b << "M216 99L192 80M296 99L320 80M216 165L192 184M296 165L320 184\"/>";
  }
}
}  // namespace

Json drawingSchema()
{
  Json names = Json::array({"sheet"});
  for (const auto& view : views) names.push_back(view.name);
  const Json flag{{"type", "boolean"}};
  return {{"type", "object"},
          {"additionalProperties", false},
          {"required", {"path"}},
          {"properties",
           {{"path",
             {{"type", "string"}, {"description", "Flat .scad or .stl filename in the workspace, mm"}}},
            {"output",
             {{"type", "string"},
              {"description", "Optional new .svg filename. Otherwise return SVG inline."}}},
            {"title", {{"type", "string"}, {"description", "Drawing title, up to 48 UTF-8 bytes"}}},
            {"paper", {{"type", "string"}, {"enum", {"A3", "A4"}}, {"default", "A3"}}},
            {"view", {{"type", "string"}, {"enum", names}, {"default", "sheet"}}},
            {"scale",
             {{"type", "number"},
              {"exclusiveMinimum", 0},
              {"description", "Printed mm per model mm. Omit to fit all views."}}},
            {"hidden", flag},
            {"guides", flag}}}};
}

Json drawing(const fs::path& path, const Json& options)
{
  const auto selected = options.value("view", std::string("sheet"));
  const bool all = selected == "sheet";
  if (!all && std::ranges::none_of(views, [&](const View& v) { return selected == v.name; }))
    throw std::invalid_argument("Unknown drawing view. See drawing in help");
  const bool hidden = options.value("hidden", false), guides = options.value("guides", true);
  const auto title = options.value("title", std::string("機械工程圖"));
  if (title.empty() || title.size() > 48)
    throw std::invalid_argument("Use a drawing title of 1 to 48 UTF-8 bytes");
  if (options.contains("scale") && !options.at("scale").is_number())
    throw std::invalid_argument("Scale must be numeric");
  const auto paper = options.value("paper", std::string("A3"));
  if (paper != "A3" && paper != "A4") throw std::invalid_argument("Choose A3 or A4 drawing paper");
  // SVG meet scaling uses the smaller physical axis ratio.
  const double mmPerUnit = paper == "A4" ? std::min(297.0 / 420, 210.0 / 297) : 1.0;
  const auto mesh = draft::loadMesh(path);
  const auto size = mesh.size;
  std::array<draft::Projection, views.size()> images;
  double fit = 1e12;
  for (std::size_t i = 0; i < views.size(); ++i) {
    const auto& view = views[i];
    if (!all && selected != view.name) continue;
    auto& image = images[i];
    image = draft::project(mesh, view.eye, view.up, hidden);
    for (const auto& line : image.lines) {
      for (const auto p : {line.a, line.b}) {
        if (p.x != 0) fit = std::min(fit, (all ? 43.0 : 185.0) / std::abs(p.x));
        if (p.y != 0) fit = std::min(fit, (all ? 31.0 : 105.0) / std::abs(p.y));
      }
    }
  }
  // Round down to a readable shared scale without stretching any axis.
  fit *= mmPerUnit;
  const double power = std::pow(10.0, std::floor(std::log10(fit)));
  const double automatic = power * (fit >= 5 * power ? 5 : fit >= 2 * power ? 2 : 1);
  const double scale = options.value("scale", automatic);
  const double layoutScale = scale / mmPerUnit;
  if (!std::isfinite(scale) || scale <= 0 || scale > fit * (1 + 1e-10))
    throw std::invalid_argument("Scale must be positive and fit the sheet. Omit scale to auto-fit");
  std::ostringstream out;
  out.imbue(std::locale::classic());
  out << std::fixed << std::setprecision(3);
  out << "<svg xmlns='http://www.w3.org/2000/svg' "
      << (paper == "A4" ? "width='297mm' height='210mm' " : "width='420mm' height='297mm' ")
      << "viewBox='0 0 420 297' "
         "role='img'><title>"
      << escaped(title) << "</title>\n";
  frame(out, title, scale, all, guides, size, hidden, paper, layoutScale);
  Json metadata = Json::array();
  for (std::size_t i = 0; i < views.size(); ++i) {
    const auto& view = views[i];
    if (!all && selected != view.name) continue;
    const auto& image = images[i];
    if (image.lines.empty())
      throw std::invalid_argument("Empty projection. Supply a 3D mesh or select a face-on view");
    const double cx = all ? 56 + 100 * view.column : 210, cy = all ? 49 + 83 * view.row : 128;
    out << "<g id='" << view.name << "' transform='translate(" << cx << " " << cy << ")'>\n";
    std::size_t count = 0;
    for (bool const covered : {true, false}) {
      if (covered && !hidden) continue;
      out << "<path class='" << (covered ? "hidden" : "visible") << "' d='";
      for (const auto& line : image.lines) {
        if (line.hidden != covered) continue;
        if (!covered) ++count;
        out << "M" << line.a.x * layoutScale << " " << -line.a.y * layoutScale << "L"
            << line.b.x * layoutScale << " " << -line.b.y * layoutScale;
        if (out.tellp() > 16LL * 1024 * 1024)
          throw std::invalid_argument("SVG exceeds 16 MiB. Reduce mesh detail or request one view");
      }
      out << "'/>\n";
    }
    label(out, 0, all ? 38 : 120, view.label, "view", "middle");
    out << "</g>\n";
    metadata.push_back({{"name", view.name},
                        {"label", view.label},
                        {"width", image.width},
                        {"height", image.height},
                        {"visibleSegments", count},
                        {"hiddenSegments", image.lines.size() - count}});
  }
  out << "</svg>\n";
  if (out.tellp() > 16LL * 1024 * 1024) throw std::invalid_argument("Drawing SVG exceeds 16 MiB");
  return {{"svg", std::move(out).str()},
          {"views", std::move(metadata)},
          {"projection", "third-angle"},
          {"paper", paper},
          {"scale", scale},
          {"units", "mm"},
          {"size", {size.x, size.y, size.z}},
          {"facets", mesh.triangles.size()}};
}
}  // namespace scadagent
