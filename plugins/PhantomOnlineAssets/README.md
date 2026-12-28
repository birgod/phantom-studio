# PhantomOnlineAssets

Free models, materials and environments from asset sites, found and added to the project in the **Online Assets** panel.

## Sites

| Site | What it has | Licence |
|---|---|---|
| [Poly Haven](https://polyhaven.com) | models, materials, HDRI environments | CC0: free for any use, no credit needed |
| [ambientCG](https://ambientcg.com) | materials, HDRI environments, a few models | CC0: free for any use, no credit needed |
| [BlendKit](https://www.blendkit.com) | models, of many authors | CC0 and, if you agree to it, Royalty Free: see below |
| [Sketchfab](https://sketchfab.com) | models, of many authors | CC0, CC BY and CC BY-SA and, if you agree to it, CC BY-NC and CC BY-NC-SA: see below |

Only Sketchfab needs an account. The panel shows where its assets come from, as Poly Haven asks of a program that uses its live API.

## BlendKit

Shown are the models that are free without an account and have a glTF file. Those that need a paid plan are left out.

At first these are the CC0 ones only. The site has far more under its Royalty Free licence: tick **Show BlendKit Royalty Free assets too**, read what the licence asks, and agree to it. That is remembered on this machine until you untick it, or until the plugin knows of newer terms. These models have a lock on their picture.

What the [terms](https://www.blendkit.com/terms-and-conditions/) of 12 June 2026 ask, as far as we read them (this is no legal advice, and the terms themselves are what counts):

- A Royalty Free model may be used in any work, sold or not, without naming its author. Pictures, movies, projections and shows made with it are free to use.
- It may be handed on only inside a work that it cannot be taken out of again. So it goes only into an application that is packed, encrypted and without remote management: anything else stops the export. An export as a folder has the model as a file, and is for yourself only.
- The project itself has the model as a file too. Do not hand on the project folder, and do not put it into a public repository.
- You answer to the author when somebody takes the model out, even if you did not know of it. The terms name reverse engineering, so **Key in a File** is the safer encryption: with **Key in the Application**, somebody determined can take the program apart. The site's [FAQ](https://www.blendkit.com/docs/licenses/licensing-faq/) asks for less, that a model cannot be extracted "in an easy way".
- The same rule about handing on is there for CC0 models from BlendKit (5.9). Many of them are Poly Haven's, and are there without that condition. Nothing stops an export because of a CC0 model.

That a model may be shared is what the person who shared it says; the name and the design of a real product in it may be somebody else's.

The API is the one the site's own add-ons use. It has no public description, so it may change without notice. A download carries a random number in place of the Blender scene the add-ons name, a new one each time the plugin starts.

## Sketchfab

Anybody can search it, but it gives a model only to who has an account there, which is free. Sign in on the site, copy the API token from [its settings](https://sketchfab.com/settings/password), and put it in **Settings > Online Assets**: the gear beside the site in the panel opens that page. It stays on this machine and is sent to Sketchfab alone. A token kept as the secret `Sketchfab` in Settings > Credentials, or given with `--secret`, is used when that field is empty.

Shown are the models that may be used in any work, sold or not: CC0, CC BY and CC BY-SA. Those that may not be changed and those under Sketchfab's own licences are left out. What the two others ask for:

- **CC BY**: name the author, the model's page and the licence where the work is shown or handed on, and say so if you changed the model.
- **CC BY-SA**: the same, and what you make of the model is to be under the same licence.

Models that are not for commercial use (CC BY-NC and CC BY-NC-SA) are left out at first too. Tick **Show Creative Commons NonCommercial assets too**, read what the licence asks, and agree to it: that is remembered on this machine until you untick it. Their licence stands on their picture in amber. They ask for what CC BY and CC BY-SA ask, and also:

- Not to be used in work that is mainly for commercial advantage or payment, whether the model is changed or not. Work for a client, a paid show and an application that is sold are most likely that; studies, tests and a hobby are most likely not. The licence draws no exact line, so ask the author when in doubt: they may allow it.
- An export of a project with one of them is made, with a warning that names it, and `credits.txt` says it of each. Before a project becomes paid work, look for the amber licences in the Assets panel, or at that warning, and replace what is there.

A model from Sketchfab is in whatever units its author had in mind, and the site does not say which: one may come out a kilometre long. So a model of more than 100 m is taken to be made in centimetres and scaled by 0.01, and any other stays as it is. That is a guess: a chair made in centimetres is 90 m high and stays so, and a whole town in metres comes out too small. Untick **Automatic scale** and the panel has a **Scale** to multiply by instead; both are remembered. The log says how long the model is after that. The other three sites have their models in metres, and nothing is done to those.

The size is the **Scale** property of the model's asset, not its file, and any other model has that property too. Changing it changes every use of the model in a scene, too.

A model's asset is called what the site calls the model, and so is what is placed in a scene. Tools and sites wrap a model in nodes that hold nothing but the next one; the asset's **Fold Empty Nodes** leaves those out, and is on for a model that comes in from a site or a file. The nodes its bones, animations and physics are on stay, with all above them: a model with a skeleton keeps most of its own. Untick it for the hierarchy as the file has it.

A model you place is one node. What is in it is made from the asset, so it follows when you change those two, or reimport the asset. Its **Model** component has the materials that are drawn in place of the model's own, and a material you drop on it goes there. To change a single node in it, or to put something on one, a sword in a hand, right-click it in the Outliner and choose **Show the Model's Parts**. What you change and what you put there is saved with the scene, and stays when the asset is reimported. **Reset to the Model** has a part as its file has it again. When a part you changed is gone from the file, the **Model** component says so, and waits for it. The names of the parts and their places in the tree are the file's. To change those too, choose **Unpack Model**: they are then nodes as any, and no longer follow the asset. Models placed before there was such a component are nodes as any already; place them again for them to follow.

## Credits

An export has a `credits.txt` beside the program when anything in the project is from one of these sites: what it is called, by whom, where it is from, its licence, and whether that allows no commercial use. A show whose audience never sees that file may need the credits somewhere else too.

## Adding one

Turn the plugin on in Settings > Plugins and open the Online Assets panel. Under the search field you can narrow the list down to a category and, where a site has several, a licence, and choose what comes first. Each picture has its licence in the lower right corner and a check mark in the upper left one when the open project has it already, and below the list the chosen one has links to that licence and to its page on the site. Pick a size and press **Add to Project**. It goes under `assets://Online Assets`:

| | |
|---|---|
| Model | a folder with the glTF or OBJ file and its pictures; from BlendKit one `.glb` file |
| Material | a folder with a PBR material and its maps |
| Environment | one `.hdr` or `.exr` file, for the texture of an Environment component |

A size the project has is marked in the list of sizes, and with it chosen the button is **Show in Project**, which shows it in the Assets panel. The Assets panel has the licence on its picture too, and names the author and links to the page of the selected one. Each asset says in its `.asset` file, under `[origin]`, which site, author and licence it is from, with `isProtected` that nobody may be able to take it out, and with `isNonCommercial` that it is not for commercial use. A file copied out of the project by hand, and imported again, no longer says so.

ambientCG gives a zip for each size, and only what is used of it comes into the project. The PBR material takes some maps together, so these are made into one PNG each: roughness with metalness, and opacity with the colour. A material with an opacity map is cut out where it is less than half opaque (its Alpha Cutoff).

Nothing is asked of a site before the panel is opened.

## By a script or an agent

What the panel does, `AssetSourceServer` does for a script, and for an AI agent by the MCP tool `object_call`, as with any other subsystem:

| Method | |
|---|---|
| `sources()` | the sites, and the kinds, licences and orders each has |
| `find(source, words, kind, category, license, sort, offset, limit)` | looks for assets; only `source` is needed |
| `categoriesOf(source, kind)` | what a site sorts its things into |
| `sizesOf(source, id)` | the sizes of something that was found |
| `add(source, id, size, scale, waitMs)` | downloads it into the open project |
| `stopAdding(source, id)` | gives that up |

```json
{ "subsystem": "AssetSourceServer", "method": "find",
  "kwargs": { "source": "Poly Haven", "words": "tree", "kind": "Model" } }
```

`add` waits for the download for up to `waitMs` milliseconds. When its state is `Downloading` after that, call it again the same way to go on waiting. A Python script in the editor runs on the engine's own thread, where nothing can arrive while it waits: give it a `waitMs` of 0 and ask again in a later step. Then place a model with the command `InstantiateAsset3dCommand` and the `path` it gave.

What you have to agree to a licence for is not found this way, also when you have agreed to it: BlendKit's Royalty Free and Sketchfab's NonCommercial assets are added by a person, in the panel.

## Not here

- Displacement: the PBR material has no map for it.
- BlendKit's materials, HDRIs and scenes: they are Blender files, and so are some of its models. Its models that need a paid plan.
- ambientCG's decals, atlases, terrains and Substance files.
- The roughness map of ambientCG's models: an OBJ comes with its colour and normal maps.

## Another site

Implement `PhAssetSource` (engine/src/asset/PhAssetSource.hpp) and hand it to `PhAssetSourceServer::addSource`. The site is then in the panel with the others. If it has assets that nobody may take out of a work, or that are not for commercial use, `restrictedLicense()` says what is to be agreed to, and `PhAssetOrigin::isProtected` or `isNonCommercial` marks each of them.

The rest is there for a site that has it: `categories()`, `licenses()` and `sorts()` are what the panel offers to narrow and sort the list by, `hasRealSizes()` says no where a model may be of any size, and `settingsSection()` names the settings section its account is given in.

## Dependencies

None beyond the engine.

## Build

```sh
cmake -B build -DPH_ENABLE_ONLINEASSETS=ON
```

The tests make up the sites. To try the real ones, set `PH_TEST_ASSET_SITES` to the name the requests are to carry as their User-Agent; to have a model from Sketchfab too, set `PH_TEST_SKETCHFAB_TOKEN` to an API token.
