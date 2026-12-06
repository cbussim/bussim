# Claim sample pair — host test harness

Host-runnable test for the IRQ bus claim sample pair, built for
spec section 17 item 4 (verification-completion conditions that
Claude's order model left out). The sample sources are compiled
**unmodified**; everything they depend on (FSP IOPORT/ICU, BSP
delays, FreeRTOS, FreeRTOS+TCP) is provided by the stubs here.

## Sources under test

- `../master-claim/ra8d/sample_present.c` (slave, RA8D)
- `../master-claim-r2/bus_reader_thread_entry.c` (master, RA8P)
- `../master-claim/ra8p/sample_bus.c` / `sample_bus.h`, `b3_report.c`

Headers that belong to the bench projects and are not in this
repository are stubbed locally: `bus_reader_thread.h`
(FSP-generated) and `b2_observe.h` (LED helper, a no-op here).
`sample_present.h` and `b3_report.h` are the real ones from
`../ra8d` and `../ra8p`.

## Model

- **Wires** (`hal_stub.c`): CLEAR, VALID_A, VALID_B, IRQ2, IRQ0,
  WR and the 16-bit data bus are shared state. Each board
  addresses its own board's pin constants (some constants
  collide across boards), so accesses resolve through the
  calling side; IRQ callbacks are delivered synchronously on a
  falling edge, in the receiving side's context, and are pended
  while the receiving side is in a critical section, like the
  real interrupt mask. Both sides driving the data bus at once
  is counted as a conflict.
- **Time** (`rtos_shim_vt.c`): virtual clock in microseconds.
  Each task runs in its own host thread but only one runs at a
  time (lock-step): a task runs until it blocks in `vTaskDelay`
  or a BSP software delay, then the scheduler advances the
  clock to the earliest wake time and runs the due tasks in a
  fixed order (slave → master → report, or master → slave in
  case a2). BSP busy delays block for their real duration, so
  the other board's task runs during a WR pulse or a B drain,
  as on the real pair. Tick length is 1 ms per board; case a3
  builds the slave with a 999 µs tick (independent crystals).
- **SAMPLE_B_STOP_MS**: used exactly as defined in
  `sample_bus.h` (300000 ms). No override seam was needed: the
  virtual clock makes a 305 s run take seconds of wall time.

## Cases

- **a1 / a2 / a3** (§17 item 4, first case): B-direction WR
  interleave at the `s_offer_active` switching boundary. Full
  traffic through phases 1–3 (210 s virtual; B blocks of 2/4
  words in phase 2, 2/4/16 words in phase 3, in every A gap).
  Asserted at every status block (357 of them): `dAck == 0`,
  `dClm == 0`; continuously: no data-bus conflict, `ngA == 0`,
  `stNgB == 0`, `stAnom == 0`, slave anomalies 0, ring
  overruns 0, no wait timeouts, no halt. a1/a2 differ only in
  scheduler step order; a3 adds the clock drift.
  - What the run shows about the boundary moments: the gap
    claim's CLEAR falling edge lands 0–6 µs after VALID_A
    falls (measured on the wires), so the first B strobe after
    every block end is classified with `s_offer_active == 0`
    and the last ack of every block with `s_offer_active == 1`,
    2550 times per run, with no miscount. The closest a claim
    ever came to the *next* offer was ≈49 ms before it
    (measured): the sources' own timing (claim right after a
    block, next offer due 50 ms later) never lets a claim land
    inside an offer window, so `bYld`, `bDef` and `aAbt` stay
    0 — those robustness paths are not exercised by the pair's
    own timing, in either step order or with drift.
- **b** (§17 item 4, second case; spec §6 end-of-run
  collation): traffic runs past `SAMPLE_B_STOP_MS`; B
  generation stops, the B FIFO empties (quiet), two more
  status blocks arrive. Asserted: `fin == 1`,
  `dBlkB == 0`, `dWB == 0`, B totals frozen after `fin` while
  A traffic continues, and the same invariants as case (a)
  throughout (517 status blocks).

## Run

```sh
./build.sh            # build both binaries and run a1, a2, b, a3
./build.sh build-only
HARNESS_LIMIT_MS=20000 ./build/test_pair a1   # short smoke run
```

Results of the 2026-12-04 run: all four cases PASS (see the
case summaries printed by the binaries; key counters in the
commit-free working tree only — this directory is not
committed).
