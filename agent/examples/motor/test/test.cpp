// The decision code of the firmware with made up motors.
#include "../firmware/main/monitor.hpp"

#include <cstdio>
#include <cstdlib>
#include <functional>

using namespace motor;

namespace {
#define CHECK(x)                                  \
  do {                                            \
    if (!(x)) {                                   \
      std::printf("line %d: %s\n", __LINE__, #x); \
      std::exit(1);                               \
    }                                             \
  } while (false)

// A motor with pulses at a real pace, so that windows get uneven counts.
struct Bench {
  Sample still{.vibration = 2, .current = 10}, run{.vibration = 60, .current = 1500};
  double pace = 0;  // pulses a second
  bool on = false, sensor = true;
  double phase = 0;
  Sample next()
  {
    Sample s = on ? run : still;
    s.sensor = sensor;
    if (on) phase += pace * windowMs / 1000;
    s.pulses = static_cast<std::uint32_t>(phase);
    phase -= s.pulses;
    return s;
  }
};

struct Rig {
  Monitor monitor;
  Bench bench;
  int events[8]{};
  explicit Rig(Settings s = {}, History h = {}) : monitor(s, h) {}
  void seconds(double t)
  {
    for (int i = 0; i < static_cast<int>(t * 1000 / windowMs); ++i)
      ++events[static_cast<int>(monitor.step(bench.next()))];
  }
  int count(Event e) const { return events[static_cast<int>(e)]; }
  bool teach()
  {
    bench.on = false;
    monitor.learn();
    seconds(8);
    CHECK(monitor.state() == State::learnWait && !monitor.relay());
    bench.on = true;
    seconds(5);
    monitor.learn();
    seconds(13);
    return monitor.settings().learned();
  }
};

void normal()
{
  Rig rig;
  rig.seconds(20);
  CHECK(rig.monitor.state() == State::unlearned && !rig.monitor.relay() && !rig.monitor.sound());
  CHECK(rig.teach());
  CHECK(rig.monitor.relay() && rig.monitor.history().stops == 0);
  CHECK(rig.monitor.settings().limit[rotation] == 0);  // no pulses in this case
  rig.seconds(3600);
  CHECK(rig.monitor.relay() && rig.monitor.history().stops == 0 && rig.monitor.history().seen);

  // Shorter than the stop time.
  rig.bench.on = false;
  rig.seconds(2);
  rig.bench.on = true;
  rig.seconds(10);
  CHECK(rig.monitor.relay() && rig.monitor.history().stops == 0);

  rig.bench.on = false;
  rig.seconds(2.75);
  CHECK(rig.monitor.relay());
  rig.seconds(0.5);
  CHECK(!rig.monitor.relay() && rig.monitor.sound() && rig.monitor.history().stops == 1);
  rig.seconds(56.75);
  CHECK(rig.monitor.history().stops == 1 && rig.monitor.history().lastStopMs == 60'000);
  // The stop stays visible after the motor runs again, until somebody has seen it.
  rig.bench.on = true;
  rig.seconds(10);
  CHECK(rig.monitor.relay() && !rig.monitor.sound() && !rig.monitor.history().seen);
  CHECK(rig.count(Event::stopped) == 1 && rig.count(Event::resumed) == 1);
  rig.monitor.acknowledge();
  CHECK(rig.monitor.history().seen && rig.monitor.history().stops == 1);

  // Muting ends with the next stop.
  rig.bench.on = false;
  rig.seconds(5);
  rig.monitor.acknowledge();
  CHECK(!rig.monitor.sound() && !rig.monitor.relay());
  rig.bench.on = true;
  rig.seconds(5);
  rig.bench.on = false;
  rig.seconds(5);
  CHECK(rig.monitor.sound() && rig.monitor.history().stops == 3);
}

void powerOn()
{
  Rig first;
  CHECK(first.teach());
  // The motor stands when the supply comes back.
  Rig rig(first.monitor.settings(), first.monitor.history());
  CHECK(!rig.monitor.relay());
  rig.seconds(5);
  CHECK(rig.monitor.sound() && rig.monitor.history().stops == 1);
  Rig running(first.monitor.settings(), first.monitor.history());
  running.bench.on = true;
  running.seconds(2);
  CHECK(running.monitor.relay() && running.monitor.history().stops == 0);
}

void brokenBelt()
{
  for (const double pace : {0.6, 3.0, 25.0, 400.0}) {
    Rig rig;
    rig.bench.pace = pace;
    CHECK(rig.teach());
    for (const float limit : rig.monitor.settings().limit) CHECK(limit > 0);
    rig.seconds(600);
    CHECK(rig.monitor.relay() && rig.monitor.history().stops == 0);
    rig.bench.pace = 0;  // current and vibration go on
    rig.seconds(15);
    CHECK(!rig.monitor.relay() && rig.monitor.history().stops == 1);
  }
}

void sensorFault()
{
  Rig rig;
  CHECK(rig.teach());
  rig.bench.sensor = false;
  rig.seconds(1);
  CHECK(rig.monitor.state() == State::fault && !rig.monitor.relay() && rig.monitor.sound() &&
        !rig.monitor.history().seen);
  CHECK(rig.count(Event::fault) == 1 && rig.monitor.history().stops == 0);
  rig.bench.sensor = true;
  rig.seconds(5);
  CHECK(rig.monitor.relay());
  // Without the sensor, the motor can still be learned by its current.
  Rig other;
  other.bench.sensor = false;
  CHECK(other.teach());
  CHECK(other.monitor.settings().limit[vibration] == 0 && other.monitor.relay());
}

void badLearning()
{
  Rig rig;
  CHECK(rig.teach());
  const auto before = rig.monitor.settings().limit;
  rig.bench.run = rig.bench.still;  // the motor was not switched on
  CHECK(rig.teach());               // the old limits stay
  CHECK(rig.count(Event::learnFailed) == 1 && rig.monitor.settings().limit == before);
  Rig empty;
  empty.bench.run = empty.bench.still;
  CHECK(!empty.teach() && empty.monitor.state() == State::unlearned && !empty.monitor.relay());
  Rig quit;
  quit.monitor.learn();
  quit.monitor.cancel();
  CHECK(quit.monitor.state() == State::unlearned);
  CHECK(!rig.monitor.stopTime(100) && rig.monitor.stopTime(10'000));
}

void rms()
{
  Rms r;
  for (int i = 0; i < 8000; ++i) r.add(1000 + 100 * std::sin(static_cast<float>(i) * 0.1F));
  CHECK(std::abs(std::sqrt(r.take()) - 70.7F) < 0.5F);
  CHECK(r.take() == 0);
}
}  // namespace

int main()
{
  normal();
  powerOn();
  brokenBelt();
  sensorFault();
  badLearning();
  rms();
  std::puts("ok");
}
