// Decides whether the motor runs. Plain C++17 without hardware, so that the tests run the same code.
//
// Three channels give one value for each window of 250 ms. Learning takes the values of the standing and
// of the running motor and keeps the channels that tell them apart. Every kept channel has to say
// "runs": a motor with a broken belt draws current but gives no pulses, and that counts as a stop.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace motor {

constexpr std::uint32_t windowMs = 250;
enum Channel { vibration, current, rotation, channels };
constexpr std::array<const char *, channels> names{"vibration", "current", "rotation"};
// Smallest difference that counts: 4 mg, 100 mA, and 0.2 pulses a second.
constexpr std::array<float, channels> least{4.0F, 100.0F, 0.2F};

struct Sample {
  float vibration = 0;       // mg, RMS without gravity
  float current = 0;         // mA, RMS
  std::uint32_t pulses = 0;  // in this window
  bool sensor = true;        // the vibration sensor answers
};

struct Settings {
  std::uint32_t magic = 0;
  std::array<float, channels> limit{};  // 0 for a channel that is not used
  std::uint32_t stopMs = 3000;          // a stop counts after this time
  float usual = 0;                      // mA, highest current while learning the running motor
  static constexpr std::uint32_t valid = 0x4D4F5432;
  bool learned() const
  {
    return magic == valid && std::any_of(limit.begin(), limit.end(), [](float v) { return v > 0; });
  }
};

// Kept over a loss of supply.
struct History {
  std::uint32_t stops = 0;
  std::uint32_t lastStopMs = 0, longestStopMs = 0;
  std::uint64_t stoppedMs = 0, runningMs = 0;
  bool seen = true;  // false from a stop until somebody acknowledges it
};

enum class State : std::uint8_t {
  unlearned,
  starting,
  running,
  stopped,
  fault,
  learnStanding,
  learnWait,
  learnRunning,
  off
};
enum class Event : std::uint8_t {
  none,
  started,
  stopped,
  resumed,
  fault,
  standingDone,
  learned,
  learnFailed
};
constexpr std::array<const char *, 9> stateNames{"not learned",
                                                 "starting",
                                                 "running",
                                                 "STOPPED",
                                                 "SENSOR FAULT",
                                                 "learning standing motor",
                                                 "waiting for the running motor",
                                                 "learning running motor",
                                                 "switched off"};

class Monitor
{
public:
  Monitor(const Settings& settings, const History& history) : settings_(settings), history_(history)
  {
    rest();
  }

  // One window of samples. Call it every 250 ms. A motor without power may stand, and after power on it
  // gets `spinUpMs` before a standing motor counts as a stop.
  Event step(const Sample& s, bool powered = true, std::uint32_t spinUpMs = 0)
  {
    value_ = {s.vibration, s.current, rate(s.pulses)};
    sensor_ = s.sensor;
    if (!learning() && state_ != State::unlearned) {
      if (!powered) {
        state_ = State::off;
        return Event::none;
      }
      if (state_ == State::off) rest(), startMs_ = spinUpMs;
    }
    switch (state_) {
    case State::learnStanding: return learnStanding();
    case State::learnRunning:  return learnRunning();
    case State::unlearned:
    case State::learnWait:     return Event::none;
    default:                   return watch();
    }
  }

  // First call: the motor stands. Second call, when the state is learnWait: the motor runs.
  void learn()
  {
    if (state_ == State::learnStanding || state_ == State::learnRunning) return;
    const bool second = state_ == State::learnWait;
    state_ = second ? State::learnRunning : State::learnStanding;
    windows_ = 0;
    if (second) low_.fill(1e9F), usual_ = 0;
    else high_.fill(0);
  }
  void cancel()
  {
    if (learning()) rest();
  }
  void acknowledge() { history_.seen = true, muted_ = true; }
  void clear() { history_ = {}; }
  bool stopTime(std::uint32_t ms)
  {
    if (ms < 500 || ms > 600'000) return false;
    settings_.stopMs = ms;
    return true;
  }

  bool learning() const
  {
    return state_ == State::learnStanding || state_ == State::learnWait || state_ == State::learnRunning;
  }
  bool relay() const { return state_ == State::running; }
  bool sound() const { return (state_ == State::stopped || state_ == State::fault) && !muted_; }
  State state() const { return state_; }
  const Settings& settings() const { return settings_; }
  const History& history() const { return history_; }
  // All used channels are above their limits.
  bool runs() const
  {
    if (!settings_.learned() || (settings_.limit[vibration] > 0 && !sensor_)) return false;
    for (int c = 0; c < channels; ++c)
      if (settings_.limit[c] > 0 && value_[c] < settings_.limit[c]) return false;
    return true;
  }
  float value(int channel) const { return value_[channel]; }

private:
  static constexpr std::uint32_t settleWindows = 4, standingWindows = 24, runningWindows = 44,
                                 startWindows = 4;

  void rest()
  {
    state_ = settings_.learned() ? State::starting : State::unlearned;
    quietMs_ = 0, good_ = 0, startMs_ = 0, started_ = false, muted_ = false;
  }

  // Pulses a second from the time since the last pulse, which also works for less than one in a window.
  float rate(std::uint32_t pulses)
  {
    if (pulses) {
      const float now = static_cast<float>(pulses) * 1000 / static_cast<float>(windowMs * (silent_ + 1));
      silent_ = 0;
      return rate_ = now;
    }
    if (silent_ < 1'000'000) ++silent_;
    // No pulse for longer than the last pace allows: the pace can only be lower than this.
    rate_ = std::min(rate_, 1000.0F / static_cast<float>(windowMs * silent_));
    return silent_ * windowMs > 10'000 ? rate_ = 0 : rate_;
  }

  Event learnStanding()
  {
    if (++windows_ <= settleWindows) return Event::none;
    for (int c = 0; c < channels; ++c) high_[c] = std::max(high_[c], value_[c]);
    if (!sensor_) high_[vibration] = 1e9F;
    if (windows_ < standingWindows) return Event::none;
    // The pace of the last pulse fades slowly. Only the end of the phase tells that nothing turns.
    high_[rotation] = value_[rotation];
    state_ = State::learnWait;
    return Event::standingDone;
  }

  Event learnRunning()
  {
    if (++windows_ <= settleWindows) return Event::none;
    for (int c = 0; c < channels; ++c) low_[c] = std::min(low_[c], value_[c]);
    if (!sensor_) low_[vibration] = 0;
    usual_ = std::max(usual_, value_[current]);
    if (windows_ < runningWindows) return Event::none;
    Settings next = settings_;
    next.magic = Settings::valid;
    for (int c = 0; c < channels; ++c) {
      const float floor = std::max(high_[c], least[c]);
      // In the middle on a logarithmic scale. A channel that cannot tell the two apart stays out.
      next.limit[c] = low_[c] >= 2 * floor ? std::sqrt(low_[c] * floor) : 0;
    }
    // Pulses come at a steady pace, so half the pace is a stop, whatever the standing motor gave.
    if (next.limit[rotation] > 0) next.limit[rotation] = low_[rotation] / 2;
    next.usual = next.limit[current] > 0 ? usual_ : 0;
    const bool good = next.learned();
    if (good) settings_ = next;
    rest();
    return good ? Event::learned : Event::learnFailed;
  }

  Event watch()
  {
    if (settings_.limit[vibration] > 0 && !sensor_) {
      // A sensor that does not answer must not look like a running motor.
      if (state_ == State::fault) return Event::none;
      state_ = State::fault, muted_ = false, good_ = 0, quietMs_ = 0;
      history_.seen = false;
      return Event::fault;
    }
    const bool up = runs();
    good_ = up ? good_ + 1 : 0;
    quietMs_ = up ? 0 : quietMs_ + windowMs;

    if (state_ == State::running) {
      history_.runningMs += windowMs;
      if (quietMs_ < settings_.stopMs) return Event::none;
      return stop(quietMs_);
    }
    if (state_ == State::stopped) {
      history_.lastStopMs += windowMs;
      history_.stoppedMs += windowMs;
      history_.longestStopMs = std::max(history_.longestStopMs, history_.lastStopMs);
    }
    if (good_ >= startWindows) {
      const bool again = state_ == State::stopped || state_ == State::fault;
      state_ = State::running, started_ = true;
      return again ? Event::resumed : Event::started;
    }
    // After power on, a motor that does not run is a stop as well.
    if (state_ != State::stopped && quietMs_ >= std::max(settings_.stopMs, startMs_))
      return stop(quietMs_);
    return Event::none;
  }

  Event stop(std::uint32_t already)
  {
    state_ = State::stopped, muted_ = false;
    ++history_.stops;
    history_.seen = false;
    history_.lastStopMs = already;
    history_.stoppedMs += already;
    history_.runningMs -= std::min<std::uint64_t>(history_.runningMs, started_ ? already : 0);
    history_.longestStopMs = std::max(history_.longestStopMs, already);
    started_ = true;
    return Event::stopped;
  }

  Settings settings_;
  History history_;
  State state_ = State::unlearned;
  std::array<float, channels> value_{}, high_{}, low_{};
  float rate_ = 0, usual_ = 0;
  std::uint32_t silent_ = 0, windows_ = 0, good_ = 0, quietMs_ = 0, startMs_ = 0;
  bool sensor_ = true, muted_ = false, started_ = false;
};

// RMS without the mean.
class Rms
{
public:
  void add(float v)
  {
    ++count_;
    const double d = v - mean_;
    mean_ += d / count_;
    sum_ += d * (v - mean_);
  }
  // Variance of the samples since the last call.
  float take()
  {
    const auto variance = count_ ? static_cast<float>(sum_ / count_) : 0.0F;
    *this = {};
    return variance;
  }

private:
  double mean_ = 0, sum_ = 0;
  std::uint32_t count_ = 0;
};

}  // namespace motor
