#!/usr/bin/env bash

set -euo pipefail

cd "$(dirname "$0")/../.."
mkdir -p bin/build_deps
cd bin/build_deps
archive=MoltenVK-all.tar
sha256=562a15a29bc358446a56a4091c5f7e08f604184187c1d34f712148b61ef17276
curl --fail --location --retry 3 --output "$archive" "https://github.com/KhronosGroup/MoltenVK/releases/download/v1.4.2/$archive"
echo "$sha256  $archive" | shasum -a 256 -c -
tar -xf "$archive" --strip-components 3 MoltenVK/MoltenVK/static/MoltenVK.xcframework
rm "$archive"
