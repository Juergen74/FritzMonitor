#pragma once

#include "CallInfo.h"

#include <string>
#include <vector>

namespace CallPresentation
{
    std::string message(const CallInfo& call, const std::string& contactName);

    // Joins the names of contacts that share one phone number, e.g. "A / B".
    // More than three names are shortened to "A / B / C +2".
    std::string joinContactNames(const std::vector<std::string>& names);
}
