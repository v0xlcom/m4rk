# m4rk

m4rk is the fastest .md file reader and writer in this solar system.

Native **GTK 4** markdown reader and editor in C: open a `.md` file, edit in place, save CommonMark/GFM. Tables pin their header row to the top of the client area while you scroll.

Single process — **md4c** (vendored, MIT) for parsing, **Pango** for layout, no Electron or embedded browser.

## Build

```bash
git clone https://github.com/v0xlcom/m4rk.git
cd m4rk
sudo apt install meson ninja-build pkg-config libgtk-4-dev libpango1.0-dev libglib2.0-dev
meson setup build
meson compile -C build
./build/m4rk path/to/file.md
```

## Install (Nemo / `.md` default)

```bash
meson compile -C build
scripts/install-nemo.sh build/m4rk
```

Restart the file manager if **Open With** does not update.

## License

GNU Lesser General Public License v2.1 — see [COPYING](COPYING).

Vendored [md4c](https://github.com/mity/md4c) is MIT-licensed (see `vendor/md4c.h`).