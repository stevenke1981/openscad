#include "agent.h"
#include "../spice/spice.h"

#include <iostream>
#include <stdexcept>
#include <string>

namespace {
void require(bool ok, const std::string& message)
{
  if (!ok) throw std::runtime_error(message);
}
template <class Fn>
void mustThrow(Fn&& fn, const std::string& part)
{
  try {
    fn();
  } catch (const std::invalid_argument& error) {
    require(std::string(error.what()).find(part) != std::string::npos,
            "wrong diagnostic: " + std::string(error.what()));
    return;
  }
  throw std::runtime_error("expected invalid_argument containing " + part);
}
}  // namespace

int main()
{
  using scadagent::importSpice;
  using scadagent::Json;
  const std::string deck =
    ".title OpenSCAD circuit\n"
    ".option filetype=ascii\n"
    ".model DIODE D(Is=1e-14 N=1)\n"
    ".model NPN NPN(Is=1e-14 Bf=100)\n"
    ".model PNP PNP(Is=1e-14 Bf=100)\n"
    ".model NMOS NMOS(Level=1 Vto=1 Kp=1m)\n"
    ".model PMOS PMOS(Level=1 Vto=-1 Kp=1m)\n"
    ".subckt OPAMP plus minus out\n"
    "EGAIN out 0 plus minus 100000\n"
    "ROUT out 0 10Meg\n"
    ".ends OPAMP\n"
    "R1 N1 0 1k\n"
    "V1 N1 0 DC 5\n"
    "C1 N1 0 1u\n"
    "L1 N1 0 2m\n"
    "I1 N1 0 DC 2m\n"
    "D1 N1 0 DIODE\n"
    "Q1 C B E NPN\n"
    "Q2 C2 B2 E2 PNP\n"
    "M1 D G S B NMOS L=10U W=10U\n"
    "M2 D2 G2 S2 B2 PMOS L=10U W=10U\n"
    "X1 P N O OPAMP\n"
    ".tran 1u 5u uic\n"
    ".end\n";
  const Json result = importSpice(deck);
  require(result["components"].size() == 11, "component count");
  require(result["step"] == 1e-6 && result["steps"] == 5 && result["uic"] == true, "transient fields");
  require(result["components"][0]["value"] == 1000.0, "kilo suffix");
  require(result["components"][1]["value"] == 5.0, "optional DC keyword");
  require(result["components"][2]["value"] == 1e-6, "micro suffix");
  require(result["components"][3]["value"] == 0.002, "milli suffix");
  require(result["components"][10]["out"] == "O", "X pins");

  require(importSpice("* title\nV1 IN 0 2\nR1 IN 0 1k\n.op\n.end\n").at("components").size() == 2,
          "starred title");
  const Json no_uic = importSpice("title\nR1 A 0 2k\nV1 A 0 2\n.tran 1u 2u\n.end\n");
  require(no_uic["uic"] == false && no_uic["steps"] == 2, "default uic");
  const Json operating = importSpice("title\nR1 A 0 2k\nV1 A 0 DC 2\n.op\n.end\n");
  require(!operating.contains("step") && operating["components"].size() == 2, "operating point");

  mustThrow([] { importSpice("title\nR1 A 0 1k\n.op\n"); }, "missing .end");
  mustThrow([] { importSpice("title\n.include secret.sp\n.op\n.end\n"); }, "unsupported directive");
  mustThrow([] { importSpice("title\n.control\nquit\n.endc\n.end\n"); }, "unsupported directive");
  mustThrow([] { importSpice("title\nR1 A 0 1k\nV1 A 0 PULSE(0 5)\n.op\n.end\n"); }, "only DC sources");
  mustThrow([] { importSpice("title\nR1 A 0 1k\nM1 D G S B NMOS L=20U W=10U\n.op\n.end\n"); },
            "fixed L=10u W=10u");
  mustThrow([] { importSpice("title\n.model DIODE D(Is=1e-14 N=2)\nD1 A 0 DIODE\n.op\n.end\n"); },
            "definition for model 'DIODE'");
  mustThrow([] { importSpice("title\nR1 A 0 1k\n.tran 1u 2.5u\n.end\n"); }, "integer multiple");
  mustThrow([] { importSpice("title\nR1 A 0 1k\n.op\n.include x\n.end\n"); }, "unsupported directive");
  mustThrow([] { importSpice("title\nR1 A 0 1k\nR1 B 0 2k\n.op\n.end\n"); }, "duplicate component");
  mustThrow([] { importSpice(std::string("title\n\x01\n.end\n")); }, "control character");
  mustThrow([] { importSpice(std::string(1024 * 1024 + 1, 'x')); }, "exceeds 1048576");

  std::cout << "SPICE import tests passed\n";
  return 0;
}
