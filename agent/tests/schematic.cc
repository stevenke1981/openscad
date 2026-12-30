#include "agent.h"
#include "schematic/schematic.h"
#include <cassert>
#include <stdexcept>
#include <string>
int main()
{
  using scadagent::Json;
  auto args = Json::parse(R"({"title":"<test> & title","components":[
    {"name":"V1","type":"V","a":"in","b":"0","value":5},
    {"name":"R1","type":"R","a":"in","b":"mid","value":1000},
    {"name":"R2","type":"R","a":"mid","b":"0","value":1000,"pinMap":[2,1]}]})");
  const auto result = scadagent::schematic(args);
  assert(result.at("layout") == "wired");
  assert(result.at("nets").at("mid")[1].at("pad") == 2);
  assert(result.at("svg").get<std::string>().contains("&lt;test&gt; &amp; title"));
  args["symbols"] = Json::parse(R"([{"name":"R1","x":1,"y":0,"rotation":90},
    {"name":"R2","x":2,"y":0},{"name":"V1","x":0,"y":0}])");
  assert(scadagent::schematic(args).at("layout") == "named_ports");
  args["symbols"][0]["x"] = 2;
  try {
    scadagent::schematic(args);
    return 1;
  } catch (const std::invalid_argument&) {
    return 0;
  }
}
