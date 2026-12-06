# hc-100us-sample — 100 µs health-check exchange sample

Standalone sample for the 100 µs STC/answer exchange between the RA8P
counterpart and the RA8D simulator (design:
`docs/design/hc-100us-sample-design-2026-11-30.md`).

- RA8P (`ra8p/`): GPT channel 4 periodic interrupt every 100 µs drives
  STC (P101) Low for 2 µs; ANS (P100) both-edges interrupt timestamps
  the answer. Period and latency statistics are measured with the DWT
  cycle counter and reported over UDP every 5 s as `HC-REPORT`.
  `configuration.xml` is the RA8P project configuration (FSP 6.2.0)
  with the GPT module `g_hc_timer` added and the ANS interrupt set to
  both edges. The RA8D project configuration is unchanged from the
  interrupt bus sample.
- RA8D (`ra8d/`): STC falling-edge interrupt (P510, ICU ch3) toggles
  ANS (P509) inside the callback — the immediate answer.

Wiring reuses two of the interrupt bus sample's added wires; the data
bus lines are unused. Bench-verification status is recorded in the
design document, section 8.
