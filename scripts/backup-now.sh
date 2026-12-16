#!/bin/sh
set -eu

cd "$(dirname "$0")/.."
docker compose up -d --wait mongo
docker compose run --rm --no-deps backup /app/ops/backup-once.sh
