#!/usr/bin/env bash
# Compress and decompress the 12 Silesia files one at a time, and check that
# each comes back exactly. Report the size and both speeds of each file as it
# finishes, then the total. Archives are discarded unless -o names a directory
# to keep them in. Existing archives are never overwritten.
# Progress and the time left appear on the terminal only, not in redirected output.
#
# usage: benchmark.sh [-c corpus-dir] [-b silpack-binary] [-o output-dir] [file...]
#
# The binary defaults to build/silpack beside this script. The corpus defaults
# to the parent directory, or ~/silesia if the files are not there.
set -u
export LC_ALL=C

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
binary=$here/build/silpack
corpus=
keep=
usage() { sed -n '2,11s/^# \{0,1\}//p' "${BASH_SOURCE[0]}" >&2; exit 2; }

while getopts c:b:o:h option; do
  case $option in
    c) corpus=$OPTARG ;;
    b) binary=$OPTARG ;;
    o) keep=$OPTARG ;;
    *) usage ;;
  esac
done
shift $((OPTIND - 1))
[ $# -gt 0 ] || set -- dickens mozilla mr nci ooffice osdb reymont samba sao webster x-ray xml

if [ -z "$corpus" ]; then
  corpus=$here/..
  [ -f "$corpus/$1" ] || corpus=$HOME/silesia
fi

# Check everything first, so a missing file does not surface an hour in.
[ -x "$binary" ] || { echo "no silpack binary at $binary (build it, or pass -b)" >&2; exit 1; }
for file in "$@"; do
  [ -f "$corpus/$file" ] || { echo "missing $corpus/$file (pass -c corpus-dir)" >&2; exit 1; }
  [ -z "$keep" ] || [ ! -e "$keep/$file.xpk" ] || { echo "$keep/$file.xpk already exists" >&2; exit 1; }
done

if [ -n "$keep" ]; then
  mkdir -p "$keep" || exit 1
  output=$keep
else
  output=$(mktemp -d "${TMPDIR:-/tmp}/silpack-bench.XXXXXX") || exit 1
fi
restored=$output/.restored.$$
trap 'rm -f "$restored"; [ -n "$keep" ] || rm -rf "$output"' EXIT
trap 'echo; exit 130' INT TERM

row() {  # name, original bytes, compressed bytes, seconds to compress, to decompress
  awk -v name="$1" -v from="$2" -v to="$3" -v c="$4" -v d="$5" '
    function commas(n,  text) {
      text = sprintf("%d", n)
      while (match(text, /[0-9][0-9][0-9][0-9]($|,)/)) text = substr(text, 1, RSTART) "," substr(text, RSTART + 1)
      return text
    }
    function clock(s) { s = int(s + 0.5); return sprintf("%d:%02d", s / 60, s % 60) }
    function rate(s) { return s > 0 ? sprintf("%.1f", from / s / 1000) : "-" }
    BEGIN {
      printf "%-9s %12s %11s %7.2f%% %9s %9s %11s %9s\n", name, commas(from), commas(to), 100 * to / from, clock(c), rate(c), clock(d), rate(d)
    }'
}

# silpack draws its progress on the terminal itself. Without one, leave it out.
verbose=
{ : > /dev/tty; } 2> /dev/null && verbose=-v

echo "$(uname -sm), $binary"
printf '%-9s %12s %11s %8s %9s %9s %11s %9s\n' file original compressed ratio compress KB/s decompress KB/s
original=0 compressed=0 compressing=0 decompressing=0 failed=0

# silpack times the codec alone, excluding file I/O: "A -> B bytes in S s (R B/s)".
seconds() { sed -n 's/.* bytes in \([0-9.]*\) s .*/\1/p' <<< "$1"; }
add() { awk -v a="$1" -v b="$2" 'BEGIN { printf "%.3f", a + b }'; }

for file in "$@"; do
  archive=$output/$file.xpk
  if ! packed=$("$binary" $verbose c "$corpus/$file" "$archive" 2>&1); then
    printf '%-9s FAILED to compress: %s\n' "$file" "$packed"
    failed=$((failed + 1))
    continue
  fi
  if ! unpacked=$("$binary" $verbose d "$archive" "$restored" 2>&1); then
    printf '%-9s FAILED to decompress: %s\n' "$file" "$unpacked"
    failed=$((failed + 1))
    continue
  fi
  if ! cmp -s "$corpus/$file" "$restored"; then
    printf '%-9s FAILED: it came back different\n' "$file"
    failed=$((failed + 1))
    continue
  fi
  rm -f "$restored"
  from=$(($(wc -c < "$corpus/$file")))
  to=$(($(wc -c < "$archive")))
  c=$(seconds "$packed")
  d=$(seconds "$unpacked")
  row "$file" "$from" "$to" "$c" "$d"
  original=$((original + from))
  compressed=$((compressed + to))
  compressing=$(add "$compressing" "$c")
  decompressing=$(add "$decompressing" "$d")
  [ -n "$keep" ] || rm -f "$archive"
done

[ "$original" -gt 0 ] && row TOTAL "$original" "$compressed" "$compressing" "$decompressing"
if [ "$failed" -gt 0 ]; then
  echo "$failed file(s) failed, so the total is incomplete" >&2
  exit 1
fi
