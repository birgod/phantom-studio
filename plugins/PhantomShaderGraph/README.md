# PhantomShaderGraph

Materials, 2D layers, particles and solids made of nodes. A `.shadergraph` asset is a graph of shader nodes ending in a Surface node (PBR or Unlit); a Graph Material draws with it and sets the values and textures the graph names. A `.layershader` asset is the same for a layer of a composite: it ends in a Layer Output node, reads the layer's picture with a Picture node, and is drawn by the Shader Graph component beside the layer's renderer, or over a whole canvas by the Canvas Effect component on the canvas. A `.particlegraph` asset says how particles are born and how they move, for the Particles assets that name it. A `.geometrygraph` asset is a shape; one that ends in a Solid Output node is a solid, a shape in space with no mesh, and the Solid component shows it where its node is. A `.shaderfunction` asset is a part that any of them share. The shader is compiled as the graph is edited.

## Dependencies

The [shadercross](https://github.com/libsdl-org/SDL_shadercross) tool the engine's own shaders are built with, and the DirectX Shader Compiler it loads. For GLSL, the [glslang](https://github.com/KhronosGroup/glslang) tool. All go into the bundle and run as separate programs; the engine links none.

## Build

```sh
cmake -B build -DPH_ENABLE_SHADERGRAPH=ON
```

## ISF and Shadertoy

A shader in [ISF](https://isf.video) (`.fs`, `.isf`) or of [Shadertoy](https://www.shadertoy.com) (`.glsl`, `.frag`, `.shadertoy`) is a GLSL Shader asset. It goes wherever a layer shader does: into the Shader Graph component of a layer, or a Canvas Effect. It opens as text, and is compiled when it is saved; what is wrong is said with its line.

- **ISF**: the inputs are values and textures of the component, with their ranges and the names of their choices. `inputImage` is the layer's picture unless a texture is set there. `PASSES` with `TARGET`, `PERSISTENT`, `FLOAT`, `WIDTH` and `HEIGHT` are drawn as they say, and `IMPORTED` files are textures to set. A `.vs` file of the same name is imported with its `.fs`; rename the two together. An `event` is a switch, on for as long as it is set. A sound is a texture like any other: nothing is wired to it by itself.
- **Shadertoy**: put the code of a shader with one tab in a `.glsl` file. `iChannel0` to `iChannel3` are textures of the component, and `iChannel0` is the layer's picture when none is set. Several tabs go into one file:

  ```glsl
  #tab Common
  const float keep = 0.95;
  #tab Buffer A
  #iChannel0 "self"
  void mainImage(out vec4 fragColor, in vec2 fragCoord)
  {
      vec4 before = texelFetch(iChannel0, ivec2(fragCoord), 0);
      float dot = step(length(fragCoord - iResolution.xy * (0.5 + 0.4 * vec2(cos(iTime), sin(iTime)))), 20.0);
      fragColor = max(before * keep, vec4(dot));
  }
  #tab Image
  #iChannel0 "Buffer A"
  void mainImage(out vec4 fragColor, in vec2 fragCoord)
  {
      fragColor = texture(iChannel0, fragCoord / iResolution.xy);
  }
  ```

  `#iChannel0::Filter "Nearest"` (or `"Mipmap"`) and `#iChannel0::WrapMode "Repeat"` say how a buffer is read; a texture is read as its own settings have it. The JSON the site exports is read too, named `.shadertoy`.
- A `uniform float speed = 1.0;` added to the code of a Shadertoy shader is a value of the component. `iMouse` is one as well: a place from 0 to 1 across the layer, which counts as held.
- A cube map is read from a texture that holds a panorama. There is no sound, keyboard, volume or `textureGather`, and a shader's Sound and Cubemap tabs are left out.
- What a Shadertoy shader draws covers the layer: its alpha is not used, as on the site.
- Buffers begin anew, with `iFrame` and `FRAMEINDEX` at 0, whenever a Feedback does (below).
- ⚠️ A shader is its author's. On Shadertoy one that does not say otherwise is under CC BY-NC-SA 3.0: not for commercial work.

## Notes

- An exported project does not carry the plugin (`[export] ship = false`), only the shaders compiled here. Code a script sets on a Point Code node as the project runs is not among them.
- Compiled shaders are kept in the project's `.phantom/shaders/<platform>`, which is not committed. A project opened without the plugin on a machine that has none shows its graph materials in a flat placeholder colour and its layers as they are without the graph.
- What is wired into a Surface node's `offset` moves the vertices of the mesh, its shadow with them; `maxOffset` is how far at most, so that a mesh is not left out of the picture while part of it is in. A mesh has no more detail than its vertices: subdivide one that is to bend. Where a material has an alpha cutoff the holes its opacity makes are in the shadow too, and move with what they go by; not where the opacity goes by the camera, the screen or the depth, nor for one that is transparent: those cast the shadow of the whole mesh.
- A Graph Material that is **additive** adds its light to what is behind, by its opacity: a glow, a hologram, a beam. Black adds nothing. The other materials of a 3D scene have it too.
- **Depth Fade** softens where a surface meets what is behind it: its Fade into the opacity takes the hard edge off smoke, mist or water, its Contact into the emission is the glow of a force field where something goes through. **Scene Depth** gives the numbers behind that: how far the opaque thing behind the pixel is, how much further than the surface, and where in the world, there or at any other place in the picture. Both only for a Graph Material that is transparent or additive: any other is drawn before the depth is known, and has nothing behind it. Neither sees other transparent things. The depth takes one of the textures a graph can have, and a camera with MSAA draws the opaque things twice for it.
- **Scene Color** gives what the opaque things behind the surface look like, sharp or blurred, there or at any other place in the picture; **Refraction** bends it as glass or water does, by the way the surface faces or a normal map. Wire either into the emission of a Surface whose base colour is black and whose opacity is 1, in a Graph Material that is transparent. They see what the camera sees: nothing beyond the edge of the picture, nothing that something hides, and no other transparent things. Each takes one of the textures a graph can have, Refraction two; the view takes a copy of its picture for them, and a camera with MSAA draws the opaque things twice.
- A Pbr Surface can let light in, as the PBR material does. With a `transmissionWeight` it is glass or water: what is behind shows through it, bent by the specular ior and the `thickness`, blurred by the roughness, and lit with the rest of the surface, which Refraction leaves to the graph. The material is then drawn with the transparent ones, whether it is set to be or not, sees what Scene Color sees, and takes two of the textures a graph can have. With a `subsurfaceWeight` it is skin, wax or marble: light comes out again a little beside where it went in, by the `subsurfaceRadius`. That takes one texture, and nothing that is transparent has it. With a `subsurfaceTranslucency` a light behind it glows through, the more the thinner it is. With `thinWalled` the mesh is a sheet, a leaf or a curtain or a window: what goes into it comes out on either side, by the `subsurfaceScatterAnisotropy`, transparent or not and without the texture, and what goes through it is not bent. Whether a graph has one of them is said by a weight that is wired in or above 0; with both, light goes through. Wire a mask into the weight for a surface that has it in places.
- A Surface whose shading is **Custom** is lit as the graph says. What is wired into its `lighting` is worked out once for each light in the scene and added up; **Light** is that light there: its colour, the shadow, how much the surface faces it, and its highlight. A cartoon: facing times shadow into a Smoothstep with its edges close together, times the light's colour and the surface's. What does not go by the light is worked out once for all of them. The light from all round comes on top, times the base colour; **Ambient Light** gives that, and the reflections, for a use of one's own.
- A Surface's coat, the clear layer of car paint and lacquer, is as uneven as what is below it. What is wired into its `coatNormal` is the coat's own: the normal of the Geometry node for a smooth coat over a rough base, another Normal Map for scratches and orange peel in the coat alone.
- **Object** is the thing the surface is of: where it stands, how it is scaled, and where on it the pixel is in its mesh's own measures, so that a pattern goes along as it moves and turns. Each copy of a Mesh Copies is a thing of its own: a colour made of the position is another for each. **Side** tells the outer side of a double-sided material from the inner one, and gives a normal turned to the side that is seen. **Tangent** gives the ways a texture's picture goes on the surface, and **Transform** takes a place, a direction or a normal from the world into the thing's own space or the surface's, and back. Object, and Transform between the world and the thing, go into the offset, too; the others need the pixel. A material that cuts its holes by the side that is seen casts the shadow of the whole mesh.
- **Normal From Height** makes bumps of any number worked out in the graph, a noise or a pattern, and **Blend Normals** puts one normal's bumps on another's. **Rotate About Axis** turns a direction or a place: less where it was, that is an offset.
- **Screen Position** says where in the picture the pixel is, so that a pattern stands still as the surface moves: scan lines, a hatching, a halftone. Its Square is not stretched by a wide picture. A pattern made of its Pixel gets finer as the output gets larger.
- What a graph leaves open is a value node with a `parameter`, set by each material or layer: **Float** (with a `min` and a `max` it is a slider), **Vector 2** to **4**, **Color**, **Bool** (a switch) and **Choice** (a list of names, a line each, that comes out as 0, 1, 2 and so on).
- A part of a graph can be a **Group**: select its nodes and choose Group Selection. Its **Graph Input** and **Graph Output** inside declare its pins, one per line, such as `amount (float) = 0.5`; in a shader the types are `float`, `float2`, `float3`, `color` and `texture2d`. An input with nothing wired to it is set on the node.
- A `.shaderfunction` asset is such a part for several graphs, of any of the three kinds: make one in the asset browser, or with Extract as Shader Function on a Group, and add it from the canvas menu or by dropping it. Each **Graph** node that is it follows it as it is edited. What is wrong in it is said at that node.
- A **Comment** says what a part of the graph is for, and is no part of the shader.
- Show Preview on a node draws what is on its first output, or another chosen in its menu: numbers as a colour, black below 0 and white above 1, on a flat picture, or on a ball when they go by the surface or the camera. Each is a shader of its own, compiled as the graph is edited and kept in the computer's cache and not in the project. There is none for a particle graph, nor of what goes by the scene's light, nor while looking inside a function from a graph that has it: open the function for that.
- A picture file has a **mipmaps** setting: smaller copies of itself, so that it does not shimmer where it is seen small or at a slant. With them a Texture node can be read softer or sharper than the pixels ask for (`bias`), or at a `level` that is wired in: a blur by a distance or a roughness.
- A texture is always one picture, whatever it is of. **Panorama** reads it by a direction, as a cube map is read: a sky, a reflection of its own. **Volume** takes a sheet of slices for a solid, as a 3D texture is, **Flipbook** a sheet of frames or of tiles, as an array of textures is. **Triplanar** puts one on a mesh that has no UV map. So a video, a camera or a canvas can be any of these. Slices and frames do not run into each other at their edges; a Volume that repeats has a fine seam there.
- **UV** set to 1 gives a mesh's second texture coordinates, which some models have for baked light or for a picture that lies otherwise than the rest. They go into the offset and the holes of a shadow too. A mesh without them has the first in their place; a layer or a particle has only the one.
- **Parallax** makes a flat surface look as deep as a height map says: wire its UV into the Texture and Normal Map nodes. It reads the height map up to its Steps times a pixel, for a UV map that goes evenly over the mesh.
- **If** takes one of two by a condition, **Choose** one of four by a number such as a Choice's, **Compare** and **Logic** make conditions: 1 where it is so, else 0. All that is wired in is worked out, whichever is taken, so this makes nothing cheaper.
- **Twirl** and **Spherize** bend a UV into a whirl or over a ball, round on a layer of any shape. **Contrast**, **Channel Mixer** and **White Balance** change a colour, and look the same on a layer and on a surface; White Balance is told the light a picture was taken in, in kelvin. **Color Temperature** is the colour of what glows that hot.
- **Gradient Map** gives the colour of a gradient of any number of them at an amount: a noise as fire. Its colours are the graph's: materials that share it do not set their own.
- **Shape** draws an ellipse, a rectangle, a polygon or a star, as a mask with a smooth edge and as the distance to that edge. An outline: the distance's size (a Function's Absolute) into a Compare or a Smoothstep.
- **Voronoi** gives cells, as of cracked mud or foam: how far the middle of one is, how far its edge, and a random number for each. In space it looks at 27 cells a pixel, on a layer or a UV at 9. A Time in its `turn` has the cells move, and they are back where they were after each whole number.
- Colours are linear in a material's graph, and as seen on screen in a layer's.
- A layer has one graph, and not beside a colour adjustment, a text or a vector shape: put those on a canvas with a Canvas Effect, or the graph on the layer that shows it.
- A **Canvas Effect** works on all the canvas shows, its background, text and shapes too: that is its graph's Picture. A canvas can have several, each working on what the one above it in the inspector came to; a Glow comes after them all. What an effect leaves see-through shows the background colour again where that is opaque, so an output gets no holes.
- **Blend** puts one colour over another in the modes image editors have. **Chroma Key** takes out a colour with its shadows and the light it casts on what stays, **Luma Key** what is dark or bright; both give an alpha for the output's opacity. **Displace** gives a UV that another picture or a noise has pushed about, and **Edge** how much of an edge there is in a picture at each pixel.
- Whole looks, each a node that takes a picture and gives a colour and an alpha: **Sharpen**, **Bilateral** (a blur that stops at edges), **Kuwahara** (dabs of paint), **RGB Shift**, **Halftone** (dots of ink, in colour or black) and **VHS** (an old tape). Sharpen reads the picture 10 times a pixel, RGB Shift and Halftone 3 or 4, VHS 9, Bilateral as often as its Samples, and Kuwahara 100.
- More of them: **CRT** (an old screen), **Pixel Sort** (each row or column from dark to bright, in runs that end at dark pixels), **Flow** (strokes along the picture's contours or a noise), **Directional Blur**, **Radial Blur** (out from a point or around it), **Tilt Shift** (sharp in a band), **Posterize** (few levels, with a pattern of dots between them) and **Picture Mosaic** (the picture made of small ones of itself). CRT reads the picture 4 times a pixel, Posterize once, Picture Mosaic 3 times, Directional Blur 32, Radial Blur 48, Tilt Shift 65 where it blurs, Flow 21 times or, along contours, 105, and Pixel Sort up to twice its Length.
- What is keyed out on a canvas with a Canvas Effect shows the canvas's own background: to put it over other layers, key it on its own layer, or make the canvas's background see-through.
- A line thinner than a pixel breaks up into dots, as thin ones far away on a surface do. **Pixel Width** says how much what is wired into it changes from one pixel to the next: draw the line no thinner than that (a Math node's Max), and multiply it by how much wider that made it. In a Shader Code node of a material or a layer `fwidth` does the same.
- Angles are in degrees, counterclockwise, as a layer's rotation is.
- A layer's graph can draw pictures before the layer. A **Pass** node draws what is wired into it, at the layer's size or a half, a quarter or an eighth of it; **Sample** reads a picture at any place; **Gaussian Blur** takes a picture and gives one, so blurs and passes chain. A picture pin with nothing wired in is the layer's own picture.
- **Feedback** gives the picture wired into it as it was a frame earlier, and is a node the wires may go in a circle through. A trail: read the Feedback of a Pass with Sample, multiply it by the `keep` of a **Frame Time** node, take the Max of that and the layer's picture, and wire it into that same Pass. The first frame has nothing before it, alpha 0.
- **Trail** is that in one node: a picture in, and out of it one in which what is bright stays and fades (Trail), or everything is on its way to what it is now (Smooth). Its half life is a time, so it looks the same at any frame rate.
- **Delay** gives a picture some time later, by seconds and not by frames. With a noise, a gradient or another picture wired into its Seconds each place is late by its own time, up to Longest. The wires may go in a circle through it too, for echoes: have a Pass draw the layer's picture and, fainter, a Delay of that same Pass. It shows nothing until there was a picture so long ago, and the frame before this one is the soonest it can give.
- **Slit Scan** shows another moment at each place, so that what moves bends: later along a direction (Line), out from a point (Circle), or all of it from a single line of the picture (Slit), as a finish-line camera has it. Places that would show what was before the first frame show the first.
- Delay and Slit Scan keep the frames they need in video memory: 8 MB each at 1920x1080 and 33 MB at 3840x2160, so 0.5 GB for a second at 1920x1080 and 60 a second (twice that when the layer's picture is HDR, four times for Data). A picture has at most 240 frames and 1 GB; what would take more goes back as far with fewer of them, and Blend smooths the steps. Half resolution takes a quarter. Those that read the same picture at the same resolution share its frames, and a graph can keep those of 8. A layer of another size starts over with new ones: to animate how large it is, animate its scale.
- **Fluid** is a fluid that fills the layer, stirred by what moves in a picture, such as a camera's or a dancer's outline; **Carry** takes a picture along with it, as ink or smoke. Wire Fluid's Flow into Carry's, Carry into **Sample**, and that into the Layer Output: what moves in the layer then leaves swirls of itself behind. The Picture of each may be another one. Push is a wind, or lets a picture's bright parts rise like smoke, Swirl has it curl up, and without Walls it flows in and out over the layer's edges. A Pass of Data stirs it with its numbers.
- A picture with nothing see-through, as a camera's is, is put back to how it is now within Carry's Renew: raise that to see it pulled about. A fluid only sees what changes from one frame of the scene to the next: a movie of 30 frames a second in a scene of 60 moves every other frame, twice as far, and stirs in harder jerks.
- A Fluid at Quarter and a Carry are 15 passes with the copy of the layer's picture, so a graph has room for two of them. They took about 9 ms at 1920x1080 on a Jetson Orin, and 20 ms with the Fluid at Half.
- What Feedback, Delay, Slit Scan, Fluid and Carry go on from is a layer's own. It is forgotten when the scene starts or stops, when the layer is another size, when the graph gets or loses a pass, when a switcher shows the layer anew, and by Reset on the component. A number changed in the graph leaves it.
- A frame is a step of the scene, however often it is drawn. Frame Time says how long it was, for a trail to last as long at any frame rate; at 240 frames a second one kept in Color fades some percent sooner than it should, rounded to 16 bits in each, and one in Data does not.
- A Pass set to Data keeps four numbers a pixel as they are, in 32-bit floats; one set to Color keeps a picture, as seen on screen.
- Gaussian Blur reads the picture some 26 to 50 times a pixel, however wide it is: 0.5 to 1.3 ms at 1920x1080 on a GeForce GTX 1080 Ti, and about 0.3 ms at Half. Blur works without a pass, and can blur each pixel by another radius, but reads the picture up to 128 times a pixel: good for about 25 px.
- A picture takes 17 MB of video memory at 1920x1080 and 66 MB at 3840x2160 (twice that for Data, a third more when it is blurred). Passes that are not read at the same time share one. One that a Feedback reads has two to itself. Each layer has its own, for as long as it draws with the graph.
- Up to 32 passes a graph; a Gaussian Blur is two, and one more copies the layer's picture for it.
- A particle graph ends in a **Particle Birth** node, run once as a particle is born, a **Particle Step** node, run for each particle at each step, or one of each. What has nothing wired in stays as the Particles asset has it, so a graph with one wire changes one thing. **Particle** gives what a particle is as it comes in: its position, velocity, age, colour and size, and four random numbers it keeps all its life.
- A `force` is an acceleration, and is added to gravity, drag and turbulence; a `velocity` or a `position` wired into a step replaces what they came to. `ends` above 0.5 ends the particle there. **Curl Noise** gives a flow that never bunches up, for smoke and swarms.
- Particles go in fixed steps, so the same graph, seed and time give the same picture at any frame rate and in a rendered movie. Its Time is the particles' own: 0 as they start.
- A particle that a graph would put at no number, or at infinity, keeps what it had. A lifetime is cut off at the longest the Particles asset gives, which is what room is kept for.
- The Particles asset sets the values and the textures its graph names. Several can go by one graph.
- A **Shader Code** node is HLSL of your own, in a layer's graph, in a material's and in a particle's:

  ```hlsl
  float4 main(float2 uv, Picture source, float amount = 0.5)
  {
      float2 pixel = 1.0 / source.Size();
      float4 here = source.Sample(uv);
      float4 beside = source.Sample(uv + pixel * float2(1.0, 0.0));
      return lerp(here, abs(here - beside), amount);
  }
  ```

  The arguments of `main` are the inputs: `float` to `float4`, `int`, `bool`, `Texture` and, for a layer, `Picture`. With nothing wired in, one is its value after `=`, or 0; `float2 uv` is where the pixel is, and a Picture the layer's own. What `main` returns is the output `out` (and `alpha`, the fourth number of a `float4`), and each `out` argument is one more. A Picture has `Sample(uv)`, `SampleLevel(uv, level)`, `Load(pixel)` for one pixel as it is, and `Size()` in pixels; colours are as Sample's are.
- A `Texture` among the arguments, such as `Texture bricks`, is no pin but a texture that is set by that name, as a Texture node's is, in any of these graphs: `bricks.Sample(uv)`, `SampleLevel(uv, level)` and `SampleGrad(uv, across, down)` give its colour, `Data(uv)` and `Data(uv, level)` numbers as they are, `Size()` its pixels, and `IsSet()` whether there is one.
- Around `main` there can be functions, structs, `#define` and `static const` values, seen by that node alone, but no `#include` or `cbuffer`, and no textures but those arguments. What is wrong is said at the node, with the line. GLSL is to be rewritten: `vec2` is `float2`, `mix` is `lerp`, `fract` is `frac`, `mod` of a positive number `fmod`, and v goes down.
- A **Point Code** node, in a scene's graph under Points, is HLSL run for every point that stays on the GPU:

  ```hlsl
  void main(inout Point p, float pull = 1.0, float3 to)
  {
      if (frame > 0)
          p = previous();
      p.velocity += (to - p.position) * pull * deltaTime;
      p.position += p.velocity * deltaTime;
  }
  ```

  `p` comes in as the points wired in are, and goes on as `main` leaves it: `position`, `size` (0 is not shown), `rotation` (a quaternion), `color`, `velocity`, `intensity` and `custom`, four numbers for any use. The arguments after it, up to 16, are the inputs: `float` to `float4`, `int` or `bool`. With nothing wired in, the points are as many as Count says, all at the origin.
- A point's code has without asking: `index` and `count`; `time`, `deltaTime` and `frame`, 0 in the first step; `previous()`, the point as the step before left it, and `previous(i)` and `incoming(i)`, another point (past the last, one that is not shown); `random(n)`, another number from 0 to 1 for each point and `n`, always the same; `noise(p)`, about -1 to 1, and `swirl(p)`, a flow that never bunches up; `turnAbout(axis, radians)`, `turnBy(rotation, vector)` and `turnAfter(last, first)`.
- `nearby()` goes through the other points round this one, as far off as the node's Nearby Reach, here for points that keep apart:

  ```hlsl
  void main(inout Point p, float push = 2.0)
  {
      if (frame > 0)
          p = previous();
      Nearby other = nearby();
      while (other.next())
          p.velocity += other.away / max(other.distance, 0.001)
              * (1.0 - other.distance / nearbyReach) * push * deltaTime;
      p.position += p.velocity * deltaTime;
  }
  ```

  Each has its `index`, for `previous(i)` and `incoming(i)`, its `position` and `velocity`, `away`, the way from it to here, and `distance`. `nearby(place)` and `nearby(place, radius)` look round another place, never further than Nearby Reach. They are as the step before left them in code that uses `previous`, else as they come in; a point that is not shown, and the point itself, are left out. In a crowd, more than 32 in a cube with sides as long as the reach, only some are looked at, each standing for `weight` of them: multiply by it what is summed up.
- Code that uses the clock or `previous` is run every frame, or as often a second as Step Rate says, which gives the same at any frame rate; other code only when something that comes in changes. `previous` begins anew with the scene and with `reset`.
- ⚠️ Code runs on the GPU as it is written. A loop that does not end, or takes too long, can hang the GPU, the whole computer's: save before trying one.
- A timeline keys the values a layer's graph names, on the layer's Shader Graph component. A material is an asset and no object of the scene, so its values are keyed on a **Material Values** component: it sets them for its node and what is under it alone, the material and whatever else is drawn with it staying as they are. It is for the mesh renderers there.
- Up to 11 textures a graph (16 when Unlit), less one each for the depth and the colour of what is behind it, and 64 values. A layer reads up to 15 textures and pictures at once, in each of its passes, and a particle graph up to 15 textures.
- A solid's graph is asked about a place and says how far the shape is from there: **Sphere**, **Box**, **Capsule**, **Cylinder**, **Torus**, **Plane**, **Gyroid** and **Fractal** give a distance, **Combine Solids** makes one of two by adding, cutting out or keeping what they share, with a `blend` for how softly they meet. Its `amount` says which of the two a place belongs to, for a Mix of their colours. **Grow Solid** and **Hollow Solid** change one shape.
- What goes into a shape's `position` moves the shape: **Move Solid** puts it where a node with the same numbers would be, **Repeat Solid** has many of it, **Mirror Solid** its other half, and **Twist Solid** and **Bend Solid** do that. They chain, the one nearest the shape first. The **Place** goes through any other node as well: add a Noise to it.
- A distance may be too small but not too large, or a ray goes past the shape. Moving, turning, repeating and mirroring keep it right. After a scale, multiply the distance by Move Solid's `scale`; for a noise, a twist or a bend that tears the shape, lower the component's Stride.
- A Solid costs by the pixels its box covers and the steps to the shape: keep its Size close round the shape. Something thin or seen at a slant may need more Steps. Its outline has no part in MSAA (FXAA smooths it), projectors do not fall on it, and a click in the editor picks its box.
