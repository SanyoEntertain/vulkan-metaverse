#!/usr/bin/env bash
set -eu

root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
assets="$root/samples/sponza_samples"
viewer="${GLTF_VIEWER:-$root/build-release/gltf_viewer}"
if [[ -z "${GLTF_VIEWER:-}" && ! -x "$viewer" ]]; then viewer="$root/build/gltf_viewer"; fi
if [[ ! -x "$viewer" ]]; then
    printf 'Viewer not built: %s\n' "$viewer" >&2
    exit 1
fi
if [[ "${1:-}" == --help || "${1:-}" == -h ]]; then exec "$viewer" --help; fi

tree="$assets/pkg_c_trees/NewSponza_CypressTree_glTF.gltf"
args=("$assets/main_sponza/NewSponza_Main_glTF_003.gltf" --environment building Building
      --addon "$assets/pkg_a_curtains/NewSponza_Curtains_glTF.gltf" --environment curtains Curtains
      --addon "$assets/pkg_b_ivy/NewSponza_IvyGrowth_glTF.gltf" --environment ivy Ivy
      --addon-at -4.2 0.02 -0.04 "$tree" --cutout --environment cypress 'Cypress Trees'
      --addon-at 4.2 0.02 -0.04 "$tree" --cutout --environment cypress 'Cypress Trees'
      --camera PhysCamera001 --speed 3 --sponza-lamps --asset-cache "$assets/cache/textures")
if [[ -d "$root/cache/splats" ]]; then args+=(--splat-cache "$root/cache/splats"); fi
if [[ -d "$root/cache/gi" ]]; then args+=(--gi-cache "$root/cache/gi"); fi

# The original 96 placements, in the same order. Keep the local asset directory
# so existing downloads and their glTF-relative paths continue to work.
declare -A model scale label
props=()
while IFS=$'\t' read -r id _archive relative factor name; do
    [[ -z "$id" || "$id" == \#* ]] && continue
    model[$id]="$assets/stress_assets/$id/$relative"
    if [[ ! -f "${model[$id]}" ]]; then
        printf 'Missing %s\nRun python3 scripts/import-sponza-assets.py first.\n' "${model[$id]}" >&2
        exit 1
    fi
    scale[$id]=$factor
    label[$id]=$name
    props+=("$id")
done < "$root/scripts/sponza-assets.tsv"
if (( ${#props[@]} != 12 || ${#model[@]} != 12 )); then
    printf 'Expected 12 unique test models in sponza-assets.tsv\n' >&2
    exit 1
fi

xs=(-6.7 -5.1 -3.5 -1.9 -0.3 1.3 2.9 4.5 6.1 7.7 9.3 10.9)
staggered=(-6.4 -4.8 -3.2 -1.6 0.0 1.6 3.2 4.8 6.4 8.0 9.6 11.2)
zs=(-1.60 1.50 -2.28 2.18 -1.06 0.97 -2.72 2.62)
short=(cake brass camera crate bermuda medium-grass)
for ((row=0; row<${#zs[@]}; ++row)); do
    for ((col=0; col<${#xs[@]}; ++col)); do
        x=${xs[col]}
        if ((row % 2)); then x=${staggered[col]}; fi
        yaw=$(((col + row * 3) % 4 * 45))
        id=${props[(col + row * 3) % ${#props[@]}]}
        if ((row == 4 || row == 5)); then id=${short[(col + row) % ${#short[@]}]}; fi
        args+=(--addon-place "$x" 0.016 "${zs[row]}" "$yaw" "${scale[$id]}" "${model[$id]}"
               --model "$id" "${label[$id]}")
    done
done
exec "$viewer" "${args[@]}" "$@"
