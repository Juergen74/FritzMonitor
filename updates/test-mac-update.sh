#!/usr/bin/env bash
# Lets a real FritzMonitor.app update itself, on a Mac. Two copies of the app get a
# throwaway key and an update list on localhost: an installed one that says it is
# version 0.0.1 and an update, 9.9.9. The installed copy has to replace itself, and has
# to refuse the same update with a wrong signature.
#
# Usage: updates/test-mac-update.sh FritzMonitor.app
#
# For GitHub's Macs: it opens FritzMonitor and changes its settings, so do not run it
# on a Mac where you use the app. Needs Homebrew's openssl@3.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
source_app="${1:?usage: test-mac-update.sh FritzMonitor.app}"
bundle_id=com.jonny.FritzMonitor
port=18437
PATH="$(brew --prefix openssl@3)/bin:$PATH"  # the Mac's own openssl lacks Ed25519

work="$(mktemp -d)"
server=""
cleanup() {
    pkill -x FritzMonitor || true
    [ -z "$server" ] || kill "$server" || true
    rm -rf "$work"
}
trap cleanup EXIT
mkdir "$work/site" "$work/update" "$work/installed"

openssl genpkey -algorithm ed25519 -out "$work/key.pem"
MAC_UPDATE_KEY="$(openssl pkey -in "$work/key.pem" -outform DER | tail -c 32 | base64)"
export MAC_UPDATE_KEY
openssl pkey -in "$work/key.pem" -pubout -outform DER | tail -c 32 | base64 > "$work/public-key.txt"

make_copy() {  # make_copy VERSION FOLDER
    local plist="$2/FritzMonitor.app/Contents/Info.plist"
    rm -rf "$2/FritzMonitor.app"
    ditto "$source_app" "$2/FritzMonitor.app"
    plutil -replace CFBundleVersion -string "$1" "$plist"
    plutil -replace CFBundleShortVersionString -string "$1" "$plist"
    plutil -replace SUPublicEDKey -string "$(cat "$work/public-key.txt")" "$plist"
    plutil -replace SUFeedURL -string "http://localhost:$port/appcast.xml" "$plist"
    plutil -replace NSAppTransportSecurity -json '{"NSAllowsLocalNetworking": true}' "$plist"
    codesign --force --sign - "$2/FritzMonitor.app"
}
installed_version() {
    /usr/libexec/PlistBuddy -c 'Print :CFBundleVersion' \
        "$work/installed/FritzMonitor.app/Contents/Info.plist" 2>/dev/null || true
}
wait_for() {  # wait_for SECONDS COMMAND...
    local seconds="$1"
    shift
    for _ in $(seq "$seconds"); do
        if "$@"; then return 0; fi
        sleep 1
    done
    return 1
}
downloaded() { grep -q '"GET /update.zip' "$work/server.log"; }
updated() { [ "$(installed_version)" = 9.9.9 ]; }

run_update() {  # opens version 0.0.1, lets it fetch the update, and quits it
    : > "$work/server.log"
    make_copy 0.0.1 "$work/installed"
    # Install without asking, and check right away.
    defaults write "$bundle_id" SUAutomaticallyUpdate -bool YES
    defaults delete "$bundle_id" SULastCheckTime 2>/dev/null || true
    open "$work/installed/FritzMonitor.app"
    if ! wait_for 60 downloaded; then
        cat "$work/server.log"
        echo "FritzMonitor did not download the update" >&2
        exit 1
    fi
    sleep 10  # unpack and check it; it is installed when the app quits
    pkill -x FritzMonitor
}

make_copy 9.9.9 "$work/update"
ditto -c -k --sequesterRsrc --keepParent "$work/update/FritzMonitor.app" "$work/site/update.zip"
python3 "$here/make-appcast.py" --zip "$work/site/update.zip" \
    --url "http://localhost:$port/update.zip" --repo-url "http://localhost:$port" \
    --public-key "$work/public-key.txt" --changelog "$here/../CHANGELOG.md" \
    --output "$work/good.xml"
python3 - "$work/good.xml" "$work/bad.xml" <<'PYTHON'
import re, sys
text = open(sys.argv[1]).read()
swap = lambda match: match.group(1) + ("B" if match.group(2) == "A" else "A")
open(sys.argv[2], "w").write(re.sub(r'(edSignature=")(.)', swap, text))
PYTHON
python3 -u -m http.server --bind 127.0.0.1 --directory "$work/site" "$port" \
    > /dev/null 2>> "$work/server.log" &
server=$!

echo "== An update with a wrong signature"
cp "$work/bad.xml" "$work/site/appcast.xml"
run_update
if wait_for 10 updated; then
    echo "FritzMonitor installed an update with a wrong signature" >&2
    exit 1
fi
echo "Refused; still version $(installed_version)"

echo "== A correctly signed update"
cp "$work/good.xml" "$work/site/appcast.xml"
run_update
if ! wait_for 60 updated; then
    echo "FritzMonitor is still version $(installed_version)" >&2
    exit 1
fi
codesign --verify --deep --strict "$work/installed/FritzMonitor.app"
echo "Updated itself to version $(installed_version)"
