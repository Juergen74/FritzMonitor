#pragma once

#include <string>

class Utils
{
public:
    // Returns an empty string if the platform cannot compute the digest.
    static std::string md5(const std::string& input);
};