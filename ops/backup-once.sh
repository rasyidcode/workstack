#!/bin/sh
set -eu
umask 077

backup_dir=${BACKUP_DIR:-/backups}
database=${MONGODB_DATABASE:-vma_todo}
retention_days=${BACKUP_RETENTION_DAYS:-30}
case "$retention_days" in
    ''|*[!0-9]*)
        printf 'BACKUP_RETENTION_DAYS must be a non-negative integer.\n' >&2
        exit 2
        ;;
esac
timestamp=$(date -u '+%Y%m%dT%H%M%SZ')
archive="$backup_dir/workstack-$timestamp.archive.gz"
if [ -e "$archive" ]; then
    archive="$backup_dir/workstack-$timestamp-$$.archive.gz"
fi
temporary="$archive.partial"

mkdir -p "$backup_dir"
trap 'rm -f "$temporary"' EXIT HUP INT TERM

mongodump \
    --uri="${MONGODB_URI:-mongodb://mongo:27017}" \
    --db="$database" \
    --archive="$temporary" \
    --gzip
chmod 600 "$temporary"
mv "$temporary" "$archive"
find "$backup_dir" -maxdepth 1 -type f \
    \( -name 'workstack-*.archive.gz' -o -name 'vma-todo-*.archive.gz' \) \
    -mtime "+$retention_days" -delete
printf 'Backup saved: %s\n' "$archive"
