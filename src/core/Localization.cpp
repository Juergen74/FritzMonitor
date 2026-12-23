#include "Localization.h"

#include <atomic>
#include <cctype>
#include <string_view>
#include <unordered_map>

namespace
{
using Catalog = std::unordered_map<std::string_view, const char*>;

struct Language
{
    const char* code;
    const Catalog* catalog; // nullptr: show the English text as written.
};

// To add a language: add its catalog below and list it in languages().
// Keys must match the English text in the code exactly, including "%1"
// placeholders and trailing punctuation.

const Catalog german = {
    // Incoming calls (shared)
    {"Incoming call", "Eingehender Anruf"},
    {"Unknown caller", "Unbekannter Anrufer"},
    {"Phone number unavailable", "Rufnummer nicht übermittelt"},
    {"No matching contact", "Kein passender Kontakt"},

    // FRITZ!Box setup progress (shared)
    {"Checking FRITZ!Box connection...", "Verbindung zur FRITZ!Box wird geprüft..."},
    {"No FRITZ!Box detected.", "Keine FRITZ!Box gefunden."},
    {"Please enter your FRITZ!Box username.", "Bitte gib den FRITZ!Box-Benutzernamen ein."},
    {"Please enter your FRITZ!Box password.", "Bitte gib das FRITZ!Box-Kennwort ein."},
    {"Authenticating with the FRITZ!Box...", "Anmeldung an der FRITZ!Box..."},
    {"Authentication failed. Check your username and password.",
     "Anmeldung fehlgeschlagen. Bitte prüfe Benutzername und Kennwort."},
    {"Authentication successful. Preparing FritzMonitor...",
     "Anmeldung erfolgreich. FritzMonitor wird vorbereitet..."},
    {"FritzMonitor setup completed successfully!", "FritzMonitor wurde erfolgreich eingerichtet!"},
    {"Checking for an existing FritzMonitor phone...", "Suche nach einem vorhandenen FritzMonitor-Telefon..."},
    {"Could not check existing FritzMonitor phones.",
     "Vorhandene FritzMonitor-Telefone konnten nicht geprüft werden."},
    {"Looking for the shared phone password on the FRITZ!Box...",
     "Gemeinsames Telefon-Kennwort wird auf der FRITZ!Box gesucht..."},
    {"Could not read the FRITZ!Box phone books.", "Die Telefonbücher der FRITZ!Box konnten nicht gelesen werden."},
    {"Could not store the shared phone password on the FRITZ!Box.",
     "Das gemeinsame Telefon-Kennwort konnte nicht auf der FRITZ!Box gespeichert werden."},
    {"Checking the phone password...", "Telefon-Kennwort wird geprüft..."},
    {"Setting a new password for the FritzMonitor phone...",
     "Das FritzMonitor-Telefon bekommt ein neues Kennwort..."},
    {"The phone is ready, but its password could not be saved in the system keyring. "
     "Unlock the keyring and run setup again.",
     "Das Telefon ist bereit, aber sein Kennwort konnte nicht im Schlüsselbund des Systems gespeichert werden. "
     "Entsperre den Schlüsselbund und starte die Einrichtung noch einmal."},
    {"No existing phone found. Preparing to create one.",
     "Kein vorhandenes Telefon gefunden. Ein neues wird angelegt."},
    {"Starting FRITZ!Box authorization...", "Bestätigung an der FRITZ!Box wird gestartet..."},
    {"Could not read authentication response.", "Die Antwort der FRITZ!Box konnte nicht gelesen werden."},
    {"Could not parse authentication response.", "Die Antwort der FRITZ!Box konnte nicht ausgewertet werden."},
    {"The FRITZ!Box returned no authentication token.", "Die FRITZ!Box hat kein Anmelde-Token zurückgegeben."},
    {"The authentication token is empty.", "Das Anmelde-Token ist leer."},
    {"Please dial %1 from a telephone connected to your FRITZ!Box.",
     "Bitte wähle %1 an einem Telefon, das mit der FRITZ!Box verbunden ist."},
    {"Please press a button on your FRITZ!Box to authorize.",
     "Bitte drück zur Bestätigung eine Taste an der FRITZ!Box."},
    {"No supported second-factor method is available.", "Keine unterstützte Bestätigungsmethode verfügbar."},
    {"Authorization successful!", "Bestätigung erfolgreich!"},
    {"Authorization failed: %1.", "Bestätigung fehlgeschlagen: %1."},
    {"blocked", "gesperrt"},
    {"failure", "Fehler"},
    {"stopped", "abgebrochen"},
    {"Authorization timed out. Please try again.",
     "Zeitüberschreitung bei der Bestätigung. Bitte versuch es noch einmal."},
    {"Finding an available phone slot...", "Freier Telefonplatz wird gesucht..."},
    {"No free FRITZ!Box phone slots available.", "Auf der FRITZ!Box ist kein Telefonplatz mehr frei."},
    {"Could not determine a free phone slot.", "Es konnte kein freier Telefonplatz ermittelt werden."},
    {"Checking whether another FritzMonitor instance created the phone...",
     "Es wird geprüft, ob ein anderer FritzMonitor das Telefon bereits angelegt hat..."},
    {"Could not check for an existing FritzMonitor phone.",
     "Vorhandenes FritzMonitor-Telefon konnte nicht geprüft werden."},
    {"Existing FritzMonitor phone found. Reusing it.",
     "Vorhandenes FritzMonitor-Telefon gefunden. Es wird weiterverwendet."},
    {"Verifying the available phone slot...", "Freier Telefonplatz wird überprüft..."},
    {"Could not recheck the available phone slot.", "Der freie Telefonplatz konnte nicht erneut geprüft werden."},
    {"Available phone slots changed. Please try again.",
     "Die freien Telefonplätze haben sich geändert. Bitte versuch es noch einmal."},
    {"Creating the FritzMonitor IP phone...", "FritzMonitor-IP-Telefon wird angelegt..."},
    {"Additional authorization required.", "Zusätzliche Bestätigung erforderlich."},
    {"Authorization successful. Setting up the phone...",
     "Bestätigung erfolgreich. Telefon wird eingerichtet..."},
    {"Could not set up the FritzMonitor phone.", "Das FritzMonitor-Telefon konnte nicht eingerichtet werden."},
    {"Invalid response from the FRITZ!Box.", "Ungültige Antwort von der FRITZ!Box."},
    {"Could not read the answer to the phone setup.",
     "Die Antwort beim Einrichten des Telefons konnte nicht gelesen werden."},
    {"The FRITZ!Box reported an error while setting up the phone.",
     "Die FRITZ!Box hat beim Einrichten des Telefons einen Fehler gemeldet."},
    {"The FRITZ!Box did not confirm the phone setup.",
     "Die FRITZ!Box hat das Einrichten des Telefons nicht bestätigt."},
    {"Verifying the phone...", "Das Telefon wird überprüft..."},
    {"The phone setup could not be verified.", "Das Einrichten des Telefons konnte nicht überprüft werden."},
    {"FritzMonitor phone created successfully!", "FritzMonitor-Telefon erfolgreich angelegt!"},

    // Dialing through the FRITZ!Box dial helper (shared)
    {"The FRITZ!Box rejected the username or password.",
     "Die FRITZ!Box hat Benutzername oder Kennwort abgelehnt."},
    {"This FRITZ!Box user is not allowed to use the phone functions.",
     "Dieser FRITZ!Box-Benutzer darf die Telefonie-Funktionen nicht nutzen."},
    {"The FRITZ!Box did not start the call. Check that the dial helper (Wählhilfe) is switched on.",
     "Die FRITZ!Box hat den Anruf nicht gestartet. Prüf bitte, ob die Wählhilfe eingeschaltet ist."},
    {"The FRITZ!Box does not know the phone to ring. Please pick it again.",
     "Die FRITZ!Box kennt das Telefon nicht, das klingeln soll. Wähl es bitte noch einmal aus."},
    {"This is not a phone number that can be dialed.", "Das ist keine wählbare Rufnummer."},
    {"The confirmation on the FRITZ!Box did not succeed.",
     "Die Bestätigung an der FRITZ!Box hat nicht geklappt."},
    {"Could not reach the FRITZ!Box.", "Die FRITZ!Box ist nicht erreichbar."},
    {"The FRITZ!Box refused the request.", "Die FRITZ!Box hat die Anfrage abgelehnt."},

    // Menu and status (Linux and macOS)
    {"FRITZ!Box: Checking...", "FRITZ!Box: Wird geprüft..."},
    {"FRITZ!Box: Detected (%1)", "FRITZ!Box: Gefunden (%1)"},
    {"FRITZ!Box: Not detected", "FRITZ!Box: Nicht gefunden"},
    {"SIP: Not registered", "SIP: Nicht angemeldet"},
    {"SIP: Not set up on this computer", "SIP: Auf diesem Computer nicht eingerichtet"},
    {"SIP: Keyring locked or not available", "SIP: Schlüsselbund gesperrt oder nicht verfügbar"},
    {"Log in to the FRITZ!Box once to set up FritzMonitor on this computer.",
     "Melde dich einmal an der FRITZ!Box an, um FritzMonitor auf diesem Computer einzurichten."},
    {"SIP: Registering...", "SIP: Wird angemeldet..."},
    {"SIP: Registered", "SIP: Angemeldet"},
    {"SIP: No response; retrying...", "SIP: Keine Antwort, neuer Versuch..."},
    {"SIP: Registration rejected", "SIP: Anmeldung abgelehnt"},
    {"SIP: No response; setup may be needed", "SIP: Keine Antwort, Einrichtung eventuell nötig"},
    {"SIP: Network error; retrying...", "SIP: Netzwerkfehler, neuer Versuch..."},
    {"SIP: Protocol error; retrying...", "SIP: Protokollfehler, neuer Versuch..."},
    {"Set Up FritzMonitor...", "FritzMonitor einrichten..."},
    {"Set Up FritzMonitor", "FritzMonitor einrichten"},
    {"FRITZ!Box username", "FRITZ!Box-Benutzername"},
    {"FRITZ!Box password", "FRITZ!Box-Kennwort"},
    {"Configure", "Einrichten"},
    {"Close", "Schließen"},
    {"Starting setup...", "Einrichtung wird gestartet..."},

    // "Dialing..." window (Linux and macOS)
    {"Dialing...", "Wählhilfe..."},
    {"Dialing", "Wählhilfe"},
    {"FritzMonitor can start calls through the FRITZ!Box dial helper: pick up the phone chosen here and the FRITZ!Box dials the number. Your FRITZ!Box login is kept in the system keyring.",
     "FritzMonitor kann Anrufe über die Wählhilfe der FRITZ!Box starten: Nimm das hier gewählte Telefon ab, dann wählt die FRITZ!Box die Nummer. Die FRITZ!Box-Anmeldung wird im Schlüsselbund des Systems gespeichert."},
    {"Phone for dialing", "Telefon für die Wählhilfe"},
    {"Load Phones", "Telefone laden"},
    {"Turn Off Dialing", "Wählhilfe ausschalten"},
    {"Save", "Speichern"},
    {"Cancel", "Abbrechen"},
    {"Loading...", "Wird geladen..."},
    {"Stored in the keyring", "Im Schlüsselbund gespeichert"},
    {"Could not use the keyring: %1", "Der Schlüsselbund konnte nicht verwendet werden: %1"},
    {"Enter your FRITZ!Box login and load the phones.",
     "Gib die FRITZ!Box-Anmeldedaten ein und lade die Telefone."},
    {"Loading the phones from the FRITZ!Box...", "Telefone werden von der FRITZ!Box geladen..."},
    {"The FRITZ!Box lists no phone that the dial helper can ring.",
     "Die FRITZ!Box nennt kein Telefon, das die Wählhilfe klingeln lassen kann."},
    {"The saved phone \"%1\" is no longer on the FRITZ!Box. Pick another one.",
     "Das gespeicherte Telefon „%1“ gibt es auf der FRITZ!Box nicht mehr. Wähl bitte ein anderes aus."},
    {"Dialing is on.", "Die Wählhilfe ist eingeschaltet."},
    {"Pick the phone for dialing, then save.", "Wähl das Telefon für die Wählhilfe aus und speichere dann."},
    {"Setting the phone on the FRITZ!Box...", "Telefon wird auf der FRITZ!Box eingestellt..."},
    {"Dialing is on. Calls go through \"%1\".",
     "Die Wählhilfe ist eingeschaltet. Anrufe laufen über „%1“."},
    {"Turn off dialing and remove the FRITZ!Box login from the keyring?",
     "Wählhilfe ausschalten und die FRITZ!Box-Anmeldung aus dem Schlüsselbund entfernen?"},
    {"Removing the login from the keyring...", "Anmeldung wird aus dem Schlüsselbund entfernt..."},
    {"Dialing is off. The FRITZ!Box login was removed from the keyring.",
     "Die Wählhilfe ist ausgeschaltet. Die FRITZ!Box-Anmeldung wurde aus dem Schlüsselbund entfernt."},

    // Calling: tel: links and Call... (Linux and macOS)
    {"Call...", "Anrufen..."},
    {"Call", "Anrufen"},
    {"Phone number", "Rufnummer"},
    {"Call %1 on \"%2\"?", "%1 über „%2“ anrufen?"},
    {"Starting the call...", "Anruf wird gestartet..."},
    {"\"%1\" is ringing. Pick it up and the FRITZ!Box dials %2.",
     "„%1“ klingelt. Nimm ab, dann wählt die FRITZ!Box %2."},
    {"Pick up \"%1\". The FRITZ!Box then dials %2.",
     "Nimm „%1“ ab, dann wählt die FRITZ!Box %2."},
    {"Hang Up", "Auflegen"},
    {"The call is connected. Hang up on your phone to end it.",
     "Das Gespräch läuft. Leg am Telefon auf, um es zu beenden."},
    {"The call has ended.", "Das Gespräch ist beendet."},
    {"Once the call is answered, hang up on your phone to end it.",
     "Sobald das Gespräch angenommen ist, leg am Telefon auf, um es zu beenden."},
    {"The call was hung up.", "Der Anruf wurde beendet."},
    {"Dialing is not set up yet. Set it up to call through the FRITZ!Box.",
     "Die Wählhilfe ist noch nicht eingerichtet. Richte sie ein, um über die FRITZ!Box anzurufen."},
    {"Set Up Dialing...", "Wählhilfe einrichten..."},
    {"Enter a phone number.", "Gib eine Rufnummer ein."},

    // Linux
    {"Contacts: from the Contacts app", "Kontakte: aus der App „Kontakte“"},
    {"Import Contacts (.vcf)...", "Kontakte importieren (.vcf)..."},
    {"Contacts", "Kontakte"},
    {"Replace Contacts (.vcf)...", "Kontakte ersetzen (.vcf)..."},
    {"Forget Imported Contacts...", "Importierte Kontakte entfernen..."},
    {"Send test notification", "Testbenachrichtigung senden"},
    {"Quit", "Beenden"},
    {"This is a test notification.", "Dies ist eine Testbenachrichtigung."},
    {"Enter your FRITZ!Box username and password to configure the FritzMonitor IP phone.",
     "Gib Benutzername und Kennwort der FRITZ!Box ein, um das FritzMonitor-IP-Telefon einzurichten."},
    {"SIP registration was rejected. Check or configure the FritzMonitor IP phone.",
     "Die SIP-Anmeldung wurde abgelehnt. Prüfe das FritzMonitor-IP-Telefon oder richte es neu ein."},
    {"The FRITZ!Box did not answer SIP registration. The FritzMonitor IP phone may need to be configured.",
     "Die FRITZ!Box hat auf die SIP-Anmeldung nicht geantwortet. Das FritzMonitor-IP-Telefon muss eventuell eingerichtet werden."},
    {"Enter your FRITZ!Box password.", "Gib das FRITZ!Box-Kennwort ein."},
    {"Enter your FRITZ!Box username and password.", "Gib Benutzername und Kennwort der FRITZ!Box ein."},
    {"Hide", "Ausblenden"},
    {"Could not open the contacts file: %1", "Die Kontaktdatei konnte nicht geöffnet werden: %1"},
    {"Could not read the contacts file: %1", "Die Kontaktdatei konnte nicht gelesen werden: %1"},
    {"The contacts file exceeds the 16 MiB import limit.",
     "Die Kontaktdatei ist größer als die Importgrenze von 16 MiB."},
    {"No contacts with a name and a supported phone number were found.",
     "Es wurden keine Kontakte mit Namen und unterstützter Rufnummer gefunden."},
    {"Could not create the FritzMonitor contacts storage directory.",
     "Der Speicherordner für FritzMonitor-Kontakte konnte nicht angelegt werden."},
    {"Could not save the private contacts copy: %1",
     "Die private Kopie der Kontakte konnte nicht gespeichert werden: %1"},
    {"The FritzMonitor data directory is unavailable.", "Der FritzMonitor-Datenordner ist nicht verfügbar."},
    {"vCard files (*.vcf *.VCF)", "vCard-Dateien (*.vcf *.VCF)"},
    {"Could Not Import Contacts", "Kontakte konnten nicht importiert werden"},
    {"Import Contacts", "Kontakte importieren"},
    {"Replace Contacts", "Kontakte ersetzen"},
    {"Forget Imported Contacts", "Importierte Kontakte entfernen"},
    {"Delete FritzMonitor's private contacts copy? The original export will not be deleted.",
     "Die private Kopie der Kontakte in FritzMonitor löschen? Die ursprüngliche Exportdatei bleibt erhalten."},
    {"Could Not Forget Contacts", "Kontakte konnten nicht entfernt werden"},
    {"Could not delete the private contacts copy: %1",
     "Die private Kopie der Kontakte konnte nicht gelöscht werden: %1"},

    // macOS
    {"Launch at Login", "Bei der Anmeldung öffnen"},
    {"Launch at Login (Needs Approval in Settings...)", "Bei der Anmeldung öffnen (Freigabe in Einstellungen nötig...)"},
    {"Quit FritzMonitor", "FritzMonitor beenden"},
    {"Check for Updates...", "Nach Updates suchen..."},
    {"Update to %1...", "Auf Version %1 aktualisieren..."},
    {"FritzMonitor %1 is available", "FritzMonitor %1 ist verfügbar"},
    {"Click to see what is new and install it.",
     "Klicke hier, um die Neuerungen zu sehen und das Update zu installieren."},
    {"SIP registration was rejected. Check or configure the IP phone.",
     "Die SIP-Anmeldung wurde abgelehnt. Prüfe das IP-Telefon oder richte es neu ein."},
    {"The FRITZ!Box did not answer SIP. The IP phone may need setup.",
     "Die FRITZ!Box antwortet nicht auf SIP. Das IP-Telefon muss eventuell eingerichtet werden."},
    {"Enter your FRITZ!Box username and password to configure FritzMonitor.",
     "Gib Benutzername und Kennwort der FRITZ!Box ein, um FritzMonitor einzurichten."},
    {"Username", "Benutzername"},
    {"Password", "Kennwort"},
    {"Please enter your username and password.", "Bitte gib Benutzername und Kennwort ein."},
    {"Setup failed. Please try again.", "Die Einrichtung ist fehlgeschlagen. Bitte versuch es noch einmal."},
    {"Could not change Launch at Login", "„Bei der Anmeldung öffnen“ konnte nicht geändert werden"},
    {"%1\n\nYou can add FritzMonitor manually in System Settings > General > Login Items.",
     "%1\n\nFritzMonitor lässt sich auch selbst unter Systemeinstellungen > Allgemein > Anmeldeobjekte hinzufügen."},
    {"Open Login Items", "Anmeldeobjekte öffnen"},
    {"Use FritzMonitor for Phone Links", "FritzMonitor für Telefonlinks verwenden"},
    {"Could not make FritzMonitor the app for phone links",
     "FritzMonitor konnte nicht als App für Telefonlinks festgelegt werden"},
    {"Could not give phone links back to FaceTime",
     "Telefonlinks konnten nicht wieder an FaceTime gegeben werden"},
    {"OK", "OK"},
};

const std::vector<Language>& languages()
{
    static const std::vector<Language> list = {
        {"en", nullptr},
        {"de", &german},
    };
    return list;
}

std::atomic<const Language*> active{nullptr};

const Language& english()
{
    return languages().front();
}

// "de-DE", "de_AT.UTF-8" and "DE" all become "de".
std::string primarySubtag(std::string_view tag)
{
    std::string result;
    for (const char c : tag)
    {
        if (!std::isalpha(static_cast<unsigned char>(c)))
            break;
        result += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return result;
}

const Language* find(std::string_view tag)
{
    const auto code = primarySubtag(tag);
    for (const auto& language : languages())
    {
        if (code == language.code)
            return &language;
    }
    return nullptr;
}
}

namespace Localization
{
const std::vector<std::string>& supportedLanguages()
{
    static const std::vector<std::string> codes = [] {
        std::vector<std::string> result;
        for (const auto& language : languages())
            result.emplace_back(language.code);
        return result;
    }();
    return codes;
}

std::string selectLanguage(const std::vector<std::string>& preferredLanguages)
{
    for (const auto& tag : preferredLanguages)
    {
        if (const auto* language = find(tag))
        {
            active.store(language);
            return language->code;
        }
    }
    active.store(&english());
    return english().code;
}

void setLanguage(std::string_view code)
{
    const auto* language = find(code);
    active.store(language ? language : &english());
}

std::string language()
{
    const auto* language = active.load();
    return language ? language->code : english().code;
}

const char* tr(const char* english)
{
    const auto* language = active.load();
    if (language == nullptr || language->catalog == nullptr || english == nullptr)
        return english;
    const auto entry = language->catalog->find(english);
    return entry == language->catalog->end() ? english : entry->second;
}

std::string format(std::string_view text, std::initializer_list<std::string_view> arguments)
{
    std::string result;
    result.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i)
    {
        if (text[i] == '%' && i + 1 < text.size() && text[i + 1] >= '1' && text[i + 1] <= '9')
        {
            const auto index = static_cast<std::size_t>(text[i + 1] - '1');
            if (index < arguments.size())
            {
                result += *(arguments.begin() + index);
                ++i;
                continue;
            }
        }
        result += text[i];
    }
    return result;
}
}
