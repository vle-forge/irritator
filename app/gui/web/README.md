# Irritator in a browser

## Build

```sh
emcmake cmake -G Ninja -B build-web -DCMAKE_BUILD_TYPE=Release -DWITH_NATIVE_ARCH=OFF
ninja -C build-web irritator-gui
```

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

## Files of the user

The home directory of the virtual file system (`/home/web_user`) is stored in
IndexedDB: each browser keeps its own files, nothing goes to the server. One
tab at a time writes them, the others work without keeping their changes.

`index.html?recovery` does not start Irritator: it downloads or deletes the
stored files, for the day one of them stops the application at each visit.
