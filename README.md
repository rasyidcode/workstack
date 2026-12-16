# Workstack

A C terminal app for the dated work checklists in `~/Desktop/vma-todo`. Docker Compose runs the interactive app, MongoDB, and an automatic logical-backup service.

## Requirements

- Docker Engine with the Compose plugin
- A terminal that supports ANSI escape sequences

The app image builds with CMake and the MongoDB C driver, so those build dependencies do not need to be installed on the host.

## Start

Build and start the database and daily backup service:

```sh
docker compose up -d --build --wait mongo backup
```

Import the existing dated Markdown checklists (the source directory is mounted read-only):

```sh
./scripts/import-markdown.sh "$HOME/Desktop/vma-todo"
```

Run the app in an attached terminal:

```sh
docker compose run --rm app
```

Or build the app image separately with `docker compose build app`. The first run creates today's dated list and carries forward unfinished tasks from the most recent prior list. Previous daily lists remain unchanged.

## Keys

| Key | Action |
| --- | --- |
| `j` / `k` | Select next / previous task |
| `J` / `K` | Move selected task down / up within its section |
| `h` / `l` | Previous / next date |
| `g` / `G` | First / last task |
| `a` | Add a task |
| `i` | Edit the selected task |
| `Space` | Toggle completion |
| `m` | Move task between Monitor and Progress |
| `x` | Delete the selected task |
| `?` | Show help |
| `q` | Quit |

The task form has `Title`, `Section`, `Label`, and `Jira URL` fields. In normal mode, `j`/`k` selects a field, `h`/`l` moves the cursor (or switches section), `i` enters insert mode, and `a` appends. In insert mode, `Esc` returns to normal mode; `Backspace` deletes before the cursor. `0`/`$` and `w`/`b` are basic Vim motions, `x` deletes a character, and `Ctrl-S` saves. Pressing `Esc` again in normal mode cancels. This is a small Vim-inspired key set, not a complete Vim implementation.

## Import behavior

The importer reads `todo-YYYYMMDD.md` files, recognizes `Monitor` and `Progress` sections, Markdown checkboxes, optional bold labels, and Markdown Jira links. Legacy lists without section headings are placed in `Progress`. Files are not modified. A date already present in MongoDB is skipped on subsequent imports, avoiding duplicate or overwritten lists. Unparseable checked task lines are reported and that day's file is not imported.

You can import another directory with:

```sh
docker compose run --rm \
  -v "/path/to/daily-lists:/import:ro" \
  app --import /import
```

## Persistence and moving computers

MongoDB stores lists in the Compose-managed `mongo-data` named volume. The volume survives container rebuilds and restarts, but it belongs to that computer; it does not synchronize data to another machine. The MongoDB port is not published to the host.

The `backup` service runs a compressed `mongodump` immediately when started and then at the configured interval (default: 24 hours). Archives are written to `./backups`, outside the MongoDB volume, and old archives are pruned after 30 days by default. Configure `BACKUP_INTERVAL_SECONDS` or `BACKUP_RETENTION_DAYS` in the environment before starting the service.

The backup container uses a restrictive file mode. With rootless Docker, its default container user maps to the host user. With rootful Docker, create an ignored `.env` file containing your host IDs so all backup commands can access the archives:

```sh
printf 'BACKUP_UID=%s\nBACKUP_GID=%s\n' "$(id -u)" "$(id -g)" > .env
```

Before moving to another computer, quit the app and create a final backup:

```sh
./scripts/backup-now.sh
```

Copy the project and the newest `backups/*.archive.gz` archive to the new computer. In that copy, restore into a fresh database:

```sh
./scripts/restore.sh ./backups/<archive-name>.archive.gz
docker compose run --rm app
```

The restore script refuses to restore over an existing non-empty database. It copies an external archive into `./backups` before restoring. Do not copy MongoDB's raw data directory between computers; use the dump archive. Automatic periodic backups can miss changes made since the last run, so run the final backup before migration. Keep the backup folder protected: it contains work task titles and Jira links.

Compose retains the existing `vma-todo` project and MongoDB database identifiers so existing data remains attached.
