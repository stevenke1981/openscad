#pragma once
#include <cstdint>

namespace rescue {
constexpr int rail(int mv)
{
  return mv >= 1700 && mv <= 1920 ? 18 : mv >= 3150 && mv <= 3450 ? 33 : 0;
}
constexpr bool match(int mv, unsigned manufacturer, unsigned family, unsigned capacity)
{
  if (manufacturer != 0xef) return false;
  return (rail(mv) == 18 && family == 0x60 && capacity == 0x17) ||
         (rail(mv) == 33 && family == 0x40 && capacity >= 0x16 && capacity <= 0x18);
}
constexpr bool safe(bool jumper, bool mode, int reference, int current)
{
  return jumper && mode && reference != 0 && reference == rail(current);
}
}  // namespace rescue
