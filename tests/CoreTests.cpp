#include "FritzBox.h"
#include "PhoneNumber.h"
#include "CallPresentation.h"
#include "Localization.h"
#include "Utils.h"
#include "VCardContacts.h"

#include <iostream>
#include <string>
#include <string_view>
#include <vector>

int main()
{
    const struct
    {
        std::string_view input;
        std::string_view expected;
    } cases[]{
        {"(030) 555-0123", "+49305550123"},
        {"+49 30 5550123", "+49305550123"},
        {"0049 30 5550123", "+49305550123"},
        {"+49 (0)30 5550123", "+49305550123"},
        {"0049 (0)30 5550123", "+49305550123"},
        {"0043 30 5550123", "+43305550123"},
        {"5550123", "5550123"},
        {"+49\xC2\xA0" "30\xE2\x80\x91" "5550123", "+49305550123"},
        {"\xE2\x80\xAA+49 30 5550123\xE2\x80\xAC", "+49305550123"},
        {"030\xE2\x82\xAC" "5550123", ""},
        {"**610", ""},
        {"anonymous", ""},
        {"00", ""},
        {"", ""},
    };

    bool success = true;
    for (const auto& test : cases)
    {
        const auto key = PhoneNumber::germanMatchKey(test.input);
        if (key != test.expected)
        {
            std::cerr << "Unexpected match key for '" << test.input
                      << "': '" << key << "' (expected '" << test.expected << "')\n";
            success = false;
        }
    }

    if (Utils::md5("abc") != "900150983cd24fb0d6963f7d28e17f72")
    {
        std::cerr << "Unexpected MD5 digest for the authentication helper\n";
        success = false;
    }

    for (const auto* ip : {"192.168.178.1", "10.0.0.1", "172.16.0.1", "172.31.255.1", "169.254.1.1"})
        if (!FritzBox::isLocalAddress(ip))
        {
            std::cerr << "Local address not accepted: " << ip << '\n';
            success = false;
        }
    for (const auto* ip : {"212.42.244.122", "172.32.0.1", "192.169.0.1", "11.0.0.1", "fritz.box", ""})
        if (FritzBox::isLocalAddress(ip))
        {
            std::cerr << "Address outside the local network accepted: " << ip << '\n';
            success = false;
        }

    CallInfo call;
    call.caller = "0305550123";
    call.displayName = "SIP name";
    if (CallPresentation::message(call, "Contact") != "Contact\n0305550123" ||
        CallPresentation::message(call, "") != "SIP name\n0305550123")
    {
        std::cerr << "Unexpected caller name precedence\n";
        success = false;
    }
    call.displayName = call.caller;
    if (CallPresentation::message(call, "") !=
        "Unknown caller\n0305550123\nNo matching contact")
    {
        std::cerr << "Unexpected unknown caller fallback\n";
        success = false;
    }
    call.caller.clear();
    call.displayName.clear();
    if (CallPresentation::message(call, "") != "Unknown caller\nPhone number unavailable")
    {
        std::cerr << "Unexpected withheld number fallback\n";
        success = false;
    }

    const auto contacts = VCardContacts::parse(
        "\xef\xbb\xbf" "BEGIN:VCARD\r\nVERSION:3.0\r\n"
        "FN:Example\\, J\xc3\xb6\r\n rg\r\n"
        "item1.TEL;TYPE=HOME:(030) 555-0123\r\n"
        "TEL:0305550124\r\nEND:VCARD\r\n"
        "BEGIN:VCARD\nVERSION:4.0\nFN:Other\n"
        "TEL;VALUE=uri:tel:+49305550124\n"
        "TEL;TYPE=\"test:work\":tel:+49305550125\nEND:VCARD\n"
        "BEGIN:VCARD\nFN:Incomplete\nTEL:0305550126");
    if (contacts.empty() ||
        contacts.nameForNumber("0049 30 5550123") != "Example, J\xc3\xb6rg" ||
        contacts.nameForNumber("0305550125") != "Other" ||
        contacts.nameForNumber("0305550124") != "Example, J\xc3\xb6rg / Other" ||
        !contacts.nameForNumber("0305550126").empty() ||
        !contacts.nameForNumber("anonymous").empty() ||
        !VCardContacts::parse("not a vCard").empty())
    {
        std::cerr << "Unexpected vCard import or caller lookup result\n";
        success = false;
    }

    // vCard 2.1 exports: quoted-printable with soft line breaks, Latin-1 bytes,
    // a structured name (N) without FN, and more than three names on one number.
    const auto legacy = VCardContacts::parse(
        "BEGIN:VCARD\r\nVERSION:2.1\r\n"
        "FN;CHARSET=UTF-8;ENCODING=QUOTED-PRINTABLE:J=C3=BCrgen M=C3=\r\n"
        "=BCller\r\n"
        "TEL;HOME;VOICE:030 5550200\r\nEND:VCARD\r\n"
        "BEGIN:VCARD\r\nVERSION:2.1\r\n"
        "N;CHARSET=ISO-8859-1:M\xfcller;Anna;;;\r\n"
        "TEL;HOME:+49 30 5550200\r\nEND:VCARD\r\n"
        "BEGIN:VCARD\r\nVERSION:2.1\r\n"
        "N;QUOTED-PRINTABLE:Gr=F6=DFe;J=F6rg\r\n"
        "TEL:0305550201\r\n"
        "PHOTO;ENCODING=BASE64;TYPE=JPEG:QUJD\r\nEND:VCARD\r\n"
        "BEGIN:VCARD\nFN:B\nTEL:0305550202\nEND:VCARD\n"
        "BEGIN:VCARD\nFN:C\nTEL:0305550202\nEND:VCARD\n"
        "BEGIN:VCARD\nFN:D\nTEL:0305550202\nEND:VCARD\n"
        "BEGIN:VCARD\nFN:B\nTEL:0305550202\nEND:VCARD\n"
        "BEGIN:VCARD\nFN:E\nTEL:0305550202\nEND:VCARD\n"
        "BEGIN:VCARD\nFN:F\nTEL:0305550202\nEND:VCARD\n");
    const struct
    {
        std::string_view number;
        std::string_view expected;
    } legacyCases[] = {
        {"0305550200", "J\xc3\xbcrgen M\xc3\xbcller / Anna M\xc3\xbcller"},
        {"0305550201", "J\xc3\xb6rg Gr\xc3\xb6\xc3\x9f" "e"},
        {"0305550202", "B / C / D +2"},
    };
    for (const auto& test : legacyCases)
    {
        if (const auto name = legacy.nameForNumber(test.number); name != test.expected)
        {
            std::cerr << "Unexpected vCard 2.1 caller name for " << test.number
                      << ": '" << name << "' (expected '" << test.expected << "')\n";
            success = false;
        }
    }

    // Language selection follows the OS preference list and falls back to English.
    const struct
    {
        std::vector<std::string> preferred;
        std::string_view expected;
    } languageCases[] = {
        {{"de-DE", "en-US"}, "de"},
        {{"de_AT.UTF-8"}, "de"},
        {{"DE"}, "de"},
        {{"fr-FR", "de-CH"}, "de"},
        {{"en-GB", "de-DE"}, "en"},
        {{"fr-FR", "es-ES"}, "en"},
        {{"C"}, "en"},
        {{}, "en"},
    };
    for (const auto& test : languageCases)
    {
        const auto selected = Localization::selectLanguage(test.preferred);
        if (selected != test.expected || Localization::language() != test.expected)
        {
            std::cerr << "Unexpected language " << selected << " (expected " << test.expected << ")\n";
            success = false;
        }
    }

    Localization::setLanguage("de");
    if (std::string_view(Localization::tr("Incoming call")) != "Eingehender Anruf" ||
        std::string_view(Localization::tr("Text without a translation")) != "Text without a translation")
    {
        std::cerr << "Unexpected German lookup\n";
        success = false;
    }
    if (CallPresentation::message(call, "") != "Unbekannter Anrufer\nRufnummer nicht übermittelt")
    {
        std::cerr << "Unexpected German withheld number text\n";
        success = false;
    }
    if (Localization::format(Localization::tr("FRITZ!Box: Detected (%1)"), {"192.168.178.1"}) !=
        "FRITZ!Box: Gefunden (192.168.178.1)")
    {
        std::cerr << "Unexpected German formatted text\n";
        success = false;
    }
    if (Localization::format(Localization::tr("Call %1 on \"%2\"?"),
                             {"Anna (+4930123)", "DECT: Mobilteil 1"}) !=
        "Anna (+4930123) über „DECT: Mobilteil 1“ anrufen?")
    {
        std::cerr << "Unexpected German call question\n";
        success = false;
    }
    if (Localization::format("%2 %1 %3", {"a", "b"}) != "b a %3")
    {
        std::cerr << "Unexpected placeholder replacement\n";
        success = false;
    }
    Localization::setLanguage("xx");
    if (Localization::language() != "en" ||
        std::string_view(Localization::tr("Incoming call")) != "Incoming call")
    {
        std::cerr << "Unsupported language did not fall back to English\n";
        success = false;
    }

    return success ? 0 : 1;
}
