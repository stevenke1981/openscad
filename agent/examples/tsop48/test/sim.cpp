// The TSOP48 board without hardware. Chips sit on the nets of the board at the level of single pins, the
// server code is that of the firmware, and the frames go over stdin and stdout.
//   sim nand | nand-onfi | nor | nor-top | spi | spi-big | none
#include "../firmware/main/server.hpp"
#include "nets.hpp"

#include <cstdio>
#include <cstdlib>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string_view>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

using namespace tsop;

namespace {
[[noreturn]] void fault(const std::string& what)
{
  std::fprintf(stderr, "SIM: %s\n", what.c_str());
  std::exit(70);
}

// A net by its name. The compiler turns the name into a number, since nets are looked up very often.
struct Net {
  int id = 0;
  consteval Net(const char *text)
  {
    const std::string_view name(text);
    if (name[0] == 'P' && name.size() < 4 && name[1] >= '0' && name[1] <= '9') {
      for (const char c : name.substr(1)) id = id * 10 + (c - '0');
      return;
    }
    id = 49;
    for (const std::string_view other : {"SER", "SCK", "RCK", "SROE", "SCS0", "FEN", "A21", "BOOT", "UTX", "URX", "LEDG", "RSTG"}) {
      if (other == name) return;
      ++id;
    }
    id = 0;  // not used by the simulation
  }
  bool operator==(const Net&) const = default;
};
constexpr int netCount = 62;
struct Gpio {
  int io;
  Net net;
};
constexpr Gpio gpio[]{NETS_GPIO};
constexpr Net shift[]{NETS_SHIFT}, up[]{NETS_UP}, down[]{NETS_DOWN};

struct Chip;

// Levels of all nets. A net is driven by the ESP32, a shift register or the chip, or held by a resistor.
class Sim final : public Io
{
public:
  std::unique_ptr<Chip> chip;
  std::uint64_t ns = 0;

  Sim()
  {
    index_.fill(-1), stage_.fill(-1);
    for (const auto& [io, net] : gpio) index_[net.id] = io;
    for (int i = 0; i < 16; ++i) stage_[shift[i].id] = i;
    for (const auto net : up) pull_[net.id] = 1;
    for (const auto net : down) pull_[net.id] = 2;
    index_[0] = stage_[0] = -1;
  }
  void outputs(Mask mask) override
  {
    out_ = mask;
    settle();
  }
  // The same two steps as the registers of the ESP32: set, then clear.
  void write(Mask set, Mask clear) override
  {
    level_ |= set;
    settle();
    level_ &= ~clear;
    settle();
  }
  Mask read() override
  {
    ns += 50;  // a loop that polls a pin takes time
    Mask value = 0;
    for (const auto& [io, net] : gpio)
      if (get(net)) value |= bit(io);
    return value;
  }
  void wait(std::uint32_t n) override { ns += n; }
  std::uint64_t micros() override { return ns / 1000; }
  void rest() override { ns += 1'000'000; }

  bool esp(Net net) const
  {
    return index_[net.id] >= 0 && (out_ & bit(index_[net.id]));
  }
  bool power() const { return esp("FEN") && (level_ & bit(pin::FEN)); }
  std::optional<bool> shifter(Net net) const
  {
    if (esp("SROE") && !(level_ & bit(pin::SROE)))
      if (stage_[net.id] >= 0) return latched_ >> stage_[net.id] & 1;
    return {};
  }
  bool driven(Net net) const { return esp(net) || shifter(net); }
  bool get(Net net);

private:
  void settle();
  std::array<int, netCount> index_{}, stage_{}, pull_{};
  Mask out_ = 0, level_ = 0;
  unsigned shift_ = 0, latched_ = 0xA5A5;
  bool clock_ = false, latch_ = false;
  std::uint32_t noise_ = 1;
};

struct Chip {
  virtual ~Chip() = default;
  virtual void change(Sim& sim) = 0;                                    // after every edge
  virtual std::optional<bool> drive(Sim& sim, Net net) = 0;  // what the chip puts on a net
};

bool Sim::get(Net net)
{
  const auto fromChip = chip && power() ? chip->drive(*this, net) : std::nullopt;
  const bool fromEsp = esp(net);
  const auto fromShift = shifter(net);
  if (fromEsp + fromShift.has_value() + fromChip.has_value() > 1) fault("two outputs drive net " + std::to_string(net.id));
  if (fromEsp) return level_ & bit(index_[net.id]);
  if (fromShift) return *fromShift;
  if (fromChip) return *fromChip;
  if (pull_[net.id]) return pull_[net.id] == 1 && power();
  noise_ = noise_ * 1664525 + 1013904223;  // floating
  return noise_ >> 16 & 1;
}

void Sim::settle()
{
  if (!power() && (out_ & ~(bit(pin::SROE) | bit(pin::FEN))) && (level_ & out_ & ~(bit(pin::SROE) | bit(pin::FEN))))
    fault("a pin drives a chip without supply");
  const bool clock = esp("SCK") && (level_ & bit(pin::SCK)), latch = esp("RCK") && (level_ & bit(pin::RCK));
  // Bit i of shift_ is output i of the chain: U3 A-H, then U4 A-H.
  if (clock && !clock_) shift_ = (shift_ << 1 | (level_ >> pin::SER & 1)) & 0xFFFF;
  if (latch && !latch_) latched_ = shift_;
  clock_ = clock, latch_ = latch;
  if (chip && power()) chip->change(*this);
}

unsigned byteOf(Sim& sim, std::initializer_list<Net> nets)
{
  unsigned value = 0, i = 0;
  for (const auto net : nets) value |= static_cast<unsigned>(sim.get(net)) << i++;
  return value;
}
std::optional<bool> bitOf(unsigned value, std::initializer_list<Net> nets, Net net)
{
  unsigned i = 0;
  for (const auto name : nets) {
    if (net == name) return value >> i & 1;
    ++i;
  }
  return {};
}

// Pins by the datasheet of an x8 SLC NAND in TSOP48.
struct NandChip final : Chip {
#define NAND_IO {"P29", "P30", "P31", "P32", "P41", "P42", "P43", "P44"}
  bool onfi;
  std::uint32_t page = 2048, spare = 64, per = 64, blocks;
  std::map<std::uint32_t, std::vector<std::uint8_t>> pages;
  std::vector<std::uint8_t> out, in;
  std::size_t position = 0;
  std::vector<std::uint8_t> address;
  std::uint8_t state = 0, status = 0xE0;
  std::uint64_t busy = 0;
  bool we = true, re = true;

  explicit NandChip(bool o) : onfi(o), blocks(o ? 32 : 1024)
  {
    // Factory marks: block 5 in page 0. Block 7 wears out at the first erase.
    at(5 * per)[page] = 0;
  }
  std::vector<std::uint8_t>& at(std::uint32_t row)
  {
    auto& p = pages[row];
    if (p.empty()) p.assign(page + spare, 0xFF);
    return p;
  }
  std::uint32_t row(std::size_t from) const
  {
    std::uint32_t value = 0;
    for (auto i = from; i < address.size(); ++i) value |= static_cast<std::uint32_t>(address[i]) << (8 * (i - from));
    return value;
  }
  void change(Sim& sim) override
  {
    const bool ce = sim.get("P9"), nowWe = sim.get("P18"), nowRe = sim.get("P8");
    if (!ce) {
      if (nowWe && !we) write(sim, static_cast<std::uint8_t>(byteOf(sim, NAND_IO)), sim.get("P16"), sim.get("P17"));
      if (nowRe && !re) ++position;  // the next byte follows after the strobe
      if (!nowRe && !nowWe) fault("RE# and WE# are low together");
    }
    we = nowWe, re = nowRe;
  }
  void write(Sim& sim, std::uint8_t value, bool cle, bool ale)
  {
    if (cle && ale) fault("CLE and ALE are high together");
    if (sim.ns < busy && !(cle && (value == 0x70 || value == 0xFF))) fault("the NAND is busy");
    if (ale) return address.push_back(value);
    if (!cle) return in.push_back(value);
    const bool writable = sim.get("P19");
    position = 0;
    switch (value) {
    case 0xFF: state = 0, busy = sim.ns + 5'000; break;
    case 0x90: case 0xEC: case 0x00: case 0x60: case 0x80: state = value, address.clear(), in.clear(); break;
    case 0x70: state = 0x70, out = {static_cast<std::uint8_t>((status & 0x7F) | (writable ? 0x80 : 0))}; break;
    case 0x30:
      if (state != 0 || address.size() != 4) fault("wrong read sequence");
      if (row(2) >= per * blocks) fault("row out of range");
      out = at(row(2));
      position = address[0] | address[1] << 8;
      busy = sim.ns + 25'000;
      break;
    case 0xD0: {
      if (state != 0x60 || address.size() != 2) fault("wrong erase sequence");
      const auto first = row(0) / per * per;
      status = 0xE0;
      busy = sim.ns + 2'000'000;
      if (!writable) break;
      if (first / per == 7) status |= 1;
      else
        for (std::uint32_t i = 0; i < per; ++i) pages.erase(first + i);
      break;
    }
    case 0x10: {
      if (state != 0x80 || address.size() != 4) fault("wrong program sequence");
      status = 0xE0;
      busy = sim.ns + 300'000;
      if (!writable) break;
      auto& data = at(row(2));
      if (in.size() > data.size()) fault("too much program data");
      for (std::size_t i = 0; i < in.size(); ++i) data[i] &= in[i];
      break;
    }
    default: fault("unknown NAND command " + std::to_string(value));
    }
  }
  void identify()
  {
    if (state == 0x90 && address.size() == 1 && address[0] == 0) out = {0xC2, 0xF1, 0x80, 0x95, 0x02, 0, 0, 0};
    else if (state == 0x90 && address.size() == 1) out = onfi ? std::vector<std::uint8_t>{'O', 'N', 'F', 'I'} : std::vector<std::uint8_t>{0, 0, 0, 0};
    else if (state == 0xEC) {
      std::vector<std::uint8_t> p(256, 0);
      p[0] = 'O', p[1] = 'N', p[2] = 'F', p[3] = 'I';
      p[81] = 8, p[84] = 64, p[92] = 64, p[96] = 32, p[100] = 1, p[101] = 0x22;
      unsigned crc = 0x4F4E;
      for (int i = 0; i < 254; ++i)
        for (int b = 7; b >= 0; --b) {
          const unsigned top = (crc >> 15 ^ p[i] >> b) & 1;
          crc = (crc << 1 & 0xFFFF) ^ (top ? 0x8005 : 0);
        }
      p[254] = crc & 255, p[255] = crc >> 8 & 255;
      out = p;
      out[10] ^= 1;  // The first copy is damaged, the second is good.
      out.insert(out.end(), p.begin(), p.end());
    }
  }
  std::optional<bool> drive(Sim& sim, Net net) override
  {
    if (net == "P7") return sim.ns < busy ? std::optional(false) : std::nullopt;  // open drain
    if (!bitOf(0, NAND_IO, net)) return {};
    if (sim.get("P9") || sim.get("P8")) return {};
    if (state == 0x90 || state == 0xEC) identify();
    if (sim.ns < busy && state != 0x70) return false;
    return bitOf(position < out.size() ? out[position] : 0xFF, NAND_IO, net);
  }
};

// Pins by the datasheet of a 29LV/29GL NOR in TSOP48, byte mode. 4 MiB.
struct NorChip final : Chip {
#define NOR_DQ {"P29", "P31", "P33", "P35", "P38", "P40", "P42", "P44"}
  bool top;
  std::vector<std::uint8_t> data = std::vector<std::uint8_t>(1U << 22, 0xFF);
  std::vector<std::pair<std::uint32_t, std::uint8_t>> cycles;
  enum { array, autoselect, cfi } view = array;
  std::uint64_t busy = 0;
  std::uint32_t pending = 0;
  std::uint8_t want = 0;
  bool we = true, erasing = false;

  explicit NorChip(bool t) : top(t)
  {
    for (std::size_t i = 0; i < data.size(); ++i) data[i] = static_cast<std::uint8_t>(i * 7 ^ i >> 9);
  }
  static std::uint32_t address(Sim& sim)
  {
    std::uint32_t value = 0;
    int i = 0;
    for (const Net net : std::initializer_list<Net>{"P45", "P25", "P24", "P23", "P22", "P21", "P20", "P19", "P18", "P8", "P7", "P6", "P5", "P4", "P3", "P2",
                            "P1", "P48", "P17", "P16", "P9", "P10"}) {
      if (!sim.driven(net)) fault("NOR address line floats: " + std::to_string(net.id));
      value |= static_cast<std::uint32_t>(sim.get(net)) << i++;
    }
    return value;
  }
  std::pair<std::uint32_t, std::uint32_t> sector(std::uint32_t at) const
  {
    const std::uint32_t small = top ? 0x3F0000 : 0;
    return at >= small && at < small + 0x10000 ? std::pair{at & ~0x1FFFU, 0x2000U} : std::pair{at & ~0xFFFFU, 0x10000U};
  }
  void change(Sim& sim) override
  {
    const bool now = sim.get("P11");
    if (!sim.get("P26")) {
      if (!now && !sim.get("P28")) fault("OE# and WE# are low together");
      if (now && !we) write(sim, address(sim), static_cast<std::uint8_t>(byteOf(sim, NOR_DQ)));
    }
    we = now;
  }
  void write(Sim& sim, std::uint32_t at, std::uint8_t value)
  {
    if (sim.ns < busy) return;
    const auto low = at & 0xFFF;
    if (value == 0xF0 && cycles.size() != 3) return view = array, cycles.clear();
    if (cycles.empty() && low == 0xAA && value == 0x98) return void(view = cfi);
    cycles.emplace_back(at, value);
    const auto is = [&](std::size_t i, std::uint32_t a, std::uint8_t v) { return (cycles[i].first & 0xFFF) == a && cycles[i].second == v; };
    const auto n = cycles.size();
    if ((n == 1 && !is(0, 0xAAA, 0xAA)) || (n == 2 && !is(1, 0x555, 0x55))) return cycles.clear();
    if (n == 3) {
      if (is(2, 0xAAA, 0x90)) view = autoselect, cycles.clear();
      else if (!is(2, 0xAAA, 0xA0) && !is(2, 0xAAA, 0x80)) cycles.clear();
    } else if (n == 4 && cycles[2].second == 0xA0) {
      data[at] &= value;
      pending = at, want = value, erasing = false, busy = sim.ns + 9'000;
      cycles.clear();
    } else if (n == 6) {
      if (is(3, 0xAAA, 0xAA) && is(4, 0x555, 0x55) && value == 0x30) {
        const auto [start, size] = sector(at);
        std::fill_n(data.begin() + start, size, std::uint8_t{0xFF});
        pending = at, want = 0xFF, erasing = true, busy = sim.ns + 400'000'000;
      }
      cycles.clear();
    }
  }
  std::uint8_t query(std::uint32_t at) const
  {
    static const std::map<unsigned, unsigned> bottom{
      {0x10, 'Q'}, {0x11, 'R'}, {0x12, 'Y'}, {0x13, 2}, {0x15, 0x40}, {0x27, 22}, {0x2C, 2}, {0x2D, 7}, {0x2F, 0x20}, {0x31, 62}, {0x34, 1}, {0x40, 'P'}, {0x41, 'R'}, {0x42, 'I'}};
    const auto i = at >> 1 & 0xFF;
    if (i == 0x4F) return top ? 3 : 2;
    const auto it = bottom.find(i);
    return it == bottom.end() ? 0 : static_cast<std::uint8_t>(it->second);
  }
  std::optional<bool> drive(Sim& sim, Net net) override
  {
    if (net == "P15") return sim.ns < busy ? std::optional(false) : std::nullopt;
    if (!bitOf(0, NOR_DQ, net) || sim.get("P26") || sim.get("P28")) return {};
    const auto at = address(sim);
    std::uint8_t value = data[at];
    if (sim.ns < busy) value = static_cast<std::uint8_t>((~want & 0x80) | (erasing ? 8 : 0));
    else if (view == autoselect) value = (at & 0xFF) == 0 ? 0xC2 : (at & 0xFF) == 2 ? (top ? 0xA7 : 0xA8) : 0;
    else if (view == cfi) value = query(at);
    return bitOf(value, NOR_DQ, net);
  }
};

// SPI flash on J3. The series resistors join SCS0-SCS, SCK-SCLK, SER-SDI and P29-SDO.
struct SpiChip final : Chip {
  bool big;
  std::map<std::uint32_t, std::uint8_t> data;
  std::vector<std::uint8_t> in;
  unsigned shift = 0, count = 0;
  std::uint8_t out = 0xFF;
  bool clock = false, selected = false, enabled = false, level = true;
  std::uint64_t busy = 0;

  explicit SpiChip(bool b) : big(b) {}
  std::uint8_t at(std::uint32_t where) const
  {
    const auto it = data.find(where);
    return it == data.end() ? static_cast<std::uint8_t>(where * 13 ^ where >> 8) : it->second;
  }
  std::uint32_t address() const
  {
    std::uint32_t value = 0;
    for (std::size_t i = 1; i < head(); ++i) value = value << 8 | in[i];
    return value;
  }
  std::size_t head() const { return in[0] == 0x13 || in[0] == 0x12 || in[0] == 0xDC ? 5 : 4; }
  void change(Sim& sim) override
  {
    const bool now = !sim.get("SCS0"), edge = sim.get("SCK");
    if (now && !selected) in.clear(), shift = count = 0, out = 0xFF;
    if (!now && selected) finish(sim);
    if (now && selected && edge && !clock) {
      shift = (shift << 1 | static_cast<unsigned>(sim.get("SER"))) & 0xFF;
      if (++count % 8 == 0) in.push_back(static_cast<std::uint8_t>(shift)), out = reply(sim);
    }
    if (now && !edge && clock) level = out >> (7 - count % 8) & 1;
    selected = now, clock = edge;
  }
  std::uint8_t reply(Sim& sim) const
  {
    const auto n = in.size();
    if (in[0] == 0x9F) return n == 1 ? 0xEF : n == 2 ? 0x40 : big ? 0x19 : 0x18;
    if (in[0] == 0x05) return sim.ns < busy ? 3 : 0;
    if (sim.ns < busy) fault("the SPI flash is busy");
    if ((in[0] == 0x03 || in[0] == 0x13) && n >= head()) return at(address() + static_cast<std::uint32_t>(n - head()));
    return 0xFF;
  }
  void finish(Sim& sim)
  {
    if (in.empty() || count % 8) return;
    if (big && (in[0] == 0x03 || in[0] == 0x02 || in[0] == 0xD8)) fault("3 byte address on a large chip");
    if (in[0] == 0x06) enabled = true;
    else if (enabled && (in[0] == 0xD8 || in[0] == 0xDC) && in.size() == head()) {
      for (std::uint32_t i = 0; i < 65536; ++i) data[(address() & ~0xFFFFU) + i] = 0xFF;
      enabled = false, busy = sim.ns + 150'000'000;
    } else if (enabled && (in[0] == 0x02 || in[0] == 0x12) && in.size() > head()) {
      for (std::size_t i = head(); i < in.size(); ++i) {
        const auto where = (address() & ~0xFFU) | ((address() + (i - head())) & 0xFF);
        data[where] = at(where) & in[i];
      }
      enabled = false, busy = sim.ns + 700'000;
    }
  }
  std::optional<bool> drive(Sim& sim, Net net) override
  {
    if (net != "P29" || sim.get("SCS0")) return {};
    return level;
  }
};

class Pipes final : public Link
{
public:
  bool read(std::uint8_t *data, std::size_t size) override { return std::fread(data, 1, size, stdin) == size; }
  void write(const std::uint8_t *data, std::size_t size) override
  {
    std::fwrite(data, 1, size, stdout);
    std::fflush(stdout);
  }
};
// A router that answers in capitals until the exit text arrives.
class Echo final : public Target
{
public:
  explicit Echo(Link& link) : link_(link) {}
  void busy(bool) override {}
  void reset(std::uint32_t) override {}
  void bridge(std::uint32_t) override
  {
    Exit exit;
    for (std::uint8_t c = 0; !exit.found() && link_.read(&c, 1);)
      for (auto b : exit.pass(&c, 1)) {
        if (b >= 'a' && b <= 'z') b = static_cast<std::uint8_t>(b - 32);
        link_.write(&b, 1);
      }
  }

private:
  Link& link_;
};
}  // namespace

int main(int count, char **values)
{
#ifdef _WIN32
  _setmode(_fileno(stdin), _O_BINARY);
  _setmode(_fileno(stdout), _O_BINARY);
#endif
  const std::string kind = count > 1 ? values[1] : "none";
  Sim sim;
  if (kind == "nand" || kind == "nand-onfi") sim.chip = std::make_unique<NandChip>(kind == "nand-onfi");
  else if (kind == "nor" || kind == "nor-top") sim.chip = std::make_unique<NorChip>(kind == "nor-top");
  else if (kind == "spi" || kind == "spi-big") sim.chip = std::make_unique<SpiChip>(kind == "spi-big");
  else if (kind != "none") fault("unknown chip");
  Board board(sim);
  Pipes link;
  Echo target(link);
  Server server(board, link, target);
  while (!std::feof(stdin)) server.step();
}
