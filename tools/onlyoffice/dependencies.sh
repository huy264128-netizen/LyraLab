#!/usr/bin/env bash
# Run from the exported sibling tree only.
set -euo pipefail
test -f sources.lock
party=$PWD/core/Common/3dParty
mkdir -p deps
cd deps

download() {
    local file=$1 hash=$2 url=$3
    if [[ ! -f $file ]]; then
        curl -fLsS --retry 3 "$url" -o "$file.part"
        echo "$hash  $file.part" | sha256sum -c -
        mv "$file.part" "$file"
    else
        echo "$hash  $file" | sha256sum -c -
    fi
}

download boost.tar.bz2 59c9b274bc451cf91a9ba1dd2c7fdcaf5d60b1b3aa83f2c9fa143417cc660722 \
    https://archives.boost.io/release/1.72.0/source/boost_1_72_0.tar.bz2
download v8.gem 27c7cc9a733e727ad1a98aeadee4ebf4a240aa907d265200c485b1286edb71f3 \
    https://rubygems.org/gems/libv8-node-16.20.0.0-x86_64-linux.gem
download icu.tgz 68db082212a96d6f53e35d60f47d38b962e9f9d207a74cfac78029ae8ff5e08c \
    https://github.com/unicode-org/icu/releases/download/release-74-2/icu4c-74_2-src.tgz
download ssl.tgz 2130e8c2fb3b79d1086186f78e59e8bc8d1a6aedf17ab3907f4cb9ae20918c41 \
    https://codeload.github.com/openssl/openssl/tar.gz/refs/tags/OpenSSL_1_1_1w
download asio.tgz 09566f5296692d042358bee4211d126cef3d5062a8fa86829d2962ac0e538a34 \
    https://codeload.github.com/chriskohlhoff/asio/tar.gz/230c0d2ae035c5ce1292233fcab03cea0d341264
download odfgen.tgz c6dd47cc88683c7589dbaac5bdc94e492333c53def88a0f40a004d3f1379d063 \
    https://codeload.github.com/Distrotech/libodfgen/tar.gz/8ef8c171ebe3c5daebdce80ee422cf7bb96aa3bc
download etonyek.tgz 951ebb7e7c9f254f9bfede0574247392d0ccaf7397a4e1b0f3b95db16564e923 \
    https://codeload.github.com/LibreOffice/libetonyek/tar.gz/cb396b4a9453a457469b62a740d8fb933c9442c3

tar xf v8.gem data.tar.gz
tar xf data.tar.gz
tar xf boost.tar.bz2
(
    cd boost_1_72_0
    ./bootstrap.sh --with-libraries=system,filesystem,regex,date_time
    ./b2 -j"$JOBS" cxxflags=-fPIC link=static stage
    # Clang rejects out-of-range enum constants in Boost 1.72 headers.
    sed -i -E 's/enum ([a-z_]+_mixture_enum)$/enum \1 : int/' boost/numeric/conversion/*_mixture_enum.hpp
)
tar xf icu.tgz
(
    cd icu/source
    ./configure --prefix="$party/icu/linux_64/build" --disable-tests --disable-samples \
        --disable-extras CFLAGS=-O1 CXXFLAGS=-O1
    make -j"$JOBS"
    make install
)
unpack() {
    mkdir -p "$2"
    tar xf "$1" --strip-components=1 -C "$2"
}
unpack ssl.tgz openssl
(
    cd openssl
    dest=$party/openssl/build/linux_64
    ./config no-shared no-asm no-tests enable-md2 -fPIC --prefix="$dest" --openssldir="$dest"
    make -j"$JOBS" build_libs
    make install_dev
)
unpack asio.tgz "$party/socketio/socket.io-client-cpp/lib/asio"
unpack odfgen.tgz "$party/apple/libodfgen"
unpack etonyek.tgz "$party/apple/libetonyek"
cd "$party"
sed -i s/is_tree_valid/valid_tree/g apple/libetonyek/src/lib/IWORKTable.cpp
for module in libxml apple md html; do (cd "$module" && python3 fetch.py); done
for module in harfbuzz brotli; do (cd "$module" && python3 make.py); done
(cd hunspell && python3 before.py)
if [[ ! -d hyphen/hyphen/.git ]]; then
    git clone https://github.com/hunspell/hyphen.git hyphen/hyphen
fi
git -C hyphen/hyphen checkout --detach c281a3334362f78a1a6a85561807a63856afa1ae
