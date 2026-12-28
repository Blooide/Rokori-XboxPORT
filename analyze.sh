#!/usr/bin/env bash
# Turns the Rokori archives into one small text report. Reads files only; runs nothing from them.
# Usage: ./analyze.sh Rokori-Windows-Payload.zip [RokoriPlayerBeta.exe] [RokoriCordialSRCLOLLL.tar.gz]
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd); [ $# -ge 1 ] || { sed -n 3p "$0"; exit 2; }
run=$here/input/$(date +%Y%m%d-%H%M%S); mkdir -p "$run/windows"; out=$run/report.txt; src=()
for f in "$@"; do
  case $f in
    *.zip) python3 -I -m zipfile -e "$f" "$run/windows" ;;
    *.tar.gz|*.tgz) src+=("$f") ;;
    *) cp -- "$f" "$run/windows/" ;;
  esac
done
{
  echo "# Inputs"; for f in "$@"; do sha256sum -- "$f" | sed 's|  .*/|  |'; done
  echo; echo "# Windows payload: files over 100 KB, plus configs"
  (cd "$run/windows" && find . -type f \( -size +100k -o -iname '*.xml' -o -iname '*.json' -o -iname '*.ini' -o -iname '*.cfg' \) -printf '%s %p\n' | sort -k2 | head -400)
  echo; echo "# PE report"
  python3 -I "$here/tools/pe_report.py" --json "$run/report.json" "$run/windows"
  for f in ${src[@]+"${src[@]}"}; do
    echo; echo "# Source archive, folders to depth 4"
    tar tzf "$f" | awk -F/ '{n=NF<5?NF:5; p=$1; for(i=2;i<n;i++)p=p"/"$i; print p}' | sort | uniq -c | sort -k2 | head -400
    echo; echo "# Source files mentioning Rokori"
    tar xzOf "$f" --wildcards '*README*' 2>/dev/null | grep -i rokori | cut -c1-300 | head -40 || true
  done
} > "$out"
echo "Report: $out"; echo "Import details: $run/report.json"
