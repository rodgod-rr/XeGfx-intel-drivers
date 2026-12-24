# Standalone HDMI helper tests

Run from a repository checkout:

```sh
bash harness/hdmi/run.sh
CXX=clang++ bash harness/hdmi/run.sh
```

These six portable C++17 tests use synthetic VBT and fake register I/O,
sanitized EDID fixtures and standard timing data. No kernel build, device
access, privileged operation, EFI change or IOGraphics service is needed.

- DDC: unique fixed DDI B VBT route, EDID bounds/checksums, busy, unplug,
  NAK, timeout and restricted register writes.
- Clock (harness-only diagnostic, not a driver header): isolated TGL DPLL1 85.5 MHz probe, lock and rollback; no DDI routing.
- Catalogue: 38 known progressive timing IDs, only advertised modes admitted,
  malformed EDID and a sink without 1080p; not every mode is physically tested.
- Timing/AVI: TGL PLL calculation and infoframe checksum/VIC across the catalogue.
- ELD: stereo PCM 48 kHz/16-bit, two verified sink EDIDs and invalid checksum.
- Extensions/RGB: checked partial EDID, CTA after DisplayID, multiple CTA blocks,
  cross-block ELD, malformed extension refusal, QS versus YQ and Q/checksum
  tests on all 38 timing IDs.

The DDC reader is still deliberately bounded to base plus first extension
in the fixed 256-byte buffer. The parser accepts this verified prefix even
when more extensions are advertised and walks every supplied CTA block
when a longer contiguous EDID is provided. Missing blocks are not read or
invented; E-DDC segment-pointer transport and DisplayID timing decoding
are separate integration work. The RGB helper selects the standard range
without QS and permits an explicit preference with QS. The AVI packet
signals the actual range only when selection is supported or it matches
the mode default. Part 2 must program the corresponding physical output
range; these tests do not change the current driver's output.

The helpers are intentionally **not wired into the driver** in this change.
They are scoped to the existing TGL physical DDI B assumptions; the caller
in a future change must check board, VBT, ownership, power, clocks and locking.
They are not a generic link-training or high-refresh implementation.

EDID fixtures: numeric and ASCII serials and manufacture dates were replaced,
base-block checksum recomputed, timings and audio descriptors retained. No user
paths, EFI, logs, firmware, Apple binaries or machine-specific credentials
are included. See `licenses/XeGfx-HDMI-references.txt` and the project LICENSE
for source provenance and licensing.
