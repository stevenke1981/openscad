#pragma once
#include <iosfwd>
namespace scadagent {
class Session;
int streamBatches(std::istream& in, std::ostream& out, Session& session);
}  // namespace scadagent
