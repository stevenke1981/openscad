// Switches the contactor of the motor: on by hand, and off by hand, after the set time, with too much
// current, or when the motor stands. The time needs no sensor.
#pragma once

#include "monitor.hpp"

namespace motor {

struct PowerSettings {
  std::uint32_t magic = valid;
  std::uint32_t limitMs = 30 * 60'000;  // running time between two rests, 0 for no limit
  std::uint32_t restMs = 15 * 60'000;
  float tripMa = 0;        // 0 for 1.5 times the learned current
  bool cutStopped = true;  // a motor that stands although it has power loses it
  bool control = true;     // false when no contactor is connected
  static constexpr std::uint32_t valid = 0x504F5732, longest = 24 * 3'600'000;
};

// Kept over a loss of supply, so that pulling the plug does not replace a rest.
struct Used {
  std::uint32_t magic = valid;
  std::uint32_t ranMs = 0;  // since the last whole rest
  bool locked = false;      // no start before a whole rest
  static constexpr std::uint32_t valid = 0x55534531;
};

enum class PowerEvent : std::uint8_t {
  none,
  on,
  off,
  timeUp,
  stopped,
  stillRuns,
  overload,
  resting,
  rested
};

class Power
{
public:
  static constexpr std::uint32_t spinUpMs = 10'000, coastMs = 30'000, overloadMs = 5'000;
  static constexpr float highestMa = 30'000;  // the current input cannot tell more

  // After a loss of supply the motor stays off until somebody starts it, and a rest starts again.
  explicit Power(const PowerSettings& settings, const Used& used = {})
    : settings_(settings.magic == PowerSettings::valid ? settings : PowerSettings{}),
      used_(used.magic == Used::valid ? used : Used{})
  {
  }

  // The START key.
  PowerEvent toggle(const Monitor& monitor)
  {
    if (!settings_.control) return PowerEvent::none;
    if (on_) return cut(PowerEvent::off);
    if (monitor.state() == State::learnStanding) return PowerEvent::none;
    if (used_.locked) return PowerEvent::resting;
    on_ = true, overMs_ = 0, reason_ = PowerEvent::none, muted_ = false;
    return PowerEvent::on;
  }

  // One window of samples for both. The event of the monitor goes to `event`.
  PowerEvent step(Monitor& monitor, const Sample& sample, Event& event)
  {
    event = monitor.step(sample, on_ || !settings_.control, settings_.control ? spinUpMs : 0);
    if (!settings_.control) return PowerEvent::none;
    if (on_) {
      used_.ranMs += windowMs;
      const float trip = tripMa(monitor.settings().usual);
      overMs_ = trip > 0 && sample.current > trip ? overMs_ + windowMs : 0;
      // A hot motor has to rest, whoever switched it off.
      if (overMs_ >= overloadMs) return used_.locked = true, cut(PowerEvent::overload);
      if (settings_.limitMs && used_.ranMs >= settings_.limitMs)
        return used_.locked = true, cut(PowerEvent::timeUp);
      if (settings_.cutStopped && monitor.state() == State::stopped) return cut(PowerEvent::stopped);
      return PowerEvent::none;
    }
    offMs_ = std::min(offMs_ + windowMs, PowerSettings::longest);
    // The contacts of the contactor may have welded.
    const bool runs = offMs_ >= coastMs && monitor.state() == State::off && monitor.runs();
    const bool first = runs && !stillRuns_;
    stillRuns_ = runs;
    if (first) return PowerEvent::stillRuns;
    if (runs) offMs_ = coastMs;  // no rest
    if (used_.ranMs && offMs_ >= settings_.restMs) {
      used_ = Used{};
      return PowerEvent::rested;
    }
    return PowerEvent::none;
  }

  void acknowledge() { muted_ = true, reason_ = PowerEvent::none; }
  bool limit(std::uint32_t ms)
  {
    if (ms > PowerSettings::longest || (ms && ms < 1000)) return false;
    settings_.limitMs = ms;
    return true;
  }
  void rest(std::uint32_t ms) { settings_.restMs = std::min(ms, PowerSettings::longest); }
  void trip(float ma) { settings_.tripMa = ma; }
  void cutStopped(bool yes) { settings_.cutStopped = yes; }
  void control(bool yes)
  {
    cut(PowerEvent::none);
    settings_.control = yes, stillRuns_ = false;
  }

  bool on() const { return on_; }
  bool stillRuns() const { return stillRuns_; }
  // Why the motor was switched off, until it is acknowledged or started again.
  PowerEvent reason() const { return reason_; }
  // A motor that runs without permission cannot be muted. The end of the time sounds for 3 s only.
  bool sound() const
  {
    if (stillRuns_) return true;
    return !on_ && !muted_ &&
           (reason_ == PowerEvent::stopped || reason_ == PowerEvent::overload ||
            (reason_ == PowerEvent::timeUp && offMs_ < 3000));
  }
  std::uint32_t leftMs() const
  {
    return on_ && settings_.limitMs > used_.ranMs ? settings_.limitMs - used_.ranMs : 0;
  }
  std::uint32_t restLeftMs() const
  {
    return used_.locked && !on_ && settings_.restMs > offMs_ ? settings_.restMs - offMs_ : 0;
  }
  float tripMa(float usual) const
  {
    return std::min(settings_.tripMa > 0 ? settings_.tripMa : usual * 1.5F, highestMa);
  }
  const PowerSettings& settings() const { return settings_; }
  const Used& used() const { return used_; }

private:
  PowerEvent cut(PowerEvent reason)
  {
    on_ = false, muted_ = false, offMs_ = 0;
    reason_ = reason == PowerEvent::off ? PowerEvent::none : reason;
    return reason;
  }

  PowerSettings settings_;
  Used used_;
  bool on_ = false, muted_ = false, stillRuns_ = false;
  std::uint32_t offMs_ = 0, overMs_ = 0;
  PowerEvent reason_ = PowerEvent::none;
};

}  // namespace motor
