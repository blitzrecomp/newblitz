#!/bin/bash
# The SDK for the small programs sent to a PS5's loader (port 9021): start and close a title. Newer than the one the game is
# built with (setup_sdk.sh), whose payloads quit without a word on firmware 14.x. v0.50 knows up to 14.22; its start-up code
# (crt1.o) is built from a later commit, which adds 14.23 to 14.42. -> build/ps5/payload-sdk, build/ps5/host/{launch,close}-<title>.elf
# usage: tools/ps5/payload_sdk.sh [title ID...]   (default: PPSA99962, New Blitz Beta)
set -euo pipefail
cd "$(dirname "$0")/../.."
sdk=build/ps5/payload-sdk commit=ca939c8d983adfce23df9d58d803695452424e3b
zip_sum=2993a69e52fea04a32bf1753318fc60b3f918ab635bdf946870e7d1849557bb2
llvm=/opt/homebrew/opt/llvm/bin ld=/opt/homebrew/opt/lld/bin/ld.lld
export LLVM_CONFIG=$llvm/llvm-config
if [ ! -f $sdk/target/lib/crt1.o ]; then
    t=$(mktemp -d)
    curl -fsSL -o "$t/sdk.zip" https://github.com/ps5-payload-dev/sdk/releases/download/v0.50/ps5-payload-sdk.zip
    [ "$(shasum -a 256 "$t/sdk.zip" | cut -d' ' -f1)" = $zip_sum ] || { echo "payload SDK: wrong checksum"; exit 1; }
    unzip -q "$t/sdk.zip" -d "$t"
    git clone -q https://github.com/ps5-payload-dev/sdk.git "$t/src" && git -C "$t/src" checkout -q $commit
    make -s -C "$t/src/crt" CC=$llvm/clang LD=$ld AR=$llvm/llvm-ar crt1.o
    cp "$t/src/crt/crt1.o" "$t/ps5-payload-sdk/target/lib/crt1.o"
    mkdir -p build/ps5 && mv "$t/ps5-payload-sdk" $sdk
fi
mkdir -p build/ps5/host
for title in "${@:-PPSA99962}"; do
    for k in launch close; do
        $sdk/bin/prospero-clang -include stdint.h -DBOOTSTRAP_TITLE_ID="\"$title\"" -lSceSystemService -lSceUserService \
            -o build/ps5/host/$k-$title.elf build/ps5/deps/unleashed-prospero/tools/controllers/$k.c
        echo "build/ps5/host/$k-$title.elf"
    done
done
