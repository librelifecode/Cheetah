#!/bin/sh
# Writes the web page and a signed Debian repository into the folder given.
# Needs apt-utils and gnupg, the package in dist/, and the signing key in APT_SIGNING_KEY.
set -e
out=${1:?usage: make-site.sh FOLDER}
[ -n "$APT_SIGNING_KEY" ] || { echo "APT_SIGNING_KEY is not set" >&2; exit 1; }
rm -rf "$out"
repo=$out/apt
dist=$repo/dists/beta
mkdir -p "$repo/pool/main" "$dist/main/binary-amd64"
cp dist/*.deb "$repo/pool/main/"
(cd "$repo" && apt-ftparchive packages pool > dists/beta/main/binary-amd64/Packages)
gzip -9nk "$dist/main/binary-amd64/Packages"
apt-ftparchive -o APT::FTPArchive::Release::Origin=Cheetah -o APT::FTPArchive::Release::Label=Cheetah \
    -o APT::FTPArchive::Release::Suite=beta -o APT::FTPArchive::Release::Codename=beta \
    -o APT::FTPArchive::Release::Components=main -o APT::FTPArchive::Release::Architectures=amd64 \
    release "$dist" > "$out/Release.tmp"
mv "$out/Release.tmp" "$dist/Release"
GNUPGHOME=$(mktemp -d); export GNUPGHOME
trap 'rm -rf "$GNUPGHOME"' EXIT
printf '%s\n' "$APT_SIGNING_KEY" | gpg --batch --quiet --import
gpg --batch --yes --clearsign -o "$dist/InRelease" "$dist/Release"
gpg --batch --yes --armor --detach-sign -o "$dist/Release.gpg" "$dist/Release"
gpg --batch --export > "$repo/cheetah.gpg"
cp site/index.html site/ad.webm "$out/"
cp docs/screenshot.png docs/screenshot-dark.png docs/ad-poster.jpg "$out/"
# the Gentoo overlay, of the same version and from the same commit
sh tools/make-gentoo.sh "$out/gentoo.git" https://librelifecode.github.io/Cheetah/gentoo.git
