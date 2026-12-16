#!/bin/sh
set -eu

project_dir=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
cd "$project_dir"

if [ "$#" -ne 1 ] || [ ! -f "$1" ]; then
    printf 'Usage: %s /path/to/vma-todo-YYYYMMDDTHHMMSSZ.archive.gz\n' "$0" >&2
    exit 2
fi

source_archive=$(CDPATH= cd -- "$(dirname "$1")" && pwd)/$(basename "$1")
archive_name=$(basename "$source_archive")
destination="$project_dir/backups/$archive_name"
mkdir -p "$project_dir/backups"
if [ "$source_archive" != "$destination" ]; then
    if [ -e "$destination" ]; then
        printf 'Refusing to overwrite existing backup: %s\n' "$destination" >&2
        exit 1
    fi
    cp -- "$source_archive" "$destination"
fi

docker compose up -d --wait mongo
collection_count=$(docker compose exec -T mongo mongosh --quiet --eval \
    'db.getSiblingDB("vma_todo").getCollectionNames().length')
case "$collection_count" in
    0) ;;
    *)
        printf 'Refusing to restore over a non-empty vma_todo database.\n' >&2
        exit 1
        ;;
esac

docker compose run --rm --no-deps backup \
    /app/ops/restore-archive.sh "/backups/$archive_name"
