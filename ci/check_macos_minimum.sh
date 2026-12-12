#!/bin/bash -e
# Fails if any Intel Mac binary under the given folder needs a newer macOS than
# the products support. Apple Silicon slices always need macOS 11, so only the
# x86_64 slice carries the real minimum. A new JUCE release or Xcode can raise
# the default deployment target silently; this keeps it from reaching users.
SUPPORTED_MACOS="10.13"

check_macos_minimum() {
  local folder="$1"
  local checked=0
  while IFS= read -r -d '' binary; do
    if ! lipo "$binary" -verify_arch x86_64 2>/dev/null; then
      continue
    fi
    local minimum
    minimum=$(vtool -arch x86_64 -show-build "$binary" | awk '$1 == "minos" || $1 == "version" { print $2 }' | head -1)
    if [ "$minimum" != "$SUPPORTED_MACOS" ]; then
      echo "::error::$binary needs macOS ${minimum:-unknown}; the products support macOS $SUPPORTED_MACOS"
      return 1
    fi
    checked=$((checked + 1))
  done < <(find "$folder" -path '*/Contents/MacOS/*' -type f -perm -u+x -print0)
  if [ "$checked" -eq 0 ]; then
    echo "::error::No Intel Mac binaries found under $folder to check"
    return 1
  fi
  echo "macOS minimum is $SUPPORTED_MACOS for $checked Intel binaries under $folder"
}
