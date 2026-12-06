# BusSim Basic Design

First edition (2026-11-24; revised 2026-11-27, r10: reflects the capacity design (event source, template method, three-tier recording, and summary frame) and the Plan A re-check, and aligns the stated FSP version with the actual environment)
Subject: BusSim (a general-purpose bus communication simulator, built from public specifications, for evaluating the processing capability of an MPU of the device under test)
Basis: commit c70f7d3 in the private repository, and the complete set of Stage 6 preparations (as of 2026-11-24)
Parent document: BusSim Functional Specification (first edition, 2026-11-24)
Details follow the design document set v1.1 (2026-11-15, 16 documents in total). This document is the authoritative basic design, incorporating the matters settled since then (the formal build, the Stage 5 pass, the Stage 6 policy, and the policy for the independent test environment).

## 1. Design Policy

1. Separate bus control from interpretation of the data format. Packet definitions (word counts, kinds, and correspondence tables) are held as data and are not embedded in the engine or the backend.
2. Hardware specifications are settled from primary sources such as manuals, and tests on real hardware are used to verify conformance. A way of proceeding that discovers the specification through testing is not adopted. The state of a specification item is shown as "settled / specification unconfirmed / source material not obtained".
3. Items whose specification is not yet settled are not filled in by conjecture; they are made explicit as parameters or provisional placements, in a structure that allows replacement once they are settled.
4. When memory is insufficient, the specification is not reduced first; optimisation of the placement is performed first (event table 6,400 entries, FreeRTOS heap 32,768 bytes, and the IP stack are not reduced lightly).
5. States are managed separately as "design only / source implemented / host-tested / formally built / verified on real hardware", and are not represented by a single progress rate.
6. The supply capability of the simulator itself and the processing capability of the MPU under test are not confused with each other. A test in which the supply side did not perform properly is not used to judge the capability of the MPU.

## 2. System Configuration Design

```
[Windows PC: BusSim.App (WPF) / BusSim.Cli / BusSim.Core]
        │ LAN (UDP, wire format v0.5)
[RA8D simulator main unit: AP-RA8D-0A (RA8D1, Cortex-M85 480 MHz)]
        │ 16-bit bus (A0–A13, D0–D15, RD, and others)
[MPU under test (MPU of the device under test)] or [RA8P counterpart device: AP-RA8P-0A]
```

- The allocation of functions is as stated in §3 of the Functional Specification. A separate system responsible for the design and generation of operation sequences (OpsSeq Studio) is outside the scope of this design.
- Independent test environment (policy decided 2026-11-23): with a PC + RA8D (FPGA emulation) + RA8P (emulation of the MPU communication part), sequence generation → execution → automatic judgment is completed without the MPU of the device under test. The MPU of the device under test is incorporated last, under the same conditions. Stage 9 is divided into 9a (RA8P counterpart) and 9b (device under test). The main deliverable for December is the completion of this independent test environment, and evaluation of the device under test is treated as a separate item.

## 3. Hardware Configuration Design

Main source: wiring.md v3 (the authoritative wiring table). Where there is a contradiction, wiring.md takes precedence.

| Equipment | Role |
|---|---|
| AP-RA8D-0A | Simulator main unit |
| AP-RA8P-0A | Counterpart device (Stage 9a) |
| Windows PC | Editing, execution instructions, and record collection |
| Bench power supply RWS50B-5 (5 V) | Power supply to both boards. Measured 5.021 V (unit alone) / 5.020 V (at the connector) |
| e2 Lite | Debug connection (pin-insertion relay. Power supply from the emulator is disabled) |

- Wiring method: jumper wiring between signal names (about 36 wires, including 2 GND wires and the RD branch). Pin-to-pin direct connection with a 60-pin flat cable is not adopted, because the pin functions differ between the two boards and there are short-circuit paths for power and GND.
- RD branch: PA01 of the RA8D1 (CN1.45) has no ICU external interrupt function (settled in Table 1.16 of the RA8D1 data sheet R01DS0416). RD branches with one wire from CN1.45 to pin 7 of CN11 (P508 / IRQ1). It does not branch to CN2.19 (P507).
- JP1: open (SDRAM not used). According to §2.4.1 of the AP-RA8D-0A manual, a short circuit means SDRAM is used (the shipping state) and open means it is not used.
- MAC address: the current build incorporates the provisional value 00:11:22:33:44:55. Replacing it with the MAC address shown on the board label remains an item to be confirmed, as source material has not been obtained for it.

## 4. Software Configuration Design

### 4.1 Layer Configuration on the RA8D Side

| Layer | Implementation | Role |
|---|---|---|
| Application core | fw-transfer/ra8d_app/ra8d_sim_app.c | Frame interpretation, session discipline, and invocation of table construction |
| Table construction | fw-transfer/table_builder.c | Constructs descriptors and region data from SEQ frames (CRC checking is performed at END) |
| Glue layer | fw-transfer/ra8d_app/ra8d_ether_glue.c | Descriptor conversion, region registration, record output, and time-unit conversion (µs ⇄ GPT count × 120) |
| Real-hardware UDP shim | fw-transfer/ra8d_app/ra8d_udp_shim.c | Provides the medium-dependent part of the glue layer using FreeRTOS+TCP. The destination is only the sender of SEQ BEGIN |
| Execution platform | fw-ra8d-backend/sim_app.c | Creation, start, and stop of the engine, tasks, and the flow of records |
| Engine | fw-engine/engine.c | Sequence execution, arbitration, timing, and execution records |
| Backend | fw-ra8d-backend/backend_ra8d.c | Driving of the FSP drivers and pins, presentation, HC, and sampling |
| Transaction layer | fw-txn/bus_txn.c | Receive FIFO, assembly and interpretation, and request/response |
| Host backend | fw-engine/backend_host.c | Emulation for host testing |

- The engine does not know the medium or the bus details, and is separated through the backend_t interface. The backend does not know the packet structure.
- On the real-hardware side, static allocation is the principle, and malloc is not used.
- Startup processing (hal_entry): at stage 0, the pin settings are applied by R_IOPORT_Open before proceeding to the later stages. Without this application, the generated pin table is not loaded and Ethernet is not established (the cause was identified on real hardware on 2026-11-23, and the fix was made permanent in commit c70f7d3).

### 4.2 Configuration on the PC Side

| Element | Role |
|---|---|
| BusSim.App (WPF) | Screens for project editing, event table editing, timing diagrams, and verification and generation |
| BusSim.Core | Project format, verifier, generator, and real-hardware client (DeviceClient) |
| BusSim.Cli | Command line. Has host execution and a real-hardware mode (device) |
| Native DLL | Runs the engine and related parts on the PC for host execution |

- Development environment: Visual Studio 2026 / PlatformToolset v145, with .NET targeting net8.0 (LTS).
- DeviceClient sends and receives over a single socket (because the real-hardware side fixes the destination of execution records to the sender of SEQ BEGIN only).

## 5. Data Design

| Structure | Size / capacity | Content |
|---|---|---|
| ev_t (engine internal) | 56 bytes | Operation, time kind and value, region, offset and length, generation, condition, and source reference |
| Event wire record | 48 bytes | LAN transfer format |
| exec_log_t | 40 bytes | Execution record |
| Event table | 6,400 entries | All events to be executed |
| Region | Descriptor-managed | Capacity, number of words loaded, generation, and owning sequence. Device word-count limit 32,768 words |
| Receive FIFO | 256 slots (255 words effective) | A single-producer, single-consumer ring. One-element-empty method |

- Time is a 64-bit logical time, and the backend performs epoch extension.
- Event source (2026-11-27): the supply of a sequence is separated into a common interface event_source_t (next / reset), so that table supply and the source method can be interchanged. In the source method, WAIT (the main clock is not stopped) is distinguished from END / ERROR, and BRANCH / LOOP are limited to table supply. ev_t carries an event attribute flags (within a small sector window) (still 56 bytes).
- Template method (2026-11-27): the standard device scenario for 900 items is composed of one set of basic data for 90° and differences for the small peak portions (retained events 4,196 = basic 3,036 + differences 1,160, which is 65.6% of the event table). Identification codes have their leading digit replaced by rule for each quadrant, and data is not retained per quadrant. Supply is performed by merging two pointers, and no sorting or searching is performed at execution time. Peak judgment is passed by the supply side as an attribute, and the recording side does not calculate it independently.
- Three-tier recording and summary (2026-11-27): for execution records, a method can be selected in which the peak intervals are recorded in full, anomalies are recorded in detail up to a limit, and everything else is recorded as a summary only. A summary of all records (total count, total number of anomalies, counts by kind, maximum delay, the times of the first and last anomalies, and the numbers of detail records recorded and missing) is always maintained at the single exit point for records, and is sent to the PC after EXECLOG in a summary frame (kind 0x37). An execution in which detail records are missing is treated as impossible to judge, due to insufficient evidence.
- Packet format (on the bus) is provisional version v0.1: 1 message = 7 words, and the kind is discriminated at the start of the data part. For word packing, Plan A (D0: bit15–12 = kind, bit11–0 = serial number. D1 = low part of the send counter, D2 = high part + mode, D3–D6 = payload) is the current authoritative form, and KIND_FORMAT allows switching to Plan B. An interpretation in a different direction (D1 = sub-command in the transaction layer) is handled independently and is not confused with it.

## 6. Interface Design

### 6.1 LAN (Wire Format v0.5, Implementation-Settled Version)

- Frame: AA 55 | kind 1 byte | length 2 bytes LE | payload up to 4,096 bytes | CRC16-CCITT (0x1021, initial value 0xFFFF).
- Kinds: SEQ 0x16 (BEGIN / DATA / RDATA / END. Settlement is by CRC checking at END), START 0x20, STOP 0x21, STATUS 0x35, EXECLOG 0x36 (40 bytes × up to 100 entries; the terminator retains the total count with an entry count of 0), summary 0x37 (fixed length 148 bytes, one frame immediately after the EXECLOG terminator. Newly established 2026-11-27; details are in §3.5 of the Interface Specification). The former kinds 0x18 / 0x19 / 0x1A are explicitly rejected. RUNCFG 0x1B / CFGCOMMIT 0x1C are not implemented as of Stage 5.5.
- Session discipline: a session is fixed to the peer of the first BEGIN. A frame from the same peer during execution is rejected as BUSY, with STOP as the only exception. A rejection does not break the session that is executing. A session ends only by an explicit close after the records have been sent.
- Known defect: the first BEGIN immediately after a transfer interruption may be consumed by session-ending processing (Functional Specification F-TR-4).

### 6.2 16-Bit Bus

- Direction control: DATA is driven by the simulator only while it is being presented, and is at high impedance at all other times. Exclusivity is in units of a transfer cycle, and does not mean that the bus is occupied from a request until its response.
- Read cycle (settled and implemented): at the start of presentation, FLAG is raised and the first word is driven in advance. The MPU presents ADDR and makes RD active. At the RD release edge, the next word is driven in advance. When the last word has been read, FLAG is lowered and the bus returns to high impedance.
- Write cycle: the existence of the signals (WR = CN1.41, CS0 = CN1.38) is settled. The conditions for establishment are "source material not obtained" (HW-10), and the procedure is not implemented. Implementation extends only as far as the capture entry point (pin sampling).
- Establishment of communication patterns: P4 (one-way, FPGA → MPU) and the P1 signal form (HC) are established. The P1 data form and P2 are conditionally established (the write cycle specification is a prerequisite). For P3 (FPGA request → MPU response), the existence itself of such a pattern is "specification unconfirmed".

### 6.3 Pin and Signal Correspondence (Summary)

| Signal | Direction (as seen from the simulator) | Pin / port |
|---|---|---|
| D0–D6, D8–D14 | Output (only while presenting) / high impedance at other times | PORT6 |
| D7, D15 | Same as above | PORT10 |
| A0–A13 | Input | P112, PORT3 |
| RD (level) | Input | PA01 (GPIO input. The external bus RD function is not used) |
| RD (release edge) | Input (interrupt) | P508 = IRQ1 (branched to pin 7 of CN11) |
| SECTOR (equivalent to IRQ0) | Output | P206 (GPT periodic interrupt + GPIO switching. There is no GTIOC) |
| NOTIFY / FLAG (equivalent to IRQ2) | Output | P509 |
| HC_RESP | Output | P510 |
| HC_REQ | Input (interrupt) | P001 = IRQ7 (polarity is a provisional placement) |
| WR, CS0 | Assumed input (not connected in the current bench) | CN1.41, CN1.38 |

## 7. Real-Time Design

### 7.1 Tasks

| Task | Role |
|---|---|
| Startup task (hal_entry) | Initialises and then deletes itself |
| engine_task | Detection of the completion counter, backend poll, receive processing poll, engine_step, and detection of natural completion |
| record_task | Reads execution records and passes them to the record sink |
| net_thread (FSP-generated) | Operating base for the IP stack and the UDP shim |

![Figure: task configuration diagram](figures/fig-tasks.svg)

The figure is the task configuration. It shows the relationships among the tasks, the interrupts, and the shared resources.

### 7.2 Interrupt Priorities and Their Grounds

| Subject | IPL | Grounds |
|---|---|---|
| HC request | 1 | Response deadline 100 µs |
| RD release edge | 2 | Stability of the next word (design estimate 2 µs or less) |
| GPT capture (logical timer) | 3 | Has tolerance to delay because it is for hardware time stamps |
| EDMAC | 6 | Requirement of the FromISR API (5 or above) |

- configMAX_SYSCALL_INTERRUPT_PRIORITY has 5 as its design value. Interrupts are given differentiated priorities in order to give precedence to timing constraints, and the final design also states explicitly, as the reason, that this is a provisional departure from the policy of giving all tasks the same priority.
- Within an interrupt, only word advance, response pulses, counter increments, and FIFO insertion are performed; table searches and engine processing are not performed.

### 7.3 RD Completion Notification Is Method (a) (Settled)

- The RD interrupt performs only µs-level word advance, and does not call a FreeRTOS API either directly or indirectly. For the last word, it only increments the completion counter.
- engine_task detects the counter at a period of at most 1 tick. This delay extends only to task processing after completion, and does not affect responses to MPU requests, RD following, or the timing of periodic events. The premise is configTICK_RATE_HZ = 1000.

### 7.4 Timers

| Use | Implementation | Setting |
|---|---|---|
| Logical timer | GPT0 | Periodic, 32-bit, PCLKD 120 MHz (1 count = 1/120 µs) |
| Start timer | GPT1 | One-shot (for arming) |
| HC pulse timer | GPT2 | One-shot (response pulse width. Default 1,200 counts = 10 µs) |

## 8. Memory Design

- The authoritative placement is the custom linker script bussim_linker.ld directly under the project. The generated file memory_regions.ld is regenerated at the start of every build, so manual editing of it is not treated as the formal method (the former procedure is abolished).
- Plan A check (2026-11-19, formal build): RAM used 914,904 / 917,504 bytes (margin 2,600 bytes), DTCM used 26,480 bytes (end 0x20006770). The RA8D SRAM is 896 KiB in general, plus ITCM / DTCM of 64 KiB each (settled in primary sources).
- Re-check (2026-11-27, formal build. The final form reflecting the capacity design and the fix batch, ELF SHA-256 711ACF22…): RAM used 917,476 / 917,504 bytes (margin 28 bytes), DTCM used 26,480 bytes (unchanged). Immediately above the main SRAM of 896 KiB is a reserved region, and the partition cannot be extended (Integrated Study Document §13.7). The static remaining amount of 28 bytes and the remaining heap amount at execution time are different indicators; the latter is measured in the coupling test.
- BufferAllocation_1 in FSP 5.1.0 is an empty stub, so linking is switched to BufferAllocation_2. For this reason, measurement of the minimum remaining heap amount is required.
- Measurements at the point of startup completion (at the Stage 5 pass, 2026-11-23): minimum remaining heap 26,112 / 32,768 bytes. Remaining stack (based on the SP saved in the TCB at the time of stopping, and not a high-water mark): sim 3,744 / 4,096 bytes, engine 3,952 / 4,096, record 3,984 / 4,096, Idle 1,904 / 2,048, Timer 1,912 / 2,048. These are the baseline at the point of startup completion, and are not the values for the load judgment (Stage 11.2). The judgment values for Stage 11.2 are: after continuous execution of the standard 900 items, a heap of 4,096 bytes or more, and remaining stack of 25% or more.

![Figure: memory placement (Plan A check)](figures/fig-memory-map.svg)

The figure shows the form of the measured memory placement (the figure is as of the Plan A check on 2026-11-19, when the free space in SRAM was 2,600 bytes. The latest re-check is 28 bytes, as stated in the main text). When capacity is insufficient, the specification is not reduced; optimisation of the placement is performed first (memory policy).

## 9. Anomaly and Diagnostic Design

| Anomaly | Handling |
|---|---|
| Read stall | Recording only. The data is retained, and if reading progresses it is treated as resolved |
| Write during presentation | Counted as a conflict, and not captured |
| Barrier breakdown | The participating sequences are ended abnormally, and the remainder is released |
| Stop on the supervising side | A record of the interruption is left for each uncompleted sequence |
| FIFO overflow | The number of words discarded and the number of losses are recorded |
| Word loss | Assembly is invalidated by a loss marker, and responses are suppressed during resynchronisation |
| Record overflow | Engine records in excess of the limit of 8,192 entries are identified as overflow |

- Fix batch (carried out before Stage 7): A-1 leak of a pending pair (fixed and host-tested on 2026-11-25. Path C is handled together with A-3), A-3 quiet loss of the 8,192 records (minimum countermeasure applied and host-tested on 2026-11-25. The permanent countermeasure is treated separately as a protocol decision), session / staging (A-4 + C-2, fixed and host-tested on 2026-11-25), STOP CRC (A-5, fixed and host-tested on 2026-11-25), and correction of the authoritative documents (dealt with on 2026-11-25). All items of the fix batch have now been dealt with as above, and the formal build after their reflection and the Plan A re-check were completed on 2026-11-27 (§8). In the review responses on the same day, two further defects were newly found and have been fixed: the reset of the template source carrying over a state from the middle of a pair (leading to an out-of-range read), and an omission in writing the delay field of an execution record (Integrated Study Document §13.1 / §13.2).

## 10. FSP and Project Configuration

- Target project: bussim_sim (the build environment is e² studio v2025-10, and the project's FSP pack is 5.1.0). The formal build has been confirmed as a Release clean build with 0 errors (only known benign warnings) (2026-11-19. Subsequent fixes are rebuilt and checked in units of commits).
- A-2 registered matter: a build is performed without executing Generate Project Content. If Generate has been executed, it is confirmed before the build that configMAX_SYSCALL_INTERRUPT_PRIORITY in the generated FreeRTOSConfig.h is the design value 5. The cause of the event in which Generate does not regenerate that header is not clarified, and it is not treated as settled as a mechanism.
- configUSE_MUTEXES is set to 1 (to prevent contention between engine replacement and record readout. The existence of contention was confirmed in the coupling test).
- Source under the Renesas FSP restricted licence is not incorporated into the repository.

## 11. Record of Design Decisions

| Decision | Content | Date |
|---|---|---|
| RD completion method (a) | The FreeRTOS API is not called in the interrupt; a completion counter + task polling is used | 2026-11-14 |
| Differentiation of priorities | A provisional departure for the reason of timing constraints, with the reason stated explicitly | 2026-11-14 |
| Separation of the flood test | Measurement of the maximum injection rate is distinguished from normal evaluation | 2026-11-15 |
| Custom linker script | bussim_linker.ld is made the formal method, and manual editing of the generated file is abolished | 2026-11-19 |
| Application of pin settings | R_IOPORT_Open is called at stage 0 of hal_entry | 2026-11-23 (c70f7d3) |
| Scope of Stage 6 | The minimum sequence (PRESENT → IRQ_SET → END) is confirmed with the existing BusSim.Cli device, and completion of sample-min, which includes WAIT_SERVED, is sent to Stage 9 | 2026-11-23 |
| Independent test environment | Generation → execution → automatic judgment is completed with the RA8P counterpart, and the device under test is incorporated last | 2026-11-23 |
| Form of publication | Publication is as a curated snapshot in a separate repository (Open-Source Release Specification) | 2026-11-20 / 23 |
| Capacity method | The standard device scenario for 900 items uses the template method (90° basic + differences), and recording uses the three-tier method + a summary of all records. Continued use of the RA8D is the premise, and enlargement of the table is a future extension | 2026-11-27 |
| Summary frame | The summary of all execution records is sent to the PC with the new kind 0x37, as evidence for judgment. The format of the existing frames is not changed | 2026-11-27 |

## 12. Unsettled Matters and Premises

| Item | State | Treatment in this design |
|---|---|---|
| HW-10 write cycle | Source material not obtained | Implemented as far as the capture entry point; the procedure is not implemented |
| HW-11 ADDR selection, HW-12 bus arbitration | Source material not obtained | The settled range is not widened |
| HW-13 base-board wiring diagram | Source material not obtained | Managed as a premise for Stage 9b |
| HC polarity | Specification unconfirmed | Implemented as a provisional placement (rising edge), and confirmed in Stage 7 |
| RD release-edge conditions | Item for confirmation on real hardware | Confirmed in Stage 7 |
| Change to the candidate board AP-RA8P-0A | Not decided | The policy is not to change if the current board satisfies 900 items. Because the pin assignments differ, a change is accompanied by a firmware modification |
| Margin for power and heat (at +4 W for the candidate board) | Unconfirmed | Treated as a separate confirmation item |

## 13. Verification State (as of 2026-11-27)

- Host tests: all 22 suites of tools/run_all_host_tests.sh passed (2026-11-27. Including the 4 new suites for the capacity design: provider-template, log-tier3, template-compose, and recv-core). The regression reference values for the standard 900 items are as stated in §6 (r6) of the Functional Specification.
- PC acceptance: all 25 C# tests passed (bench PC, 2026-11-27. Including 1 new test for summary reception). Both Cli and GUI built with 0 errors. Waiting for the results of the r5 acceptance items (T-0, G-1, G-2, V-1 to V-6) continues separately.
- Formal build: completed (§8, §10). Re-performed on 2026-11-27 in the final form reflecting the capacity design and the fix batch, and Plan A was re-checked.
- Stage 5 standalone startup: passed (2026-11-23). s_boot_stage = 5, s_boot_result = 0, s_net_state = 2 (LISTENING), pin setting values P401 = 0x17010000, P402 / P403 = 0x17010002 (read address 0x40400904). One item, the all-zero check of DTCM initialisation, has its judgment held (it is checked against a dump taken at a stop after a reset and before the scheduler starts. It does not impede later stages).
- Stage 6: preparations complete (generator, all 14 items of the host round-trip test passed, test project, procedure document r2). Execution on real hardware is still to come.
- Stage 7: work without power applied is complete (2026-11-27. Including correction of 5 incorrectly wired lines). Next is the bus coupling test with power applied, and the final judgment for Stage 6 is made from its results.
