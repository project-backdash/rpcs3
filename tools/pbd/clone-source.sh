#!/usr/bin/env bash
set -Eeuo pipefail
[[ $# = 3 ]] || { echo 'Usage: clone-source.sh REPOSITORY REF DESTINATION'; exit 2; }
repository=$1
ref=$2
destination=$3
[[ ! -e "$destination" ]] || { echo 'FAIL: source destination already exists'; exit 2; }

# Git bundles do not carry the shallow boundaries needed to traverse their commits.
if [[ -f "$repository" && -f "$repository.shallow" ]]; then
  repository=$(realpath "$repository")
  if [[ ! -s "$repository.shallow" ]] || grep -Ev '^[0-9a-f]{40}$' "$repository.shallow"; then
    echo 'FAIL: invalid source bundle shallow boundaries'; exit 2
  fi
  git init --initial-branch="$ref" "$destination"
  install -m 0644 "$repository.shallow" "$destination/.git/shallow"
  git -C "$destination" config remote.origin.url "$repository"
  git -C "$destination" fetch "$repository" "$ref"
  git -C "$destination" reset --hard FETCH_HEAD
else
  git clone --branch "$ref" "$repository" "$destination"
fi
