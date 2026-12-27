#!/bin/bash
# XNU's CCACHE launcher. Clang -MJ is unsupported by ccache, but the board
# archive builders replay its exact compile records, even on cache hits.
set -euo pipefail
case " $* " in
  *' owner-data-volume.h '*|*'/owner-data-volume.h '*) exec "$@" ;;
  *' -MJ '*) ;;
  *) exec ccache "$@" ;;
esac

original=("$@")
compile=()
while (($#)); do
  if [[ $1 == -MJ ]]; then
    record=$2
    shift 2
  else
    compile+=("$1")
    shift
  fi
done
# Run only the driver for metadata. Never pass -fdriver-only to a replay.
"${original[@]}" -fdriver-only
json=$(<"$record")
printf '%s\n' "${json//, \"-fdriver-only\"/}" > "$record"
exec ccache "${compile[@]}"
