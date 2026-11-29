# Sources and licenses

The Amiga library/Resident organization follows Michal Schulz's
[VideoCore.card](https://github.com/michalsc/VideoCore.card), revision
`8deb024c6991be89c5f389f405fa4f39660e73ce` (MPL-2.0), and the existing independent
PC card project.
The Amiga binding (`main.c`, headers/build files) is MPL-2.0.

G200ER PLL and display-register programming in `g200er.c` and `hardware.c`
is adapted from the permissively licensed X.Org
[xf86-video-mga 2.1.0 release](https://xorg.freedesktop.org/archive/individual/driver/xf86-video-mga-2.1.0.tar.xz),
principally `src/mga_dacG.c`, `src/mga_driver.c`, and `src/mga_reg.h`.
The release archive's SHA-256 is:

`7bf85dbf4efa17b7cdd483be8f61cf11fd73d0310514b6ae10d89358de63ab73`

Its complete original notice collection is preserved in `COPYING.Xorg` and
installed with the driver. These files retain the upstream notices and use
MIT terms for the new adaptation. No GPL Matrox/Linux driver implementation
is included. The adaptation replaces X server PCI/MMIO/time operations with
public Amiga `pcie.library` and `timer.device` calls. It restricts PLL fields
to their actual encoded width, preserves the caller's timing instead of
silently changing stripe-producing totals, and exposes P96 clock indices.

The published Matrox MGA-G200 specification, document 10582-MS-0301,
November 30, 1998, sections 3-270 and 4-65/66, was consulted for framebuffer
pitch and the 21-bit start address, including CRTCEXT0 bit 6. The specification
is a hardware reference; its copyrighted text is not included here. ER-specific
PLL and tag-FIFO programming come from the X.Org source above.

The public P96 development documentation and its SDK define the callback ABI.
The SDK's Cirrus example establishes that ModeInfo sync starts are offsets
from visible width/height and that the polarity flags select negative sync.
No Cirrus implementation or P96 binary is copied or patched. Users supply P96.
