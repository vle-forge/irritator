# Irritator in a browser

## Build

Tested with Emscripten 7.0.5. The version 3.1.6 of Ubuntu 24.04 is too old: its
C++ library has no `<memory_resource>`.

```sh
source /opt/emsdk/emsdk_env.sh
emcmake cmake -G Ninja -B build-web -DCMAKE_BUILD_TYPE=Release -DWITH_NATIVE_ARCH=OFF
ninja -C build-web irritator-gui
```

If you can not write in the directory of the emsdk, give another cache to
Emscripten, after `emsdk_env.sh` which clears this variable:

```sh
export EM_CACHE="$HOME/.emscripten_cache"
```

`ctest --test-dir build-web` runs the tests with node, after a complete build.

Files to publish, from `build-web/app/gui`: `index.html`, `index.js`,
`index.wasm`, `index.data`, `irritator-web.js`, `coi-serviceworker.min.js` and
`coi-serviceworker.LICENSE`. They come from the same build: publish them
together.

## Server

The page needs https (or localhost) and, for the threads, the headers COOP and
COEP. Without them `coi-serviceworker.min.js` adds them in the browser, at the
cost of a reload at the first visit. Give them to this directory only: they
would block the images and scripts that other pages take from other sites.

`no-cache` lets the browser keep the files but check them at each visit:
otherwise an update may mix two builds.

nginx:

```nginx
location /irritator/ {
    add_header Cross-Origin-Opener-Policy same-origin always;
    add_header Cross-Origin-Embedder-Policy require-corp always;
    add_header Cache-Control no-cache always;
    gzip on;
    gzip_types text/javascript application/javascript application/wasm application/octet-stream;
}
```

Apache, with `a2enmod headers deflate`:

```apache
<Location "/irritator/">
    Header always set Cross-Origin-Opener-Policy same-origin
    Header always set Cross-Origin-Embedder-Policy require-corp
    Header always set Cache-Control no-cache
    AddType application/wasm .wasm
    SetOutputFilter DEFLATE
</Location>
```

## Memory

A page has at most 4 GB, the limit of WebAssembly in 32 bits. Leaves simulated
in Chromium 159 in the mode Complete, all but the first written by
`irritator-leaf components <directory> --full-leaf --area <mm2>`:

| Leaf                       | Memory of the page |
|----------------------------|--------------------|
| 0.5 mm² (with the page)    | 0.4 GB             |
| 2 mm²                      | 1.8 GB             |
| 6 mm²                      | 3.6 GB             |
| 12 mm²                     | not enough memory  |

The mode Debug keeps the past states to go back. They fill the memory with a
large model, even with the leaf of 0.5 mm²: use the mode Complete.

## Files of the user

The home directory of the virtual file system (`/home/web_user`) is stored in
IndexedDB: each browser keeps its own files, nothing goes to the server. One
tab at a time writes them, the others work without keeping their changes.

A save stays in the browser. The file is downloaded only if the browser does
not keep it: second tab, storage refused. The menu Irritator downloads all the
files in a zip.

`index.html?recovery` does not start Irritator: it downloads or deletes the
stored files, for the day one of them stops the application at each visit.

## Third party

`coi-serviceworker.min.js` is the file of the npm package `coi-serviceworker`
0.1.7 (MIT, <https://github.com/gzuidhof/coi-serviceworker>), unchanged. Its
SHA-256:

```
03d2f35be3249f5eeb4e214c5daf2be8067e2b24630aaef26a1247b723f2d05d
```
