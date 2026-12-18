#!/usr/bin/env bash
set -eu

scripts=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
assets="$scripts/../samples/sponza_samples/stress_assets"
profile=mixed-96
case "${1:-}" in
    repeat-*|mixed-*|candles) profile=$1; shift ;;
    -h|--help)
        printf '%s\n' 'Usage: view-sponza-stress.sh [repeat-{24,64,96}|mixed-{24,64,96}|candles] [viewer options]' \
            'Default: mixed-96. To see viewer options, run view-sponza.sh --help.'
        exit 0 ;;
esac

case "$profile" in
    repeat-24|repeat-64|repeat-96|mixed-24|mixed-64|mixed-96|candles) ;;
    *) printf 'Unknown stress profile: %s\n' "$profile" >&2; exit 2 ;;
esac

declare -A model scale
props=()
while IFS=$'\t' read -r id _archive relative factor; do
    [[ -z "$id" || "$id" == \#* ]] && continue
    model[$id]="$assets/$id/$relative"
    scale[$id]=$factor
    [[ "$factor" == - ]] || props+=("$id")
done < "$scripts/sponza-stress-assets.tsv"

require_model() {
    if [[ ! -f "${model[$1]}" ]]; then
        printf 'Missing %s\nImport first: python3 "%s/import-sponza-stress.py"\n' "${model[$1]}" "$scripts" >&2
        exit 1
    fi
}

if [[ "$profile" == candles ]]; then
    require_model candles
    # The original package contains 10,000 unbounded punctual lights.
    exec "$scripts/view-sponza.sh" --addon "${model[candles]}" --preset Night --size 480x270 "$@"
fi

# Two staggered sets of columns along X. Reserve the central Z lane, including
# the PhysCamera001 start, and fill the side bands starting at the middle rows.
xs=(-6.7 -5.1 -3.5 -1.9 -0.3 1.3 2.9 4.5 6.1 7.7 9.3 10.9)
staggered=(-6.4 -4.8 -3.2 -1.6 0.0 1.6 3.2 4.8 6.4 8.0 9.6 11.2)
zs=(-1.60 1.50 -2.28 2.18 -1.06 0.97 -2.72 2.62)
short=(cake brass camera crate bermuda medium-grass)
args=()
count=${profile##*-}
for ((row=0; row<${#zs[@]}; ++row)); do
    if (( (count == 24 && row >= 2) || (count == 64 && row >= 6) )); then break; fi
    for ((col=0; col<${#xs[@]}; ++col)); do
        # The middle tier adds 10 positions on each of 4 rows (24 + 40).
        if ((count == 64 && row >= 2 && (col == 0 || col == ${#xs[@]}-1))); then continue; fi
        x=${xs[col]}
        if ((row % 2)); then x=${staggered[col]}; fi
        yaw=$(((col + row * 3) % 4 * 45))
        id=crate
        if [[ "$profile" == mixed-* ]]; then
            id=${props[(col + row * 3) % ${#props[@]}]}
            if ((row == 4 || row == 5)); then
                # Short props/grass near the open lane; no trees or statues here.
                id=${short[(col + row) % ${#short[@]}]}
            fi
        fi
        require_model "$id"
        args+=(--addon-place "$x" 0.016 "${zs[row]}" "$yaw" "${scale[$id]}" "${model[$id]}")
    done
done

exec "$scripts/view-sponza.sh" "${args[@]}" "$@"
