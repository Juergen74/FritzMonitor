// CredentialStore on the freedesktop Secret Service through libsecret.
// On Linux Mint, GNOME Keyring provides the service and unlocks the login
// keyring when the user logs in.

#include "CredentialStore.h"

#include <libsecret/secret.h>

#include <string_view>

namespace
{
// The item's label in Seahorse ("Passwords and Keys") and its attributes.
constexpr char ITEM_LABEL[] = "FritzMonitor: FRITZ!Box login";
constexpr char USERNAME_ATTRIBUTE[] = "username";

const SecretSchema* schema()
{
    static const SecretSchema value = {
        "io.github.juergen74.FritzMonitor.BoxLogin",
        SECRET_SCHEMA_NONE,
        {
            {USERNAME_ATTRIBUTE, SECRET_SCHEMA_ATTRIBUTE_STRING},
            {nullptr, SECRET_SCHEMA_ATTRIBUTE_STRING},
        },
        0, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
    };
    return &value;
}

// The phone password is an item of its own, so turning dialing off (which
// removes every BoxLogin item) leaves it alone.
constexpr char PHONE_ITEM_LABEL[] = "FritzMonitor: phone password";

const SecretSchema* phoneSchema()
{
    static const SecretSchema value = {
        "io.github.juergen74.FritzMonitor.PhonePassword",
        SECRET_SCHEMA_NONE,
        {
            {nullptr, SECRET_SCHEMA_ATTRIBUTE_STRING},
        },
        0, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
    };
    return &value;
}

// Takes ownership of a GError and turns it into a status.
CredentialStore::Status fail(GError* error, std::string* detail)
{
    if (detail)
        *detail = error && error->message ? error->message : "unknown keyring error";
    if (error)
        g_error_free(error);
    return CredentialStore::Status::Failed;
}

// Every stored FritzMonitor login, unlocking the keyring if needed.
// Returns nullptr with error set on failure; the list may be empty.
GList* search(bool loadSecrets, GError** error)
{
    const auto flags = static_cast<SecretSearchFlags>(
        SECRET_SEARCH_ALL | SECRET_SEARCH_UNLOCK | (loadSecrets ? SECRET_SEARCH_LOAD_SECRETS : 0));
    return secret_password_search_sync(schema(), flags, nullptr, error, nullptr);
}

std::string usernameOf(SecretRetrievable* item)
{
    GHashTable* attributes = secret_retrievable_get_attributes(item);
    std::string username;
    if (attributes)
    {
        if (const auto* value = static_cast<const char*>(g_hash_table_lookup(attributes, USERNAME_ATTRIBUTE)))
            username = value;
        g_hash_table_unref(attributes);
    }
    return username;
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

    // Stores (or replaces) the item for this user name first, so a failure
    // leaves the previous login in place.
    GError* error = nullptr;
    if (!secret_password_store_sync(schema(), SECRET_COLLECTION_DEFAULT, ITEM_LABEL,
                                    login.password.c_str(), nullptr, &error,
                                    USERNAME_ATTRIBUTE, login.username.c_str(), nullptr))
        return fail(error, detail);

    // Then drops logins stored for other user names: there is only one.
    GList* items = search(false, &error);
    if (error)
        return fail(error, detail);
    Status status = Status::Ok;
    for (GList* entry = items; entry; entry = entry->next)
    {
        const std::string username = usernameOf(SECRET_RETRIEVABLE(entry->data));
        if (username == login.username)
            continue;
        GError* clearError = nullptr;
        secret_password_clear_sync(schema(), nullptr, &clearError,
                                   USERNAME_ATTRIBUTE, username.c_str(), nullptr);
        if (clearError)
            status = fail(clearError, detail);
    }
    g_list_free_full(items, g_object_unref);
    return status;
}

LoadResult load()
{
    LoadResult result;
    GError* error = nullptr;
    GList* items = search(true, &error);
    if (error)
    {
        result.status = fail(error, &result.detail);
        return result;
    }
    if (!items)
    {
        result.status = Status::NotFound;
        return result;
    }

    auto* item = SECRET_RETRIEVABLE(items->data);
    result.login.username = usernameOf(item);
    if (SecretValue* secret = secret_retrievable_retrieve_secret_sync(item, nullptr, &error))
    {
        if (const char* text = secret_value_get_text(secret))
            result.login.password = text;
        secret_value_unref(secret);
    }
    g_list_free_full(items, g_object_unref);

    if (error)
    {
        result.status = fail(error, &result.detail);
        result.login = {};
    }
    else if (result.login.username.empty() || result.login.password.empty())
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
    // No attributes: every item of FritzMonitor's schema.
    GError* error = nullptr;
    secret_password_clear_sync(schema(), nullptr, &error, nullptr);
    if (error)
        return fail(error, detail);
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
    GError* error = nullptr;
    if (!secret_password_store_sync(phoneSchema(), SECRET_COLLECTION_DEFAULT, PHONE_ITEM_LABEL,
                                    password.c_str(), nullptr, &error, nullptr))
        return fail(error, detail);
    return Status::Ok;
}

PhonePassword loadPhonePassword(bool mayAsk)
{
    PhonePassword result;
    GError* error = nullptr;
    const auto flags = static_cast<SecretSearchFlags>(
        SECRET_SEARCH_LOAD_SECRETS | (mayAsk ? SECRET_SEARCH_UNLOCK : 0));
    GList* items = secret_password_search_sync(phoneSchema(), flags, nullptr, &error, nullptr);
    if (error)
    {
        result.status = fail(error, &result.detail);
        return result;
    }
    if (!items)
        return result;

    SecretValue* secret = secret_retrievable_retrieve_secret_sync(
        SECRET_RETRIEVABLE(items->data), nullptr, &error);
    if (secret)
    {
        if (const char* text = secret_value_get_text(secret))
            result.password = text;
        secret_value_unref(secret);
    }
    g_list_free_full(items, g_object_unref);

    if (error)
        result.status = fail(error, &result.detail);
    else if (result.password.empty())
    {
        // The item is there, but its secret is not readable.
        result.status = Status::Failed;
        result.detail = "the keyring is locked";
    }
    else
        result.status = Status::Ok;
    return result;
}
}
