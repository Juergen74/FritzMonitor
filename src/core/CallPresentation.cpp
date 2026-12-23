#include "CallPresentation.h"
#include "Localization.h"

std::string CallPresentation::message(const CallInfo& call, const std::string& contactName)
{
    const auto& candidate = contactName.empty() || contactName == call.caller
        ? call.displayName : contactName;
    const std::string displayName = candidate == call.caller ? "" : candidate;
    std::string result = displayName.empty() ? Localization::tr("Unknown caller") : displayName;
    result += '\n';
    result += call.caller.empty() ? Localization::tr("Phone number unavailable") : call.caller;
    if (displayName.empty() && !call.caller.empty())
    {
        result += '\n';
        result += Localization::tr("No matching contact");
    }
    return result;
}

std::string CallPresentation::joinContactNames(const std::vector<std::string>& names)
{
    constexpr std::size_t maxShown = 3;
    std::string result;
    for (std::size_t i = 0; i < names.size() && i < maxShown; ++i)
    {
        if (!result.empty())
            result += " / ";
        result += names[i];
    }
    if (names.size() > maxShown)
        result += " +" + std::to_string(names.size() - maxShown);
    return result;
}
