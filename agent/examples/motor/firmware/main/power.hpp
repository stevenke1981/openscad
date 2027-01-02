// Switches the contactor of the motor: on by hand, off by hand, after the set time, or when the motor
// stands. The time counts from the start and needs no sensor.
#pragma once

#include "monitor.hpp"

namespace motor {

struct PowerSettings {
  std::uint32_t magic = 0x504F5731;
  std::uint32_t limitMs = 30 * 60'000;  // 0 for no limit
  bool cutStopped = true;               // a motor that stands although it has power loses it
  bool control = true;                  // false when no contactor is connected
  static constexpr std::uint32_t valid = 0x504F5731, longest = 24 * 3'600'000;
};

enum class PowerEvent : std::uint8_t { none, on, off, timeUp, stopped, stillRuns };

class Power
{
public:
  static constexpr std::uint32_t spinUpMs = 10'000, coastMs = 30'000;

  // After a loss of supply the motor stays off until somebody starts it.
  explicit Power(const PowerSettings& settings)
    : settings_(settings.magic == PowerSettings::valid ? settings : PowerSettings{})
  {
  }

  // The START key.
  PowerEvent toggle(const Monitor& monitor)
  {
    if (!settings_.control) return PowerEvent::none;
    if (on_) return cut(PowerEvent::off);
    if (monitor.state() == State::learnStanding) return PowerEvent::none;
    on_ = true, ranMs_ = 0, reason_ = PowerEvent::none, muted_ = false;
    return PowerEvent::on;
  }

  // One window of samples for both. The event of the monitor goes to `event`.
  PowerEvent step(Monitor& monitor, const Sample& sample, Event& event)
  {
    event = monitor.step(sample, on_ || !settings_.control, settings_.control ? spinUpMs : 0);
    if (!settings_.control) return PowerEvent::none;
    if (on_) {
      ranMs_ += windowMs;
      if (settings_.limitMs && ranMs_ >= settings_.limitMs) return cut(PowerEvent::timeUp);
      if (settings_.cutStopped && monitor.state() == State::stopped) return cut(PowerEvent::stopped);
      return PowerEvent::none;
    }
    offMs_ = std::min(offMs_ + windowMs, coastMs * 2);
    // The contacts of the contactor may have welded.
    const bool runs = offMs_ >= coastMs && monitor.state() == State::off && monitor.runs();
    const bool first = runs && !stillRuns_;
    stillRuns_ = runs;
    return first ? PowerEvent::stillRuns : PowerEvent::none;
  }

  void acknowledge() { muted_ = true, reason_ = PowerEvent::none; }
  bool limit(std::uint32_t ms)
  {
    if (ms > PowerSettings::longest || (ms && ms < 1000)) return false;
    settings_.limitMs = ms;
    return true;
  }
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
           (reason_ == PowerEvent::stopped || (reason_ == PowerEvent::timeUp && offMs_ < 3000));
  }
  std::uint32_t leftMs() const { return on_ && settings_.limitMs > ranMs_ ? settings_.limitMs - ranMs_ : 0; }
  const PowerSettings& settings() const { return settings_; }

private:
  PowerEvent cut(PowerEvent reason)
  {
    on_ = false, muted_ = false, offMs_ = 0;
    reason_ = reason == PowerEvent::off ? PowerEvent::none : reason;
    return reason;
  }

  PowerSettings settings_;
  bool on_ = false, muted_ = false, stillRuns_ = false;
  std::uint32_t ranMs_ = 0, offMs_ = coastMs;
  PowerEvent reason_ = PowerEvent::none;
};

}  // namespace motor
