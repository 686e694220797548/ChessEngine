#!/usr/bin/env bash
set -euo pipefail

PROJECT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_NAME="$(basename -- "$PROJECT_DIR")"
PARENT_DIR="$(dirname -- "$PROJECT_DIR")"
ARCHIVE_DIR="$PROJECT_DIR/archive"
ARCHIVE_PATH="$ARCHIVE_DIR/$PROJECT_NAME.zip"

mkdir -p "$ARCHIVE_DIR"
(cd "$PARENT_DIR" && zip -r "$ARCHIVE_PATH" "$PROJECT_NAME" \
    -x "$PROJECT_NAME/archive/" "$PROJECT_NAME/archive/*" \
       "$PROJECT_NAME/build/*" "$PROJECT_NAME/chess_engine" \
       "$PROJECT_NAME/perft")
printf 'Created archive: %s\n' "$ARCHIVE_PATH"
