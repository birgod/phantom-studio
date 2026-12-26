# PhantomBrowser

Web pages as pictures with sound, in Chromium (through [CEF](https://github.com/chromiumembedded/cef)).
New Asset > Web Browser; show it wherever a camera goes: a Media Player, a texture.

- A site, or an HTML file of the project. A file's page may use everything in the
  project's assets (module scripts, `fetch`, video), and is loaded again when a file
  it uses changes.
- Transparent where the page has no background, if asked for.
- WebGL on the graphics card; pages may play sound and video by themselves.
- Sound goes to the mixer, once however many show the page.
- New Layer > Web Browser is a Media Player with a Web Browser Input beside it: choose the
  asset as its source, and the page is used at an output window with a mouse, with fingers
  and with a keyboard, input methods included.
- The same in a 3D scene: New Node > Web Browser is a screen with the page on it, and on any
  mesh whose material shows the page, a Web Browser Input beside it lets a mouse and fingers
  use it, however it is bent. There is no typing there: a page that needs letters brings its
  own keys.
- Links lead on to other pages; the asset's Back, Forward and Home (also for the node Call
  Method) lead back, Home to the address of the asset.

## Pages and graphs

The node **Run in Web Browser** runs JavaScript in the page. Its input is there as `value`:

```js
document.title                                  // an expression is its own result
```

```js
const answer = await fetch('data.json');        // longer code returns it
return (await answer.json()).items[value];
```

The other way round, a page sends to **Web Browser Message** nodes:

```js
phantom.send('score', {player: 1, points: 20}); // a name, and any JSON value
```

Values go to the page with the node **Send to Web Browser**, which sends whenever its value
changes. The page listens:

```js
const stop = phantom.on('level', value => { bar.style.width = value * 100 + '%'; });
```

- With `keep`, as it is at first, a value holds until the next: only the newest is told when
  they come faster than they can be, and a page that is loaded again, is reached by a link or
  listens only later is told it as well.
- Without, it is something that happens, like a hit: told once, each in its turn, and to
  nobody who comes later.

`phantom` is there in the page itself, not in frames within it, and only here: a page that
is also opened elsewhere asks `window.phantom?.send(...)`.

## Dependencies

- CEF, as its project builds it (`conan/recipes/cef`, downloaded by Conan: about 100 MB,
  360 MB in the bundle on Linux).

## Build

```sh
cmake -B build -DPH_ENABLE_BROWSER=ON
```

## Notes

- A 3D screen whose page is not to be used, a Media Player alone, lets pointers through to
  what is behind it.
- The keyboard is the page's only while one of its fields has the focus, so that the keys of
  a graph go on working. Escape gives it back.
- Not in a page: a menu under the right button, dragging and dropping (moving things with
  pointer events works), choosing files, downloads, `alert`.
- Pages run in a program of their own (`runtime/<platform>/PhBrowserHelper`), one for all
  pages of the application. When it ends unexpectedly it is started again.
- No H.264 or AAC: CEF's builds leave out what needs a patent licence. VP9, AV1, Opus,
  MP3 and FLAC play.
- Chromium shuts pages in (its sandbox). On Linux that needs unprivileged user namespaces,
  which some systems restrict (Ubuntu since 24.04): there it runs without, says so in the
  log, and should be shown only pages you trust.
- Pages from the internet need a current browser. Move the recipe on to a new CEF
  regularly: the version and the checksums are in `conan/recipes/cef/all/conandata.yml`.
- Cookies and what pages store are kept per machine, in the user's local folder
  (`browser/profile-N`), beside Chromium's log.
- `PH_BROWSER_STDERR=1` shows what Chromium writes in the terminal (Linux, macOS).
- `PH_BROWSER_NO_GPU=1` has pages drawn as on a machine without a graphics card.
