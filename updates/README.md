# Updates and releases

Installed copies of FritzMonitor get new versions from
<https://juergen74.github.io/FritzMonitor/>, a site that GitHub Pages serves from this
repository. It holds a download page, an APT repository and the Mac app's update list.

- **Linux.** Installing the .deb adds the APT repository
  (`/etc/apt/sources.list.d/fritzmonitor.list`), so new versions come through the Update
  Manager. An updated FritzMonitor runs from the next login, or after quitting and
  opening it. `apt purge fritzmonitor` removes the entry; a plain remove keeps it, and so
  does turning it off in Software Sources.
- **Mac.** The app looks for a new version once a day with
  [Sparkle](https://sparkle-project.org/) and announces it with a notification and in its
  menu. After a click on **Install** it replaces itself and restarts. It has to be in
  `/Applications`: macOS runs a copy opened from Downloads from a read-only place.

Both check a signature against a public key that the installed app already contains, so
nobody can slip in an update without the secret keys.

## Publish a release

1. Set the version in `CMakeLists.txt` and add its section to `CHANGELOG.md`. The Mac app
   shows that section to users. Merge this to `main`.
2. Push the tag `v<version>`, for example `v1.0.0`.

GitHub Actions does the rest: **Release** builds and tests both packages and attaches them
to a GitHub release; **Update site** then publishes them, and installed copies find them
within a day. To publish the site again, run **Update site** by hand on `main`.

A version must be higher than the installed one to count as an update.

## One-time setup

1. **Make the repository public** (Settings > General > Danger Zone > Change visibility).
   Pages on a free account and downloads for other people need it.
2. **Create the signing keys** on a Linux computer, in this checkout:

   ```sh
   updates/new-signing-keys.sh ~/fritzmonitor-update-keys
   ```

   Commit the two public keys it writes to `updates/keys/`. Put the content of each file
   in `~/fritzmonitor-update-keys` into a repository secret with the file's name,
   `APT_SIGNING_KEY` and `MAC_UPDATE_KEY` (Settings > Secrets and variables > Actions).
   Keep a backup in a password manager, then delete the folder. If a key is lost, every
   user has to install a new version by hand once.
3. **Turn on Pages:** Settings > Pages > Build and deployment > Source: **GitHub Actions**.

Do this before the first release: packages built without the public keys never look for
updates, so the Release workflow refuses a tag until they are there.

## What the missing Apple signature means

The Mac app is ad-hoc signed, not signed with an Apple Developer ID. Updates work without
one, but to macOS every version is a different app:

- The first download has to be allowed under **System Settings > Privacy & Security >
  Open Anyway**. Updates that the app installs itself do not need this.
- After an update, macOS can ask again for access to Contacts and to the keychain, and
  **Launch at Login** may need switching on again.

Signing with a Developer ID (Apple Developer Program, paid yearly) solves this, and
Sparkle accepts the switch as long as the update key stays the same.

## Tests

- `updates/test-site.sh DEB` builds the site with throwaway keys and lets apt update from it.
- `updates/test-mac-update.sh APP` lets the real app update itself, on GitHub's Macs.
