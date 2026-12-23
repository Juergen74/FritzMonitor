#!/usr/bin/env python3
"""Writes the Mac app's update list (a Sparkle appcast) for one zipped app.

The secret key comes from $MAC_UPDATE_KEY: the base64 of an Ed25519 seed, the format
of Sparkle's own tools. Called by build-site.sh.
"""
import argparse
import base64
import os
import plistlib
import re
import subprocess
import sys
import tempfile
import zipfile
from email.utils import formatdate
from pathlib import Path
from xml.sax.saxutils import escape, quoteattr

# DER header of an Ed25519 private key (PKCS #8); the 32-byte seed follows.
PKCS8_HEADER = bytes.fromhex("302e020100300506032b657004220420")


def openssl(*arguments):
    return subprocess.run(["openssl", *arguments], check=True, stdout=subprocess.PIPE).stdout


def sign(path, seed, expected_public_key):
    with tempfile.TemporaryDirectory() as folder:
        key = os.path.join(folder, "key.der")
        Path(key).write_bytes(PKCS8_HEADER + seed)
        public_key = openssl("pkey", "-inform", "DER", "-in", key, "-pubout", "-outform", "DER")[-32:]
        if public_key != expected_public_key:
            sys.exit("MAC_UPDATE_KEY does not belong to the public key in the app.")
        return openssl("pkeyutl", "-sign", "-rawin", "-keyform", "DER", "-inkey", key, "-in", path)


def release_notes(changelog, version):
    """The text below "## VERSION" in the changelog, or an empty string."""
    match = re.search(rf"^## \[?{re.escape(version)}\]?(?![\w.]).*?\n(.*?)(?=^## |\Z)",
                      changelog, re.MULTILINE | re.DOTALL)
    return match.group(1).strip() if match else ""


def main():
    parser = argparse.ArgumentParser()
    for name in ("zip", "url", "repo-url", "public-key", "changelog", "output"):
        parser.add_argument(f"--{name}", required=True)
    options = parser.parse_args()

    with zipfile.ZipFile(options.zip) as archive:
        info = plistlib.loads(archive.read("FritzMonitor.app/Contents/Info.plist"))
    public_key = Path(options.public_key).read_text().strip()
    if info.get("SUPublicEDKey") != public_key:
        sys.exit(f"{options.zip} was built without the public key in {options.public_key}.")
    version = info["CFBundleVersion"]
    seed = base64.b64decode(os.environ["MAC_UPDATE_KEY"].strip(), validate=True)
    if len(seed) != 32:
        sys.exit("MAC_UPDATE_KEY is not the base64 of a 32-byte key.")
    signature = base64.b64encode(sign(options.zip, seed, base64.b64decode(public_key))).decode()

    notes = release_notes(Path(options.changelog).read_text(encoding="utf-8"), version)
    description = (f'\n      <description sparkle:format="markdown">{escape(notes)}</description>'
                   if notes else "")
    Path(options.output).write_text(f"""<?xml version="1.0" encoding="utf-8"?>
<rss version="2.0" xmlns:sparkle="http://www.andymatuschak.org/xml-namespaces/sparkle">
  <channel>
    <title>FritzMonitor</title>
    <item>
      <title>{escape(info["CFBundleShortVersionString"])}</title>
      <pubDate>{formatdate(os.path.getmtime(options.zip))}</pubDate>
      <link>{escape(options.repo_url)}</link>
      <sparkle:version>{escape(version)}</sparkle:version>
      <sparkle:shortVersionString>{escape(info["CFBundleShortVersionString"])}</sparkle:shortVersionString>
      <sparkle:minimumSystemVersion>{escape(info["LSMinimumSystemVersion"])}</sparkle:minimumSystemVersion>
      <sparkle:fullReleaseNotesLink>{escape(options.repo_url)}/releases</sparkle:fullReleaseNotesLink>{description}
      <enclosure url={quoteattr(options.url)} length="{os.path.getsize(options.zip)}"
        type="application/octet-stream" sparkle:edSignature="{signature}"/>
    </item>
  </channel>
</rss>
""", encoding="utf-8")


if __name__ == "__main__":
    main()
