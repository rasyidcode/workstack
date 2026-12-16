#!/bin/sh
set -eu

if [ "$#" -ne 1 ] || [ ! -d "$1" ]; then
    printf 'Usage: %s /path/to/dated-todo-markdown-directory\n' "$0" >&2
    exit 2
fi

source_dir=$(CDPATH= cd -- "$1" && pwd)
cd "$(dirname "$0")/.."
docker compose run --rm \
    -v "$source_dir:/import:ro" \
    app --import /import
