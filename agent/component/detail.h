#pragma once

#include "agent.h"
#include "component/sexpr.h"

#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

// Shared between the KiCad readers and writers. Not part of the public interface.
//
// Rule for "extra" arrays: each entry is the text of one complete list. A child that the document
// does not model is stored verbatim. If that child sits inside a modelled list, the entry repeats
// the enclosing heads only: "(effects (justify left))", "(stroke (color 0 0 0 1))",
// "(drill (offset 0.1 0))", "(name (effects (justify left)))". Writers merge such entries back into
// the modelled list, all other entries are written as direct children.
// A graphic that cannot be represented exactly (bezier, pts with arcs, several layers, hatch fill)
// is kept whole: in land.extra verbatim, in symbol.extra as "(symbol UNIT STYLE (bezier ...))".
namespace scadagent::component::detail {

constexpr int oldestVersion = 20231120;  // KiCad 8 symbol libraries and later
constexpr int largestUnit = 1000;        // units and body styles of a symbol

// Input text of a node.
std::string source(std::string_view text, const Node& node);

// Append every child list of `node` whose head is not in `known` to `extra`. With a non-empty
// `wrap` such as "effects" or "name effects" the entry is wrapped in these heads, outermost first.
// The bare word locked of KiCad 6 and 7 becomes (locked yes).
void keepUnknown(Json& extra, std::string_view text, const Node& node,
                 std::initializer_list<std::string_view> known, std::string_view wrap = {});

// Texts of the children stored under the wrapper path, e.g. nested(extra, "name effects") returns
// " (justify left)". Each child is preceded by one space. Empty if there are none.
std::string nested(const Json& extra, std::string_view path);

// Entries whose head is not in `wrappers`, as complete lists to write as direct children.
std::vector<std::string> direct(const Json& extra, std::initializer_list<std::string_view> wrappers);

// Yes/no child: (head), (head yes) -> true, (head no) -> false, absent -> fallback.
bool flag(const Node& node, std::string_view head, bool fallback);

// Bare word among the direct children after the head, such as `hide` in "(pin_names hide)".
bool hasWord(const Node& node, std::string_view word);

struct Effects {
  double size = 1.27;    // font height
  double thickness = 0;  // 0 if absent
  bool hidden = false;   // `hide` or (hide yes) inside effects
};
// `owner` is the list that contains (effects ...). Unknown children go to `extra` with `wrap`
// ("" for a direct effects list, "name" for the name of a pin). A font whose width differs from its
// height keeps its exact size as "(effects (font (size h w)))" in extra.
// Symbols do not model the stroke thickness of text. With keepThickness it goes to `extra` as well.
Effects readEffects(const Node& owner, std::string_view text, Json& extra, std::string_view wrap = {},
                    bool keepThickness = false);

// One-line "(effects (font (size 1 1) (thickness 0.15)) (justify left) (hide yes))". Merges the
// entries stored under `wrap`. thickness 0 writes a stored thickness, if any. `hide` adds (hide yes). A
// stored exact font size wins if its height still equals `size`, otherwise the square `size` is written.
std::string effects(double size, double thickness, bool hide, const Json& extra,
                    std::string_view wrap = {});

// "(stroke (width 0.1) (type default))" with stored "(stroke ...)" children such as color.
std::string stroke(const Json& graphic);

// " (xy 0 0) (xy 1 2)" from the "points" of a graphic.
std::string points(const Json& graphic);

// Document field that holds the value of a symbol property, e.g. "Reference" -> "reference", or null.
const char *mainField(std::string_view key);

// Field access with a readable error. Wrong types throw std::invalid_argument.
double numberField(const Json& object, const char *key);
std::string textField(const Json& object, const char *key);
bool boolField(const Json& object, const char *key);
int intField(const Json& object, const char *key);
const Json& arrayField(const Json& object, const char *key);

}  // namespace scadagent::component::detail
