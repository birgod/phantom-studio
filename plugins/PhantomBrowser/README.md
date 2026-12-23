# PhantomBrowser

Web pages as pictures with sound, in Chromium (through [CEF](https://github.com/chromiumembedded/cef)).
New Asset > Web Browser; show it wherever a camera goes: a Media Player, a texture.

- A site, or an HTML file of the project. A file's page may use everything in the
  project's assets (module scripts, `fetch`, video), and is loaded again when a file
  it uses changes.
- Transparent where the page has no background, if asked for.
- WebGL on the graphics card; pages may play sound and video by themselves.
- Sound goes to the mixer, once however many show the page.

## Dependencies

- CEF, as its project builds it (`conan/recipes/cef`, downloaded by Conan: about 100 MB,
  360 MB in the bundle on Linux).

## Build

```sh
cmake -B build -DPH_ENABLE_BROWSER=ON
```

## Notes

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
