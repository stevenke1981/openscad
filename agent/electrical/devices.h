#pragma once

#include "agent.h"
#include "subckt/flatten.h"

#include <set>
#include <string>
#include <vector>

// The diodes and transistors of a subcircuit model. The parameters of their .MODEL are
//   used      by the solver: D IS N RS BV IBV NBV CJO IKF. Q IS BF BR NF NR VAF VAR IKF IKR ISE NE
//             ISC NC RB RC RE CJE CJC. M (LEVEL=1) VTO KP LAMBDA GAMMA PHI IS RD RS CGSO CGDO CGBO CBD
//             CBS, with W and L of the instance.
//   ignored   without effect on the operating point at 27 degrees C: temperature, noise, transit time,
//             junction grading, ratings. Analyses list them.
//   refused   when they would change the operating point, and when the name is unknown.
// Capacitances are fixed at their zero bias value. The parameter names are those of ngspice.
namespace scadagent::electrical {

struct Ignored {
  std::string model;                       // .MODEL name, upper case
  std::set<std::string> parameters;        // accepted and not used
  std::set<std::string> fixedCapacitance;  // used at the zero bias value
};

// Appends the solver components of one D, Q or M line. Series resistances and capacitances become
// components of their own, marked "parasitic". The device itself carries "card", its .MODEL text for
// ngspice, and "outer", its nodes outside the series resistances. Names of added nodes and components
// hold "(", which no name of a model can.
void expandDevice(const eda::SpiceDevice& device, Json& output, std::vector<Ignored>& ignored);

}  // namespace scadagent::electrical
