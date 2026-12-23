#pragma once

#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

// User-visible text is written in English in the code and looked up in a
// per-language catalog at run time. English needs no catalog: any text
// without a translation is shown as written.
namespace Localization
{
    // Languages with a catalog, as ISO 639-1 codes. English is the fallback.
    const std::vector<std::string>& supportedLanguages();

    // Picks the first supported language from the operating system's
    // preference list (best first; tags such as "de-DE", "de_AT.UTF-8" or
    // "en"), makes it active and returns its code. Returns "en" when the list
    // names no supported language.
    std::string selectLanguage(const std::vector<std::string>& preferredLanguages);

    // Makes a language active; an unsupported code selects English.
    void setLanguage(std::string_view code);
    std::string language();

    // The active language's translation of an English text, or the text itself.
    // The returned pointer stays valid for the life of the program.
    const char* tr(const char* english);

    // Replaces %1 ... %9 in text with the given arguments.
    std::string format(std::string_view text, std::initializer_list<std::string_view> arguments);
}
