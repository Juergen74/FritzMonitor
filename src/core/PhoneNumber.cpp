#include "PhoneNumber.h"

#include <algorithm>

namespace
{
// The length of a UTF-8 separator at the start of text, or 0: no-break
// spaces, typographic dashes and the invisible marks that address books and
// web pages put around numbers.
std::size_t unicodeSeparator(std::string_view text)
{
    if (text.starts_with("\xC2\xA0")) // U+00A0
        return 2;
    if (text.size() < 3 || text[0] != '\xE2')
        return 0;
    const auto second = static_cast<unsigned char>(text[1]);
    const auto third = static_cast<unsigned char>(text[2]);
    const bool separator =
        (second == 0x80 && ((third >= 0x80 && third <= 0x95) ||   // U+2000-2015
                            (third >= 0xAA && third <= 0xAF))) || // U+202A-202F
        (second == 0x81 && third >= 0xA0 && third <= 0xAF);       // U+2060-206F
    return separator ? 3 : 0;
}
}

std::string PhoneNumber::stripSeparators(std::string_view number)
{
    std::string result;
    while (!number.empty())
    {
        if (const auto length = unicodeSeparator(number); length > 0)
        {
            number.remove_prefix(length);
            continue;
        }
        const char ch = number.front();
        number.remove_prefix(1);
        if (ch != ' ' && ch != '\t' && ch != '-' && ch != '.' && ch != '/')
            result += ch;
    }
    return result;
}

std::string PhoneNumber::germanMatchKey(std::string_view number)
{
    std::string compact = stripSeparators(number);

    // Drop a German trunk prefix only when explicitly marked as optional.
    if (compact.starts_with("+49(0)"))
        compact.erase(3, 3);
    else if (compact.starts_with("0049(0)"))
        compact.erase(4, 3);

    std::erase(compact, '(');
    std::erase(compact, ')');

    const bool international = compact.starts_with('+') ||
        compact.starts_with("00");
    const std::string_view digits = std::string_view(compact).substr(
        compact.starts_with('+') ? 1 : (international ? 2 : 0));

    if (digits.empty() || !std::ranges::all_of(digits, [](char character)
        { return character >= '0' && character <= '9'; }))
        return {};

    if (international)
        return digits.front() == '0' ? std::string{} : "+" + std::string(digits);

    if (digits.size() > 1 && digits.front() == '0')
        return "+49" + std::string(digits.substr(1));

    return compact;
}
