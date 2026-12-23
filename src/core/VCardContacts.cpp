#include "VCardContacts.h"

#include "CallPresentation.h"
#include "PhoneNumber.h"

#include <algorithm>
#include <utility>
#include <vector>

namespace
{
std::string upperAscii(std::string_view text)
{
    std::string result(text);
    for (char& ch : result)
        if (ch >= 'a' && ch <= 'z')
            ch -= 'a' - 'A';
    return result;
}

// Position of the colon that ends the property header. A quoted parameter
// can contain a colon, so the first unquoted one counts.
std::size_t headerEnd(std::string_view line)
{
    bool quoted = false;
    for (std::size_t i = 0; i < line.size(); ++i)
    {
        if (line[i] == '"')
            quoted = !quoted;
        else if (line[i] == ':' && !quoted)
            return i;
    }
    return std::string_view::npos;
}

// The upper-cased parameters of a header such as "FN;CHARSET=UTF-8", one per entry.
std::vector<std::string> parameters(std::string_view header)
{
    std::vector<std::string> result;
    auto rest = header.substr(std::min(header.find(';'), header.size()));
    while (!rest.empty())
    {
        rest.remove_prefix(1);
        const auto end = std::min(rest.find(';'), rest.size());
        result.push_back(upperAscii(rest.substr(0, end)));
        rest.remove_prefix(end);
    }
    return result;
}

// vCard 2.1 writes non-ASCII text as ENCODING=QUOTED-PRINTABLE, or just QUOTED-PRINTABLE.
bool isQuotedPrintable(const std::vector<std::string>& params)
{
    return std::ranges::any_of(params, [](const std::string& param) {
        return param == "QUOTED-PRINTABLE" || param == "ENCODING=QUOTED-PRINTABLE";
    });
}

bool isQuotedPrintableLine(std::string_view line)
{
    const auto colon = headerEnd(line);
    return colon != std::string_view::npos && isQuotedPrintable(parameters(line.substr(0, colon)));
}

std::string decodeQuotedPrintable(std::string_view text)
{
    const auto hex = [](char ch) -> int {
        if (ch >= '0' && ch <= '9')
            return ch - '0';
        if (ch >= 'A' && ch <= 'F')
            return ch - 'A' + 10;
        if (ch >= 'a' && ch <= 'f')
            return ch - 'a' + 10;
        return -1;
    };

    std::string result;
    for (std::size_t i = 0; i < text.size(); ++i)
    {
        if (text[i] == '=' && i + 2 < text.size() && hex(text[i + 1]) >= 0 && hex(text[i + 2]) >= 0)
        {
            result += static_cast<char>(hex(text[i + 1]) * 16 + hex(text[i + 2]));
            i += 2;
        }
        else if (text[i] == '=' && i + 1 == text.size())
            break; // A soft line break that was not followed by another line.
        else
            result += text[i];
    }
    return result;
}

bool isValidUtf8(std::string_view text)
{
    for (std::size_t i = 0; i < text.size();)
    {
        const auto byte = static_cast<unsigned char>(text[i]);
        const std::size_t length = byte < 0x80 ? 1
            : (byte & 0xE0) == 0xC0 && byte >= 0xC2 ? 2
            : (byte & 0xF0) == 0xE0 ? 3
            : (byte & 0xF8) == 0xF0 && byte <= 0xF4 ? 4
            : 0;
        if (length == 0 || i + length > text.size())
            return false;
        for (std::size_t j = 1; j < length; ++j)
            if ((static_cast<unsigned char>(text[i + j]) & 0xC0) != 0x80)
                return false;
        i += length;
    }
    return true;
}

// Older exports often write Latin-1 (ISO-8859-1 or Windows-1252) text, e.g. an
// umlaut as the single byte 0xFC. Such text is never valid UTF-8, so convert it.
std::string toUtf8(std::string text)
{
    if (isValidUtf8(text))
        return text;
    std::string result;
    for (const char ch : text)
    {
        const auto byte = static_cast<unsigned char>(ch);
        if (byte < 0x80)
            result += ch;
        else
        {
            result += static_cast<char>(0xC0 | (byte >> 6));
            result += static_cast<char>(0x80 | (byte & 0x3F));
        }
    }
    return result;
}

std::string unescapeName(std::string_view text)
{
    std::string result;
    for (std::size_t i = 0; i < text.size(); ++i)
    {
        const char ch = text[i];
        if (ch == '\\' && i + 1 < text.size())
        {
            const char next = text[i + 1];
            if (next == '\\' || next == ',' || next == ';' || next == 'n' || next == 'N')
            {
                result += next == 'n' || next == 'N' ? ' ' : next;
                ++i;
                continue;
            }
        }
        result += ch;
    }

    const auto start = result.find_first_not_of(" \t");
    if (start == std::string::npos)
        return {};
    return result.substr(start, result.find_last_not_of(" \t") - start + 1);
}

// Builds "Given Family" from a structured name "Family;Given;Middle;Prefix;Suffix",
// in the same order the macOS app uses for the Contacts app.
std::string nameFromStructuredName(std::string_view value)
{
    std::vector<std::string_view> components;
    std::size_t start = 0;
    for (std::size_t i = 0; i <= value.size(); ++i)
    {
        if (i == value.size() || value[i] == ';')
        {
            components.push_back(value.substr(start, i - start));
            start = i + 1;
        }
        else if (value[i] == '\\')
            ++i;
    }

    std::string name;
    for (const std::size_t index : {std::size_t{1}, std::size_t{0}})
    {
        if (index >= components.size())
            continue;
        if (auto part = unescapeName(components[index]); !part.empty())
            name += (name.empty() ? "" : " ") + part;
    }
    return name;
}
}

VCardContacts VCardContacts::parse(std::string_view text)
{
    VCardContacts contacts;
    bool inCard = false;
    std::string formattedName;
    std::string structuredName;
    std::vector<std::string> numbers;

    const auto readProperty = [&](std::string_view line) {
        const auto colon = headerEnd(line);
        if (colon == std::string_view::npos)
            return;

        const auto header = upperAscii(line.substr(0, colon));
        auto property = std::string_view(header).substr(0, header.find(';'));
        if (const auto dot = property.rfind('.'); dot != std::string_view::npos)
            property.remove_prefix(dot + 1);
        const auto params = parameters(header);
        std::string value(line.substr(colon + 1));

        if (property == "BEGIN" && upperAscii(value) == "VCARD")
        {
            inCard = true;
            formattedName.clear();
            structuredName.clear();
            numbers.clear();
        }
        else if (inCard && property == "END" && upperAscii(value) == "VCARD")
        {
            inCard = false;
            const auto& name = formattedName.empty() ? structuredName : formattedName;
            if (name.empty())
                return;
            for (const auto& number : numbers)
            {
                // A shared number (e.g. a family landline) keeps every contact's name.
                auto& names = contacts.names[number];
                if (std::ranges::find(names, name) == names.end())
                    names.push_back(name);
            }
        }
        else if (inCard && (property == "FN" || property == "N" || property == "TEL"))
        {
            if (isQuotedPrintable(params))
                value = decodeQuotedPrintable(value);
            else if (std::ranges::any_of(params, [](const std::string& param) {
                         return param.starts_with("ENCODING="); }))
                return; // Binary encodings (BASE64) never hold a name or number.
            value = toUtf8(std::move(value));

            if (property == "FN" && formattedName.empty())
                formattedName = unescapeName(value);
            else if (property == "N" && structuredName.empty())
                structuredName = nameFromStructuredName(value);
            else if (property == "TEL")
            {
                std::string_view number = value;
                if (number.size() >= 4 && upperAscii(number.substr(0, 4)) == "TEL:")
                    number.remove_prefix(4);
                if (auto key = PhoneNumber::germanMatchKey(number); !key.empty())
                    numbers.push_back(std::move(key));
            }
        }
    };

    if (text.starts_with("\xef\xbb\xbf"))
        text.remove_prefix(3);
    std::string line;
    while (!text.empty())
    {
        const auto end = text.find('\n');
        auto physical = text.substr(0, end);
        text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
        if (physical.ends_with('\r'))
            physical.remove_suffix(1);
        if (!line.empty() && line.ends_with('=') && isQuotedPrintableLine(line))
        {
            // A quoted-printable soft line break continues on the next line.
            line.pop_back();
            line.append(physical);
        }
        else if (!physical.empty() && (physical.front() == ' ' || physical.front() == '\t'))
            line.append(physical.substr(1));
        else
        {
            readProperty(line);
            line = physical;
        }
    }
    readProperty(line);
    return contacts;
}

std::string VCardContacts::nameForNumber(std::string_view number) const
{
    const auto it = names.find(PhoneNumber::germanMatchKey(number));
    return it == names.end() ? std::string{} : CallPresentation::joinContactNames(it->second);
}

bool VCardContacts::empty() const
{
    return names.empty();
}
