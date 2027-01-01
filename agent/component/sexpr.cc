#include "component/sexpr.h"

#include <charconv>
#include <cmath>
#include <cctype>
#include <cstddef>
#include <stdexcept>
#include <string_view>
#include <system_error>

namespace scadagent::component {
namespace {

[[noreturn]] void invalid(const char *message)
{
  throw std::invalid_argument(message);
}

class Reader
{
public:
  explicit Reader(std::string_view input) : input_(input)
  {
    if (input_.size() > std::size_t{16} * 1024 * 1024) invalid("S-expression input exceeds 16 MiB");
  }

  Node read()
  {
    skipSpace();
    if (position_ == input_.size() || input_[position_] != '(')
      invalid("expected one S-expression list");
    Node result = readNode(1);
    skipSpace();
    if (position_ != input_.size()) invalid("trailing data after S-expression");
    return result;
  }

private:
  void skipSpace()
  {
    while (position_ < input_.size()) {
      const auto ch = static_cast<unsigned char>(input_[position_]);
      if (std::isspace(ch) != 0) {
        ++position_;
      } else if (input_[position_] == ';') {
        while (position_ < input_.size() && input_[position_] != '\n') ++position_;
      } else {
        break;
      }
    }
  }

  Node readNode(std::size_t depth)
  {
    if (position_ >= input_.size()) invalid("unexpected end of S-expression");
    const std::size_t start = position_;
    if (input_[position_] == '(') {
      if (depth > 64) invalid("S-expression nesting exceeds 64");
      ++position_;
      Node result;
      result.kind = Node::Kind::List;
      result.begin = start;
      for (;;) {
        skipSpace();
        if (position_ >= input_.size()) invalid("unbalanced S-expression list");
        if (input_[position_] == ')') {
          ++position_;
          result.end = position_;
          return result;
        }
        if (input_[position_] == '(') {
          result.children.push_back(readNode(depth + 1));
        } else if (input_[position_] == '"') {
          result.children.push_back(readQuoted());
        } else {
          result.children.push_back(readWord());
        }
      }
    }
    if (input_[position_] == ')') invalid("unexpected closing parenthesis");
    if (input_[position_] == '"') return readQuoted();
    return readWord();
  }

  Node readQuoted()
  {
    Node result;
    result.kind = Node::Kind::Quoted;
    result.begin = position_++;
    while (position_ < input_.size()) {
      const char ch = input_[position_++];
      if (ch == '"') {
        result.end = position_;
        return result;
      }
      if (ch != '\\') {
        result.text.push_back(ch);
        continue;
      }
      if (position_ == input_.size()) invalid("unterminated escape in quoted string");
      const char escaped = input_[position_++];
      switch (escaped) {
      case '"':  result.text.push_back('"'); break;
      case '\\': result.text.push_back('\\'); break;
      case 'n':  result.text.push_back('\n'); break;
      case 'r':  result.text.push_back('\r'); break;
      case 't':  result.text.push_back('\t'); break;
      default:   result.text.push_back(escaped); break;
      }
    }
    invalid("unterminated quoted string");
  }

  Node readWord()
  {
    const std::size_t start = position_;
    while (position_ < input_.size()) {
      const auto ch = static_cast<unsigned char>(input_[position_]);
      if (std::isspace(ch) != 0 || input_[position_] == '(' || input_[position_] == ')' ||
          input_[position_] == '"')
        break;
      ++position_;
    }
    if (position_ == start) invalid("expected S-expression atom");
    Node result;
    result.kind = Node::Kind::Word;
    result.text.assign(input_.substr(start, position_ - start));
    result.begin = start;
    result.end = position_;
    return result;
  }

  std::string_view input_;
  std::size_t position_ = 0;
};

}  // namespace

bool Node::isList(std::string_view head) const
{
  return kind == Kind::List && !children.empty() && children.front().kind == Kind::Word &&
         children.front().text == head;
}

const Node *Node::find(std::string_view head) const
{
  if (kind != Kind::List) return nullptr;
  for (const auto& child : children) {
    if (child.isList(head)) return &child;
  }
  return nullptr;
}

const std::string& Node::atom(std::size_t index) const
{
  if (kind != Kind::List || index >= children.size() || children[index].kind == Kind::List)
    invalid("S-expression child is not an atom");
  return children[index].text;
}

double Node::number(std::size_t index) const
{
  const std::string& value = atom(index);
  double result = 0;
  const char *first = value.data();
  const char *last = first + value.size();
  const auto parsed = std::from_chars(first, last, result, std::chars_format::general);
  if (value.empty() || parsed.ec != std::errc{} || parsed.ptr != last || !std::isfinite(result))
    invalid("invalid finite S-expression number");
  return result;
}

Node parse(std::string_view text)
{
  return Reader(text).read();
}

std::string quote(std::string_view text)
{
  std::string result;
  result.reserve(text.size() + 2);
  result.push_back('"');
  for (const char ch : text) {
    switch (ch) {
    case '"':  result += "\\\""; break;
    case '\\': result += "\\\\"; break;
    case '\n': result += "\\n"; break;
    case '\r': result += "\\r"; break;
    case '\t': result += "\\t"; break;
    default:   result.push_back(ch); break;
    }
  }
  result.push_back('"');
  return result;
}

std::string number(double value, int decimals)
{
  if (!std::isfinite(value)) invalid("cannot write a non-finite number");
  if (value == 0) return "0";

  char buffer[1024];
  const auto converted =
    decimals < 0
      ? std::to_chars(buffer, buffer + sizeof(buffer), value, std::chars_format::fixed)
      : std::to_chars(buffer, buffer + sizeof(buffer), value, std::chars_format::fixed, decimals);
  if (converted.ec != std::errc{}) invalid("number is outside the writable range");
  std::string result(buffer, converted.ptr);
  const std::size_t dot = result.find('.');
  if (dot != std::string::npos) {
    while (!result.empty() && result.back() == '0') result.pop_back();
    if (!result.empty() && result.back() == '.') result.pop_back();
  }
  if (result == "-0" || result.empty()) return "0";
  return result;
}

}  // namespace scadagent::component
