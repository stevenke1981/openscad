#pragma once
#include "agent.h"

class TopoDS_Shape;
namespace scadagent::eda {
Json exportAndRead(const TopoDS_Shape& model);
}
