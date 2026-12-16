#!/bin/sh
set -u

interval=${BACKUP_INTERVAL_SECONDS:-86400}
case "$interval" in
    ''|*[!0-9]*|0)
        printf 'BACKUP_INTERVAL_SECONDS must be a positive integer.\n' >&2
        exit 2
        ;;
esac

while :; do
    if ! /app/ops/backup-once.sh; then
        printf 'Scheduled MongoDB backup failed; will retry after %s seconds.\n' "$interval" >&2
    fi
    sleep "$interval"
done
