#pragma once

#include <optional>
#include <string>

#include "shaman/provider/provider.hpp"

namespace shaman::provider {

// GET the provider's credit endpoint (when configured) and return the smallest
// positive USD budget it reports. Nullopt means unknown, not "no credits".
std::optional<double> remaining_credits(const Endpoint& endpoint);

}  // namespace shaman::provider
