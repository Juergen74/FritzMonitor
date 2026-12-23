#!/usr/bin/env bash
# Builds the update site (GitHub Pages): a signed APT repository for Linux, the signed
# update list (appcast) for the Mac app, and a download page.
#
# Usage: updates/build-site.sh RELEASES_DIR OUTPUT_DIR
#
# RELEASES_DIR holds fritzmonitor_*_amd64.deb and FritzMonitor-*-macos.zip files. APT
# gets every .deb; the Mac list offers the newest .zip.
# The secret keys come from $APT_SIGNING_KEY and $MAC_UPDATE_KEY (new-signing-keys.sh).
# They must belong to the public keys in updates/keys/ that the released apps contain;
# otherwise users' computers would refuse the updates. For tests, UPDATE_KEYS_DIR
# names other public keys and SITE_URL another address.
# Needs apt-ftparchive (apt-utils), dpkg-deb, gpg, openssl, python3 and unzip.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
site_url="${SITE_URL:-}"
# shellcheck source=site.conf
. "$here/site.conf"
SITE_URL="${site_url:-$SITE_URL}"
releases="${1:?usage: build-site.sh RELEASES_DIR OUTPUT_DIR}"
out="${2:?usage: build-site.sh RELEASES_DIR OUTPUT_DIR}"
keys="${UPDATE_KEYS_DIR:-"$here/keys"}"
package=fritzmonitor

for name in APT_SIGNING_KEY MAC_UPDATE_KEY; do
    if [ -z "${!name:-}" ]; then
        echo "$name is not set: add the repository secret (updates/README.md)." >&2
        exit 1
    fi
done
for file in fritzmonitor-archive-keyring.gpg mac-update-key.txt; do
    if [ ! -f "$keys/$file" ]; then
        echo "$keys/$file is missing: run updates/new-signing-keys.sh first." >&2
        exit 1
    fi
done
shopt -s nullglob
debs=("$releases/${package}"_*_"$APT_ARCH.deb")
zips=("$releases"/FritzMonitor-*-macos.zip)
if [ ${#debs[@]} -eq 0 ] || [ ${#zips[@]} -eq 0 ]; then
    echo "$releases needs at least one ${package}_*_$APT_ARCH.deb and one FritzMonitor-*-macos.zip" >&2
    exit 1
fi

work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
export GNUPGHOME="$work/gnupg"
mkdir -m 700 "$GNUPGHOME"
fingerprint() { awk -F: '/^fpr:/ {print $10; exit}'; }
printf '%s\n' "$APT_SIGNING_KEY" | gpg --batch --quiet --import
key="$(gpg --batch --with-colons --list-secret-keys | fingerprint)"
expected="$(gpg --batch --with-colons --show-keys "$keys/fritzmonitor-archive-keyring.gpg" | fingerprint)"
if [ -z "$key" ] || [ "$key" != "$expected" ]; then
    echo "APT_SIGNING_KEY ($key) is not the key in $keys ($expected)." >&2
    exit 1
fi

# --- Linux -------------------------------------------------------------------------
rm -rf "$out"
binary="dists/$APT_SUITE/$APT_COMPONENT/binary-$APT_ARCH"
mkdir -p "$out/pool/$APT_COMPONENT" "$out/$binary" "$out/mac"
out="$(cd "$out" && pwd)"  # absolute: the script changes into it below
latest_deb=""
linux_version=""
for deb in "${debs[@]}"; do
    version="$(dpkg-deb -f "$deb" Version)"
    if [ "$(dpkg-deb -f "$deb" Package)" != "$package" ]; then
        echo "$deb is not a $package package" >&2
        exit 1
    fi
    cp "$deb" "$out/pool/$APT_COMPONENT/${package}_${version}_$APT_ARCH.deb"
    if [ -z "$latest_deb" ] || dpkg --compare-versions "$version" gt "$linux_version"; then
        latest_deb="$deb"
        linux_version="$version"
    fi
done
# A fixed link for the website: download, open, and updates are set up.
cp "$latest_deb" "$out/${package}_latest_$APT_ARCH.deb"
cp "$keys/fritzmonitor-archive-keyring.gpg" "$out/"

(
    cd "$out"
    apt-ftparchive packages "pool/$APT_COMPONENT" > "$binary/Packages"
    gzip -9nk "$binary/Packages"
    apt-ftparchive \
        -o "APT::FTPArchive::Release::Origin=FritzMonitor" \
        -o "APT::FTPArchive::Release::Label=FritzMonitor" \
        -o "APT::FTPArchive::Release::Suite=$APT_SUITE" \
        -o "APT::FTPArchive::Release::Codename=$APT_SUITE" \
        -o "APT::FTPArchive::Release::Architectures=$APT_ARCH" \
        -o "APT::FTPArchive::Release::Components=$APT_COMPONENT" \
        release "dists/$APT_SUITE" > "$work/Release"
    mv "$work/Release" "dists/$APT_SUITE/Release"
    gpg --batch --local-user "$key" --digest-algo SHA512 --clearsign \
        -o "dists/$APT_SUITE/InRelease" "dists/$APT_SUITE/Release"
    gpg --batch --local-user "$key" --digest-algo SHA512 --armor --detach-sign \
        -o "dists/$APT_SUITE/Release.gpg" "dists/$APT_SUITE/Release"
)

# --- Mac ---------------------------------------------------------------------------
latest_zip="$(printf '%s\n' "${zips[@]}" | sort -V | tail -n1)"
cp "$latest_zip" "$out/mac/"
mac_zip="$(basename "$latest_zip")"
MAC_UPDATE_KEY="$MAC_UPDATE_KEY" python3 "$here/make-appcast.py" \
    --zip "$latest_zip" --url "$SITE_URL/mac/$mac_zip" --repo-url "$REPO_URL" \
    --public-key "$keys/mac-update-key.txt" --changelog "$here/../CHANGELOG.md" \
    --output "$out/appcast.xml"

# --- Download page -----------------------------------------------------------------
cp "$here/../assets/linux/fritzmonitor-128.png" "$out/icon.png"
mac_version="${mac_zip#FritzMonitor-}"
sed -e "s|@LINUX_VERSION@|$linux_version|g" -e "s|@MAC_VERSION@|${mac_version%-macos.zip}|g" \
    -e "s|@MAC_ZIP@|mac/$mac_zip|g" -e "s|@ARCH@|$APT_ARCH|g" -e "s|@REPO_URL@|$REPO_URL|g" \
    "$here/index.html.in" > "$out/index.html"
touch "$out/.nojekyll"
echo "Built the update site in $out: Linux $linux_version (${#debs[@]} package(s)), Mac ${mac_version%-macos.zip}"
