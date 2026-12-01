# SMAA (vendored)

`SMAA.hlsl`, `AreaTex.h`, `SearchTex.h` and `LICENSE.txt` from the reference implementation of
Enhanced Subpixel Morphological Antialiasing (Jimenez et al. 2012), unmodified.

- Source: https://github.com/iryoku/smaa
- Branch `master`, commit `71c806a838bdd7d517df19192a20f0c61b3ca29d` (the repository has no release tags)
- `SMAA.hlsl` SHA-256 `4db53d92ef0b45661f8450303589ffabce93c352cae4282a6f32dd2b80efbeb9`
- `Textures/AreaTex.h` SHA-256 `1933bf43ce86ba71f7ed5f0fa94b148610c634dc3395b9bc67a817d51ee73af2`
- `Textures/SearchTex.h` SHA-256 `1fac315ab5f87b60083c9b8387af17f056204d3d1bf21500f2acc5b3e8c1a37a`
- `LICENSE.txt` (MIT) SHA-256 `2b848b67ba50ac40b53e11cf1ccdaee2a190ca83b4652cba695a5f1ce81f52ae`

`Shaders/smaa.slang` includes `SMAA.hlsl` with its own porting macros (`SMAA_CUSTOM_SL`, the
bindless table's textures and samplers) and the high preset; `Scene/AntiAliasing.cpp` uploads the
two precomputed textures from the headers (rend-rewrite M6.4). To update, replace the files from a
newer commit and update this file.
