# Linux tray app

Notes for working on the Qt 6 app. For building, see
[debian/README](../../debian/README).

## Tray icon

On Cinnamon the app waits up to 10 seconds for the symbolic tray host, then
uses Mint's phone icon (`xapp-symbolic-icons`) or its own symbolic icon, so the
panel theme colors it. Other desktops and unpackaged builds get the bundled
white SVG.

## When setup opens

Setup opens by itself when the keyring has no phone password, when the FRITZ!Box
rejects the registration, or when it ignores two registrations but its login
page answers. Other errors are retried without opening setup. A locked keyring
asks once to be unlocked.

## Where data is kept

| Data | Place |
| --- | --- |
| Phone password | keyring item "FritzMonitor: phone password" |
| FRITZ!Box login for dialing | keyring item "FritzMonitor: FRITZ!Box login" |
| Phone for dialing | `~/.config/FritzMonitor/FritzMonitor.ini` |
| Imported contacts | `~/.local/share/FritzMonitor/contacts.vcf` (up to 16 MiB) |

## D-Bus

One FritzMonitor runs per session. It owns `io.github.juergen74.FritzMonitor`
(object `/io/github/juergen74/FritzMonitor`, interface
`io.github.juergen74.FritzMonitor1`). A second start, such as
`FritzMonitor tel:+49301234567`, passes its number to `Dial(s)` and quits. `Dial`
only opens the call window, so no program can place a call without a click.

Caller names come from `contactsd`, the Contacts app's session bus service. All
numbers are loaded at start and after every change, so names are ready before
the phone rings. While the service is available, the imported vCard is not used.
