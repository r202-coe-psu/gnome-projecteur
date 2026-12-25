#!/usr/bin/env bash
# Regenerate po/projecteur.pot from the C++ sources, the GNOME Shell extension, the GSettings
# schema and the desktop file template.
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$root"

pot=po/projecteur.pot
tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT

xgettext --from-code=UTF-8 --language=C++ --add-comments=TRANSLATORS \
  --keyword=_ --keyword=N_ --keyword=i18n --keyword=i18np:1,2 \
  --flag=i18n:1:no-c-format --flag=i18np:1:no-c-format --flag=i18np:2:no-c-format \
  --output="$tmp/cpp.pot" src/*.cc src/*.h src/ui/*.cc

xgettext --from-code=UTF-8 --language=JavaScript --add-comments=TRANSLATORS \
  --keyword=_ --keyword=ngettext:1,2 \
  --output="$tmp/js.pot" gnome-shell-extension/*.js

xgettext --from-code=UTF-8 --output="$tmp/schema.pot" \
  data/org.projecteur.Projecteur.gschema.xml

xgettext --from-code=UTF-8 --language=Desktop --output="$tmp/desktop.pot" \
  cmake/templates/projecteur.desktop.in

msgcat --use-first --sort-by-file \
  "$tmp"/*.pot --output-file="$pot"
echo "Updated $pot"
