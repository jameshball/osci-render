#!/bin/bash -e
# Fails if any Intel Mac binary under the given folder needs a newer macOS than
# the product's .jucer promises (its macOSDeploymentTarget). Apple Silicon slices
# always need macOS 11, so only the x86_64 slice carries the real minimum. A new
# JUCE release or Xcode can raise the default deployment target silently; this
# keeps that from reaching users of a product that supports older macOS.

check_macos_minimum() {
  local folder="$1"
  local jucer="$2"
  local supported
  supported=$(grep -o 'macOSDeploymentTarget="[^"]*"' "$jucer" | cut -d'"' -f2 | sort -u)
  if [ -z "$supported" ]; then
    echo "$(basename "$jucer") sets no macOS deployment target, so there is no minimum to hold it to"
    return 0
  fi
  if [ "$(echo "$supported" | wc -l)" -ne 1 ]; then
    echo "::error::$(basename "$jucer") sets different macOS deployment targets: $(echo $supported)"
    return 1
  fi
  local checked=0
  while IFS= read -r -d '' binary; do
    if ! lipo "$binary" -verify_arch x86_64 2>/dev/null; then
      continue
    fi
    local minimum
    minimum=$(vtool -arch x86_64 -show-build "$binary" | awk '$1 == "minos" || $1 == "version" { print $2 }' | head -1)
    if [ "$minimum" != "$supported" ]; then
      echo "::error::$binary needs macOS ${minimum:-unknown}; $(basename "$jucer") supports macOS $supported"
      return 1
    fi
    checked=$((checked + 1))
  done < <(find "$folder" -path '*/Contents/MacOS/*' -type f -perm -u+x -print0)
  if [ "$checked" -eq 0 ]; then
    echo "::error::No Intel Mac binaries found under $folder to check"
    return 1
  fi
  echo "macOS minimum is $supported for $checked Intel binaries under $folder"
}
