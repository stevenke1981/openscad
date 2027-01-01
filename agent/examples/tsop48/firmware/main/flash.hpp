// Flash access for the TSOP48 board. Plain C++17 over the Io interface, so that the tests can run the
// same code against simulated chips. pins.hpp is written from the board design by test/pins.cjs.
#pragma once
#include "pins.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace tsop {

using Mask = std::uint64_t;  // bit n is GPIO n
constexpr Mask bit(int gpio) { return Mask{1} << gpio; }

struct Io {
  virtual ~Io() = default;
  virtual void outputs(Mask mask) = 0;  // exactly these pins drive, all others are inputs
  virtual void write(Mask set, Mask clear) = 0;
  virtual Mask read() = 0;
  virtual void wait(std::uint32_t ns) = 0;
  virtual std::uint64_t micros() = 0;
  virtual void rest() = 0;  // called in long waits so that other tasks run
};

struct Error : std::runtime_error {
  using std::runtime_error::runtime_error;
};

enum class Mode : std::uint8_t { off, nand, nor, spi };

struct NandInfo {
  std::array<std::uint8_t, 8> id{};
  bool onfi = false;
  std::uint32_t page = 0, spare = 0, pagesPerBlock = 0, blocks = 0;
  std::uint8_t rowCycles = 2;
};
struct Region {
  std::uint32_t count, size;
};
struct NorInfo {
  std::uint8_t maker = 0, device = 0;
  std::uint32_t size = 0;
  std::vector<Region> regions;  // in address order
};
struct SpiInfo {
  std::array<std::uint8_t, 3> id{};
  std::uint32_t size = 0;
};

class Board
{
public:
  explicit Board(Io& io) : io_(io) { off(); }

  void off()
  {
    // Drive nothing into an unpowered chip. The pull-ups of the board run from its supply.
    const Mask keep = bit(pin::SROE) | bit(pin::FEN);
    io_.write(bit(pin::SROE), 0);
    io_.outputs(keep);
    io_.write(0, bit(pin::FEN));
    mode_ = Mode::off;
  }

  void start(Mode mode)
  {
    off();
    io_.wait(80'000'000);  // the discharge resistor empties 10 uF in 10 ms steps of 1/e
    if (mode == Mode::off) return;
    io_.write(bit(pin::FEN), 0);
    io_.wait(10'000'000);
    const Mask common = bit(pin::SROE) | bit(pin::FEN);
    if (mode == Mode::nand) {
      io_.write(nandIdle, nandLow);
      io_.outputs(common | nandIdle | nandLow);
    } else if (mode == Mode::nor) {
      io_.write(norIdle, bit(pin::SCK) | bit(pin::RCK) | bit(pin::SER) | direct(~0U));
      io_.outputs(common | norIdle | bit(pin::SCK) | bit(pin::RCK) | bit(pin::SER) | direct(~0U));
      address(0, true);
      io_.write(0, bit(pin::SROE));
    } else {
      // RCK stays low, so the clock of the SPI bus never reaches the outputs of the shift registers.
      io_.write(bit(pin::SCS0), bit(pin::SCK) | bit(pin::SER) | bit(pin::RCK));
      io_.outputs(common | bit(pin::SCS0) | bit(pin::SCK) | bit(pin::SER) | bit(pin::RCK));
    }
    mode_ = mode;
    io_.wait(1'000'000);
  }

  Mode mode() const { return mode_; }

  // ---- NAND -----------------------------------------------------------------------------------
  NandInfo nandInfo()
  {
    need(Mode::nand);
    select(true);
    command(0xFF);
    io_.wait(1000);
    ready(5'000, "NAND reset");
    NandInfo info;
    command(0x90);
    addressByte(0);
    io_.wait(200);
    receive(info.id.data(), info.id.size());
    std::array<std::uint8_t, 4> mark{};
    command(0x90);
    addressByte(0x20);
    io_.wait(200);
    receive(mark.data(), mark.size());
    if (mark == std::array<std::uint8_t, 4>{'O', 'N', 'F', 'I'}) parameters(info);
    if (!info.onfi) decode(info);
    select(false);
    nand_ = info;
    return info;
  }

  void setNand(const NandInfo& info)
  {
    if (!info.page || info.page > 16384 || info.spare > 4096 || !info.pagesPerBlock || !info.blocks ||
        info.rowCycles < 2 || info.rowCycles > 3)
      throw Error("NAND geometry is not supported");
    nand_ = info;
  }

  // Reads page and spare bytes as stored, without error correction.
  void nandRead(std::uint32_t row, std::uint8_t *data, std::size_t size)
  {
    page(row, size);
    select(true);
    command(0x00);
    place(0, row);
    command(0x30);
    io_.wait(300);  // tWB, before R/B# is valid
    ready(10'000, "NAND page read");
    receive(data, size);
    select(false);
  }

  void nandErase(std::uint32_t row)
  {
    page(row, 1);
    if (row % nand_.pagesPerBlock) throw Error("Erase needs the first page of a block");
    protect(false);
    select(true);
    command(0x60);
    rowBytes(row);
    command(0xD0);
    finish("NAND erase", 50'000);
  }

  void nandProgram(std::uint32_t row, const std::uint8_t *data, std::size_t size)
  {
    page(row, size);
    protect(false);
    select(true);
    command(0x80);
    place(0, row);
    send(data, size);
    command(0x10);
    finish("NAND program", 20'000);
  }

  // ---- Parallel NOR, AMD command set, byte mode ------------------------------------------------
  NorInfo norInfo()
  {
    need(Mode::nor);
    NorInfo info;
    norWrite(0, 0xF0);
    io_.wait(10'000);
    norWrite(0xAA, 0x98);
    std::array<std::uint8_t, 0x50> cfi{};
    for (std::uint32_t i = 0x10; i < cfi.size(); ++i) cfi[i] = norByte(2 * i);
    norWrite(0, 0xF0);
    io_.wait(10'000);
    unlock(0x90);
    info.maker = norByte(0);
    info.device = norByte(2);
    norWrite(0, 0xF0);
    io_.wait(10'000);
    if (cfi[0x10] != 'Q' || cfi[0x11] != 'R' || cfi[0x12] != 'Y') return nor_ = info;
    if (cfi[0x13] != 2 || cfi[0x14] != 0) throw Error("NOR chip does not use the AMD command set");
    if (cfi[0x27] < 16 || cfi[0x27] > 23) throw Error("NOR size is outside 64 KiB to 8 MiB");
    info.size = 1U << cfi[0x27];
    std::uint32_t total = 0;
    const unsigned count = cfi[0x2C];
    if (count < 1 || count > 4) throw Error("NOR sector table is not valid");
    for (unsigned i = 0; i < count; ++i) {
      const auto *e = &cfi[0x2D + 4 * i];
      const std::uint32_t units = e[2] | e[3] << 8;
      const Region region{(e[0] | e[1] << 8) + 1U, units ? units * 256U : 128U};
      total += region.count * region.size;
      info.regions.push_back(region);
    }
    if (total != info.size) throw Error("NOR sector table does not match the size");
    // CFI lists the small sectors first. A top boot chip has them at the end.
    norWrite(0xAA, 0x98);
    const std::uint32_t extended = cfi[0x15] | cfi[0x16] << 8;
    const bool top = extended && extended < 0x100 && norByte(2 * extended) == 'P' && norByte(2 * (extended + 15)) == 3;
    norWrite(0, 0xF0);
    io_.wait(10'000);
    if (top && info.regions.size() > 1 && info.regions.front().size < info.regions.back().size)
      info.regions = {info.regions.rbegin(), info.regions.rend()};
    return nor_ = info;
  }

  void norRead(std::uint32_t at, std::uint8_t *data, std::size_t size)
  {
    need(Mode::nor);
    if (at > norLimit || size > norLimit - at) throw Error("NOR address is out of range");
    for (std::size_t i = 0; i < size; ++i) data[i] = norByte(at + static_cast<std::uint32_t>(i));
  }

  void norErase(std::uint32_t at)
  {
    need(Mode::nor);
    unlock(0x80);
    norWrite(0xAAA, 0xAA);
    norWrite(0x555, 0x55);
    norWrite(at, 0x30);
    io_.wait(100'000);
    norWait(at, 0xFF, 15'000'000, "NOR erase");
  }

  void norProgram(std::uint32_t at, const std::uint8_t *data, std::size_t size)
  {
    need(Mode::nor);
    if (at > norLimit || size > norLimit - at) throw Error("NOR address is out of range");
    for (std::size_t i = 0; i < size; ++i) {
      if (data[i] == 0xFF) continue;
      const auto to = at + static_cast<std::uint32_t>(i);
      unlock(0xA0);
      norWrite(to, data[i]);
      io_.wait(1000);
      norWait(to, data[i], 10'000, "NOR program");
    }
  }

  // ---- SPI NOR --------------------------------------------------------------------------------
  SpiInfo spiInfo()
  {
    need(Mode::spi);
    SpiInfo info;
    spi({0x9F}, nullptr, info.id.data(), info.id.size());
    const auto power = info.id[2];
    if (info.id[0] != 0 && info.id[0] != 0xFF && power >= 0x10 && power <= 0x1A) info.size = 1U << power;
    return spi_ = info;
  }

  void spiRead(std::uint32_t at, std::uint8_t *data, std::size_t size)
  {
    spiRange(at, size);
    spi(spiCommand(0x03, 0x13, at), nullptr, data, size);
  }

  void spiErase(std::uint32_t at)  // 64 KiB
  {
    spiRange(at, 1);
    spi({0x06}, nullptr, nullptr, 0);
    spi(spiCommand(0xD8, 0xDC, at), nullptr, nullptr, 0);
    spiWait(5'000'000, "SPI erase");
  }

  void spiProgram(std::uint32_t at, const std::uint8_t *data, std::size_t size)
  {
    spiRange(at, size);
    if (size == 0 || at % 256 + size > 256) throw Error("SPI program must stay inside a 256 byte page");
    spi({0x06}, nullptr, nullptr, 0);
    spi(spiCommand(0x02, 0x12, at), data, nullptr, size);
    spiWait(20'000, "SPI program");
  }

private:
  static constexpr std::uint32_t norLimit = 1U << 23;
  static constexpr Mask nandIdle = bit(pin::P9) | bit(pin::P8) | bit(pin::P18);                 // CE# RE# WE#
  static constexpr Mask nandLow = bit(pin::P16) | bit(pin::P17) | bit(pin::P19);                // CLE ALE WP#
  static constexpr Mask norIdle = bit(pin::P26) | bit(pin::P28) | bit(pin::P11);                // CE# OE# WE#
  static constexpr std::array<int, 8> nandData{pin::P29, pin::P30, pin::P31, pin::P32,
                                               pin::P41, pin::P42, pin::P43, pin::P44};
  static constexpr std::array<int, 8> norData{pin::P29, pin::P31, pin::P33, pin::P35,
                                              pin::P38, pin::P40, pin::P42, pin::P44};

  static Mask spread(const std::array<int, 8>& pins, std::uint8_t value)
  {
    Mask mask = 0;
    for (int i = 0; i < 8; ++i)
      if (value >> i & 1) mask |= bit(pins[i]);
    return mask;
  }
  static std::uint8_t gather(const std::array<int, 8>& pins, Mask levels)
  {
    unsigned value = 0;
    for (int i = 0; i < 8; ++i) value |= static_cast<unsigned>(levels >> pins[i] & 1) << i;
    return static_cast<std::uint8_t>(value);
  }
  void need(Mode mode) const
  {
    if (mode_ != mode) throw Error("Select the chip type first");
  }
  void drive(const std::array<int, 8>& pins, bool on, Mask control)
  {
    const Mask common = bit(pin::SROE) | bit(pin::FEN) | control;
    io_.outputs(on ? common | spread(pins, 0xFF) : common);
  }

  // ---- NAND bus
  void select(bool on)
  {
    io_.write(on ? 0 : bit(pin::P9), on ? bit(pin::P9) : 0);
    io_.wait(100);
  }
  void protect(bool on)
  {
    io_.write(on ? 0 : bit(pin::P19), on ? bit(pin::P19) : 0);
    io_.wait(200);
  }
  void latch(std::uint8_t value)
  {
    const auto set = spread(nandData, value);
    io_.write(set, bit(pin::P18) | (spread(nandData, 0xFF) & ~set));
    io_.wait(50);
    io_.write(bit(pin::P18), 0);
    io_.wait(50);
  }
  void command(std::uint8_t value)
  {
    drive(nandData, true, nandIdle | nandLow);
    io_.write(bit(pin::P16), 0);
    io_.wait(50);
    latch(value);
    io_.write(0, bit(pin::P16));
    io_.wait(100);
  }
  void addressByte(std::uint8_t value)
  {
    drive(nandData, true, nandIdle | nandLow);
    io_.write(bit(pin::P17), 0);
    io_.wait(50);
    latch(value);
    io_.write(0, bit(pin::P17));
    io_.wait(100);
  }
  void rowBytes(std::uint32_t row)
  {
    for (int i = 0; i < nand_.rowCycles; ++i) addressByte(static_cast<std::uint8_t>(row >> (8 * i)));
  }
  void place(std::uint32_t column, std::uint32_t row)
  {
    addressByte(static_cast<std::uint8_t>(column));
    addressByte(static_cast<std::uint8_t>(column >> 8));
    rowBytes(row);
  }
  void send(const std::uint8_t *data, std::size_t size)
  {
    drive(nandData, true, nandIdle | nandLow);
    for (std::size_t i = 0; i < size; ++i) latch(data[i]);
  }
  void receive(std::uint8_t *data, std::size_t size)
  {
    drive(nandData, false, nandIdle | nandLow);
    for (std::size_t i = 0; i < size; ++i) {
      io_.write(0, bit(pin::P8));
      io_.wait(60);
      data[i] = gather(nandData, io_.read());
      io_.write(bit(pin::P8), 0);
      io_.wait(40);
    }
  }
  void ready(std::uint32_t limitUs, const char *what)
  {
    const auto start = io_.micros();
    while (!(io_.read() & bit(pin::P7))) {
      if (io_.micros() - start > limitUs) throw Error(std::string(what) + " timed out");
      if (io_.micros() - start > 1000) io_.rest();
    }
    io_.wait(100);
  }
  void finish(const char *what, std::uint32_t limitUs)
  {
    try {
      io_.wait(300);
      ready(limitUs, what);
      command(0x70);
      io_.wait(100);
      std::uint8_t status = 0;
      receive(&status, 1);
      if (!(status & 0x80)) throw Error(std::string(what) + ": the chip is write protected");
      if (status & 1) throw Error(std::string(what) + " failed, treat the block as bad");
    } catch (...) {
      select(false);
      protect(true);
      throw;
    }
    select(false);
    protect(true);
  }
  void page(std::uint32_t row, std::size_t size) const
  {
    need(Mode::nand);
    if (!nand_.page) throw Error("Identify the NAND first");
    if (row >= nand_.pagesPerBlock * nand_.blocks) throw Error("NAND page is out of range");
    if (size == 0 || size > nand_.page + nand_.spare) throw Error("NAND page size is wrong");
  }
  void parameters(NandInfo& info)
  {
    command(0xEC);
    addressByte(0);
    io_.wait(300);
    ready(5'000, "ONFI parameters");
    for (int copy = 0; copy < 3; ++copy) {
      std::array<std::uint8_t, 256> p{};
      receive(p.data(), p.size());
      std::uint16_t crc = 0x4F4E;
      for (int i = 0; i < 254; ++i) {
        crc ^= static_cast<std::uint16_t>(p[i] << 8);
        for (int b = 0; b < 8; ++b) crc = static_cast<std::uint16_t>(crc & 0x8000 ? crc << 1 ^ 0x8005 : crc << 1);
      }
      if (crc != (p[254] | p[255] << 8)) continue;
      const auto word = [&](int at) {
        return p[at] | p[at + 1] << 8 | p[at + 2] << 16 | static_cast<std::uint32_t>(p[at + 3]) << 24;
      };
      if (p[6] & 1) throw Error("16 bit NAND is not supported");
      info.onfi = true;
      info.page = word(80);
      info.spare = p[84] | p[85] << 8;
      info.pagesPerBlock = word(92);
      info.blocks = word(96) * p[100];
      info.rowCycles = p[101] & 15;
      if ((p[101] >> 4) != 2) throw Error("NAND does not use two column address cycles");
      setNand(info);
      return;
    }
  }
  // Chips without ONFI: capacity by device code, the rest from the fourth ID byte.
  static void decode(NandInfo& info)
  {
    unsigned megabytes = 0;
    switch (info.id[1]) {
    case 0xF0: megabytes = 64; break;
    case 0xF1: megabytes = 128; break;
    case 0xDA: megabytes = 256; break;
    case 0xDC: megabytes = 512; break;
    case 0xD3: megabytes = 1024; break;
    default: return;  // Unknown or 512 byte pages. The host may give the geometry.
    }
    const auto e = info.id[3];
    if (e & 0x40) return;  // 16 bit
    info.page = 1024U << (e & 3);
    info.spare = (e & 4 ? 16U : 8U) * (info.page / 512);
    info.pagesPerBlock = (65536U << (e >> 4 & 3)) / info.page;
    info.blocks = static_cast<std::uint32_t>(std::uint64_t{megabytes} * 1048576 / (info.pagesPerBlock * info.page));
    info.rowCycles = info.pagesPerBlock * info.blocks > 65536 ? 3 : 2;
  }

  // ---- NOR bus
  // Byte address bit 0 is A-1, bit n is A(n-1).
  static Mask direct(std::uint32_t at)
  {
    Mask mask = 0;
    for (const auto& [line, gpio] : {std::pair{6, pin::P19}, {7, pin::P18}, {8, pin::P8}, {9, pin::P7},
                                     {17, pin::P17}, {18, pin::P16}, {19, pin::P9}})
      if (at >> (line + 1) & 1) mask |= bit(gpio);
    return mask;
  }
  // U4 is behind U3 and its output H takes the first bit. Order: U4 H..A, then U3 H..A.
  static std::uint16_t shifted(std::uint32_t at)
  {
    constexpr std::array<int, 16> line{21, 5, 4, 3, 2, 1, 0, 20, 15, 14, 13, 12, 11, 10, -1, 16};
    unsigned value = 0;
    for (const int n : line) value = value << 1 | (at >> (n + 1) & 1);
    return static_cast<std::uint16_t>(value);
  }
  void address(std::uint32_t at, bool force = false)
  {
    const auto value = shifted(at);
    const auto on = direct(at);
    io_.write(on, direct(~0U) & ~on);
    if (!force && value == shiftedNow_) return;
    // The 74HC595 is only specified at 2 V and 4.5 V, so its clock stays near 4 MHz.
    for (int i = 15; i >= 0; --i) {
      const bool one = value >> i & 1;
      io_.write(one ? bit(pin::SER) : 0, bit(pin::SCK) | (one ? 0 : bit(pin::SER)));
      io_.wait(120);
      io_.write(bit(pin::SCK), 0);
      io_.wait(120);
    }
    io_.write(bit(pin::RCK), bit(pin::SCK));
    io_.wait(120);
    io_.write(0, bit(pin::RCK));
    io_.wait(120);
    shiftedNow_ = value;
  }
  static Mask norControl()
  {
    return norIdle | bit(pin::SCK) | bit(pin::RCK) | bit(pin::SER) | direct(~0U);
  }
  void norWrite(std::uint32_t at, std::uint8_t value)
  {
    address(at);
    drive(norData, true, norControl());
    const auto set = spread(norData, value);
    io_.write(set, bit(pin::P26) | (spread(norData, 0xFF) & ~set));
    io_.wait(50);
    io_.write(0, bit(pin::P11));
    io_.wait(100);
    io_.write(bit(pin::P11), 0);
    io_.wait(50);
    io_.write(bit(pin::P26), 0);
    io_.wait(50);
    drive(norData, false, norControl());
  }
  std::uint8_t norByte(std::uint32_t at)
  {
    address(at);
    io_.write(0, bit(pin::P26) | bit(pin::P28));
    io_.wait(150);
    const auto value = gather(norData, io_.read());
    io_.write(bit(pin::P26) | bit(pin::P28), 0);
    io_.wait(40);
    return value;
  }
  void unlock(std::uint8_t command)
  {
    norWrite(0xAAA, 0xAA);
    norWrite(0x555, 0x55);
    norWrite(0xAAA, command);
  }
  void norWait(std::uint32_t at, std::uint8_t want, std::uint32_t limitUs, const char *what)
  {
    const auto start = io_.micros();
    for (;;) {
      const auto seen = norByte(at);
      if (seen == want && norByte(at) == want) return;
      const bool late = io_.micros() - start > limitUs;
      if (late || ((seen & 0x20) && (seen ^ want) & 0x80 && (norByte(at) ^ want) & 0x80)) {
        norWrite(0, 0xF0);
        throw Error(std::string(what) + (late ? " timed out" : " failed"));
      }
      if (io_.micros() - start > 1000) io_.rest();
    }
  }

  // ---- SPI bus, mode 0
  using Head = std::vector<std::uint8_t>;
  Head spiCommand(std::uint8_t three, std::uint8_t four, std::uint32_t at) const
  {
    Head head;
    if (spi_.size > 1U << 24) head = {four, static_cast<std::uint8_t>(at >> 24)};
    else head = {three};
    for (const int shift : {16, 8, 0}) head.push_back(static_cast<std::uint8_t>(at >> shift));
    return head;
  }
  std::uint8_t spiByte(std::uint8_t out)
  {
    unsigned in = 0;
    for (int i = 7; i >= 0; --i) {
      const bool one = out >> i & 1;
      io_.write(one ? bit(pin::SER) : 0, bit(pin::SCK) | (one ? 0 : bit(pin::SER)));
      io_.wait(100);
      in = in << 1 | static_cast<unsigned>(io_.read() >> pin::P29 & 1);
      io_.write(bit(pin::SCK), 0);
      io_.wait(100);
    }
    return static_cast<std::uint8_t>(in);
  }
  void spi(const Head& head, const std::uint8_t *out, std::uint8_t *in, std::size_t size)
  {
    need(Mode::spi);
    io_.write(0, bit(pin::SCS0) | bit(pin::SCK));
    io_.wait(100);
    for (const auto b : head) spiByte(b);
    for (std::size_t i = 0; i < size; ++i) {
      const auto got = spiByte(out ? out[i] : 0xFF);
      if (in) in[i] = got;
    }
    io_.write(0, bit(pin::SCK));
    io_.wait(100);
    io_.write(bit(pin::SCS0), 0);
    io_.wait(200);
  }
  void spiRange(std::uint32_t at, std::size_t size) const
  {
    need(Mode::spi);
    if (!spi_.size) throw Error("Identify the SPI flash first");
    if (at >= spi_.size || size > spi_.size - at) throw Error("SPI address is out of range");
  }
  void spiWait(std::uint32_t limitUs, const char *what)
  {
    const auto start = io_.micros();
    for (;;) {
      std::uint8_t status = 0;
      spi({0x05}, nullptr, &status, 1);
      if (!(status & 1)) return;
      if (io_.micros() - start > limitUs) throw Error(std::string(what) + " timed out");
      if (io_.micros() - start > 1000) io_.rest();
    }
  }

  Io& io_;
  Mode mode_ = Mode::off;
  NandInfo nand_;
  NorInfo nor_;
  SpiInfo spi_;
  std::uint16_t shiftedNow_ = 0;
};

}  // namespace tsop
