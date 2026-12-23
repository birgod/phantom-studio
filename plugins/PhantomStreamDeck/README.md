# PhantomStreamDeck

Elgato Stream Decks: keys, dials and the touch strip into a graph, and texts, colours and pictures on them.

## The deck

Make a **Stream Deck** asset. It takes the first deck that is plugged in; with several, choose which in **Deck**, by its serial number. Unplugged, it waits, and goes on when it is back.

**Keys** is what is on it while no graph says otherwise: a colour, a picture over that, a text over both. Keys count from 1, from the left and the top; **Last Event** shows which one was pressed last. With **Place** on Strip it is the part of the strip above that dial, or all of it with **Number** 0.

The deck shows what the asset says while something uses it, such as a graph with one of these nodes. Afterwards it shows its logo.

## In a graph

| | |
|---|---|
| **Stream Deck Key** node | `pressed`, `released` and `held` of a key; `text`, `color` and `image` put something on it while the graph plays, also moving pictures. Key 0 is any key, and `number` says which |
| **Stream Deck Dial** node | a `value` that the dial turns up and down in its range, `steps` for what has no end, and `pressed`. What comes in at `set` is where it goes on from |
| **Stream Deck Strip** node | where it is tapped, held or swiped, and what is on it |
| **Call Method** node, scripts | `setKeyText`, `setKeyColor`, `clearKey`, `isHeld` |

To choose the key of a Key node, turn on its **Learn** while the graph runs, and press it.

A key or a dial can also set a property without a graph: right-click the property and choose **Learn a Controller**. An expression reads `key3` (1 while it is held), `dial1` (0 to 1 in 50 clicks) and `press1`.

## Models

| | keys | |
|---|---|---|
| Stream Deck (2017, 2019, MK.2, Module 15) | 15 | |
| Mini, Module 6 | 6 | |
| XL, Module 32 | 32 | |
| Neo | 8 | and two that light up in a colour, 9 and 10; a strip that cannot be touched |
| + | 8 | 4 dials, a touch strip |
| + XL | 36 | 6 dials, a touch strip |
| Pedal | 3 | shows nothing |

The reports are those Elgato documents. What it does not say, or what others found to be different, is taken from what the free implementations agree on: all of the 2017 model and the Pedal, and which way round a picture lies on a Mini.

## Beside Elgato's program

Quit Elgato's own program: both would draw on the deck, and both hear its keys.

On Linux a user may not open the deck until a rule says so. Put this in `/etc/udev/rules.d/70-streamdeck.rules`, run `sudo udevadm control --reload-rules`, and plug it in again:

```
KERNEL=="hidraw*", ATTRS{idVendor}=="0fd9", TAG+="uaccess"
```

## Not here

Pages and folders of keys, which a graph makes of what it puts on them; the Stream Deck Studio and the network dock.

## Dependencies

- [HIDAPI](https://github.com/libusb/hidapi) (BSD-3-Clause), from Conan.

## Build

```sh
cmake -B build -DPH_ENABLE_STREAMDECK=ON
```
