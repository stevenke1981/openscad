#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// Minimal reader and writer for KiCad S-expression files.
namespace scadagent::component {

struct Node {
  enum class Kind : std::uint8_t { List, Word, Quoted };
  Kind kind = Kind::List;
  std::string text;            // Word and Quoted: decoded value
  std::vector<Node> children;  // List
  std::size_t begin = 0;       // byte range [begin, end) in the parsed text
  std::size_t end = 0;

  bool isList(std::string_view head) const;          // list whose first child is the word `head`
  const Node *find(std::string_view head) const;     // first direct child list with that head
  const std::string& atom(std::size_t index) const;  // text of child `index`, throws if absent
  double number(std::size_t index) const;            // finite number, throws otherwise
};

// One complete list. Throws std::invalid_argument on unbalanced lists, unterminated strings,
// trailing data, input above 16 MiB or nesting deeper than 64.
Node parse(std::string_view text);

std::string quote(std::string_view text);  // adds quotes, escapes \ " \n \r \t
// Shortest text, "-0" becomes "0". Negative decimals keep the exact value.
std::string number(double value, int decimals = 6);

}  // namespace scadagent::component
