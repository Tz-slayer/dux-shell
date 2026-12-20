# Spine wallpaper compatibility evaluation

This is the compatibility gate for a planned Dux Shell wallpaper plugin. It does
not install or enable a plugin, start a shell, or change the supplied assets.
A successful JSON parse or a finite mesh does not establish visual fidelity.

## Intended separation

- One DMS plugin owns the wallpaper scene, interaction and settings.
- A reusable native `Dux.Spine` module owns skeleton playback and rendering.
- A user-selected material pack owns images, skeletons and scene descriptions.

The current shell has no `wallpaper` plugin surface. After the compatibility gate,
add a small provider interface to the existing wallpaper host rather than treating
a draggable desktop widget as a wallpaper. The host should own per-screen lifetime,
input, lock/fullscreen/power suspension and fallback when a plugin is disabled.
The renderer must not know about ZZZ, and material files must not be embedded in it.

## Export and file preflight

Requires Node.js 18 or newer:

```sh
node --test scripts/spine-compat/inspect-pack.test.mjs
node scripts/spine-compat/inspect-pack.mjs /path/to/material-pack
```

The pack is expected to contain `spine/*.json`, matching `.atlas` files and every
PNG page referenced by those atlases. `models.json` is not trusted as a substitute
for inspecting the actual skeleton files. Exit code 1 means blocked, 2 means bad
CLI usage, and 0 means the structural preflight passed, not that rendering passed.

`4.2-from-4.3.26` is an editor downgrade intermediate. The supported route is to
import it into the matching Spine editor and re-export for runtime use. Changing
its version string does not convert constraints, timelines or attachment data.

Sources:

- [Official versioning guide](https://esotericsoftware.com/spine-versioning)
- [Official FAQ on downgrade exports](https://en.esotericsoftware.com/spine-unity-faq)

## Native runtime evaluation

The evaluation probe uses official `spine-cpp` outside this checkout. It does not
vendor a runtime, download during CMake configuration, or modify the runtime.
Build separate probe executables for each version: the two runtimes use the same
C++ namespace and must not be linked together without symbol isolation.

Pinned evaluation sources:

| Family | Official repository | Commit |
| --- | --- | --- |
| 4.2 | https://github.com/EsotericSoftware/spine-runtimes | `5cb78e77d3711ddcd80c7bd043bb11cf70fcc88c` |
| 4.3 | https://github.com/EsotericSoftware/spine-runtimes | `a1f7e8d9c40cc72fbefed8242456e6f2d1a71dca` |

The official runtime README permits free evaluation. Integration and redistribution
have Spine license requirements; review the official terms before distribution.
No third-party runtime or asset license is changed by this tool.

- [Runtime README and evaluation terms](https://github.com/EsotericSoftware/spine-runtimes/blob/4.3/spine-cpp/README.md)
- [Runtime license](https://esotericsoftware.com/spine-runtimes-license)

Keep these conclusions separate in a compatibility report:

1. **Supported export:** whether it is a proper runtime export for the family.
2. **Runtime geometry:** actual texture decoding, skeleton loading, animation
   sampling and finite/index-valid render-command geometry.
3. **Visual fidelity:** character parts, overlapping hands, clipping, tint,
   blending, atlas sampling and animation compared with the original scene.

Only the first two can be checked without a visual rendering test. In particular,
a permissive C++ parser accepting a `-from-` export does not make it a supported
export or prove that its animation is correct.

## Before wallpaper integration

Confirm the full pack through the three checks above. Then implement:

1. Native playback and render commands, with explicit support for meshes, clipping,
   multiple atlas pages, normal/additive/multiply/screen blending and tint.
2. A single plugin that registers a scene with the wallpaper host. Plugin disable
   must destroy scene resources and restore the existing wallpaper.
3. Small pointer parallax and an energy-orb hotspot using the host input path.
4. Settings with defaults/reset actions and no animation ticks while inactive.

Use the project's nested seat script for manual UI checks after the repository
build, lint and test gates. Do not restart or reconfigure the daily-driver shell.

## Building and running the CPU probe

With the pinned official source checked out externally, configure one build per
family (substitute paths appropriate to your machine):

```sh
cmake -S scripts/spine-compat/native -B /tmp/dms-spine-probe-43 \
  -DSPINE_RUNTIME_DIR=/path/to/spine-runtimes-4.3 -DCMAKE_BUILD_TYPE=Release
cmake --build /tmp/dms-spine-probe-43 -j 4
ctest --test-dir /tmp/dms-spine-probe-43 --output-on-failure

cmake -S scripts/spine-compat/native -B /tmp/dms-spine-probe-42 \
  -DSPINE_RUNTIME_DIR=/path/to/spine-runtimes-4.2 -DCMAKE_BUILD_TYPE=Release
cmake --build /tmp/dms-spine-probe-42 -j 4
ctest --test-dir /tmp/dms-spine-probe-42 --output-on-failure
```

No display server is needed. The native probe uses Qt 6 Core/Gui to decode actual
PNG pages and the official runtime to generate meshes; it does not render pixels.

```sh
/tmp/dms-spine-probe-43/probe /pack/spine/kv_da.json /pack/spine/kv_da.atlas a idle
/tmp/dms-spine-probe-43/probe /pack/spine/kv_da.json /pack/spine/kv_da.atlas b idle
/tmp/dms-spine-probe-42/probe /pack/spine/kv_xiao.json /pack/spine/kv_xiao.atlas bady idle
```

Positional arguments are JSON, atlas, optional skin (or comma-separated skins),
and optional animation. An omitted animation selects the first declared animation.
`--snapshot /tmp/frame.json --frame 0.5` additionally exports render commands at a
particular time for a later renderer test. Combined skins are useful for attachment
coverage; preserve the original per-node layers when assembling the final scene.
The probe exits 0 for successful CPU geometry sampling and 1 on failure, separately
from the structural preflight's export-support decision.

See [the 2026-12-01 evaluation](results/zzz-2026-12-01.md) for the initial pack.
