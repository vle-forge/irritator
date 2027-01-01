// Copyright (c) 2026 INRAE Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

// The browser side of Irritator: keeps the home directory between two visits
// (IndexedDB), imports the dropped files and gives files to the user.
'use strict';

var Module = (() => {
  // Given to the application as HOME. IDBFS also names its database after it.
  const home = '/home/web_user';
  const known = ['.irt', '.pirt', '.dot', '.desc', '.csv', '.irb', '.bin', '.f64'];
  const nameMax = 63; // Bytes in irt::file_path_str and directory_path_str.

  const recovery = new URLSearchParams(location.search).has('recovery');
  const byId = id => document.getElementById(id);
  const bytes = str => new TextEncoder().encode(str);

  let started = false;   // main() succeeds.
  let ready = false;     // The application runs.
  let reloading = false; // The page reloads itself: no question to the user.

  const status = text => {
    byId('status').textContent = text;
    byId('status').hidden = !text;
  };

  // ---------------------------------------------------------------- storage

  const storage = {
    kept: false, // This page is the one that writes in IndexedDB.
    last: '',    // Snapshot of the files in IndexedDB.
    seen: '',    // Snapshot at the previous tick.
    age: 0,      // Ticks since the first change not stored.
    busy: null,  // Promise of the running write.

    // A second page only reads: IDBFS removes from IndexedDB the files that a
    // page does not have, so two writers would delete each other's files. The
    // delay lets a reloaded page release its lock.
    async lock() {
      if (!navigator.locks) return true;
      return new Promise(resolve => {
        navigator.locks.request('irritator-storage',
          { signal: AbortSignal.timeout(1500) },
          () => { resolve(true); return new Promise(() => {}); })
          .catch(() => resolve(false));
      });
    },

    async load() {
      const { FS, IDBFS } = Module;
      const locked = await this.lock();
      FS.mount(IDBFS, {}, home);
      const error = await new Promise(resolve => FS.syncfs(true, resolve));
      if (error) {
        // Without the stored files, a write would remove them.
        console.error('storage: ' + error);
        return;
      }
      this.last = this.seen = this.snapshot();
      this.kept = locked;
    },

    snapshot() {
      const { FS } = Module;
      const all = [];
      const walk = dir => {
        for (const name of FS.readdir(dir)) {
          if (name === '.' || name === '..') continue;
          const path = dir + '/' + name, stat = FS.stat(path);
          all.push(path + ':' + stat.mtime.getTime() + ':' + stat.size);
          if (FS.isDir(stat.mode)) walk(path);
        }
      };
      walk(home);
      return all.join('\n');
    },

    // Writes the changes, if any. Resolves to true once all is stored.
    async flush() {
      if (!this.kept) return false;
      while (this.busy) await this.busy;
      const now = this.snapshot();
      if (now === this.last) return true;

      this.busy = new Promise(resolve => Module.FS.syncfs(false, resolve));
      const error = await this.busy;
      this.busy = null;
      this.age = 0;
      if (error) {
        this.kept = false;
        notice('Your browser refuses to store your files (' + error +
               '). Download them before you leave: menu Irritator.');
        return false;
      }
      this.last = now;
      return true;
    },

    // Waits for a quiet second, at most thirty: a simulation may write a large
    // file for a long time.
    tick() {
      if (!this.kept || this.busy) return;
      const now = this.snapshot();
      if (now !== this.last && (now === this.seen || ++this.age >= 30))
        this.flush();
      this.seen = now;
    },
  };

  let noticeTimer = 0;
  const notice = text => {
    byId('notice').textContent = text;
    byId('notice').hidden = false;
    clearTimeout(noticeTimer);
    noticeTimer = setTimeout(() => { byId('notice').hidden = true; }, 8000);
  };
  // -------------------------------------------------------------------- zip

  const crcTable = Uint32Array.from({ length: 256 }, (_, n) => {
    for (let k = 0; k < 8; ++k) n = n & 1 ? 0xedb88320 ^ (n >>> 1) : n >>> 1;
    return n >>> 0;
  });
  const crc32 = data => {
    let c = 0xffffffff;
    for (const b of data) c = crcTable[(c ^ b) & 0xff] ^ (c >>> 8);
    return (c ^ 0xffffffff) >>> 0;
  };

  // [name, Uint8Array][] -> Blob, without compression.
  const zip = files => {
    const parts = [], central = [];
    let offset = 0;
    for (const [name, data] of files) {
      const raw = bytes(name);
      const common = new DataView(new ArrayBuffer(26));
      common.setUint16(0, 20, true); common.setUint16(2, 0x0800, true);
      common.setUint16(8, 0x21, true);
      common.setUint32(10, crc32(data), true);
      common.setUint32(14, data.length, true); common.setUint32(18, data.length, true);
      common.setUint16(22, raw.length, true);
      parts.push(new Uint8Array([0x50, 0x4b, 3, 4]), common.buffer, raw, data);
      const tail = new DataView(new ArrayBuffer(14));
      tail.setUint32(10, offset, true);
      central.push(new Uint8Array([0x50, 0x4b, 1, 2, 20, 0]), common.buffer, tail.buffer, raw);
      offset += 30 + raw.length + data.length;
    }
    const size = central.reduce((n, p) => n + p.byteLength, 0);
    const end = new DataView(new ArrayBuffer(22));
    end.setUint32(0, 0x06054b50, true);
    end.setUint16(8, files.length, true); end.setUint16(10, files.length, true);
    end.setUint32(12, size, true); end.setUint32(16, offset, true);
    return new Blob([...parts, ...central, end.buffer], { type: 'application/zip' });
  };

  // Blob -> [name, Uint8Array][], stored or deflated entries.
  const unzip = async blob => {
    const buffer = await blob.arrayBuffer(), view = new DataView(buffer);
    let end = buffer.byteLength - 22;
    while (end >= 0 && view.getUint32(end, true) !== 0x06054b50) --end;
    if (end < 0) throw new Error('not a zip file');

    const files = [];
    let at = view.getUint32(end + 16, true);
    for (let n = view.getUint16(end + 10, true); n > 0; --n) {
      if (view.getUint32(at, true) !== 0x02014b50) throw new Error('damaged zip file');
      const flags = view.getUint16(at + 8, true), method = view.getUint16(at + 10, true);
      const crc = view.getUint32(at + 16, true), size = view.getUint32(at + 20, true);
      const nameSize = view.getUint16(at + 28, true), local = view.getUint32(at + 42, true);
      const name = new TextDecoder().decode(new Uint8Array(buffer, at + 46, nameSize));
      at += 46 + nameSize + view.getUint16(at + 30, true) + view.getUint16(at + 32, true);

      if (name.endsWith('/')) continue;
      if (flags & 1) throw new Error('encrypted zip file');
      if (method !== 0 && method !== 8) throw new Error('unknown zip compression');

      const from = local + 30 + view.getUint16(local + 26, true) + view.getUint16(local + 28, true);
      let data = new Uint8Array(buffer, from, size);
      if (method === 8)
        data = new Uint8Array(await new Response(new Blob([data]).stream()
          .pipeThrough(new DecompressionStream('deflate-raw'))).arrayBuffer());
      if (crc32(data) !== crc) throw new Error('damaged zip file: ' + name);
      files.push([name, data]);
    }
    return files;
  };

  // ----------------------------------------------------------------- import

  const readEntry = async (entry, prefix, out) => {
    if (entry.isFile) {
      out.push([prefix + entry.name,
                await new Promise((ok, ko) => entry.file(ok, ko))]);
      return;
    }
    const reader = entry.createReader();
    for (;;) { // By batches of 100 entries.
      const some = await new Promise((ok, ko) => reader.readEntries(ok, ko));
      if (!some.length) return;
      for (const child of some) await readEntry(child, prefix + entry.name + '/', out);
    }
  };

  // The directories that the files give to each other: a file dropped without
  // its directory goes where the others search it.
  const wantedDirectories = files => {
    const dirs = new Map();
    const reference = /"(?:component-)?directory"\s*:\s*"([^"\\\/]+)"\s*,\s*"(?:component-)?file"\s*:\s*"([^"\\\/]+)"/g;
    for (const f of files)
      if (/\.p?irt$/.test(f.name))
        for (const [, dir, name] of new TextDecoder().decode(f.data).matchAll(reference))
          dirs.set(name, dir);
    return dirs;
  };

  // [path, Blob][] -> { files: { dir, name, data }[], ignored: path[] }
  const prepare = async sources => {
    const raw = [], ignored = [];
    for (const [path, blob] of sources) {
      if (/\.zip$/i.test(path)) raw.push(...await unzip(blob));
      else raw.push([path, new Uint8Array(await blob.arrayBuffer())]);
    }

    const files = [];
    for (const [path, data] of raw) {
      const parts = path.split(/[\/\\]/).filter(p => p);
      if (parts.some(p => p.startsWith('.') || p === '__MACOSX')) continue;
      const name = parts.pop(), dir = parts.pop();
      if (known.some(ext => name.endsWith(ext)) &&
          bytes(name).length <= nameMax && bytes(dir ?? '').length <= nameMax)
        files.push({ dir, name, data });
      else
        ignored.push(path);
    }

    const dirs = wantedDirectories(files);
    const loose = files.filter(f => !f.dir);
    const other = loose.map(f => dirs.get(f.name)).find(d => d) ?? 'import';
    for (const f of loose) f.dir = dirs.get(f.name) ?? other;
    return { files, ignored };
  };

  const same = (a, b) => a.length === b.length && a.every((v, i) => v === b[i]);

  const importFiles = async sources => {
    const { FS } = Module;
    if (!Module.irtUserDir) throw new Error('no directory for your files');
    const { files, ignored } = await prepare(sources);
    const added = [], replaced = [];
    let identical = 0;

    for (const f of files) {
      f.path = Module.irtUserDir + '/' + f.dir + '/' + f.name;
      if (!FS.analyzePath(f.path).exists) added.push(f);
      else if (same(FS.readFile(f.path), f.data)) ++identical;
      else replaced.push(f);
    }

    const write = list => {
      for (const f of list) {
        FS.mkdirTree(Module.irtUserDir + '/' + f.dir);
        FS.writeFile(f.path, f.data);
      }
    };

    // A component in memory may be used by others and by open projects: to
    // replace one, the application starts again from the files.
    let refused = 0;
    if (replaced.length) {
      const names = replaced.slice(0, 10).map(f => f.dir + '/' + f.name).join('\n') +
        (replaced.length > 10 ? '\n…' : '');
      if (!storage.kept)
        refused = replaced.length;
      else if (confirm(replaced.length + ' file(s) already exist with another content:\n\n' +
                       names + '\n\nReplace them? Irritator restarts and unsaved changes are lost.' +
                       '\nCancel keeps the existing files.')) {
        write(added);
        write(replaced);
        if (await storage.flush()) {
          reloading = true;
          location.reload();
        }
        return;
      } else
        refused = replaced.length;
    }

    write(added);
    if (added.length) Module._irt_web_files_added();
    storage.flush();

    const text = [];
    if (added.length) {
      const dirs = [...new Set(added.map(f => f.dir))].join(', ');
      text.push(added.length + ' file(s) added in user: ' + dirs);
    }
    if (identical) text.push(identical + ' already there');
    if (refused) text.push(refused + ' existing kept' + (storage.kept ? '' :
      ' (Irritator is open in another tab)'));
    if (ignored.length) text.push(ignored.length + ' ignored: ' + ignored.slice(0, 3).join(', '));
    notice(text.join(' · ') || 'Nothing to import');
  };

  const importOrTell = sources =>
    importFiles(sources).catch(e => notice('Import failed: ' + e.message));

  let dropTimer = 0;
  const hasFiles = event => ready && event.dataTransfer?.types.includes('Files');
  addEventListener('dragover', event => {
    if (!hasFiles(event)) return;
    event.preventDefault();
    event.dataTransfer.dropEffect = 'copy';
    byId('drop').hidden = false;
    clearTimeout(dropTimer);
    dropTimer = setTimeout(() => { byId('drop').hidden = true; }, 200);
  });
  addEventListener('drop', event => {
    if (!event.dataTransfer?.types.includes('Files')) return;
    event.preventDefault(); // Otherwise the browser leaves the page.
    byId('drop').hidden = true;
    if (!ready) return;
    // The list is empty after the first await: takes the entries now.
    const entries = [...event.dataTransfer.items]
      .filter(item => item.kind === 'file')
      .map(item => item.webkitGetAsEntry()).filter(entry => entry);
    (async () => {
      const sources = [];
      for (const entry of entries) await readEntry(entry, '', sources);
      await importOrTell(sources);
    })().catch(e => notice('Import failed: ' + e.message));
  });

  const pickFiles = () => {
    const input = document.createElement('input');
    input.type = 'file';
    input.multiple = true;
    input.accept = [...known, '.zip'].join(',');
    input.onchange = () => importOrTell([...input.files].map(f => [f.name, f]));
    input.click();
  };

  // ----------------------------------------------------------------- export

  const save = (blob, name) => {
    const a = document.createElement('a');
    a.href = URL.createObjectURL(blob);
    a.download = name;
    a.click();
    setTimeout(() => URL.revokeObjectURL(a.href), 10000);
  };

  // A download only if the browser does not keep the file.
  const fileSaved = async path => {
    const name = path.substring(path.lastIndexOf('/') + 1);
    if (await storage.flush())
      notice('Saved in this browser: ' + name);
    else // slice(): a Blob refuses a view on a SharedArrayBuffer.
      save(new Blob([Module.FS.readFile(path).slice()]), name);
  };

  const downloadUserFiles = () => {
    const { FS } = Module;
    if (!Module.irtUserDir) { notice('No directory for your files'); return; }
    const files = [];
    const walk = (dir, prefix) => {
      for (const name of FS.readdir(dir)) {
        if (name === '.' || name === '..') continue;
        const path = dir + '/' + name;
        if (FS.isDir(FS.stat(path).mode)) walk(path, prefix + name + '/');
        else files.push([prefix + name, FS.readFile(path).slice()]);
      }
    };
    walk(Module.irtUserDir, '');
    if (files.length) save(zip(files), 'irritator.zip');
    else notice('No file saved yet');
  };

  // --------------------------------------------------------------- recovery

  // A stored file may stop Irritator at each visit: with ?recovery, the page
  // reads IndexedDB without the application.
  const openDatabase = () => new Promise((ok, ko) => {
    const request = indexedDB.open(home); // In the version of IDBFS.
    request.onupgradeneeded = () => request.transaction.abort(); // No file.
    request.onsuccess = () => ok(request.result);
    request.onerror = () => ko(request.error);
  });

  // IDBFS creates a single store.
  const openStore = (db, mode) => {
    const name = db.objectStoreNames[0];
    return db.transaction(name, mode).objectStore(name);
  };

  const storedFiles = async () => {
    const db = await openDatabase().catch(() => null);
    if (!db) return [];
    return new Promise((ok, ko) => {
      const files = [];
      const request = openStore(db, 'readonly').openCursor();
      request.onerror = () => ko(request.error);
      request.onsuccess = () => {
        const cursor = request.result;
        if (!cursor) { db.close(); ok(files); return; }
        const at = cursor.key.indexOf('/components/');
        if (cursor.value.contents && at >= 0)
          files.push([cursor.key.substring(at + 12), cursor.value.contents]);
        cursor.continue();
      };
    });
  };

  const showRecovery = async () => {
    const files = await storedFiles();
    const button = (text, action) => {
      const b = document.createElement('button');
      b.textContent = text;
      b.onclick = action;
      return b;
    };
    const start = () => { location.href = location.pathname; };
    const text = document.createElement('p');
    text.textContent = files.length + ' file(s) of yours are stored in this browser.';
    const list = [text];
    if (files.length)
      list.push(button('Download them (.zip)', () => save(zip(files), 'irritator.zip')));
    list.push(button('Start Irritator', start));
    list.push(button('Delete all and start', async () => {
      if (!confirm('Delete your files and your settings from this browser? This cannot be undone.'))
        return;
      const db = await openDatabase().catch(() => null);
      if (!db) return start();
      const files = openStore(db, 'readwrite');
      files.clear();
      files.transaction.oncomplete = start;
    }));
    status('');
    byId('recovery').append(...list);
    byId('recovery').hidden = false;
  };

  const stopped = what => {
    if (reloading || byId('stopped')) return;
    ready = false;
    // A crash in a thread gives no message.
    status('Irritator stopped (' +
           (what || 'unexpected error, perhaps not enough memory') + '). ');
    const link = document.createElement('a');
    link.id = 'stopped';
    link.href = '?recovery';
    link.textContent = 'Get your files or restart';
    byId('status').append(link);
  };

  addEventListener('error', event => {
    if (event.error instanceof WebAssembly.RuntimeError ||
        /worker sent an error|unreachable|Aborted/.test(event.message))
      stopped(event.message);
  });

  // ----------------------------------------------------------------- module

  const fit = () => { if (ready) Module._irt_web_resize(innerWidth, innerHeight); };
  addEventListener('resize', fit);

  addEventListener('visibilitychange', () => {
    if (ready && document.visibilityState === 'hidden') storage.flush();
  });
  addEventListener('beforeunload', event => {
    if (ready && !reloading && Module._irt_web_have_unsaved()) event.preventDefault();
  });

  if (!self.crossOriginIsolated && !('serviceWorker' in navigator))
    status('This page needs https and the COOP/COEP headers.');

  return {
    canvas: byId('canvas'),
    // Emscripten clears the status after main(), even if it failed.
    setStatus: text => { if (!byId('stopped')) status(text); },
    onAbort: stopped,
    preRun: [() => {
      // The files are there before main(). Never removed for the recovery: the
      // application does not start.
      Module.ENV.HOME = home;
      Module.addRunDependency('irritator-storage');
      if (recovery) { showRecovery(); return; }
      storage.load().catch(e => console.error('storage: ' + e))
        .finally(() => Module.removeRunDependency('irritator-storage'));
    }],
    postRun: [() => setTimeout(() => {
      if (!started) { stopped('it does not start'); return; }
      ready = true;
      fit();
      setInterval(() => storage.tick(), 1000);
      if (!storage.kept)
        notice('Your files are not kept in this tab (Irritator is open in another one, ' +
               'or your browser refuses to store them). Download them before you leave.');
    }, 0)],
    irtUserDir: '', // Set by main(), empty without directory.
    irtStarted: () => { started = true; },
    irtFailed: stopped,
    irtPickFiles: pickFiles,
    irtFileSaved: path => fileSaved(path)
      .catch(e => notice('The browser does not save the file: ' + e.message)),
    irtDownloadUserFiles: downloadUserFiles,
  };
})();
