# PhantomMQTT

Messages through an MQTT broker: sensors, home automation, other machines.

## The broker

Make an **MQTT Connection** asset and give it the broker's **Host**. With a login, give the **User**, and in **Credential** the name of a secret that holds the password (Settings > Credentials): the password itself is never saved with the project.

With **TLS** the connection is encrypted; for a broker with a certificate of its own, give its authority as **CA File**. Without TLS, the password and every message can be read on the network.

All nodes that name the asset share its connection. It is made again when it is lost, and the subscriptions with it.

**Will Topic** tells others whether this program is there: **Online Payload** as it connects, **Will Payload** once it is gone, also when it crashed or lost the network.

## Nodes

| Node | |
|---|---|
| **MQTT Subscribe** | fires for each message of a topic, with its JSON as a value. `+` stands for one level (`home/+/light`), `#` for all below (`home/#`). **Latest** gives only the newest each step |
| **MQTT Publish** | publishes its payload when triggered, or with **On Change** whenever it is another |
| **Home Assistant Device** | shows the variables of Variables assets in Home Assistant while the graph plays, and sets them from there |

Scripts publish with the asset's `publish(topic, payload, qos, retain)`.

## In Home Assistant

1. Home Assistant needs its **MQTT** integration, on the same broker (its **Mosquitto broker** app is one; log in as a user of Home Assistant).
2. Put a **Home Assistant Device** node into a graph, with the **MQTT Connection** and the **Variables** assets to show, and play it.

The device appears by itself, called by the node's **Title**. Each variable is an entity of it:

| Variable | Entity | with **Writable** off |
|---|---|---|
| number | a number, in the variable's range | a sensor |
| bool | a switch | a binary sensor |
| text | a text, of up to 255 characters | a sensor |
| color | a light with a colour; its transitions fade the variable, and the alpha is left alone | a sensor (`#RRGGBB`) |
| vec2, vec3 | a sensor | a sensor |

Assets, nodes and JSON are left out. A variable that is taken out of the asset goes from Home Assistant too.

While the graph does not play, and when this program or its network fails, the entities are unavailable. For that the connection says on `phantom/<device>/connected` whether it is there; with a **Will Topic** of your own that is used, as long as it is retained and has an **Online Payload**.

A value that keeps changing is told once an **Interval** (1 s), because Home Assistant records each one. Something set from there is answered at once.

With **Writable** on, whoever may publish to the broker can set the variables, not only Home Assistant.

A device that is no longer wanted is deleted in Home Assistant, on its page; it comes back when the graph plays again. The same project played by two programs at once is the same device: give one of them another **Device Id**.

## Limits

- MQTT 3.1.1 over TCP or TLS. Not MQTT 5, WebSocket, client certificates (AWS IoT) or shared subscriptions.
- Home Assistant 2024.11 or later, for the Home Assistant Device.
- QoS 0 and 1. A message published with QoS 2 arrives as QoS 1: at least once, so perhaps twice.
- Two subscriptions that overlap without one holding the other (`a/+` and `+/b`) may bring a message of both twice, as the broker chooses.
- Up to 1000 messages wait for a node, and 1000 to be sent; a message can be 16 MB. Brokers have limits of their own (Mosquitto 2.1: 2 MB) and close the connection over a larger one; it is then given up, and the log says so.

## Build

No dependencies.

```sh
cmake -B build -DPH_ENABLE_MQTT=ON
```
