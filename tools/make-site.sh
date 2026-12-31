#!/bin/sh
# Writes the web page and a signed Debian repository into the folder given.
# Needs apt-utils and gnupg, a package for each processor in dist/, and the signing key in APT_SIGNING_KEY.
set -e
out=${1:?usage: make-site.sh FOLDER}
[ -n "$APT_SIGNING_KEY" ] || { echo "APT_SIGNING_KEY is not set" >&2; exit 1; }
rm -rf "$out"
repo=$out/apt
dist=$repo/dists/beta
arches="amd64 arm64"
mkdir -p "$repo/pool/main"
cp dist/*.deb "$repo/pool/main/"
for arch in $arches; do
    packages=dists/beta/main/binary-$arch/Packages
    mkdir -p "$dist/main/binary-$arch"
    (cd "$repo" && apt-ftparchive --arch "$arch" packages pool > "$packages")
    [ -s "$repo/$packages" ] || { echo "no $arch package in dist/" >&2; exit 1; }
    gzip -9nk "$repo/$packages"
done
apt-ftparchive -o APT::FTPArchive::Release::Origin=Cheetah -o APT::FTPArchive::Release::Label=Cheetah \
    -o APT::FTPArchive::Release::Suite=beta -o APT::FTPArchive::Release::Codename=beta \
    -o APT::FTPArchive::Release::Components=main -o "APT::FTPArchive::Release::Architectures=$arches" \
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
