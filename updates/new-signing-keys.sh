#!/usr/bin/env bash
# Creates the two signing keys for updates. Run it once, on your own Linux computer.
#
# Usage: updates/new-signing-keys.sh SECRET_DIR
#
# Writes the secret keys to SECRET_DIR, each named like the repository secret it goes
# into: APT_SIGNING_KEY (Linux packages) and MAC_UPDATE_KEY (Mac app). The public keys
# go to updates/keys/, are committed, and end up in the .deb and the Mac app.
# Keep a backup of SECRET_DIR somewhere safe: without these keys, installed copies
# refuse every later update and have to be replaced by hand once.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
secret_dir="${1:?usage: new-signing-keys.sh SECRET_DIR}"
public_dir="${UPDATE_KEYS_DIR:-"$here/keys"}"

for file in "$secret_dir/APT_SIGNING_KEY" "$secret_dir/MAC_UPDATE_KEY" \
    "$public_dir/fritzmonitor-archive-keyring.gpg" "$public_dir/mac-update-key.txt"; do
    if [ -e "$file" ]; then
        echo "$file exists already; not overwriting it." >&2
        exit 1
    fi
done

umask 077
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
mkdir -p "$secret_dir" "$public_dir"

# Linux: an OpenPGP key without passphrase, so the workflow can sign without asking.
export GNUPGHOME="$work/gnupg"
mkdir "$GNUPGHOME"
gpg --batch --quiet --passphrase '' \
    --quick-gen-key "FritzMonitor updates (github.com/Juergen74/FritzMonitor)" ed25519 sign never
gpg --batch --armor --export-secret-keys > "$secret_dir/APT_SIGNING_KEY"
gpg --batch --export > "$public_dir/fritzmonitor-archive-keyring.gpg"

# Mac: an Ed25519 key in Sparkle's format, the base64 of the 32-byte seed. The raw
# keys are the last 32 bytes of the DER encodings.
openssl genpkey -algorithm ed25519 -out "$work/mac.pem"
openssl pkey -in "$work/mac.pem" -outform DER | tail -c 32 | base64 > "$secret_dir/MAC_UPDATE_KEY"
openssl pkey -in "$work/mac.pem" -pubout -outform DER | tail -c 32 | base64 > "$public_dir/mac-update-key.txt"
chmod 644 "$public_dir/fritzmonitor-archive-keyring.gpg" "$public_dir/mac-update-key.txt"

echo "Secret keys (for the repository secrets of the same names, then a safe backup):"
echo "  $secret_dir/APT_SIGNING_KEY"
echo "  $secret_dir/MAC_UPDATE_KEY"
echo "Public keys (commit them): $public_dir"
