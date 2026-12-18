#!/usr/bin/env bash
set -eu

root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
assets="$root/samples/sponza_samples"
viewer="${GLTF_VIEWER:-$root/build/gltf_viewer}"
if [[ ! -x "$viewer" ]]; then
    printf 'Viewer not built: %s\n' "$viewer" >&2
    exit 1
fi

# The curtains and ivy are registered to the original building coordinates.
# Place two copies of the tree along the centerline of the ground-floor court.
tree="$assets/pkg_c_trees/NewSponza_CypressTree_glTF.gltf"
exec "$viewer" "$assets/main_sponza/NewSponza_Main_glTF_003.gltf" \
    --addon "$assets/pkg_a_curtains/NewSponza_Curtains_glTF.gltf" \
    --addon "$assets/pkg_b_ivy/NewSponza_IvyGrowth_glTF.gltf" \
    --addon-at -4.2 0.02 -0.04 "$tree" --cutout \
    --addon-at 4.2 0.02 -0.04 "$tree" --cutout \
    --camera PhysCamera001 --speed 3 --sponza-lamps \
    --asset-cache "$assets/cache/textures" "$@"
