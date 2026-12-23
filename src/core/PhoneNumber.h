#pragma once

#include <string>
#include <string_view>

namespace PhoneNumber
{
    // Removes spaces, dashes, dots, slashes and invisible formatting marks.
    std::string stripSeparators(std::string_view number);

    // One key for the ways to write a German number ("030 ...", "+49 30 ...",
    // "0049 30 ..."); empty when the text is not a plain phone number.
    std::string germanMatchKey(std::string_view number);
}
