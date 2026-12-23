#pragma once

#include <string>

struct CallInfo
{
    std::string caller;
    std::string calledParty;
    std::string displayName;
    std::string callId;
};