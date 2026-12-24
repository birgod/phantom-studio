# PhantomOnlineAssets

Free models, materials and environments from asset sites, found and added to the project in the **Online Assets** panel.

## Sites

| Site | What it has | Licence |
|---|---|---|
| [Poly Haven](https://polyhaven.com) | models, materials, HDRI environments | CC0: free for any use, no credit needed |
| [ambientCG](https://ambientcg.com) | materials, HDRI environments, a few models | CC0: free for any use, no credit needed |

No account and no key is needed. The panel shows where its assets come from, as Poly Haven asks of a program that uses its live API.

## Adding one

Turn the plugin on in Settings > Plugins and open the Online Assets panel. Pick a size and press **Add to Project**. It goes under `assets://Online Assets`:

| | |
|---|---|
| Model | a folder with the glTF or OBJ file and its pictures |
| Material | a folder with a PBR material and its maps |
| Environment | one `.hdr` or `.exr` file, for the texture of an Environment component |

Adding the same one in the same size again shows the one the project has. Each asset says in its `.asset` file, under `[origin]`, which site, author and licence it is from.

ambientCG gives a zip for each size, and only what is used of it comes into the project. The PBR material takes some maps together, so these are made into one PNG each: roughness with metalness, and opacity with the colour. A material with an opacity map is cut out where it is less than half opaque (its Alpha Cutoff).

Nothing is asked of a site before the panel is opened.

## Not here

- Displacement: the PBR material has no map for it.
- ambientCG's decals, atlases, terrains and Substance files.
- The roughness map of ambientCG's models: an OBJ comes with its colour and normal maps.

## Another site

Implement `PhAssetSource` (engine/src/asset/PhAssetSource.hpp) and hand it to `PhAssetSourceServer::addSource`. The site is then in the panel with the others.

## Dependencies

None beyond the engine.

## Build

```sh
cmake -B build -DPH_ENABLE_ONLINEASSETS=ON
```

The tests make up the sites. To try the real ones, set `PH_TEST_ASSET_SITES` to the name the requests are to carry as their User-Agent.
