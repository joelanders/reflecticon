# TMS32010

`tms32010.h`, `tms32010.cpp`: a TMS32010 / TMS320M10 interpreter, one instruction per call, with the
program, data and port buses as virtual hooks so each board wires its own memories and I/O.

Where it comes from: ours, written for the Korg DVP-1 research project from TI's *TMS32010 User's
Guide* (1985) and *First-Generation TMS320 User's Guide* (1987) (bitsavers.org); each instruction
names the page it follows. It is not derived from MAME's `tms32010.cpp`. It sat in `dvp1/core/` and
moved here unchanged on 2026-12-18 when the H3000 came to use it (its three PELs).

Licence: the repository's (`LICENSE`).

Used by: `dvp1`, `h3000`. Run both machines' check tools after a change.
