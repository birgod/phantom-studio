# PhantomLaser

Show laser projectors: the lines of a drawing, an SVG or an ILDA file as the points a beam goes through, over and over.

> ⚠️ **A show laser can blind and burn.** What is described under [Safety](#safety) makes mistakes less likely. It does not make a projector safe, does not work out what an eye can bear, and does not replace the projector's own emergency stop, a person who watches over it, or what the law asks for where it is used. Try a picture with **Simulated** first, and a projector at its lowest power, pointed where nobody is.

It has been tested with simulated projectors that follow the descriptions of the protocols, and not yet with a real one.

## Drawing

Make a **Laser Output** asset and choose its **Protocol**:

| | |
|---|---|
| **Simulated** | no projector, to make a picture without one |
| **Ether Dream** | the interface of that name, on the network |
| **Idn** | any projector or interface that speaks the ILDA Digital Network |

While **Host** is empty the status says which projectors are found, and **Use Found** takes the one there is. Then, in a graph:

| | |
|---|---|
| **Laser Send** | has the projector draw what comes in at `drawing`: from Draw Line, Draw Shapes, Draw Text and the others that make one. **Picture** is an SVG to draw as well. **Size** is how large the drawing is, in its own units. **Center Lines** is described below |
| **ILDA Player** | plays an ILDA file as drawings, for Laser Send's `drawing` |
| **Laser Preview** | what the projector draws, as a drawing for Show Drawing: placed, and with the zones taken out, armed or not. **Lag** shows it as mirrors would that are a little behind |

A beam has one width and fills nothing. A line is drawn as it goes, however wide it is, and all that is filled as the line around it: shapes, letters, and the lines of an SVG too, unless **Center Lines** is on. Nothing hides what is under it, and opacity is brightness. Several Laser Send nodes draw one picture.

Last, turn on **Armed**.

### Center Lines

Around a letter the beam goes there and back, and takes about twice as long as along its middle. With **Center Lines** on, Laser Send draws as a single line:

- the lines of an SVG, exactly as they were drawn, dashes too. What is filled *and* has a line around it is that line.
- letters, from Draw Text or as shapes in an SVG, and any other shape of the SVG that looks like a thick line, such as those of a logo. Their middle is worked out: ends reach as far as the shape does, and where strokes meet they meet in one place.

What is no line, such as a disc, a star or the dot of an i, is drawn around as before. So are the shapes of Draw Shapes. Plain letters of an even width come out best; where strokes run into each other, as in a heavy face or a dense kanji, small bends are left. A face that is not bold helps.

## ILDA files

Laser programs exchange pictures and animations as ILDA files (`.ild`). Put one among the assets, choose it as **Animation** of an **ILDA Player**, and connect `drawing` to a Laser Send, or to Show Drawing for a layer.

- The file does not say how fast it goes: **Frame Rate** does. Or `frame` says which one is seen, as from a timeline.
- **Projector** is for files made for several projectors. Have an ILDA Player and a Laser Output for each.
- All kinds of the format (revision 011) are read, with their palettes or the usual one. Depth is left out: it is seen from the front.
- What is taken from a file is its lines, and not the points as they are. They are drawn at the pace this projector is set to, and are placed, cut off and dimmed like any other picture. So the ILDA test pattern looks as it should, but ⚠️ **is of no use for tuning a projector's mirrors**: that takes its very points at a certain rate.

## Safety

- **Armed** is off when a project is opened, when nothing uses the asset any more, and after another protocol, host or service is chosen. It is not saved. A graph or a script can turn it on, for a show that starts by itself: whoever builds that answers for it. A projector whose cable was pulled goes on once it is back, as long as it is armed.
- **Brightness** is the most light there is, whatever the picture has. It begins at a fifth, and **Size** at half of what the projector reaches.
- **Zones** are where no light may go, in what the projector reaches, however the picture is placed. The beam is a little behind what it is told, so leave a margin.
- **Standing** turns off a beam that stands still, after a tenth of a second. It knows a single spot, and not a picture so small that it is nearly one.
- It goes dark when whoever draws has said nothing for a second, as when a graph hangs. Shows Frame goes on by itself, until it is turned off or nothing uses the asset.
- **emergencyStop** makes it dark at once and disarms it. An Ether Dream then stays in its emergency stop until it is armed again; one stopped at the projector does so too.

## From the side

A projector that looks at its wall from the side, or from below, draws a square as something that leans. **Top Left**, **Top Right**, **Bottom Right** and **Bottom Left** say where it points for the corners of an upright square on the wall, from -1 to 1 in what it reaches:

1. Have a graph with a Laser Send run, and turn on **Shows Frame**: a square with a circle and an arrow up, in place of the picture and as large as it is. With a **Size** of 1 its corners are the four of them, so look first where that light goes.
2. Move the corners until the square is upright on the wall and the circle is round. Moving them in keeps all of it in reach.
3. Turn Shows Frame off. Size, **Position** and **Turn** are from now on those of the picture on the wall, and it stays upright wherever it is moved.

Zones are not moved along: they stay where they are in what the projector reaches. Corners that cross over draw nothing, and the status says so. For a wall that is not flat, go on [below](#walls-that-are-not-flat).

## Walls that are not flat

On a column, in a corner of a room or on a dome, what is straight looks bent. A grid of points over the square between the corners says how the wall does that:

1. Set the corners first, as above, or leave them. Stand where the picture is to be seen from: it is right from there, and less so the further away one is.
2. Turn on **Shows Grid**: the lines of the grid in place of the picture, with a ring around the point that is chosen. ⚠️ It goes all across the square, **however small Size is**, so look first where that light goes.
3. Choose a point by **Wall Point**, its column from the left and its row from the top, and move it by **Wall Move** until it is where it would be on a flat wall. Go on until the lines look straight and evenly far apart.
4. Where it is still bent between the points, have more of them by **Wall Grid**, up to 17 each way. The shape stays when their number is changed. The more there are, the more the grid flickers, and the picture does not.
5. Turn Shows Grid off.

**Round Wall** is for what is round. Turn it off for a wall with an edge, such as a corner of a room, and have a line of the grid lie along that edge.

Wall Point and Wall Move can be set by a graph, as from a MIDI controller in the hand of whoever stands in front of the wall. **resetWall** makes it flat again. Zones are not moved along here either, and what is moved out of reach is cut off. Where the wall jumps, as from a pillar to the wall behind it, a line has a gap or a step that no grid takes away.

## Making it look right

The mirrors that move the beam have a weight, and are a little behind what they are told.

| | |
|---|---|
| it flickers | draw less, or raise **Point Rate** as far as the projector's papers allow: more can break its mirrors |
| corners are round | more **Corner Points** |
| lines have tails, or begin too late | more **End Points**, and **Color Delay** until both ends are right |
| long lines are dim, or wobble | a smaller **Line Step**, or **Jump Step** for the dark ways |

The status says how many points the picture takes and how often a second it is drawn. The lines are put in an order with short dark ways between them.

## Protocols

[Ether Dream](https://ether-dream.com/protocol.html) over TCP, port 7765; it is found by what it says on UDP port 7654. IDN over UDP, port 7255, after [ILDA's](https://www.ilda.com/technical.htm) IDN-Stream revision 002 and the IDN-Hello draft of 2022-03-27, as a wave of X, Y, red, green and blue. Neither has a password: whoever is on the network can use the projector.

## Not here

Projectors on USB; finding the shape of a wall with a camera; writing ILDA files.

## Dependencies

None beyond the engine.

## Build

```sh
cmake -B build -DPH_ENABLE_LASER=ON
```
