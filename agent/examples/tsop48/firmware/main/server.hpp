// Request and answer frames over a byte stream.
//   request  'Q' command length(2) payload crc16(2)      answer  'A' status length(2) payload crc16(2)
// Numbers are little endian. The CRC (CCITT, start 0xFFFF) covers everything after the first byte.
// Status 0 is the last or only frame, 1 means more frames follow, 2 carries an error text.
#pragma once
#include "flash.hpp"

#include <cstring>

namespace tsop {

// Finds the text that ends a bridge, also when it arrives in parts. Everything else passes.
class Exit
{
public:
  static constexpr const char *text = "\x01TSOP48-EXIT\x01";
  std::vector<std::uint8_t> pass(const std::uint8_t *data, std::size_t size)
  {
    std::vector<std::uint8_t> out;
    for (std::size_t i = 0; i < size && !found(); ++i) {
      if (data[i] == static_cast<std::uint8_t>(text[seen_])) {
        ++seen_;
        continue;
      }
      // Only the first character occurs again in the text, at its end, so no shorter match can hide here.
      out.insert(out.end(), text, text + seen_);
      seen_ = data[i] == static_cast<std::uint8_t>(text[0]) ? 1 : 0;
      if (!seen_) out.push_back(data[i]);
    }
    return out;
  }
  bool found() const { return text[seen_] == 0; }

private:
  std::size_t seen_ = 0;
};

struct Link {
  virtual ~Link() = default;
  virtual bool read(std::uint8_t *data, std::size_t size) = 0;  // false on timeout or end
  virtual void write(const std::uint8_t *data, std::size_t size) = 0;
};
struct Target {
  virtual ~Target() = default;
  virtual void bridge(std::uint32_t baud) = 0;  // returns after the host sent the exit text
  virtual void reset(std::uint32_t ms) = 0;
  virtual void busy(bool on) = 0;
};

enum class Command : std::uint8_t {
  hello, mode, nandInfo, nandSet, nandRead, nandErase, nandProgram,
  norInfo, norRead, norErase, norProgram, spiInfo, spiRead, spiErase, spiProgram, bridge, reset
};

inline std::uint16_t crc16(const std::uint8_t *data, std::size_t size, std::uint16_t crc = 0xFFFF)
{
  for (std::size_t i = 0; i < size; ++i) {
    crc ^= static_cast<std::uint16_t>(data[i] << 8);
    for (int b = 0; b < 8; ++b) crc = static_cast<std::uint16_t>(crc & 0x8000 ? crc << 1 ^ 0x1021 : crc << 1);
  }
  return crc;
}

class Server
{
public:
  static constexpr const char *version = "TSOP48 1";
  Server(Board& board, Link& link, Target& target) : board_(board), link_(link), target_(target) {}

  // Handles at most one request. Returns false when the stream has nothing complete.
  bool step()
  {
    std::uint8_t start = 0;
    if (!link_.read(&start, 1) || start != 'Q') return false;
    std::array<std::uint8_t, 3> head{};
    if (!link_.read(head.data(), head.size())) return false;
    const std::size_t size = head[1] | head[2] << 8;
    if (size > limit) return false;
    in_.resize(size + 2);
    if (!link_.read(in_.data(), in_.size())) return false;
    const auto crc = crc16(in_.data(), size, crc16(head.data(), head.size()));
    if (crc != (in_[size] | in_[size + 1] << 8)) {
      text(2, "The request was damaged");
      return true;
    }
    in_.resize(size);
    at_ = 0;
    target_.busy(true);
    try {
      run(static_cast<Command>(head[0]));
    } catch (const std::exception& error) {
      text(2, error.what());
    }
    target_.busy(false);
    return true;
  }

private:
  static constexpr std::size_t limit = 16384 + 4096 + 8;
  void run(Command command)
  {
    switch (command) {
    case Command::hello: text(0, version); return;
    case Command::mode: {
      const auto mode = number(1);
      if (mode > 3) throw Error("Unknown chip type");
      board_.start(static_cast<Mode>(mode));
      return answer(0);
    }
    case Command::nandInfo: {
      const auto info = board_.nandInfo();
      out_.assign(info.id.begin(), info.id.end());
      put(info.onfi, 1), put(info.page, 4), put(info.spare, 4), put(info.pagesPerBlock, 4), put(info.blocks, 4), put(info.rowCycles, 1);
      return answer(0);
    }
    case Command::nandSet: {
      NandInfo info;
      info.page = number(4), info.spare = number(4), info.pagesPerBlock = number(4), info.blocks = number(4);
      info.rowCycles = static_cast<std::uint8_t>(number(1));
      board_.setNand(info);
      return answer(0);
    }
    case Command::nandRead: {
      const auto row = number(4), count = number(4), size = number(4);
      if (!count || size > limit) throw Error("Wrong read size");
      for (std::uint32_t i = 0; i < count; ++i) {
        out_.resize(size);
        board_.nandRead(row + i, out_.data(), size);
        answer(i + 1 < count);
      }
      return;
    }
    case Command::nandErase: board_.nandErase(number(4)); return answer(0);
    case Command::nandProgram: {
      const auto row = number(4);
      board_.nandProgram(row, rest(), left());
      return answer(0);
    }
    case Command::norInfo: {
      const auto info = board_.norInfo();
      put(info.maker, 1), put(info.device, 1), put(info.size, 4), put(static_cast<std::uint32_t>(info.regions.size()), 1);
      for (const auto& region : info.regions) put(region.count, 4), put(region.size, 4);
      return answer(0);
    }
    case Command::norRead: return stream([&](auto at, auto *data, auto size) { board_.norRead(at, data, size); });
    case Command::norErase: board_.norErase(number(4)); return answer(0);
    case Command::norProgram: {
      const auto at = number(4);
      board_.norProgram(at, rest(), left());
      return answer(0);
    }
    case Command::spiInfo: {
      const auto info = board_.spiInfo();
      out_.assign(info.id.begin(), info.id.end());
      put(info.size, 4);
      return answer(0);
    }
    case Command::spiRead: return stream([&](auto at, auto *data, auto size) { board_.spiRead(at, data, size); });
    case Command::spiErase: board_.spiErase(number(4)); return answer(0);
    case Command::spiProgram: {
      const auto at = number(4);
      board_.spiProgram(at, rest(), left());
      return answer(0);
    }
    case Command::bridge: {
      const auto baud = number(4);
      if (baud < 300 || baud > 3'000'000) throw Error("Baud rate is out of range");
      answer(0);
      target_.bridge(baud);
      return;
    }
    case Command::reset: {
      const auto ms = number(4);
      if (ms > 10'000) throw Error("Reset time is too long");
      target_.reset(ms);
      return answer(0);
    }
    }
    throw Error("Unknown command");
  }

  template <typename Read> void stream(Read read)
  {
    auto at = number(4), size = number(4);
    if (!size) throw Error("Wrong read size");
    while (size) {
      const auto part = size < 4096 ? size : 4096;
      out_.resize(part);
      read(at, out_.data(), part);
      at += part, size -= part;
      answer(size != 0);
    }
  }
  std::uint32_t number(int bytes)
  {
    if (in_.size() - at_ < static_cast<std::size_t>(bytes)) throw Error("The request is too short");
    std::uint32_t value = 0;
    for (int i = 0; i < bytes; ++i) value |= static_cast<std::uint32_t>(in_[at_++]) << (8 * i);
    return value;
  }
  const std::uint8_t *rest() const { return in_.data() + at_; }
  std::size_t left() const { return in_.size() - at_; }
  void put(std::uint32_t value, int bytes)
  {
    for (int i = 0; i < bytes; ++i) out_.push_back(static_cast<std::uint8_t>(value >> (8 * i)));
  }
  void text(std::uint8_t status, const char *message)
  {
    out_.assign(message, message + std::strlen(message));
    answer(status);
  }
  void answer(std::uint8_t status)
  {
    const std::array<std::uint8_t, 4> head{'A', status, static_cast<std::uint8_t>(out_.size()), static_cast<std::uint8_t>(out_.size() >> 8)};
    const auto crc = crc16(out_.data(), out_.size(), crc16(head.data() + 1, 3));
    put(crc, 2);
    link_.write(head.data(), head.size());
    link_.write(out_.data(), out_.size());
    out_.clear();
  }

  Board& board_;
  Link& link_;
  Target& target_;
  std::vector<std::uint8_t> in_, out_;
  std::size_t at_ = 0;
};

}  // namespace tsop
