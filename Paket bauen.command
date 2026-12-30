#!/bin/bash
# Baut alle Plugins und packt sie in ein Installationspaket fuer macOS. Installiert selbst nichts.
export PATH="$PATH:/opt/homebrew/bin:/usr/local/bin:/Applications/CMake.app/Contents/bin"
cd "$(dirname "$0")" || exit 1
if ! xcode-select -p >/dev/null 2>&1; then echo "Please install Apple's command line tools first: xcode-select --install"; exit 1; fi
if ! command -v cmake >/dev/null; then echo "Please install CMake first: https://cmake.org/download/ or 'brew install cmake'"; exit 1; fi
mkdir -p "$HOME/Library/Logs"
bash installer/paket.sh 2>&1 | tee "$HOME/Library/Logs/FL Plugin Wrapper Build.log"
result=${PIPESTATUS[0]}
echo
if [ "$result" -ne 0 ]; then echo "Something went wrong, see above."; exit 1; fi
echo "Done, the installer opens now. You can close this window."
[ -t 0 ] && open "$(cat build/paket.txt)"
