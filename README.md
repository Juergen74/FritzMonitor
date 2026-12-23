# FritzMonitor

FritzMonitor shows a desktop notification when someone calls your landline
through a FRITZ!Box. It sits in the Linux system tray or the macOS menu bar,
shows the caller's name, and can start calls from phone links.

<img src="docs/images/incoming-call.png" width="480" alt="An incoming call and the FritzMonitor menu on the Cinnamon desktop">

## Features

- **Incoming calls** with the caller's name from your contacts: Apple Contacts
  on macOS, the [Contacts app](https://github.com/Juergen74/Contacts) or a
  vCard (`.vcf`) file on Linux.
- **Calls from phone links.** Click a `tel:` link or choose **Call...** in the
  menu, pick up your phone, and the FRITZ!Box dials.
- **Simple setup.** Log in to the FRITZ!Box once; FritzMonitor sets up
  everything else.
- **Works behind firewalls** such as ufw and firewalld with their default
  settings.
- **English and German**, following your system language.

## Requirements

- A FRITZ!Box with telephony, reachable as `fritz.box`, and a FRITZ!Box user
  who may change its settings.
- Linux Mint 22.3 or newer, or another distribution based on Ubuntu 24.04 with
  a system tray. FritzMonitor is tested on Cinnamon.
- Or macOS 13 Ventura or newer.

## Install

### Linux Mint and Ubuntu

Download the `.deb` from the
[releases page](https://github.com/Juergen74/FritzMonitor/releases) and install
it from the folder you saved it in:

```bash
sudo apt install ./fritzmonitor_1.0.0_amd64.deb
```

Open **FritzMonitor** from the menu. From then on it starts when you log in, and
new versions arrive through the Update Manager.

To uninstall, choose **Quit** in the tray menu, then run
`sudo apt purge fritzmonitor`.

### macOS

Download the app from the
[releases page](https://github.com/Juergen74/FritzMonitor/releases), move
`FritzMonitor.app` to `/Applications` and open it.

The app is not notarized by Apple, so macOS blocks it the first time. Go to
**System Settings > Privacy & Security** and choose **Open Anyway**.

FritzMonitor appears in the menu bar, not in the Dock. Allow notifications, and
allow Contacts access if you want caller names. Choose **Launch at Login** in
the menu to start it automatically.

FritzMonitor looks for a new version once a day and offers to install it. **Check
for Updates...** in the menu does so right away.

## Set up

1. The **Set Up FritzMonitor** window opens on the first start. Enter your
   FRITZ!Box password (and username, if it is not filled in) and choose
   **Configure**.
2. If the FRITZ!Box asks for a confirmation, follow the instructions in the
   window: press a button on the box, or dial the code shown.
3. When the menu shows **SIP: Registered**, call your landline to try it.

Do the same once on every other computer.

Setup adds an IP phone named **FritzMonitor** to the box, shared by all your
computers, and an empty phone book named **FritzMonitor**. Please keep that
phone book: it holds the phone's password for your other computers.

To choose which of your numbers FritzMonitor reports, edit the FritzMonitor
device in the FRITZ!Box under **Telephony > Telephony Devices**.

## Caller names

- **macOS:** names come from Apple Contacts.
- **Linux with the [Contacts app](https://github.com/Juergen74/Contacts):**
  names come from there without further setup. Clicking a call notification
  opens the contact.
- **Linux without it:** choose **Import Contacts (.vcf)** in the tray menu and
  pick a vCard export. FritzMonitor keeps its own copy, so import the file
  again after changes.

Numbers match however they are written: `030 …`, `+49 30 …` or `0049 30 …`. A
number that several contacts share shows all their names.

## Start calls

FritzMonitor uses the FRITZ!Box dial helper (Wählhilfe). The call runs on one
of your phones; the computer only starts it.

<img src="docs/images/call.png" width="360" alt="The call window with a contact's name and the phone to use">

1. Choose **Dialing...** in the menu, enter your FRITZ!Box login and choose
   **Load Phones**.
2. Pick the phone for dialing and choose **Save**. The box offers analog (FON),
   ISDN and DECT phones, but no IP phones such as FRITZ!App Fon.
3. Click a phone link, or choose **Call...** in the menu and type a number.
   Nothing is dialed until you choose **Call**.

A DECT phone rings first, and the box dials when you pick it up. An analog
phone does not ring; just pick it up. Once the other side has answered, hang up
on the phone.

**Phone links open another app?** On macOS, choose **Use FritzMonitor for Phone
Links** in the menu. On Linux, run:

```bash
xdg-mime default fritzmonitor.desktop x-scheme-handler/tel
```

**Optional:** dial `#96*5*` once on a phone connected to the FRITZ!Box to turn
on its call monitor. The call window then shows when the call is answered and
when it has ended. `#96*4*` turns it off again.

## Troubleshooting

**SIP: Registered, but no calls show up.** On Linux, choose **Send test
notification** in the tray menu. If nothing appears, allow notifications and
switch off Do Not Disturb. If it does appear, a strict firewall may be blocking
the FRITZ!Box. With ufw, allow it with your box's address:

```bash
sudo ufw allow proto udp from 192.168.178.1 port 5060 to any port 5062
```

**FRITZ!Box: Not detected.** The computer must be in the FRITZ!Box network and
able to find `fritz.box`. FritzMonitor keeps trying.

**Setup cannot reach the FRITZ!Box.** In the box, switch on **Heimnetz > Netzwerk
> Netzwerkeinstellungen > Zugriff für Anwendungen zulassen**.

**The user is not allowed to use the phone functions.** In the box under
**System > FRITZ!Box-Benutzer**, allow the user **FRITZ!Box Einstellungen**.

**SIP: Keyring locked or not available.** On Linux, unlock the login keyring in
**Passwords and Keys**, and install `gnome-keyring` if it is missing. On macOS,
open FritzMonitor again and choose **Always Allow**.

**The FRITZ!Box did not start the call.** Check that the dial helper is on under
**Telefonie > Anrufe > Wählhilfe**.

## Privacy

FritzMonitor talks only to your FRITZ!Box. The one exception is looking for new
versions: the Mac app and the Linux Update Manager fetch them from this project's
GitHub page, without sending anything about you or your calls.

- The phone's password is kept in the system keyring and in the FritzMonitor
  phone book on the box, where users who may change phone settings can read it.
- Your FRITZ!Box login is stored only if you set up **Dialing...**, and only in
  the system keyring. **Turn Off Dialing** removes it.
- An imported vCard copy stays in `~/.local/share/FritzMonitor/`. Apple Contacts
  and the Contacts app are only read.

## Development

FritzMonitor is written in C++20 with CMake: the shared core in `src/core`, the
Qt 6 tray app in `src/linux` and the AppKit menu bar app in `src/macos`.

- [Build for Linux](debian/README) and [notes on the Linux app](src/linux/README.md)
- [Build for macOS](src/macos/README.md)
- [Updates and releases](updates/README.md)

**How it works:** FritzMonitor registers with the box as an IP phone over SIP
(UDP port 5062 to port 5060 on the box) and shows a notification when that phone
rings. It never answers, so your other phones ring as usual. Setup and dialing
use the box's [TR-064 interface](https://fritz.com/schnittstellen/) on port
49000.

## License

[MIT](LICENSE). FritzMonitor includes [pugixml](https://pugixml.org/) by Arseny
Kapoulkine, and the Mac app includes [Sparkle](https://sparkle-project.org/), both
also under the MIT License.

FRITZ!Box is a trademark of FRITZ! GmbH (formerly AVM). FritzMonitor is an
independent project, not affiliated with or endorsed by it.
