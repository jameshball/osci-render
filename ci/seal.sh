#!/bin/bash
# seal.sh seal|open FROM TO: encrypts a file (with FROM's checksum beside it, in
# TO.sha256), or decrypts it again and checks it is what was sealed.
#
# This repository is public, and what a workflow run uploads can be downloaded
# by anyone signed in to GitHub: an installer passed from one job to another is sealed on the way.
# The key is made from the release signing key, which only CI has.
set -euo pipefail
if [ -z "${RELEASE_SIGNING_PRIVATE_KEY:-}" ]; then echo "RELEASE_SIGNING_PRIVATE_KEY is not set" >&2; exit 1; fi
SEAL_KEY=$(printf 'installer between jobs:%s' "$RELEASE_SIGNING_PRIVATE_KEY" | openssl dgst -sha256 | sed 's/.* //')
export SEAL_KEY
checksum() { openssl dgst -sha256 "$1" | sed 's/.* //'; }
case "$1" in
  seal)
    openssl enc -aes-256-cbc -md sha256 -pbkdf2 -iter 100000 -salt -pass env:SEAL_KEY -in "$2" -out "$3"
    checksum "$2" > "$3.sha256" ;;
  open)
    openssl enc -d -aes-256-cbc -md sha256 -pbkdf2 -iter 100000 -pass env:SEAL_KEY -in "$2" -out "$3"
    if [ "$(checksum "$3")" != "$(cat "$2.sha256")" ]; then echo "$3 is not what was sealed" >&2; rm -f "$3"; exit 1; fi ;;
  *) echo "usage: seal.sh seal|open FROM TO" >&2; exit 2 ;;
esac
