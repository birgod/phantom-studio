# PhantomUSD

Universal Scene Description through OpenUSD. So far it only carries the library: reading `.usd`,
`.usda`, `.usdc` and `.usdz` as 3D models is to come.

## Dependencies

- OpenUSD (TOST-1.0: the Apache License 2.0 with another trademark clause), shared
- oneTBB (Apache-2.0), shared

The recipe in `conan/recipes/` builds the scene description alone, as one library, without Hydra or
Python. oneTBB is the version PhantomOpen3D carries, since a process holds one of the two.

OpenUSD plugins are looked for where `PHANTOM_USD_PLUGINPATH` says, not `PXR_PLUGINPATH_NAME`,
which names those of other applications.

## Build

```sh
cmake -B build -DPH_ENABLE_USD=ON
```
