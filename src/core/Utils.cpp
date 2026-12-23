#include "Utils.h"

#ifdef __APPLE__
#include <CommonCrypto/CommonDigest.h>
#else
#include <openssl/evp.h>
#endif

std::string Utils::md5(const std::string& input)
{
#ifdef __APPLE__
    unsigned char digest[CC_MD5_DIGEST_LENGTH];
    unsigned int length = sizeof(digest);

    CC_MD5(
        input.data(),
        static_cast<CC_LONG>(input.size()),
        digest
    );
#else
    unsigned char digest[EVP_MAX_MD_SIZE];
    unsigned int length = 0;
    if (EVP_Digest(input.data(), input.size(), digest, &length,
                   EVP_md5(), nullptr) != 1)
        return {};
#endif

    static const char hex[] = "0123456789abcdef";

    std::string result;
    result.reserve(length * 2);

    for (unsigned int i = 0; i < length; ++i)
    {
        const unsigned char byte = digest[i];
        result += hex[byte >> 4];
        result += hex[byte & 0x0F];
    }

    return result;
}