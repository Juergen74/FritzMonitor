// CredentialStore in the macOS login keychain (Security framework).
//
// Uses the file-based login keychain, not the data protection keychain: the
// latter needs a keychain-access-groups entitlement, which an ad-hoc signed
// app does not have. The item appears in Keychain Access as
// "FritzMonitor: FRITZ!Box login". After a rebuild with a new ad-hoc
// signature, macOS may ask once whether FritzMonitor may use it.

#include "CredentialStore.h"

#include <CoreFoundation/CoreFoundation.h>
#include <Security/Security.h>

#include <string>

namespace
{
constexpr char SERVICE[] = "FritzMonitor: FRITZ!Box login";

// The phone password is an item of its own, so turning dialing off leaves it
// alone.
constexpr char PHONE_SERVICE[] = "FritzMonitor: phone password";
constexpr char PHONE_ACCOUNT[] = "FritzMonitor";

// Owns a Core Foundation object.
template <typename T>
class CfRef
{
public:
    explicit CfRef(T value = nullptr) : value(value) {}
    ~CfRef()
    {
        if (value)
            CFRelease(value);
    }
    CfRef(const CfRef&) = delete;
    CfRef& operator=(const CfRef&) = delete;
    T get() const { return value; }
    T* out() { return &value; }

private:
    T value;
};

CFStringRef makeString(const std::string& text)
{
    return CFStringCreateWithBytes(kCFAllocatorDefault, reinterpret_cast<const UInt8*>(text.data()),
                                   static_cast<CFIndex>(text.size()), kCFStringEncodingUTF8, false);
}

std::string toString(CFStringRef text)
{
    if (!text)
        return {};
    const CFIndex length = CFStringGetLength(text);
    const CFIndex size = CFStringGetMaximumSizeForEncoding(length, kCFStringEncodingUTF8) + 1;
    std::string result(static_cast<std::size_t>(size), '\0');
    if (!CFStringGetCString(text, result.data(), size, kCFStringEncodingUTF8))
        return {};
    result.resize(std::char_traits<char>::length(result.c_str()));
    return result;
}

std::string describe(OSStatus status)
{
    CfRef<CFStringRef> message(SecCopyErrorMessageString(status, nullptr));
    std::string text = toString(message.get());
    if (text.empty())
        text = "keychain error";
    return text + " (" + std::to_string(status) + ")";
}

// A query for FritzMonitor's generic password items.
CFMutableDictionaryRef baseQuery(CFStringRef service)
{
    CFMutableDictionaryRef query = CFDictionaryCreateMutable(
        kCFAllocatorDefault, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFDictionarySetValue(query, kSecClass, kSecClassGenericPassword);
    CFDictionarySetValue(query, kSecAttrService, service);
    return query;
}

CredentialStore::Status fail(OSStatus status, std::string* detail)
{
    if (detail)
        *detail = describe(status);
    return CredentialStore::Status::Failed;
}
}

namespace CredentialStore
{
Status save(const Login& login, std::string* detail)
{
    if (login.username.empty() || login.password.empty())
    {
        if (detail)
            *detail = "empty username or password";
        return Status::Failed;
    }

    CfRef<CFStringRef> service(makeString(SERVICE));
    CfRef<CFStringRef> account(makeString(login.username));
    CfRef<CFDataRef> password(CFDataCreate(kCFAllocatorDefault,
                                           reinterpret_cast<const UInt8*>(login.password.data()),
                                           static_cast<CFIndex>(login.password.size())));
    if (!service.get() || !account.get() || !password.get())
    {
        if (detail)
            *detail = "could not prepare the keychain item";
        return Status::Failed;
    }

    // Update the item for this user name if there is one, so its access
    // settings stay; otherwise add it.
    CfRef<CFMutableDictionaryRef> query(baseQuery(service.get()));
    CFDictionarySetValue(query.get(), kSecAttrAccount, account.get());
    CfRef<CFMutableDictionaryRef> changes(CFDictionaryCreateMutable(
        kCFAllocatorDefault, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks));
    CFDictionarySetValue(changes.get(), kSecValueData, password.get());

    OSStatus status = SecItemUpdate(query.get(), changes.get());
    if (status == errSecItemNotFound)
    {
        CfRef<CFMutableDictionaryRef> item(baseQuery(service.get()));
        CFDictionarySetValue(item.get(), kSecAttrAccount, account.get());
        CFDictionarySetValue(item.get(), kSecAttrLabel, service.get());
        CFDictionarySetValue(item.get(), kSecValueData, password.get());
        status = SecItemAdd(item.get(), nullptr);
    }
    if (status != errSecSuccess)
        return fail(status, detail);

    // Drop logins stored for other user names: there is only one.
    CfRef<CFMutableDictionaryRef> all(baseQuery(service.get()));
    CFDictionarySetValue(all.get(), kSecMatchLimit, kSecMatchLimitAll);
    CFDictionarySetValue(all.get(), kSecReturnAttributes, kCFBooleanTrue);
    CfRef<CFTypeRef> found;
    status = SecItemCopyMatching(all.get(), found.out());
    if (status != errSecSuccess || !found.get() || CFGetTypeID(found.get()) != CFArrayGetTypeID())
        return Status::Ok;

    Status result = Status::Ok;
    const auto items = static_cast<CFArrayRef>(found.get());
    for (CFIndex i = 0; i < CFArrayGetCount(items); ++i)
    {
        const auto attributes = static_cast<CFDictionaryRef>(CFArrayGetValueAtIndex(items, i));
        const auto other = static_cast<CFStringRef>(CFDictionaryGetValue(attributes, kSecAttrAccount));
        if (!other || CFStringCompare(other, account.get(), 0) == kCFCompareEqualTo)
            continue;
        CfRef<CFMutableDictionaryRef> stale(baseQuery(service.get()));
        CFDictionarySetValue(stale.get(), kSecAttrAccount, other);
        const OSStatus deleted = SecItemDelete(stale.get());
        if (deleted != errSecSuccess && deleted != errSecItemNotFound)
            result = fail(deleted, detail);
    }
    return result;
}

LoadResult load()
{
    LoadResult result;
    CfRef<CFStringRef> service(makeString(SERVICE));
    CfRef<CFMutableDictionaryRef> query(baseQuery(service.get()));
    CFDictionarySetValue(query.get(), kSecMatchLimit, kSecMatchLimitOne);
    CFDictionarySetValue(query.get(), kSecReturnAttributes, kCFBooleanTrue);
    CFDictionarySetValue(query.get(), kSecReturnData, kCFBooleanTrue);

    CfRef<CFTypeRef> found;
    const OSStatus status = SecItemCopyMatching(query.get(), found.out());
    if (status == errSecItemNotFound)
    {
        result.status = Status::NotFound;
        return result;
    }
    if (status != errSecSuccess || !found.get() || CFGetTypeID(found.get()) != CFDictionaryGetTypeID())
    {
        result.status = fail(status == errSecSuccess ? errSecInternalError : status, &result.detail);
        return result;
    }

    const auto attributes = static_cast<CFDictionaryRef>(found.get());
    const auto account = static_cast<CFStringRef>(CFDictionaryGetValue(attributes, kSecAttrAccount));
    const auto data = static_cast<CFDataRef>(CFDictionaryGetValue(attributes, kSecValueData));
    if (account && CFGetTypeID(account) == CFStringGetTypeID())
        result.login.username = toString(account);
    if (data && CFGetTypeID(data) == CFDataGetTypeID())
        result.login.password.assign(reinterpret_cast<const char*>(CFDataGetBytePtr(data)),
                                     static_cast<std::size_t>(CFDataGetLength(data)));

    if (result.login.username.empty() || result.login.password.empty())
    {
        result.status = Status::NotFound;
        result.login = {};
    }
    else
    {
        result.status = Status::Ok;
    }
    return result;
}

Status remove(std::string* detail)
{
    CfRef<CFStringRef> service(makeString(SERVICE));
    CfRef<CFMutableDictionaryRef> query(baseQuery(service.get()));
    // SecItemDelete removes every matching item on macOS.
    const OSStatus status = SecItemDelete(query.get());
    if (status != errSecSuccess && status != errSecItemNotFound)
        return fail(status, detail);
    return Status::Ok;
}

Status savePhonePassword(const std::string& password, std::string* detail)
{
    if (password.empty())
    {
        if (detail)
            *detail = "empty phone password";
        return Status::Failed;
    }

    CfRef<CFStringRef> service(makeString(PHONE_SERVICE));
    CfRef<CFStringRef> account(makeString(PHONE_ACCOUNT));
    CfRef<CFDataRef> data(CFDataCreate(kCFAllocatorDefault,
                                       reinterpret_cast<const UInt8*>(password.data()),
                                       static_cast<CFIndex>(password.size())));
    if (!service.get() || !account.get() || !data.get())
    {
        if (detail)
            *detail = "could not prepare the keychain item";
        return Status::Failed;
    }

    CfRef<CFMutableDictionaryRef> query(baseQuery(service.get()));
    CFDictionarySetValue(query.get(), kSecAttrAccount, account.get());
    CfRef<CFMutableDictionaryRef> changes(CFDictionaryCreateMutable(
        kCFAllocatorDefault, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks));
    CFDictionarySetValue(changes.get(), kSecValueData, data.get());

    OSStatus status = SecItemUpdate(query.get(), changes.get());
    if (status == errSecItemNotFound)
    {
        CFDictionarySetValue(query.get(), kSecAttrLabel, service.get());
        CFDictionarySetValue(query.get(), kSecValueData, data.get());
        status = SecItemAdd(query.get(), nullptr);
    }
    return status == errSecSuccess ? Status::Ok : fail(status, detail);
}

PhonePassword loadPhonePassword(bool mayAsk)
{
    PhonePassword result;
    if (!mayAsk)
    {
        // The login keychain has no reliable way to look without asking.
        result.status = Status::Failed;
        result.detail = "access to the keychain was not allowed";
        return result;
    }

    CfRef<CFStringRef> service(makeString(PHONE_SERVICE));
    CfRef<CFMutableDictionaryRef> query(baseQuery(service.get()));
    CFDictionarySetValue(query.get(), kSecMatchLimit, kSecMatchLimitOne);
    CFDictionarySetValue(query.get(), kSecReturnData, kCFBooleanTrue);

    CfRef<CFTypeRef> found;
    const OSStatus status = SecItemCopyMatching(query.get(), found.out());
    if (status == errSecItemNotFound)
        return result;
    if (status != errSecSuccess || !found.get() || CFGetTypeID(found.get()) != CFDataGetTypeID())
    {
        result.status = fail(status == errSecSuccess ? errSecInternalError : status, &result.detail);
        return result;
    }

    const auto data = static_cast<CFDataRef>(found.get());
    result.password.assign(reinterpret_cast<const char*>(CFDataGetBytePtr(data)),
                           static_cast<std::size_t>(CFDataGetLength(data)));
    result.status = result.password.empty() ? Status::NotFound : Status::Ok;
    return result;
}
}
