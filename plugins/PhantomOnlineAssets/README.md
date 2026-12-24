# PhantomOnlineAssets

Free models, materials and environments from asset sites, found and added to the project in the **Online Assets** panel.

## Sites

| Site | What it has | Licence |
|---|---|---|
| [Poly Haven](https://polyhaven.com) | models, materials, HDRI environments | CC0: free for any use, no credit needed |
| [ambientCG](https://ambientcg.com) | materials, HDRI environments, a few models | CC0: free for any use, no credit needed |
| [BlendKit](https://www.blendkit.com) | models, of many authors | CC0, under the site's terms: see below |
| [Sketchfab](https://sketchfab.com) | models, of many authors | CC0, CC BY and CC BY-SA: see below |

Only Sketchfab needs an account. The panel shows where its assets come from, as Poly Haven asks of a program that uses its live API.

## BlendKit

Only the free CC0 models that have a glTF file are shown. The site has far more under its Royalty Free licence, and those are left out: that licence asks that nobody can take a model out of the project it is used in, and an exported project has its files as they are.

By its [terms](https://www.blendkit.com/terms-and-conditions-2021/) a CC0 model from BlendKit, too, may be passed on as a part of a project but not by itself. Many of them are Poly Haven's and are there without that condition. That a model is CC0 is what the person who shared it says; the name and the design of a real product in it may be somebody else's.

The API is the one the site's own add-ons use. It has no public description, so it may change without notice. A download carries a random number in place of the Blender scene the add-ons name, a new one each time the plugin starts.

## Sketchfab

Anybody can search it, but it gives a model only to who has an account there, which is free. Sign in on the site, copy the API token from [its settings](https://sketchfab.com/settings/password), and put it in Settings > Credentials as the secret `Sketchfab`. It stays on this machine and is sent to Sketchfab alone.

Shown are the models that may be used in any work, sold or not: CC0, CC BY and CC BY-SA. Those for non-commercial use only, those that may not be changed and those under Sketchfab's own licences are left out. What the two others ask for:

- **CC BY**: name the author, the model's page and the licence where the work is shown or handed on, and say so if you changed the model.
- **CC BY-SA**: the same, and what you make of the model is to be under the same licence.

## Credits

An export has a `credits.txt` beside the program when anything in the project is from one of these sites: what it is called, by whom, where it is from and its licence. A show whose audience never sees that file may need the credits somewhere else too.

## Adding one

Turn the plugin on in Settings > Plugins and open the Online Assets panel. Pick a size and press **Add to Project**. It goes under `assets://Online Assets`:

| | |
|---|---|
| Model | a folder with the glTF or OBJ file and its pictures; from BlendKit one `.glb` file |
| Material | a folder with a PBR material and its maps |
| Environment | one `.hdr` or `.exr` file, for the texture of an Environment component |

Adding the same one in the same size again shows the one the project has. Each asset says in its `.asset` file, under `[origin]`, which site, author and licence it is from.

ambientCG gives a zip for each size, and only what is used of it comes into the project. The PBR material takes some maps together, so these are made into one PNG each: roughness with metalness, and opacity with the colour. A material with an opacity map is cut out where it is less than half opaque (its Alpha Cutoff).

Nothing is asked of a site before the panel is opened.

## Not here

- Displacement: the PBR material has no map for it.
- BlendKit's materials, HDRIs and scenes: they are Blender files. So are some of its models, and what needs an account.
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

The tests make up the sites. To try the real ones, set `PH_TEST_ASSET_SITES` to the name the requests are to carry as their User-Agent; to have a model from Sketchfab too, set `PH_TEST_SKETCHFAB_TOKEN` to an API token.
