#!/usr/bin/env bash
# Compress the 12 Silesia files one at a time. Report the size and speed of
# each as it finishes, then the total. Archives are discarded unless -o names
# a directory to keep them in. Existing archives are never overwritten.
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
usage() { sed -n '2,10s/^# \{0,1\}//p' "${BASH_SOURCE[0]}" >&2; exit 2; }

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
  trap 'rm -rf "$output"' EXIT
fi
trap 'echo; exit 130' INT TERM

row() {  # name, original bytes, compressed bytes, seconds
  awk -v name="$1" -v from="$2" -v to="$3" -v s="$4" '
    function commas(n,  text) {
      text = sprintf("%d", n)
      while (match(text, /[0-9][0-9][0-9][0-9]($|,)/)) text = substr(text, 1, RSTART) "," substr(text, RSTART + 1)
      return text
    }
    BEGIN {
      rate = "-"
      if (s > 0) rate = sprintf("%.1f", from / s / 1000)
      printf "%-9s %13s %12s %8.2f%% %10.2f %12s\n", name, commas(from), commas(to), 100 * to / from, s, rate
    }'
}

# silpack draws its progress on the terminal itself. Without one, leave it out.
verbose=
{ : > /dev/tty; } 2> /dev/null && verbose=-v

echo "$(uname -sm), $binary"
printf '%-9s %13s %12s %9s %10s %12s\n' file original compressed ratio seconds KB/s
original=0 compressed=0 seconds=0 failed=0
for file in "$@"; do
  archive=$output/$file.xpk
  if ! report=$("$binary" $verbose c "$corpus/$file" "$archive" 2>&1); then
    printf '%-9s FAILED: %s\n' "$file" "$report"
    failed=$((failed + 1))
    continue
  fi
  from=$(($(wc -c < "$corpus/$file")))
  to=$(($(wc -c < "$archive")))
  # silpack times the codec alone, excluding file I/O: "A -> B bytes in S s (R B/s)".
  took=$(sed -n 's/.* bytes in \([0-9.]*\) s .*/\1/p' <<< "$report")
  row "$file" "$from" "$to" "$took"
  original=$((original + from))
  compressed=$((compressed + to))
  seconds=$(awk -v a="$seconds" -v b="$took" 'BEGIN { printf "%.3f", a + b }')
  [ -n "$keep" ] || rm -f "$archive"
done

[ "$original" -gt 0 ] && row TOTAL "$original" "$compressed" "$seconds"
if [ "$failed" -gt 0 ]; then
  echo "$failed file(s) failed, so the total is incomplete" >&2
  exit 1
fi
