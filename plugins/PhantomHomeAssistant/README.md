# PhantomHomeAssistant

The devices of a home that [Home Assistant](https://www.home-assistant.io/) looks after, whatever make they are: followed in a graph, and switched from one.

## The home

1. Make a **Home Assistant** asset. Choose its **URL** from the list, which has those on the same network a second after the asset is selected, or type it as a browser has it (`http://192.168.1.10:8123`).
2. Give in **Credential** a name for the secret with the access token, such as `home`. The token itself is never saved with the project.
3. Press **Sign In**. Home Assistant's own page opens in the browser of this machine; it says that it gives access to `http://127.0.0.1:...`, which is this machine. The token it gives is kept in this machine's settings (Credentials).

The token is listed in the Home Assistant profile, under **Security**, as "PhantomStudio" with the asset's name and the time, and lasts ten years. Delete it there to take the access away. Signing in again makes another and leaves the old one.

Without a browser, create a **long-lived access token** in the profile under **Security**, and give it to this machine under that name (Settings > Credentials, or `--secret name=...`). A machine that only runs the show gets its token this way too.

All nodes that name the asset share its connection, which is made again when it is lost. Entities and actions are offered by name once it is connected.

The token can do whatever its user can. A user of its own that is no administrator is enough. Without https, the token can be read on the network.

## Nodes

| Node | |
|---|---|
| **Home Assistant State** | an entity as it is, or one of its **Attributes**: a number, on or off as a truth value, or a text. `changed` fires when it becomes another; in a OneShot Graph Scene each change starts a run |
| **Home Assistant Action** | has something done when triggered (`switch.toggle`, `media_player.volume_set`), with more to say in **Data**. `done` fires once it is, `failed` with an `error` when it is not |

A device that cannot be reached for a while is not `available`; `value` stays what it was last, and coming back the same is no change.

An action triggered again before the last one is done is sent once more after it, with the values of that moment: a fader on a volume does not flood the device.

Scripts use the asset's `callAction(action, entity, data)` and `value(entity, attribute)`.

## Safety

- What is asked for without a connection fails; it is not done later. **Retries** on the node asks again.
- Actions on locks and alarms are not sent unless the asset's **Allow Security Actions** is on. What a script or a scene of Home Assistant does with them is not seen from here.

## For AI agents

Home Assistant's own [Model Context Protocol Server](https://www.home-assistant.io/integrations/mcp_server/) integration gives an agent its devices: name its address in an **MCP Server** asset. This plugin is not needed for that.

## Limits

- Home Assistant 2022.4 or later.
- Not events, cameras, history, or areas and labels as targets. An area can be named in **Data** (`{"area_id": "hall"}`).
- One on another network is not found by itself.
- Sign In needs a browser on this machine.

## Build

No dependencies.

```sh
cmake -B build -DPH_ENABLE_HOMEASSISTANT=ON
```
