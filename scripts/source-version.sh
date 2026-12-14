#!/usr/bin/env bash
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd -P)
case "${1:-}" in
'') format=provenance ;;
--commit | --public | --tag) format=${1#--} ;;
*)
  echo 'Usage: source-version.sh [--commit | --public | --tag]' >&2
  exit 2
  ;;
esac
[[ $# -le 1 ]] || exit 2
exec "${PYTHON:-python3}" "$root/scripts/fork_version.py" source --root "$root" --format "$format"
