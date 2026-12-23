#pragma once

#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

class VCardContacts
{
public:
    static VCardContacts parse(std::string_view text);
    std::string nameForNumber(std::string_view number) const;
    bool empty() const;

private:
    // All contact names for a number, in file order; shared numbers keep every name.
    std::unordered_map<std::string, std::vector<std::string>> names;
};
