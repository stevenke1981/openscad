// Switches the two relays of the motor: on by hand, and off by hand, after the set time, with too much
// current, or when the motor stands. Time and overload protection need no learning.
#pragma once

#include "monitor.hpp"

namespace motor {

struct PowerSettings {
  std::uint32_t magic = valid;
  std::uint32_t limitMs = 30 * 60'000;  // running time between two rests, 0 for no limit
  std::uint32_t restMs = 15 * 60'000;
  float motorMa = 5'000;   // current on the name plate, like the dial of an overload relay
  float tripMa = 0;        // off after 5 s. 0 for 1.5 times the learned current, or 3 times motorMa
  bool cutStopped = true;  // a motor that stands although it has power loses it
  bool control = true;     // false when something else switches the motor
  static constexpr std::uint32_t valid = 0x504F5733, longest = 24 * 3'600'000;
};

// Kept over a loss of supply, so that pulling the plug does not replace a rest.
struct Used {
  std::uint32_t magic = valid;
  std::uint32_t ranMs = 0;  // since the last whole rest
  float heat = 0;           // of the motor, 1 for its rated current for ever
  bool locked = false;      // no start before a whole rest
  bool welded = false;      // a relay conducted without its coil. No start until somebody repaired it
  bool firstA = false;      // relay A closed first at the last start
  static constexpr std::uint32_t valid = 0x55534532;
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
  rested,
  hot,
  welded,
  stopKey,
  noLoop
};

class Power
{
public:
  static constexpr std::uint32_t spinUpMs = 10'000, coastMs = 30'000, overloadMs = 5'000;
  static constexpr float highestMa = 35'000;  // the current sensor cannot tell more
  static constexpr float lowestMotorMa = 500, highestMotorMa = 10'000;  // terminals and copper
  // With both contacts of one relay open nothing flows.
  static constexpr float weldMa = 500;
  // As an overload relay of class 10: never below 1.05 times the rated current, 1.5 times for one minute
  // when warm, and 7.2 times for 6 s when cold.
  static constexpr float heatSeconds = 240, hotLimit = 1.13F * 1.13F;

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
    if (used_.welded) return PowerEvent::welded;
    if (!loop_) return PowerEvent::noLoop;
    if (monitor.state() == State::learnStanding) return PowerEvent::none;
    if (used_.locked) return PowerEvent::resting;
    if (used_.heat > 1) return PowerEvent::resting;
    on_ = true, overMs_ = 0, reason_ = PowerEvent::none, muted_ = false;
    // Each start closes the other relay first, so two starts test both and share the wear.
    test_ = 2, used_.firstA = !used_.firstA;
    return PowerEvent::on;
  }

  // The loop of the STOP button. It carries the supply of both coils: open, the motor is off already,
  // and must not start again when the loop closes.
  PowerEvent loop(bool closed)
  {
    loop_ = closed;
    return on_ && !closed ? cut(PowerEvent::stopKey) : PowerEvent::none;
  }

  // One window of samples for both. The event of the monitor goes to `event`.
  PowerEvent step(Monitor& monitor, const Sample& sample, Event& event)
  {
    event = monitor.step(sample, on_ || !settings_.control, settings_.control ? spinUpMs : 0);
    if (!settings_.control) return PowerEvent::none;
    const float load = sample.current / settings_.motorMa;
    used_.heat += (load * load - used_.heat) * (windowMs / 1000.0F / heatSeconds);
    if (on_ && test_) {
      // The first window holds the moment of switching. In the second only one relay is closed.
      if (--test_ == 0 && sample.current > weldMa) return used_.welded = true, cut(PowerEvent::welded);
    }
    if (on_) {
      used_.ranMs += windowMs;
      const float trip = tripMa(monitor.settings().usual);
      overMs_ = trip > 0 && sample.current > trip ? overMs_ + windowMs : 0;
      // A hot motor has to rest, whoever switched it off.
      if (overMs_ >= overloadMs) return used_.locked = true, cut(PowerEvent::overload);
      if (used_.heat >= hotLimit) return used_.locked = true, cut(PowerEvent::hot);
      if (settings_.limitMs && used_.ranMs >= settings_.limitMs)
        return used_.locked = true, cut(PowerEvent::timeUp);
      if (settings_.cutStopped && monitor.state() == State::stopped) return cut(PowerEvent::stopped);
      return PowerEvent::none;
    }
    offMs_ = std::min(offMs_ + windowMs, PowerSettings::longest);
    // Current without permission: both relays have welded.
    const bool runs = offMs_ >= coastMs &&
                      (sample.current > weldMa || (monitor.state() == State::off && monitor.runs()));
    const bool first = runs && !stillRuns_;
    stillRuns_ = runs;
    if (first) return PowerEvent::stillRuns;
    if (runs) offMs_ = coastMs;  // no rest
    if (used_.ranMs && offMs_ >= settings_.restMs) {
      used_.ranMs = 0, used_.locked = false;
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
  bool motor(float ma)
  {
    if (!(ma >= lowestMotorMa && ma <= highestMotorMa)) return false;
    settings_.motorMa = ma;
    return true;
  }
  void repaired() { used_.welded = false; }
  void cutStopped(bool yes) { settings_.cutStopped = yes; }
  void control(bool yes)
  {
    cut(PowerEvent::none);
    settings_.control = yes, stillRuns_ = false;
  }

  bool on() const { return on_; }
  bool relayA() const { return on_ && (!test_ || used_.firstA); }
  bool relayB() const { return on_ && (!test_ || !used_.firstA); }
  bool loopClosed() const { return loop_; }
  bool stillRuns() const { return stillRuns_; }
  // Why the motor was switched off, until it is acknowledged or started again.
  PowerEvent reason() const { return reason_; }
  // A motor that runs without permission cannot be muted. The end of the time sounds for 3 s only.
  bool sound() const
  {
    if (stillRuns_) return true;
    return !on_ && !muted_ &&
           (reason_ == PowerEvent::stopped || reason_ == PowerEvent::overload ||
            reason_ == PowerEvent::hot || reason_ == PowerEvent::welded ||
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
    const float learned = usual > 0 ? usual * 1.5F : settings_.motorMa * 3;
    return std::min(settings_.tripMa > 0 ? settings_.tripMa : learned, highestMa);
  }
  const PowerSettings& settings() const { return settings_; }
  const Used& used() const { return used_; }

private:
  PowerEvent cut(PowerEvent reason)
  {
    on_ = false, muted_ = false, offMs_ = 0;
    reason_ = reason == PowerEvent::off || reason == PowerEvent::stopKey ? PowerEvent::none : reason;
    return reason;
  }

  PowerSettings settings_;
  Used used_;
  bool on_ = false, muted_ = false, stillRuns_ = false, loop_ = true;
  int test_ = 0;  // windows until the second relay closes
  std::uint32_t offMs_ = 0, overMs_ = 0;
  PowerEvent reason_ = PowerEvent::none;
};

}  // namespace motor
