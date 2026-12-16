#!/bin/sh
set -eu

archive=${1:-}
if [ -z "$archive" ] || [ ! -f "$archive" ]; then
    printf 'Usage: restore-archive.sh /backups/backup.archive.gz\n' >&2
    exit 2
fi

mongorestore \
    --uri="${MONGODB_URI:-mongodb://mongo:27017}" \
    --archive="$archive" \
    --gzip \
    --nsInclude="${MONGODB_DATABASE:-vma_todo}.*"
printf 'Restore completed from %s\n' "$archive"
