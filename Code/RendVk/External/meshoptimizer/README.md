# meshoptimizer (vendored)

Four files of `src/` and `LICENSE.md` from meshoptimizer's official repository, unmodified: the
simplifier with its allocator, and the vertex cache optimizer, for the generated levels of detail
(`Code/RendVk/Lod/`).

- Source: https://github.com/zeux/meshoptimizer
- Release tag `v1.3`, commit `9e1f07b159d3cb777f1c67ed31fc11fd117986f4` (2026-09-25)
- `meshoptimizer.h` SHA-256 `e3688ef553f603391747895a5c221ef1528574cc7f8173782417a96cb531f61b`
- `simplifier.cpp` SHA-256 `719303b6970398631e30724e8eebc6cd2e7e08b67fe8ab7cbf7eecafdaa08616`
- `vcacheoptimizer.cpp` SHA-256 `618429ef4db8ab9b16fde4e73dcf425d89452acbf103085478bc8b1761fa6689`
- `allocator.cpp` SHA-256 `d2cc48691fe2f4c6d097bf7a766389cfb7f83ca14a5f747e3944332656d02254`
- `LICENSE.md` (MIT) SHA-256 `f03037ca7bad1e3eb7f4a63fa6084a8baabd5ba30d3c239a9a7f35705d873e26`

The files are compiled into their own library, `bf2_rendvk_meshopt` (`RendVk.cmake`), without
warnings. `Code/BF2/External/meshoptimizer` holds the same release's header and stripifier for the
macOS D3DX replacement; the two copies are not built into the same image. To update, replace these
files from a newer release tag and update this file.
