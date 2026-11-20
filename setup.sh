#!/bin/sh
# Fetches the REAPER SDK and WDL/SWELL into vendor/ with the layout the SDK expects.
set -e
cd "$(dirname "$0")"
mkdir -p vendor
[ -d vendor/reaper-sdk ] || git clone --depth 1 https://github.com/justinfrankel/reaper-sdk.git vendor/reaper-sdk
[ -d vendor/WDL-repo ]   || git clone --depth 1 https://github.com/justinfrankel/WDL.git vendor/WDL-repo
[ -e vendor/reaper-sdk/WDL ] || ln -s ../WDL-repo/WDL vendor/reaper-sdk/WDL
echo "Done. Now: cmake -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build"
