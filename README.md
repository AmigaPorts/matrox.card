# matrox.card

Picasso96 driver for the Matrox G200ER (`102b:0534`) on AmigaOS 3.x. It supports indexed
8-bit, RGB555, RGB565 and 32-bit display modes. Rectangle copies, solid fills and
monochrome text templates use the G200ER drawing engine.

Install `matrox.card` in `LIBS:Picasso96/`, select `BOARDTYPE=matrox` in the Picasso96
monitor tooltypes, and configure the screen mode in P96 preferences. Requires Picasso96
and `pcie.library` 2.0 or later.

When the monitor supplies EDID, the driver publishes it as `ENV:P96-G200ER-<unit>.edid`.
`P96Modes` reads it automatically and adds screen modes for an existing G200ER
profile to a new settings file. [P96Modes source](https://github.com/MBeijer/Emu68-tools/tree/feature/wip/P96Modes)

```text
P96Modes DEVS:Picasso96Settings RAM:Picasso96Settings.new ALL BOARD=G200ER
```

## Building

Use an `m68k-amigaos` cross-toolchain with the AmigaOS SDK, the Picasso96 developer
headers, `sfdc`, CMake, Git and `xxd`.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX="$PWD/install" \
    -DM68K_CPU=custom -DM68K_FPU=custom -DM68K_CRT=custom
cmake --build build --parallel
cmake --build build --target install
```

The build produces `build/matrox.card` and its ROM embedding header, `build/matrox.card.h`.

## License

MPL-2.0 with MIT-licensed X.Org hardware routines. [Sources and notices](SOURCES.md).
