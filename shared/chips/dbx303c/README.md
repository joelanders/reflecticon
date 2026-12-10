# dbx 303C TYPE II card

`dbx303c.hpp`: the dbx 303C noise-reduction card as the Eventide units use it: a 2:1 compressor before
the converter and 1:2 expanders after it. The signal networks are exact s-domain transfer functions of
the drawn circuit; the VCA and RMS detector are behavioural.

Where it comes from: the Eventide H949 technical manual draws the card (PDF p32), and the H949 research
project modelled it (`eventide-h949/emu/analog.py`). This is that model's C++ port, written for the H949
machine (`h949/core/analog.hpp`) and moved here unchanged on 2026-12-10 when the H910 came to use it.
The filter design it is built on is `shared/core/sdomain.hpp`.

What is not from the drawing (HYPOTHESIS or PLACEHOLDER, as in `h949/core/SOURCE.md`): the detector
constant (taken as exactly the one that gives 2:1 and 1:2), the RMS averaging time (C15 / R33 "select
per spec", values not printed) and, on the record card, the H949's external Sallen-Key high-pass in the
detector path. The H910 manual shows its 303A modules only as boxes, with a different detector
pre-emphasis network around the compressor (a T-network, not the H949's Sallen-Key); the H910 machine
uses this card as it is (`h910/core/SOURCE.md`).

Licence: the repository's (`LICENSE`).

Used by: `h949`, `h910`. Run both machines' check tools after a change.
