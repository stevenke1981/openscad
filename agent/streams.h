#pragma once
#include <mutex>

namespace scadagent {
// OCCT temporarily redirects process-wide stream buffers during STEP export.
// A subscription may deliver JSON-RPC output from a different thread.
inline std::mutex streamMutex;
}  // namespace scadagent
