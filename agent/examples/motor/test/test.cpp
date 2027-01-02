// The decision code of the firmware with made up motors.
#include "../firmware/main/power.hpp"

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

// The motor of this rig gets its power from both relays.
struct Plant {
  Monitor monitor;
  Power power;
  Bench bench;
  bool weldA = false, weldB = false, jammed = false;
  int events[13]{};
  explicit Plant(const Settings& s, PowerSettings p = {}, Used u = {}) : monitor(s, {}), power(p, u) {}
  void seconds(double t)
  {
    for (int i = 0; i < static_cast<int>(t * 1000 / windowMs); ++i) {
      bench.on = (power.relayA() || weldA) && (power.relayB() || weldB) && !jammed;
      Event event;
      ++events[static_cast<int>(power.step(monitor, bench.next(), event))];
    }
  }
  int count(PowerEvent e) const { return events[static_cast<int>(e)]; }
};

void powerTime()
{
  Rig teacher;
  CHECK(teacher.teach());
  const Settings learned = teacher.monitor.settings();

  Plant plant(learned);
  plant.seconds(60);
  CHECK(!plant.power.on() && !plant.power.sound());  // never starts alone
  CHECK(plant.monitor.state() == State::off && plant.monitor.history().stops == 0);
  CHECK(plant.power.limit(60'000));
  CHECK(plant.power.toggle(plant.monitor) == PowerEvent::on);
  plant.seconds(59.5);
  CHECK(plant.power.on() && plant.monitor.relay());
  plant.seconds(0.5);
  CHECK(!plant.power.on() && plant.count(PowerEvent::timeUp) == 1 && plant.power.sound());
  plant.seconds(120);
  CHECK(!plant.power.on() && !plant.power.sound() && plant.power.reason() == PowerEvent::timeUp);
  CHECK(plant.monitor.history().stops == 0);  // a planned end is no stop
  // The next start gets the whole time, after a rest.
  CHECK(plant.power.toggle(plant.monitor) == PowerEvent::resting && !plant.power.on());
  plant.seconds(15 * 60 - 121);
  CHECK(plant.power.toggle(plant.monitor) == PowerEvent::resting && plant.power.restLeftMs() == 1000);
  plant.seconds(1);
  CHECK(plant.count(PowerEvent::rested) == 1 && plant.power.restLeftMs() == 0);
  plant.power.toggle(plant.monitor);
  plant.seconds(59.5);
  CHECK(plant.power.on());
  CHECK(plant.power.toggle(plant.monitor) == PowerEvent::off && !plant.power.sound());

  // The time works without learning and with a dead sensor.
  for (const Settings& s : {Settings{}, learned}) {
    Plant blind(s);
    blind.bench.sensor = false;
    CHECK(blind.power.limit(60'000));
    blind.power.toggle(blind.monitor);
    blind.seconds(59.5);
    CHECK(blind.power.on());
    blind.seconds(0.5);
    CHECK(!blind.power.on());
  }

  Plant endless(learned);
  CHECK(endless.power.limit(0));
  endless.power.toggle(endless.monitor);
  endless.seconds(100'000);
  CHECK(endless.power.on());
  CHECK(!endless.power.limit(10) && !endless.power.limit(PowerSettings::longest + 1));
}

void powerRest()
{
  Rig teacher;
  CHECK(teacher.teach());
  const Settings learned = teacher.monitor.settings();
  const auto minutes = [](Plant& p, double m) { p.seconds(m * 60); };

  // 30 minutes and 15 minutes without any setting. Switching off and on again gives no extra time.
  Plant plant(learned);
  plant.power.toggle(plant.monitor);
  minutes(plant, 20);
  plant.power.toggle(plant.monitor);
  minutes(plant, 14);
  CHECK(plant.power.toggle(plant.monitor) == PowerEvent::on);
  CHECK(plant.power.leftMs() == 10 * 60'000);
  minutes(plant, 10);
  CHECK(!plant.power.on() && plant.power.reason() == PowerEvent::timeUp);

  // Pulling the plug is no rest.
  Plant again(learned, plant.power.settings(), plant.power.used());
  CHECK(again.power.toggle(again.monitor) == PowerEvent::resting);
  minutes(again, 14.9);
  CHECK(again.power.toggle(again.monitor) == PowerEvent::resting);
  minutes(again, 0.1);
  CHECK(again.power.toggle(again.monitor) == PowerEvent::on && again.power.leftMs() == 30 * 60'000);

  // A whole rest in between.
  minutes(again, 29);
  again.power.toggle(again.monitor);
  minutes(again, 15);
  again.power.toggle(again.monitor);
  minutes(again, 29);
  CHECK(again.power.on());

  Plant eager(learned);
  eager.power.rest(0);
  CHECK(eager.power.limit(60'000));
  eager.power.toggle(eager.monitor);
  eager.seconds(60);
  CHECK(!eager.power.on());
  eager.seconds(0.25);
  CHECK(eager.power.toggle(eager.monitor) == PowerEvent::on);
}

void powerOverload()
{
  Rig teacher;
  CHECK(teacher.teach());
  const Settings learned = teacher.monitor.settings();
  CHECK(learned.usual == 1500);

  Plant plant(learned);
  plant.power.toggle(plant.monitor);
  plant.bench.run.current = 9000;  // start of the motor
  plant.seconds(2);
  plant.bench.run.current = 2200;
  plant.seconds(60);
  CHECK(plant.power.on());
  plant.bench.run.current = 2300;
  plant.seconds(4.75);
  CHECK(plant.power.on());
  plant.bench.run.current = 2200;  // for a moment only
  plant.seconds(1);
  plant.bench.run.current = 2300;
  plant.seconds(4.75);
  CHECK(plant.power.on());
  plant.seconds(0.25);
  CHECK(!plant.power.on() && plant.count(PowerEvent::overload) == 1 && plant.power.sound());
  CHECK(plant.power.toggle(plant.monitor) == PowerEvent::resting);

  // A blocked motor draws the starting current for ever.
  Plant blocked(learned);
  blocked.bench.run = {.vibration = 2, .current = 9000};
  blocked.seconds(1);
  blocked.power.toggle(blocked.monitor);
  blocked.seconds(5.25);
  CHECK(blocked.power.on());
  blocked.seconds(0.25);  // the relays take two windows for their test
  CHECK(!blocked.power.on() && blocked.power.reason() == PowerEvent::overload);

  // A set current works without learning. Never above what the input can measure.
  Plant set{Settings{}};
  set.power.trip(1000);
  set.power.toggle(set.monitor);
  set.seconds(5.5);
  CHECK(!set.power.on() && set.power.reason() == PowerEvent::overload);
  CHECK(set.power.tripMa(0) == 1000);
  set.power.trip(0);
  CHECK(set.power.tripMa(25'000) == Power::highestMa && set.power.tripMa(0) == 15'000);
}

// Time until the overload protection trips, with a constant current. 0 when it does not.
double tripTime(float rated, float amperes, float heat = 0, double longest = 7200)
{
  Used used;
  used.heat = heat;
  Plant plant(Settings{}, {}, used);
  CHECK(plant.power.motor(rated * 1000) && plant.power.limit(0));
  plant.power.trip(Power::highestMa);
  plant.bench.run.current = amperes * 1000;
  plant.power.toggle(plant.monitor);
  for (double t = 0; t < longest; t += 0.25) {
    plant.seconds(0.25);
    if (!plant.power.on()) {
      CHECK(plant.power.reason() == PowerEvent::hot && plant.power.sound());
      CHECK(plant.power.toggle(plant.monitor) == PowerEvent::resting);
      return t;
    }
  }
  return 0;
}

// The limits of IEC 60947-4-1 for class 10 A, for which a dial of 5 A is set.
void powerHeat()
{
  CHECK(tripTime(5, 5.25F) == 0);
  CHECK(tripTime(5, 6, 1) > 0);
  const double warm = tripTime(5, 7.5F, 1);
  CHECK(warm > 30 && warm < 120);
  const double blocked = tripTime(4, 28.8F);
  CHECK(blocked > 2 && blocked < 10);
  CHECK(tripTime(8, 7.5F) == 0);  // the dial counts

  // A start with six times the current for a second, every time the motor has run for 5 minutes.
  Plant plant(Settings{});
  plant.power.toggle(plant.monitor);
  plant.bench.run.current = 30'000;
  plant.seconds(1.5);
  plant.bench.run.current = 5000;
  plant.seconds(1700);
  CHECK(plant.power.on());

  // Heat stays over a loss of supply, and without a rest time as well.
  PowerSettings eager;
  eager.restMs = 0;
  Used used;
  used.heat = 1.2F;
  Plant hot(Settings{}, eager, used);
  CHECK(hot.power.toggle(hot.monitor) == PowerEvent::resting);
  hot.seconds(120);
  CHECK(hot.power.toggle(hot.monitor) == PowerEvent::on);
  CHECK(!hot.power.motor(0.4F) && !hot.power.motor(10'001) && !hot.power.motor(std::nanf("")));
}

void powerRelays()
{
  // One relay, then both. The other one goes first at the next start.
  Plant plant(Settings{});
  CHECK(!plant.power.relayA() && !plant.power.relayB());
  plant.power.toggle(plant.monitor);
  const bool first = plant.power.relayA();
  CHECK(plant.power.relayA() != plant.power.relayB());
  plant.seconds(0.25);
  CHECK(plant.power.relayA() != plant.power.relayB());
  plant.seconds(0.25);
  CHECK(plant.power.relayA() && plant.power.relayB());
  plant.power.toggle(plant.monitor);
  CHECK(!plant.power.relayA() && !plant.power.relayB());
  plant.power.toggle(plant.monitor);
  CHECK(plant.power.relayA() != first);
  // Also when the plug is pulled after every use.
  Used used;
  for (const bool expected : {first, !first, first}) {
    Plant next(Settings{}, {}, used);
    next.power.toggle(next.monitor);
    CHECK(next.power.relayA() == expected);
    used = next.power.used();
  }

  // One welded relay shows at the second start at the latest. The other one still switches off.
  for (const bool a : {true, false}) {
    Plant weld(Settings{});
    (a ? weld.weldA : weld.weldB) = true;
    for (int i = 0; i < 2 && !weld.count(PowerEvent::welded); ++i) {
      weld.power.toggle(weld.monitor);
      weld.seconds(2);
      if (weld.power.on()) weld.power.toggle(weld.monitor);
      weld.seconds(2);
      CHECK(!weld.bench.on);
    }
    CHECK(weld.count(PowerEvent::welded) == 1 && weld.power.sound());
    // For good, also after a loss of supply and a rest.
    Plant again(Settings{}, weld.power.settings(), weld.power.used());
    again.seconds(3600);
    CHECK(again.power.toggle(again.monitor) == PowerEvent::welded && !again.power.on());
    again.power.repaired();
    CHECK(again.power.toggle(again.monitor) == PowerEvent::on);
  }

  // The STOP loop. The motor stays off when the loop closes again.
  Plant stop(Settings{});
  stop.power.toggle(stop.monitor);
  stop.seconds(10);
  CHECK(stop.power.loop(true) == PowerEvent::none && stop.power.on());
  CHECK(stop.power.loop(false) == PowerEvent::stopKey && !stop.power.on() && !stop.power.sound());
  CHECK(stop.power.toggle(stop.monitor) == PowerEvent::noLoop && !stop.power.on());
  CHECK(stop.power.loop(true) == PowerEvent::none && !stop.power.on());
  CHECK(stop.power.toggle(stop.monitor) == PowerEvent::on);

  // Both welded, without learning.
  Plant both(Settings{});
  both.power.toggle(both.monitor);
  both.seconds(2);
  both.power.toggle(both.monitor);
  both.weldA = both.weldB = true;
  both.seconds(31);
  CHECK(both.count(PowerEvent::stillRuns) == 1 && both.power.sound());
}

void powerFaults()
{
  Rig teacher;
  CHECK(teacher.teach());
  const Settings learned = teacher.monitor.settings();

  // The motor jams on the way, or never starts.
  Plant plant(learned);
  plant.power.toggle(plant.monitor);
  plant.seconds(30);
  plant.jammed = true;
  plant.seconds(2.5);
  CHECK(plant.power.on());
  plant.seconds(1);
  CHECK(!plant.power.on() && plant.power.reason() == PowerEvent::stopped && plant.power.sound());
  CHECK(plant.monitor.history().stops == 1);
  plant.power.acknowledge();
  CHECK(!plant.power.sound());
  plant.power.toggle(plant.monitor);
  plant.seconds(9.5);
  CHECK(plant.power.on());
  plant.seconds(1);
  CHECK(!plant.power.on());

  Plant stay(learned);
  stay.power.cutStopped(false);
  stay.power.toggle(stay.monitor);
  stay.seconds(30);
  stay.jammed = true;
  stay.seconds(30);
  CHECK(stay.power.on() && stay.monitor.sound());

  Plant weld(learned);
  weld.power.toggle(weld.monitor);
  weld.seconds(30);
  weld.weldA = weld.weldB = true;
  weld.power.toggle(weld.monitor);
  weld.seconds(29);
  CHECK(!weld.power.sound());
  weld.seconds(2);
  CHECK(weld.count(PowerEvent::stillRuns) == 1 && weld.power.sound());
  weld.power.acknowledge();
  CHECK(weld.power.sound());
  weld.weldA = weld.weldB = false;
  weld.seconds(1);
  CHECK(!weld.power.sound());

  // When something else switches the motor, the board only watches.
  Plant watch(learned);
  watch.power.control(false);
  watch.weldA = watch.weldB = true;
  CHECK(watch.power.toggle(watch.monitor) == PowerEvent::none);
  watch.seconds(7200);
  CHECK(watch.monitor.relay() && !watch.power.on() && !watch.power.sound());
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
  powerTime();
  powerRest();
  powerOverload();
  powerHeat();
  powerRelays();
  powerFaults();
  rms();
  std::puts("ok");
}
