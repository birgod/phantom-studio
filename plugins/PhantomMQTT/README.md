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

Scripts publish with the asset's `publish(topic, payload, qos, retain)`.

## Limits

- MQTT 3.1.1 over TCP or TLS. Not MQTT 5, WebSocket, client certificates (AWS IoT) or shared subscriptions.
- QoS 0 and 1. A message published with QoS 2 arrives as QoS 1: at least once, so perhaps twice.
- Two subscriptions that overlap without one holding the other (`a/+` and `+/b`) may bring a message of both twice, as the broker chooses.
- Up to 1000 messages wait for a node, and 1000 to be sent; a message can be 16 MB. Brokers have limits of their own (Mosquitto 2.1: 2 MB) and close the connection over a larger one; it is then given up, and the log says so.

## Build

No dependencies.

```sh
cmake -B build -DPH_ENABLE_MQTT=ON
```
