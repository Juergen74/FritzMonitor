#!/usr/bin/env bash
# Checks build-site.sh end to end with throwaway keys: builds the site, serves it on
# localhost, and lets apt (with its own config, no root needed) fetch it, verify the
# signature, find the newest version and download it. A site signed with other keys
# must be refused. Also checks the signature in the Mac update list with openssl.
#
# Usage: updates/test-site.sh DEB [MAC_ZIP]
#
# Without MAC_ZIP a stand-in is used that has just the Info.plist. How the real app
# updates itself is tested on a Mac by test-mac-update.sh.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# shellcheck source=site.conf
. "$here/site.conf"
deb="${1:?usage: test-site.sh DEB [MAC_ZIP]}"
version="$(dpkg-deb -f "$deb" Version)"

work="$(mktemp -d)"
server=""
cleanup() { [ -z "$server" ] || kill "$server" 2>/dev/null || true; rm -rf "$work"; }
trap cleanup EXIT
fail() { echo "$*" >&2; exit 1; }

for name in good other; do
    UPDATE_KEYS_DIR="$work/$name" "$here/new-signing-keys.sh" "$work/$name-secret" > /dev/null
done
mkdir "$work/releases"
cp "$deb" "$work/releases/"
# An older package too: apt has to offer the newer one.
dpkg-deb --raw-extract "$deb" "$work/old"
sed -i 's/^Version: .*/Version: 0.0.1/' "$work/old/DEBIAN/control"
dpkg-deb --root-owner-group --build "$work/old" "$work/releases/fritzmonitor_0.0.1_$APT_ARCH.deb" > /dev/null

if [ $# -gt 1 ]; then
    cp "$2" "$work/releases/"
else
    PUBLIC_KEY="$(cat "$work/good/mac-update-key.txt")" VERSION="$version" ZIP_DIR="$work/releases" \
        python3 - <<'PYTHON'
import os, plistlib, zipfile
version = os.environ["VERSION"]
info = {"CFBundleVersion": version, "CFBundleShortVersionString": version,
        "LSMinimumSystemVersion": "13.0", "SUPublicEDKey": os.environ["PUBLIC_KEY"]}
with zipfile.ZipFile(f"{os.environ['ZIP_DIR']}/FritzMonitor-{version}-macos.zip", "w") as archive:
    archive.writestr("FritzMonitor.app/Contents/Info.plist", plistlib.dumps(info))
PYTHON
fi

build() {  # build SECRETS OUTPUT: always checked against the "good" public keys
    APT_SIGNING_KEY="$(cat "$work/$1-secret/APT_SIGNING_KEY")" \
        MAC_UPDATE_KEY="$(cat "$work/$1-secret/MAC_UPDATE_KEY")" \
        UPDATE_KEYS_DIR="$work/good" "$here/build-site.sh" "$work/releases" "$2"
}
build good "$work/site"
if build other "$work/wrong" > /dev/null 2>&1; then
    fail "build-site.sh signed with a key that the apps do not know"
fi
if grep -q '@[A-Z_]*@' "$work/site/index.html"; then
    fail "index.html has unreplaced placeholders"
fi
test "$(dpkg-deb -f "$work/site/fritzmonitor_latest_$APT_ARCH.deb" Version)" = "$version"

echo "== Mac update list"
SITE="$work/site" KEY_FILE="$work/good/mac-update-key.txt" python3 - <<'PYTHON'
import base64, os, subprocess, tempfile
import xml.etree.ElementTree as ET
site = os.environ["SITE"]
item = ET.parse(f"{site}/appcast.xml").find("channel/item")
enclosure = item.find("enclosure")
archive = f"{site}/mac/{enclosure.get('url').rsplit('/', 1)[1]}"
assert int(enclosure.get("length")) == os.path.getsize(archive)
namespace = "{http://www.andymatuschak.org/xml-namespaces/sparkle}"
with tempfile.TemporaryDirectory() as folder:
    key, signature = f"{folder}/key.der", f"{folder}/signature"
    raw = base64.b64decode(open(os.environ["KEY_FILE"]).read())
    open(key, "wb").write(bytes.fromhex("302a300506032b6570032100") + raw)
    open(signature, "wb").write(base64.b64decode(enclosure.get(namespace + "edSignature")))
    subprocess.run(["openssl", "pkeyutl", "-verify", "-rawin", "-pubin", "-keyform", "DER",
                    "-inkey", key, "-sigfile", signature, "-in", archive], check=True)
print("Offers version", item.find(namespace + "version").text)
PYTHON

echo "== APT repository"
port=$((20000 + RANDOM % 20000))
python3 -m http.server --bind 127.0.0.1 --directory "$work/site" "$port" > /dev/null 2>&1 &
server=$!
for _ in $(seq 50); do
    curl -sf --noproxy '*' "http://127.0.0.1:$port/" > /dev/null && break
    sleep 0.1
done

apt_run() {  # apt_run KEYRING COMMAND...: apt with a private state folder
    local root command="$2"
    root="$work/apt-$(basename "$(dirname "$1")")"
    mkdir -p "$root/lists/partial" "$root/cache/archives/partial" "$root/etc/sources.list.d" "$root/etc/preferences.d"
    : > "$root/status"
    echo "deb [arch=$APT_ARCH signed-by=$1] http://127.0.0.1:$port $APT_SUITE $APT_COMPONENT" \
        > "$root/etc/sources.list"
    shift 2
    "$command" -o Dir::Etc="$root/etc" -o Dir::Etc::sourcelist="$root/etc/sources.list" \
        -o Dir::Etc::sourceparts="$root/etc/sources.list.d" -o Dir::Etc::Trusted=/dev/null \
        -o Dir::Etc::TrustedParts="$root/etc/trusted.gpg.d" -o Dir::State::Lists="$root/lists" \
        -o Dir::State::status="$root/status" -o Dir::Cache="$root/cache" \
        -o Acquire::http::Proxy=DIRECT -o APT::Sandbox::User="$(id -un)" -o Debug::NoLocking=1 \
        "$@"
}
keyring=fritzmonitor-archive-keyring.gpg
chmod -R go+rX "$work"
apt_run "$work/good/$keyring" apt-get -q update 2>&1 | tee "$work/update.log"
if grep -qE '^(W|E):' "$work/update.log"; then
    fail "apt update reported problems"
fi
candidate="$(apt_run "$work/good/$keyring" apt-cache policy fritzmonitor | awk '/Candidate:/ {print $2}')"
test "$candidate" = "$version" || fail "apt offers $candidate instead of $version"
(cd "$work" && apt_run "$work/good/$keyring" apt-get -q download fritzmonitor)
apt_run "$work/other/$keyring" apt-get -q update > "$work/bad.log" 2>&1 || true
if ! grep -qE "NO_PUBKEY|not signed|BADSIG" "$work/bad.log"; then
    cat "$work/bad.log"
    fail "apt accepted a site signed with another key"
fi
echo "Update site test passed"
