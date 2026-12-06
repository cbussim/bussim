# BusSim Functional Specification

First edition (24 November 2026; revised r6 on 27 November 2026: the authoritative source for the number of replies was updated to 6, per SPEC-189 §3.2, the reference values in §6 were revised, and the way execution values are shown was changed to aggregation over all records)
Subject: BusSim (a general-purpose bus communication simulator built from public specifications)
Basis: BusSim repository commit c70f7d3, and the set of Stage 6 preparation materials (as of 24 November 2026)

The status categories are as follows, and are not to be confused with each other.

- State of determination of the specification: Confirmed / Specification unconfirmed / Material not obtained
- Stage reached in implementation and verification: Design only / Source implemented / Host tested / Formal build completed / Verified on real hardware

## 1. Purpose and Scope

### 1.1 Purpose

BusSim simulates, on an RA8D board, the behaviour of the bus communication of an FPGA, and supplies bus signals and reply data conforming to the specification to the MPU under test, so that the processing capability of that MPU can be measured quantitatively.

The evaluation takes 250 items as the baseline, and raises the load in steps to 400 items, 500 items, 600 items and 900 items, to confirm by actual measurement how far the MPU can process. 900 items is a condition aimed at in the evaluation, and its achievement is not assumed as a premise. A result in which the simulator side could not supply in time is not treated as the capability of the MPU under test.

### 1.2 Scope

- The scope is the evaluation environment on the MPU board side of the device under test. The analogue processing board is outside the scope.
- This document defines the functional specification of the BusSim system as a whole (the PC application, the RA8D simulator main unit, and the counterpart device). The basic design is placed in the "BusSim Basic Design" document, and the specification at the time of publication in the "BusSim Open-Source Release Specification" document.

## 2. System Overview

```
[Windows PC] ── LAN (UDP) ── [RA8D simulator main unit] ── 16-bit bus ── [MPU under test]
   Test control and data generation            FPGA simulation                    or [RA8P counterpart device]
```

| Element | Role |
|---|---|
| Windows PC | Editing, generation and validation of sequences; transfer to the RA8D and execution instructions; recovery of execution records and collation |
| RA8D simulator main unit (AP-RA8D-0A) | Simulation of the FPGA. Sequence execution, and data supply and timing recreation on the 16-bit bus |
| MPU under test | The MPU of the device under test (the object of evaluation. It is incorporated last) |
| RA8P counterpart device (AP-RA8P-0A) | Simulation of the MPU communication part. It acts as the counterpart so that, without incorporating the device under test, the test system alone can be taken through generation → execution → automatic judgment |

The bench configuration fixes the orientation as "FPGA simulation (RA8D) — 16-bit bus — MPU under test — LAN secondary side — PC", and is not connected in the reverse orientation.

![Figure: item placement against azimuth (EMS §6 placement)](figures/fig-azimuth.svg)

The figure is the geometry of the item placement that is the object of the evaluation. The nesting of quadrants, sectors and peak windows determines the shape of the concentration of the load.

## 3. Functional Requirements

### 3.1 PC-Side Functions

| No | Function | Content | Stage reached |
|---|---|---|---|
| F-PC-1 | Project management | Creates, saves and reloads a set of test conditions (a project) (JSON format) | Implemented. Confirmed on Windows in r4; r5 is awaiting judgment |
| F-PC-2 | Event table editing | Grid editing of the event table, and two-way editing with the timing diagram (dragging, axis zoom, selection synchronisation) | Implemented (as above) |
| F-PC-3 | Scenario generation | Generates the event table and region data from conditions of the number of items, the distribution and the injection timing. Handles uniform placement and EMS concentrated placement | Implemented, host tested |
| F-PC-4 | Validity validation | Collates a generated or edited sequence against the validation rules, and shows the points raised | Implemented, host tested |
| F-PC-5 | Host execution | Executes the engine on the PC and confirms the result without real hardware | Implemented, host tested |
| F-PC-6 | Transfer to real hardware and execution instructions | Transfers a sequence to the RA8D and instructs start and stop (CLI real-hardware mode and DeviceClient) | Implemented. One full pass on real hardware is to be confirmed in Stage 6 |
| F-PC-7 | Recovery and collation of execution records | Recovers execution records (EXECLOG) from the RA8D and collates them against the expected values | Implemented. Real hardware is Stage 6 onwards |

### 3.2 Transfer and Session Functions (RA8D)

| No | Function | Content | Stage reached |
|---|---|---|---|
| F-TR-1 | Sequence transfer | Receives the event table and region data in SEQ frames (BEGIN / DATA / RDATA / END), and at END collates them by CRC and settles them | Implemented, host tested |
| F-TR-2 | Session management | A session is fixed to the sender of the first BEGIN, and execution records are sent to that party alone. Frames from another party are rejected without breaking the state | Implemented, host tested |
| F-TR-3 | Execution control | Accepts START (including CRC collation of the table and the data) and STOP. Frames from the same party during execution are rejected as BUSY, with STOP as the sole exception | Implemented, host tested |
| F-TR-4 | Handling of a known defect | The first BEGIN immediately after an interruption of a transfer may be consumed by the session termination processing. In that case, it is recorded as a known defect and retransmitted once. The success of the retransmission is not recorded as the resolution of the defect | Registered as a defect |

### 3.3 Sequence Execution Functions (RA8D)

| No | Function | Content | Stage reached |
|---|---|---|---|
| F-EX-1 | Event execution | Executes the actions PRESENT, IRQ_SET, WAIT_TIME, WAIT_SERVED, WAIT_SYNC, BRANCH, LOOP (up to one level), MARK and END | Implemented, host tested |
| F-EX-2 | Concurrent arbitration | Arbitrates multiple sequences in a common engine. Contention of presentations is recorded | Implemented, host tested |
| F-EX-3 | Arming | When a PRESENT comes within the advance width, it presents in advance, and starts the actual signal at the scheduled time | Implemented, host tested |
| F-EX-4 | Flood injection | Separately from normal evaluation, carries out a flood test that examines the maximum injection rate. The content, order and count of the message set are the same as in standard generation, and the presentation times alone are replaced with continuous injection at a fixed interval (default 50 µs) | Implemented, host tested. Execution on real hardware has not been carried out |

### 3.4 Bus Simulation Functions (RA8D)

| No | Function | Content | Stage reached |
|---|---|---|---|
| F-BUS-1 | Data presentation | The DATA lines are driven (values are placed on the data lines) only while presenting, and are kept in the high-impedance state at other times. The first word is driven in advance, and the next word is driven in advance on the RD release edge | Implemented, host tested. Waveform confirmation on real hardware is Stage 7 |
| F-BUS-2 | Sector notification | The sector signal is issued not as data but on an interrupt line (equivalent to IRQ0) | Implemented, host tested |
| F-BUS-3 | Health check response | In response to an HC request, a response pulse is returned immediately by interrupt. The response deadline is 100 µs (bus profile) | Implemented, host tested. Actual measurement is Stage 7 onwards |
| F-BUS-4 | Write capture | Provision is made up to the port that captures words written from the MPU. Because the conditions under which a write cycle is established are material not obtained (HW-10), the procedure is not implemented | Implemented up to the capture port. The procedure is specification not yet determined |
| F-BUS-5 | Handling of dwell | Where completion of reading dwells, the matter is recorded only, and the data is retained. It is not discarded automatically | Implemented, host tested |

### 3.5 Request and Response Functions (Logical Layer)

| No | Function | Content | Stage reached |
|---|---|---|---|
| F-TX-1 | Management of request and response pairs | Requests and responses are managed as logical pairs. A response is selected in accordance with the packet definitions and the request–response correspondence table, and the correspondence is not embedded in the program | Provisional implementation (the logical layer is implemented and host tested. The physical procedure that forms its input is specification not yet determined) |
| F-TX-2 | Loss protection | The receive FIFO is a single-producer, single-consumer ring; a loss of a word is given a loss marker, the assembly is invalidated, and resynchronisation is performed | Provisional implementation (as above) |
| F-TX-3 | Pending limit | The upper limit of pairs that can be pending at the same time is 8. This is an implementation value, and is not a specification value | Provisional implementation |
| F-TX-4 | Response timeout | Because the specification has not been determined, it is not implemented. It is not inserted by conjecture | Not implemented (specification not yet determined) |

### 3.6 Recording and Diagnostic Functions

| No | Function | Content | Stage reached |
|---|---|---|---|
| F-LG-1 | Execution records | An execution record (40 bytes) is left for each event, and the result is classified (normal, delayed, contended, data not loaded, synchronisation timeout, synchronisation error, budget / range abnormality) | Implemented, host tested |
| F-LG-2 | Sending out of records | Execution records are sent to the session party in execution record frames | Implemented, host tested. Real hardware is Stage 6 onwards |
| F-LG-3 | Reading out of statistics | Statistics of the engine, the backend and the transaction layer (counts, maximum delay, overflow counts and others) can be read out | Implemented, host tested |
| F-LG-4 | Handling of the record limit | The portion beyond the record limit of 8,192 records in the engine is to be identifiable as overflow, rather than being discarded silently. The current implementation has a defect (A-3) in which the portion beyond the limit is lost quietly, and its correction is required before a load test over multiple scans | Registered as a defect. Correction is before Stage 7 |

### 3.7 Counterpart Device Functions (RA8P, Stage 9a)

| No | Function | Content | Stage reached |
|---|---|---|---|
| F-CP-1 | Bus reading | Reads the bus in RD cycles, and records the received words, messages, order, intervals and response times | Design only |
| F-CP-2 | Result reporting and automatic collation | Reports the records to the PC and collates them automatically against the expected values | Design only |
| F-CP-3 | Positioning | Numbers measured against the RA8P are recorded as the capability of the test system, and are not treated as the limit of the device under test | Confirmed as a policy (23 November 2026) |

## 4. Performance Requirements

![Figure: geometry of the scan time](figures/fig-scan-time.svg)

The figure is the geometry of time. The scan (seconds), the peak window (milliseconds), and responses and the bus cycle (microseconds) are handled separately as quantities of different orders of magnitude.

| No | Item | Requirement | Basis / state |
|---|---|---|---|
| P-1 | Evaluation range | Evaluation can be carried out in steps from 250 items to 900 items (including 400 / 500 / 600 items) | Implemented as a function. Evaluation on real hardware is Stage 10 |
| P-2 | Placement | Both uniform placement and EMS concentrated placement can be generated | Implemented, host tested |
| P-3 | Continuous execution | Continuous execution over multiple scans can be carried out | Implemented, host tested. Correction of defect A-3 is a prerequisite |
| P-4 | Bus cycle | Based on 50 µs per communication | A confirmed value derived from the timing diagram of the counterpart FPGA |
| P-5 | Sector period | 62.5 ms (at a rotation rate of 15 RPM) | Confirmed in the bus profile |
| P-6 | HC response | A response is to be made within 100 µs of the request. The design estimate is 3 µs or less (this is an estimate, and is not a measured value). Pass / fail is judged by actual measurement alone | The deadline is confirmed. Actual measurement has not been carried out |
| P-7 | Event table capacity | 6,400 entries. Where capacity is insufficient, the memory placement is optimised first, rather than the specification being reduced | Confirmed (memory policy, 15 November 2026) |
| P-8 | Region data capacity | Upper limit of the device word count 32,768 words (SRAM placement Plan A) | Confirmed and collated (Basic Design, §8) |
| P-9 | Flood | Measurement of the maximum injection rate can be carried out distinguished from normal evaluation | Implemented, host tested |

## 5. Interface Requirements

### 5.1 Between the PC and the RA8D (LAN)

- Transmission: UDP. The address of the RA8D is 192.168.1.200 and the port is 5000 (both provisional values).
- Frame format (wire format v0.5, implemented settled version): synchronisation 2 bytes (AA 55), type 1 byte, length 2 bytes (little-endian), payload (maximum 4,096 bytes), CRC16-CCITT (polynomial 0x1021, initial value 0xFFFF, covering from the type through to the payload).
- Main types: SEQ 0x16 (BEGIN / DATA / RDATA / END), START 0x20, STOP 0x21 (implemented. The one frame that is also accepted during execution. Defect A-5 (the device side accepting it without CRC verification) was corrected on 25 November 2026 (host tested). Its reflection into real hardware is to be made in the next formal build), STATUS 0x35, EXECLOG 0x36.
- RUNCFG 0x1B / CFGCOMMIT 0x1C are confirmed, and not implemented, as items of Stage 5.5 (infrastructure extension). Stage 5.5 is treated as being carried out separately as an independent extension stage (List of Undecided Items, 15 November 2026, No. 8), and is not a prerequisite for Stage 6. Stage 6 uses the implemented transfer path alone (SEQ / START / EXECLOG), in accordance with the policy as decided on 23 November 2026. The sequence of stages (5 → 5.5 → 6 → 7) shows the series of the stage plan, and Stage 5.5 is carried out before a stage that needs it.
- The wire record of an event is 48 bytes, and an execution record is 40 bytes.

### 5.2 Between the RA8D and the MPU Under Test (16-Bit Bus)

- Signals: A0–A13, D0–D15, RD and others. The bus communication of the device under test uses both CN1 and CN2.
- The read cycle (FPGA → MPU) is confirmed and implemented. The conditions under which the write cycle (MPU → FPGA) is established are material not obtained (HW-10).
- The packet format is provisional version v0.1 (an internal bench standard): 1 message = 7 words. As types, sweep 0x8 and reply 0xC are confirmed and implemented; the direction and format of Mode S control 0xA, and the type codes of display data and alarms, have not been determined. They are to be replaced when the formal specification of the counterpart FPGA becomes known.
- For word packing, Plan A is the current authoritative plan, and switching to Plan B is possible (the difference is absorbed by parameters).

## 6. Regression Reference Values

![Figure: placement diagram of the 900-item data (Standard 900)](figures/fig-ppi900.svg)

The figure is a placement diagram of the generated data itself for Standard 900. The 6,075 presentations generated with the default configuration of the generator seqgen (seed 20261113, 6 replies per item) are converted from presentation time to azimuth and drawn on a radar circular display. The numbers of presentations in each quadrant are 1,518 / 1,519 / 1,519 / 1,519, density gathers in the sectors of the small peaks (33.8–45.0° and 213.8–225.0°), and the densest 3.5° window (221.0–224.5°) contains 291 presentations. The radius is schematic, and there is no distance information in the data. The figure can be regenerated from the actual data by the generation script (figures/gen_fig_ppi900.py).

The generated and execution values under the Standard 900 condition take the following as their reference, and a change to them requires a documentary basis. The authoritative source for the number of replies is 6, per SPEC-189 §3.2 (the all-call replies of an item that is not locked out are, on average, 6 or fewer per 200 ms), and the 3 of r5 and earlier is the former reference. The counts are derived from the definitions (number of presentations = 900 × 6 + (900 × 6) / 8 = 6,075; number of events = 2 × number of presentations + 139 = 12,289; number of words = number of presentations × 7 = 42,525).

| Item | Value |
|---|---|
| Number of events | 12,289 |
| Number of presentations | 6,075 |
| Number of words | 42,525 |
| Total number of abnormalities (aggregation, all records) | 471 |
| Maximum delay (aggregation, abnormal portion) | 717 µs |
| Table CRC32 | 173490BD |
| Data CRC32 | FC0CC719 |

For the breakdown of execution, because the number exceeds the upper limit of the detailed records (8,192 records), the aggregation over all records (the aggregation of the three-tier records), rather than the aggregation of the details, is the authoritative form. For reference, the breakdown of presentations within the range recorded in detail (the first 8,192 records) is on time 3,685 / delayed 369, and the 471 abnormalities of the aggregation agree with the sum of the 369 delayed items and the 102 abnormalities outside the recording range.

The reference values for the minimum sequence of Stage 6 (PRESENT → IRQ_SET → END) are: transfer 275 bytes / 5 frames, table CRC32 DC43DF50, data CRC32 E498A978, 3 execution records. The host round-trip test has passed all 14 items.

## 7. Operation and Constraints

- Power supply: bench power supply 5 V (RWS50B-5). A separate lead is used for each board, and the VDD lines of the two boards are not connected to each other.
- Debug connection: e2 Lite is set so that power is not supplied from the emulator (an operating condition confirmed by actual measurement, 23 November 2026).
- Wiring: jumper connections are made between signal names, and a 60-pin flat cable is not connected directly pin-to-pin.
- Positioning of the test data: the word content of a sequence is at present a synthetic pattern (Plan A), and is not an actual operating sequence itself. The load and scenario layer is based on public documents (EMS SPEC-189 and FAA-E-2716), and, for the message format layer, putting it into an actual format based on ICAO Annex 10 Volume IV / Doc 9871 is a future extension.

## 8. Items Not Yet Determined

| No | Item | State | Impact |
|---|---|---|---|
| U-1 | HW-10, the conditions under which a write cycle is established | Material not obtained | The physical procedures of F-BUS-4 and F-TX-1 |
| U-2 | HW-11 ADDR selection, HW-12 bus arbitration | Material not obtained | The confirmed range of the bus design |
| U-3 | HW-13 baseboard wiring diagram | Material not obtained | A prerequisite for Stage 9 (coupling of the device under test) |
| U-4 | HC polarity | Specification unconfirmed (the provisional placement is the rising edge) | To be confirmed on real hardware in Stage 7 |
| U-5 | The formal specification of packet boundaries | Specification unconfirmed (the current 7-word assembly is a provisional placement) | F-TX-1 |
| U-6 | The specification values of response order and response timeout | Specification unconfirmed | F-TX-3, F-TX-4 |
| U-7 | The reason the Generate Project Content of FSP does not regenerate FreeRTOSConfig.h | Not clarified | Confirmation of the set values is needed at each regeneration (Basic Design, §10) |

## 9. Approach to Acceptance

- Acceptance is carried out stage by stage, and the status categories (design only / source implemented / host tested / formal build completed / verified on real hardware) are recorded separately. It is not shown by a single progress rate.
- The point reached as of 24 November 2026: Stage 4 formal build completed (19 November 2026), Stage 5 standalone start-up passed (23 November 2026; one all-zero collation of the DTCM initialisation is held over for judgment, and does not impede later stages), Stage 6 preparation completed (real hardware not yet carried out), and PC acceptance is awaiting the judgment of r5.
- Passing a host test does not prove the capability of real hardware (including whether 900 items can be handled).
