---
title: "BusSim Operation Manual"
subtitle: "Edition 1 r4"
date: "2026-11-25"
lang: en
---

# 1. Position of This Document

This document is a manual for people who operate BusSim. The
operations it covers are: executing the host tests, checking on
the PC side, starting the hardware and checking its state,
transferring to the device and executing, collecting and
checking the execution records, isolating faults when an
abnormality occurs, and managing records and versions.

For each operation, this document gives the purpose, the key
points of the procedure, the criteria for passing, and a
reference to the authoritative source. For an operation whose
procedural detail is separately defined in a procedure document,
this document shows the key points and the entry point, and the
authoritative procedure document takes precedence. To check a
specification, use the Functional Specification, the Basic
Design, the Detailed Design, and the Interface Specification
(all Edition 1). This document is not a document that newly
defines specifications.

# 2. Environment and Prerequisites

## 2.1 Version Basis

| Item | Version |
|---|---|
| Renesas FSP | 5.1.0 |
| Renesas Flash Programmer | V3.25.00 |
| GDB server | 10.3.1 |
| Visual Studio | Community 2026 (18.12.0) |
| .NET | net8.0 (LTS) |
| BusSim source | The project's private repository on GitHub. Record the commit that forms the basis of the operation in the record |

The version of e² studio itself has not been confirmed. Check
it at the next start-up and add it to the first bring-up
procedure document.

## 2.2 Prerequisites on the Hardware (for Safety and Reproducibility)

- Run the board (AP-RA8D-0A) from an external power supply
  (RWS50B-5, measured at 5.02 V). In the debugger connection,
  use the setting "do not supply power from the emulator". If
  the setting is left at supplying power, connection is not
  possible, with Error 0x0003080E.
- JP1 is open (the state in which the solder jumper on the
  back side has been removed). BusSim does not use SDRAM.
- Connect the LAN cable at start-up. The judgement that
  start-up has completed (LISTENING) is on the premise that
  the cable is connected.
- The program has already been written to the code flash, and
  it starts by re-applying power alone as well. The debugger
  is used to observe the state and to halt it.

![Figure: Flow of operations](figures/fig-ops-flow.svg)

![Figure: Bench configuration](figures/fig-bench-topology.svg)

The figures show the form of the bench connections. The boards
are connected to each other by a 16-bit bus, and the PC and the
RA8D are connected by LAN.

## 2.3 Screen Composition

Photographs of the actual screens are not pasted into this
document. Instead, layout diagrams created from the screen
definitions (XAML) themselves show the composition and wording
of the screens. For operation, it is sufficient to know where
on which screen to look.

![Figure: Main screen of the screen application](figures/fig-screen-app.svg)

The figure shows the main screen of the screen application
(BusSim.App). The project tree is placed on the left, the event
table and the timing chart in the centre, and the verification
results and the execution results on the right. The rows of the
event table show the three items of the stage 6 minimum
sequence (stage6-min).

![Figure: Device connection dialog](figures/fig-screen-device.svg)

The figure shows the device connection dialog opened by "Run
on Device" in the "Run" menu. The inputs are three items —
host, port, and timeout — and their initial values agree with
the provisional values on the device side. Note that the stage
6 checks are first carried out with the Cli, and execution on
the hardware from the screen application is used after the Cli
route has passed.

# 3. Operation 1: Executing the Host Tests

Purpose: to confirm, without using the hardware, the regression
of the engine, the transfer, the verification, and the
generator.

Key points of the procedure: execute
tools/run_all_host_tests.sh in the repository. All 18 suites
are executed (on 2026-11-25, the round-trip test stage6min for
the stage 6 minimum sequence was added).

Criteria for passing: all suites pass, and the regression
golden values agree with the values in §6 of the Functional
Specification. If they do not agree, do not proceed to operation
on the hardware, and check the cause of the difference.

Record: leave the commit that was executed and the result for
each suite.

# 4. Operation 2: Automatic Checks on the PC Side (Windows)

Purpose: confirmation of the build and the C# tests on Windows.

Key points of the procedure: on the user's Windows PC, execute
Run-PcAutoChecks.ps1, and bring back the summary.txt that is
output.

Criteria for passing: the build succeeds, and all 24 of the C#
tests pass. Do not confuse this with the results on the Linux
side (23 passing, and 1 item arising from the execution
environment).

# 5. Operation 3: Starting the Hardware and Checking Its State

Purpose: to confirm that the program starts on the board and
reaches the point of waiting for network connections.

![Figure: Layout of the e² studio debug screen](figures/fig-screen-e2.svg)

The figure is a schematic of the layout of the e² studio debug
screen. The standard layout places Debug and the project on the
left, the editor in the centre, Expressions (reading variables)
on the right, and the console below. Because the actual layout
can differ depending on the version and the settings, operations
are matched by the line numbers in the procedure document and
by variable names.

Key points of the procedure: the authoritative source is the
first bring-up procedure document
(ra8d-first-bringup-debug-procedure-2026-11-23). The key points
are as follows.

1. Connect the LAN cable, the external power supply, and the
   e2 Lite to the board.
2. Open the project bussim_sim in e² studio, and connect in the
   debug configuration (do not supply power from the emulator).
3. Resume the program, and halt it at the stop position for
   start-up completion.
4. Read the state variables, and confirm that s_boot_stage is
   5, s_boot_result is 0, and the network state is LISTENING
   (2).

Criteria for passing: the three values above are all present.
Record the minimum remaining heap and the stack usage as the
reference values at the point of start-up completion
(distinguish them from the values used for load judgement). The
all-zero collation of DTCM is an item for which judgement is
held, and it is not included in the pass/fail judgement of this
operation.

Note: GDB's interrupt and call cannot be used in this
environment. Halting is done by a break at the stop position,
and diagnosis is done by reading memory and by the records on
the firmware side.

# 6. Operation 4: Transfer and Execution (Stage 6)

Purpose: to confirm one complete cycle of transferring a
sequence from the PC to the RA8D, executing it, and collecting
the execution record.

The authoritative source for the procedure is
stage6-lan-connectivity-procedure-2026-11-24-r2. The key points
are as follows.

1. Start the board, and confirm that it is LISTENING
   (Operation 3). If the program is starting from flash,
   re-applying power or resuming it is sufficient.
2. On the user's Windows PC, execute the device mode of
   BusSim.Cli with the minimum sequence (stage6-min).

![Figure: Cli execution screen (expected output for stage 6)](figures/fig-screen-cli.svg)

The figure shows the form of the Cli output. The number of
frames and both CRCs are deterministic values, and if the
display differs from this, isolate the matter as a problem
prior to transfer. A measured value goes into delay.

```
BusSim.Cli device 192.168.1.200 stage6-min.json
```

3. Bring back the output as it is, as the record.

Criteria for passing: the transmission is 5 frames, the table
CRC32 is DC43DF50, the data CRC32 is E498A978, the execution
record completes with 3 items, and the exit code is 0.

Response to a known defect: in cases such as immediately after
a transfer is interrupted, the first BEGIN may be consumed by
the session-end processing and may not proceed. In that case,
re-execute the same command once only. Even if the re-execution
succeeds, do not record that the defect has been fixed.

# 7. Operation 5: Checking the Execution Records

Purpose: to read the result of an execution from the collected
execution records.

Key points: the Cli output includes the number of records,
whether completion occurred, and the first 5 records. Each
record has a scheduled time, an execution time, a delay, and a
result code (RES_*). For aggregation of the delays and for
checking the dwell in each window, use log_analyze on the host
side.

Discipline for reading: an event that could not be presented
for reasons on the supplying side is not recorded as a lack of
processing capability on the counterpart side. Judgement is
carried out by combining the execution records with the
observation on the device side (Interface Specification IF-6).

# 8. Operation 6: Generating Sequences and Confirming Regression

Purpose: to generate sequences for evaluation, and to confirm
that the generated product agrees with the regression
reference.

Key points: the standard conditions of the generator (seqgen)
are 900 items, with the placement of EMS SPEC-189 §6. At each
generation, collate the number of events, the number of
presentations, the number of words, and the CRC32 of the table
and of the data against the golden values (§6 of the Functional
Specification). The configuration of the generator (the number
of items, the type of placement, the seed, and the designation
of a flood test) is always included in the execution record.
Record the results of a flood test separately from a normal
capability evaluation.

# 9. Isolating Faults When an Abnormality Occurs

| Event | What to check first | Response |
|---|---|---|
| Error 0x0003080E on debugger connection | The power-supply setting of the debugger | Set it so that power is not supplied from the emulator |
| Start-up stops at stage 4 (result -11) | The connection of the LAN cable, the listening state | Connect the cable and start again. The application of the pin settings (stage 0) has been corrected, and the same cause is not investigated again |
| Transfer does not proceed | Whether the device under test is LISTENING, and the destination and port (192.168.1.200, 5000) | Check the state. If it is immediately after an interruption, re-execute as in Operation 4 (once) |
| An error on reading memory (such as 0x0F000000) | The soundness of the debugger session | Unplug and replug the USB of the e2 Lite, and turn the power of the board on again. Both are needed |
| The golden values deviate in the host tests | The change history of the generator and of the code concerned | Do not proceed to the hardware, and check which of the change and the golden values is correct. Do not replace a golden value silently |

Record the results of fault isolation with the cause and the
response kept separate. Write speculation as speculation, and
do not mix it with measured values.

# 10. Management of Records and Versions

- In a record of measured values, leave the base commit, the
  SHA-256 of the ELF concerned, the date and time of the work,
  and the operator. For a read value, write the raw value and
  how it was read (the address, and whether there was an offset
  correction) separately.
- Put a version in the file name of a deliverable, and change
  the file name at each reissue. Reissuing under the same name
  is a source of the accident in which an old version is
  displayed on the receiving side.
- Registration into Git is done at milestones, and the commit
  ID is reported. At each push, prepare an archive ZIP of that
  commit for review. The source of Renesas FSP, which is under
  a restricted licence, is not registered.
- The operating time on the hardware (the time the hands were
  moving) is left separately, as a record of the stage.

# 11. Correspondence of Documents

| What you want to know | Document |
|---|---|
| What is to be made (functions and requirements) | Functional Specification |
| How it is structured (layers, priorities, memory) | Basic Design |
| The specifications of functions | Detailed Design |
| Formats between modules and between devices | Interface Specification |
| Details of the wire format | fw-transfer/wire-record-spec.md (v0.5) |
| First bring-up of the hardware | First bring-up procedure document (2026-11-23) |
| Carrying out stage 6 | Stage 6 procedure document r2 (2026-11-24) |
| Wiring | wiring.md v3 |
