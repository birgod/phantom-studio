# PhantomHomeAssistant

The devices of a home that [Home Assistant](https://www.home-assistant.io/) looks after, whatever make they are: followed in a graph, and switched from one.

## The home

1. Make a **Home Assistant** asset. Choose its **URL** from the list, which has those on the same network a second after the asset is selected, or type it as a browser has it (`http://192.168.1.10:8123`).
2. Give in **Credential** a name for the secret with the access token, such as `home`. The token itself is never saved with the project.
3. Press **Sign In**. Home Assistant's own page opens in the browser of this machine; it says that it gives access to `http://127.0.0.1:...`, which is this machine. The token it gives is kept in this machine's settings (Credentials).

The token is listed in the Home Assistant profile, under **Security**, as "PhantomStudio" with the asset's name and the time, and lasts ten years. Delete it there to take the access away. Signing in again makes another and leaves the old one.

Without a browser, create a **long-lived access token** in the profile under **Security**, and give it to this machine under that name (Settings > Credentials, or `--secret name=...`). A machine that only runs the show gets its token this way too.

All nodes that name the asset share its connection, which is made again when it is lost. Entities and actions are offered by name once it is connected.

The token can do whatever its user can. A user of its own that is no administrator is enough, but for types of events. Without https, the token can be read on the network.

## Nodes

| Node | |
|---|---|
| **Home Assistant State** | an entity as it is, or one of its **Attributes**: a number, on or off as a truth value, or a text. `changed` fires when it becomes another; in a OneShot Graph Scene each change starts a run |
| **Home Assistant Event** | fires when something happens that is no state: a remote's button, a doorbell, a tag held to a reader. `type` and `data` say what; **Match** takes only some of them |
| **Home Assistant Action** | has something done when triggered (`switch.toggle`, `media_player.volume_set`), with more to say in **Data**. `done` fires once it is, `failed` with an `error` when it is not |

A device that cannot be reached for a while is not `available`; `value` stays what it was last, and coming back the same is no change.

An event is one of two kinds:

- an **entity** that stands for it (`event.doorbell`), when the device has one: `type` is what happened (`double_press`). Any user may follow it.
- a **type of event** (`tag_scanned`, `zha_event`, `mobile_app_notification_action`, or one an automation fires). Home Assistant tells only an administrator of these, so the token has to be one's. **Developer tools > Events** in Home Assistant shows what a device sends when you listen to its type there.

**Match** is a JSON object of what the data must have: `{"event_type": "double_press"}`, `{"tag_id": "stage"}`. What happens without a connection is not made up for later.

An action triggered again before the last one is done is sent once more after it, with the values of that moment: a fader on a volume does not flood the device.

Scripts use the asset's `callAction(action, entity, data)` and `value(entity, attribute)`.

## Safety

- What is asked for without a connection fails; it is not done later. **Retries** on the node asks again.
- Actions on locks and alarms are not sent unless the asset's **Allow Security Actions** is on. What a script or a scene of Home Assistant does with them is not seen from here.

## For AI agents

Home Assistant's own [Model Context Protocol Server](https://www.home-assistant.io/integrations/mcp_server/) integration gives an agent its devices: name its address in an **MCP Server** asset. This plugin is not needed for that.

## Limits

- Home Assistant 2022.4 or later.
- Not cameras, history, or areas and labels as targets. Events are received, not fired. An area can be named in **Data** (`{"area_id": "hall"}`).
- One on another network is not found by itself.
- Sign In needs a browser on this machine.

## Build

No dependencies.

```sh
cmake -B build -DPH_ENABLE_HOMEASSISTANT=ON
```
