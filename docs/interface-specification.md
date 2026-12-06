---
title: "BusSim Interface Specification"
subtitle: "Version 1, r9"
date: "2026-12-02"
lang: en
---

# 1. Position of This Document

This document fixes the interfaces between the modules of BusSim and
between devices. Functional requirements are covered by the Functional
Specification (Version 1, 2026-11-24), the overall configuration by the
Basic Design Document (Version 1, 2026-11-24), and specifications at the
function level by the Detailed Design Document (Version 1, 2026-11-25).

Each interface is given a status (Confirmed / Specification unconfirmed /
Documents not obtained, or Implementation confirmed / Provisional /
Not implemented). The normative source for the wire format is the
implementation (fw-transfer/seqwire.h and seq_codec.c), and
fw-transfer/wire-record-spec.md (v0.5) is the document that fixes that
format in a human-readable form. Section IF-1 of this document is a
summary of that document and fixes the operating conditions. When the
format is changed, the implementation and wire-record-spec.md are to be
revised at the same time, and are to be cross-checked using the check
values.

# 2. Layer Structure and Boundaries

Interfaces appear at the boundaries between layers. In this document, so
that the distinction between a provider and a user is always visible, each
boundary fixes "who provides it, who uses it, and what may and may not
cross the boundary."

## 2.1 Layers on the Device Side (RA8D)

The layers, in order from the top, are as follows.

| Layer | Provider | Surface of the boundary |
|---|---|---|
| Application core (ra8d_sim_app) | In-house | app_feed / app_emit_execlog. Does not depend on the medium or the backend |
| Execution engine (fw-engine) | In-house | The function table of backend_t. Hardware is touched only across this boundary |
| UDP shim (ra8d_udp_shim) | In-house | The socket API of FreeRTOS+TCP (FreeRTOS_socket, FreeRTOS_bind, FreeRTOS_recvfrom, etc.) |
| Transaction layer (fw-txn) | In-house | A boundary of the logical layer. Its input is a received word sequence, and the procedure of physical cycles is not included in its premises |
| Backend (fw-ra8d-backend) | In-house | The driver API of FSP and the generated code (pin table, interrupt settings) |
| FreeRTOS kernel and FreeRTOS+TCP | Renesas FSP pack 5.1.0 bundled with the project (the build environment is e² studio v2025-10) | The APIs for tasks, queues and sockets. In-house code affects them only through configuration values (FreeRTOSConfig.h, etc.) |
| FSP drivers and generated code (ra_gen) | Renesas (generated) | APIs such as R_IOPORT_Open and R_ETHER, and the settings generated from configuration.xml. Generated output is not edited directly (a registered item of A-2) |
| Hardware (AP-RA8D-0A, LAN8740A) | Alpha Project / Microchip | The electrical boundary of registers and pins. The normative source for the specifications on the board side is the manufacturer's instruction manual (the hardware manual hm_ap_ra8d_0a), and this document does not redefine them. For the PHY, the normative source is the Microchip data sheet (DS00001987A) |

![Figure: Layer structure and boundaries on the device side](figures/fig-layers-device.svg)

The discipline of the boundaries is as follows.

- The application core and the engine do not depend on the headers of FSP
  or FreeRTOS. That they can be executed as they are on a host is the
  verification of this boundary (the host test suite).
- The FreeRTOS API is not called from an interrupt context. The RD
  interrupt (IPL 2) performs only the advance of words and the addition
  to the completion counter, and notification is handled by polling in a
  task context (Method a).
- Application of the pin settings is within the scope of responsibility
  of the generated code, but the call to it (R_IOPORT_Open) is made by
  in-house code (the start-up processing). The problem in Stage 5 was
  caused by a mistaken attribution of this boundary (it had been
  mistakenly recognised as something the generating side calls), and this
  is the reason this document states the attribution of the boundary
  explicitly.
- The behaviour of FreeRTOS+TCP depends on the version bundled with FSP.
  Even if it passes with an equivalent implementation on the host
  (Linux) side, it is not regarded as equivalent to the network behaviour
  on the actual device.

## 2.2 Layers on the PC Side

| Layer | Provider | Surface of the boundary |
|---|---|---|
| Screen (BusSim.App, WPF) / Cli (BusSim.Cli) | In-house | The public API of BusSim.Core |
| BusSim.Core | In-house | DeviceClient (device communication), FrameCodec and SequenceFrames (wire format), ProjectModel (file format) |
| .NET runtime (net8.0) | Microsoft | Standard APIs such as UdpClient. The in-house transfer layer operates on top of this, and handling sockets directly is limited to DeviceClient |
| UDP/IP of the OS | Windows | Destination 192.168.1.200, port 5000 (provisional) |

![Figure: Layer structure and boundaries on the PC side](figures/fig-layers-pc.svg)

## 2.3 Boundaries as a Protocol Stack

The communication protocol is treated as a boundary that hides the lower
medium.

- The wire format (IF-1) is an in-house protocol on top of UDP, and the
  fact that the medium is UDP is not within the knowledge of the
  application core. The core receives only the byte sequence of a frame.
- In the 16-bit bus (IF-2), the physical layer (signals and cycles), the
  logical layer (assembly of messages and request/response), and the
  evaluation layer (presentation and execution records) are separated.
  What is undetermined in the physical layer (HW-10, etc.) does not
  change the specification of the logical layer.
- The UDP of the counterpart prototype (IF-5) is a format internal to
  the test environment, and is independent of IF-1. The two are not to
  be confused.


## 2.4 Boundaries with OSS

Within the layers, open-source software (OSS), components under a
vendor's restricted licence, and in-house components are mixed. The
boundary for publication (making it OSS) and the boundary for use are
fixed here. The normative source for the details of the scope of
publication is the OSS Conversion Specification (Version 1, 2026-11-24).

| Component | Category | Handling of the boundary |
|---|---|---|
| FreeRTOS kernel, FreeRTOS+TCP | OSS (MIT). Included in, and distributed with, the FSP pack 5.1.0 bundled with the project | Use follows the distribution conditions of FSP. In-house code makes contact only through the API and configuration values. It is not copied in its entirety, as a bundled item of FSP, into the public repository |
| SEGGER RTT | Provided by the vendor (bundled) | Used only as a component for diagnostics. At the time of publication, whether it may be bundled follows the exclusion confirmation of the OSS Conversion Specification |
| FSP drivers and generated code (ra_gen, ra/fsp) | Renesas restricted licence | Not copied into the repository (the prohibition on registration is an established rule). Not included in the scope of publication either. A user obtains FSP separately and generates the code |
| .NET runtime and standard libraries | OSS / Microsoft distribution | A prerequisite for execution on the PC side, and not included in the published material |
| In-house components (fw-engine, fw-txn, fw-transfer, fw-ra8d-backend, fw-comm-test, BusSim.Core / Cli / App, the generator and the tests) | In-house | The subject of conversion to OSS. The form of publication (a curated snapshot into a new repository) and the licence follow the OSS Conversion Specification, and confirmation of the rights to publish is a prerequisite |
| Manuals for the board and the PHY | Manufacturer materials | Not included in the published material. Only the document name is shown as the reference destination |

The main points of the boundary are as follows.

- In-house components do not depend on the internal implementation of OSS
  components. Because the dependence is limited to the public API and
  configuration values, even if the version on the OSS side changes, the
  scope of the effect stops at the boundary.
- Components under a restricted licence (FSP) are not mixed in files with
  in-house components. Whether registration in the repository is permitted
  is judged file by file, and for generated code only the procedure for
  generation is left.
- The boundary for publication does not coincide with the boundary for
  operation. Even a component necessary for operation is excluded from
  publication if confirmation of the rights cannot be obtained, and the
  method of obtaining it is shown in a document.

# 3. IF-1: Transfer Interface Between the PC and the RA8D (Implementation Confirmed)

## 3.1 Medium and Destination

The medium is UDP. The address on the RA8D side is 192.168.1.200 and the
port is 5000, and both are provisional values (a formal allocation is
undetermined). One frame is carried in one UDP datagram.

## 3.2 Frame Format

Actual examples of frames (byte sequences generated by the actual code
and passed through verification) are in the collection of examples
`docs/design/examples/packet-parameter-examples-2026-11-19.md`. This
document is the definition of the format, the collection of examples is
its actual examples, and the two are connected by the generator
`packet_examples_gen.c`.

| Position | Size | Content |
|---|---|---|
| 0 | 2 | Synchronisation 0xAA 0x55 |
| 2 | 1 | Type |
| 3 | 2 | Payload length (little-endian, maximum 4,096) |
| 5 | n | Payload |
| 5+n | 2 | CRC-16/CCITT (polynomial 0x1021, initial value 0xFFFF, the range of calculation is from the type to the end of the payload, stored in little-endian) |

Check values: for ASCII "123456789", CRC-16 is 0x29B1 and CRC-32 (IEEE,
reflected form) is 0xCBF43926. For cross-checking between implementations,
this check value is always to be used.

The types are: 0x16 = the SEQ family (distinguished by a sub-type),
0x20 = START, 0x21 = STOP (implemented. The only frame that is accepted
even during execution), 0x36 = EXECLOG, and 0x37 = Summary (newly
established on 2026-11-27, §3.5). RUNCFG (0x1B) and CFGCOMMIT (0x1C) are
not implemented, under the handling of Stage 5.5. Regarding STOP, there
was defect A-5, in which the device side accepted it without passing
through CRC verification, but this was corrected on 2026-11-25 (host
tested. Audit report A-2026-11-20).

## 3.3 The SEQ Family (Type 0x16)

The first 1 byte of the payload is the sub-type.

- SEQ_BEGIN (0x01): Carries the total number of events, the total number
  of words, the number of sequences (maximum 8), the number of regions
  (maximum 8), the table CRC32, the data CRC32, the sequence descriptor
  sequence (18 bytes each: seq_id, arbitration priority, number of
  events, execution budget, time progression window), and the region
  declaration sequence (10 bytes each: region ID, capacity, generation).
- SEQ_DATA (0x02): Carries the start position, the number of items
  (maximum 80), and the event record sequence (48 bytes each). Events are
  sent in the order of the partitions of the descriptors. The receiving
  side verifies the continuity of the start position and that the seq_id
  of each record matches the partition.
- SEQ_RDATA (0x03): Carries the region ID, the start position, the number
  of words (maximum 2,000), and the word sequence (u16, little-endian).
  Regions are sent in the order of declaration, and within a region in
  ascending order of position.
- SEQ_END (0x04): Carries the total number of events and the total number
  of words received (as declared by the sending side). The receiving side
  finalises the table only when the declaration and the actual results,
  the totals in BEGIN, and both CRC32 values all match. If they do not
  match, it stops safely, and a partial table is not passed to execution.

## 3.4 Event Record (Fixed Length of 48 Bytes)

All are little-endian. A reserved area is sent as 0, and the receiving
side ignores it.

| Offset | Size | Field |
|---|---|---|
| 0 | 4 | ev_id (unique within a run) |
| 4 | 1 | seq_id (dedicated to partition cross-checking on the receiving side) |
| 5 | 1 | time_kind (TK_ABS=0, TK_REL=1, TK_NONE=2) |
| 6 | 1 | action (EV_PRESENT=1, IRQ_SET=2, WAIT_TIME=3, WAIT_SERVED=4, WAIT_SYNC=5, BRANCH=6, LOOP=7, MARK=8, END=9) |
| 7 | 1 | cond (COND_ALWAYS=0, SERVED_GE=1, TIME_GE=2) |
| 8 | 8 | time (64-bit logical time) |
| 16 | 2 | region |
| 18 | 1 | prov (Measured=0, Configured=1, Estimated=2, Generated=3) |
| 19 | 1 | flags (event attribute: bit0 = within a small-sector window. Allocated from the former reserved area in the extension of 2026-11-27, with the record length unchanged. Older versions send 0) |
| 20 | 4 | offset (offset within a region, in words) |
| 24 | 4 | length (number of words) |
| 28 | 4 | target (branch destination) |
| 32 | 4 | aux (for IRQ_SET, the line number and value; for WAIT_SYNC, the barrier ID; for LOOP, the number of repetitions) |
| 36 | 4 | src_ref |
| 40 | 8 | cond_val (threshold value of the condition) |

generation is not included in the record. It is declared in SEQ_BEGIN for
each region, and the receiving side supplements it into the PRESENT
events.

## 3.5 START (0x20), EXECLOG (0x36) and Summary (0x37)

The payload of START is the table CRC32 and the data CRC32 (each u32).
The receiving side cross-checks them against the CRC of the finalised
table, and does not start if they do not match.

The payload of EXECLOG is the start position (u32), the number of items
(u16, maximum 100), and the execution record record sequence. Each record
has a fixed length of 40 bytes and has ev_id, seq_id, action, result
(RES_*), prov, scheduled time, execution time, delay (signed), src_ref,
flags (offset 36: bit0 = within a small-sector window. Allocated from the
former reserved area in the extension of 2026-11-27, with the record
length unchanged), and a reserved area. The end of acquisition is shown
by a response with 0 items.

The Summary (type 0x37, newly established on 2026-11-27) is a payload of
a fixed length of 148 bytes, of which the device sends only 1 frame
immediately after the end of EXECLOG. It carries a summary of all items,
including the portion that did not remain in the detailed records (the
total number of all items, the total number of anomalies, the number of
items by type, the maximum delay among the anomalous portion and its
ev_id and time, the first and last anomaly times, the number of detailed
records recorded and missing, and the distinction of the recording
method), and the evidence for a capability judgment is based on this
Summary as the normative source. If the details of an anomaly are missing,
the receiving side treats it as insufficient evidence and handles it as
"judgment not possible." The details of the format are fixed in
wire-record-spec.md §4. A receiving side of an older version skips it as
an unknown type (under the handling of versions in §3.7).

## 3.6 Session Procedure

1. The sending source constitutes 1 session by a transfer from BEGIN to
   END. The device side fixes the session by the sending source of the
   first BEGIN, and also makes that sending source the destination to
   which EXECLOG is sent.
2. After the table has been finalised, START is sent. The device side
   cross-checks the CRC, and accepts it if it matches. Acceptance and
   the start of execution are separate events, and the delay between
   them (the start delay) is a subject of measurement.
3. After execution has completed, EXECLOG is acquired while advancing the
   start position, and ends with 0 items. Immediately after that, 1 frame
   of the Summary (0x37) arrives (it does not arrive from older-version
   firmware).
4. The end of a session is performed, on the device side, only by the
   internal processing after sending has completed (app_session_close).
   A rejected frame does not cause a session to end.

As a known defect, there are cases in which the first BEGIN immediately
after an interruption of a transfer is consumed by the session-end
processing. In terms of procedure, this is handled by 1 retransmission
(see the Operation Manual).

![Figure: Procedure of a transfer session](figures/fig-transfer-sequence.svg)

The figure shows the procedure from transfer to the acquisition of
execution records.

## 3.7 Handling of Versions

When the format is changed, the change is distinguished by newly
establishing a type value, and the meaning of a current value is not
changed. A change revises the implementation (seqwire.h / seq_codec.c)
and wire-record-spec.md at the same time, and the versions of the two are
aligned and managed.

# 4. IF-2: 16-Bit Bus Interface

This is the interface between the emulation of the FPGA (the RA8D
simulator) and the counterpart (the device under test or the RA8P
counterpart). It is described with the physical layer, the logical layer
and the evaluation layer separated.

![Figure: Layers of the 16-bit bus](figures/fig-bus-layers.svg)

The figure shows the 3 layers of the bus interface.

## 4.1 Physical Layer (Signals)

The bus is a 16-bit bus with A0–A13 and D0–D15, and on the device under
test both CN1 and CN2 are used. On the bench, signal names are connected
to each other with jumpers (the normative source for the wiring is
wiring.md v3, and a straight connection between pin numbers is not made).

The assignment of the output lines on the simulator side
(fw-ra8d-backend) is as follows.

| Signal | Pin | Remarks |
|---|---|---|
| Sector line | P206 (CN2.35) | Generated by a GPT periodic interrupt and GPIO switching (because P206 has no GTIOC) |
| Notification line | P509 (CN2.18) | Provisionally placed as a combined FLAG / IRQ2 line |
| HC response line | P510 (CN2.17) | Polarity is specification unconfirmed (the provisional placement is rising edge) |
| RD | CN1.45 (PA01) | PA01 has no ICU external interrupt function (confirmed). It is branched and connected to pin 7 of CN11 (P508, IRQ1) |

Status: the specification of the write cycle (HW-10), address selection
(HW-11), bus arbitration (HW-12), and the wiring diagram of the base
board (HW-13) are documents not obtained, and the procedure on the write
side within the physical layer has not been finalised. The read side
(presentation by an RD cycle) is a subject for confirming conformance by
actual measurement from Stage 7 onwards.

## 4.2 Logical Layer (Messages and Request/Response)

- 1 message is 7 words (packet definition, provisional v0.1). This is a
  value that shows conformance for storage, and finalisation of the
  actual format is performed at the stage of generation based on the
  format layer of Mode S (ICAO Annex 10 Volume IV / Doc 9871).
- Form of a word (Proposal A): D0 is a type nibble and a serial number
  for each type, D1 and D2 are the lower and upper parts of a
  transmission counter, and D3–D6 are an incremental pattern for
  checking.
- Request/response: a received word sequence is assembled in units of
  7 words, a response is selected with a correspondence table, and it is
  returned by dynamic presentation by the engine. The upper limit of 8
  on the pairs that can be held pending is an upper limit in the
  implementation, and is not a specification value. A timeout for a
  response is not provided.
- The direction of the physical bus, the direction of a logical packet,
  and the relationship of request/response are concepts of separate
  layers respectively, and are not to be confused.

## 4.3 Evaluation Layer

The scheduled time and execution time of a presentation, the delay, and
the result code remain in the execution record (EXECLOG of IF-1), and
evaluation is performed by cross-checking them. Events that could not be
presented for reasons on the supplying side and the processing capability
of the counterpart side are recorded in a distinguished manner.

## 4.4 Timing of Bus Communication

![Figure: Timing chart of bus communication](figures/fig-bus-timing.svg)

The figure is a timing chart. It shows the temporal relationship between
reading (slave supply to a presentation), the HC request/response, and
the signals of the sector line.

### 4.4.1 Reading (Slave Supply to a Presentation)

The wiring (on the simulator side, fw-ra8d-backend) is: A0 = P112,
A1–A13 = bit0–12 of PORT3, RD = PA01 (input, negative logic is a
provisional placement), and the backend places the words on D0–D15 (it
drives D0–D15).

The procedure is as follows.

1. At the start of a presentation, the first word is placed on the data
   lines in advance. If a presentation is to be prepared before the
   scheduled time, the word sequence is held by arming, and placing the
   words on the data lines is started at the scheduled time.
2. The counterpart presents an address and pulls RD to read 1 word. The
   counterpart side (the RA8P prototype) generates an RD cycle by a read
   of the external bus. The read procedure of the device under test is a
   procedure between it and the counterpart FPGA, and this document
   defines the manner of response on the emulation side.
3. At the edge at which the counterpart releases RD, an interrupt
   (IPL 2) enters, the number supplied is added, and the next word is
   placed on the data lines. Within the interrupt, only this sending of
   words is performed, and the FreeRTOS API is not called.
4. On release of the final word, the completion counter is added. Detection
   of completion and the subsequent processing are performed by
   engine_task at a period of at most 1 tick (Method a). Progression of
   WAIT_SERVED is measured by the cumulative number supplied
   (served_total).
5. The upper limit for 1 presentation is 256 words. If it does not
   complete even after a fixed time has passed from the start of the
   presentation, poll detects it as a stall.

The grounds for the numerical values are as follows. 50 µs per data item
is a base value on the FPGA side, and is a premise for the progress of
reading by the counterpart. The time from the release of RD until the
next word becomes stable is 2 µs or less in the design estimate, and is
the grounds for IPL 2. The logical timer is GPT0 (120 MHz, 1 count is
1/120 µs).

Status: the read path has been implemented in source, and the backend has
been tested on a host. Confirmation by the bus waveform on the actual
device is performed in Stage 7.

### 4.4.2 Capture of Addresses and Writes

The procedure for the write direction (counterpart side → simulator) is
defined for the form of this bench as follows, in line with the traffic
model that is to serve as the norm (the traffic model designated as
normative for this document on 2026-12-02). This is the form established
on the desk with evaluation samples (a semaphore, claim-r1 / r2).

1. The writing side, after obtaining the right to use the bus, places the
   address and the data on the respective lines and pulses WR. Only the
   side that holds the right to use the bus places values on the data
   lines.
2. The backend captures a word at the falling edge of WR and stacks it
   onto the receive ring. If the ring is full, the word is discarded and
   counted (data already stored is not overwritten). A captured word is
   passed to the intake of the logical layer (sim_app_write_word).
3. The free space in the ring is conveyed to the writing side by a
   backpressure signal (corresponding to VALID_B in the samples). The
   writing side waits while there is no free space (this is flow
   control, and it is not made an anomaly by a timeout).

Diagnostic sampling of the addresses and data presented by the
counterpart (an acquisition function, and a record of the number of words
captured) is provided as before. The write cycle itself of the
counterpart FPGA is undetermined because HW-10 is documents not obtained,
and the above defines the procedure as that of this bench (between the
RA8D and the RA8P).

### 4.4.3 HC Request/Response

An HC request is an input at P001 (IRQ7), the interrupt is IPL 1, and the
response deadline is 100 µs. For the response, a pulse is output from
P510, and the default for its width is 10 µs (Basic Design Document
§7.4, a one-shot of GPT2 of 1,200 counts). The polarity is specification
unconfirmed, and is a provisional placement.

### 4.4.4 Sector Line and Notification Line

The sector line is the output of P206, and its period is 1/64 of 1 scan
(the default). Because P206 has no GTIOC, it is generated by a GPT
periodic interrupt and GPIO switching. The notification line is the
output of P509, and is controlled by IRQ_SET of a sequence (the line
number and the value are specified by aux).

# 5. IF-3: Project File (JSON)

An actual example is `docs/design/examples/stage6-min.json` (the project
file of the minimum sequence of Stage 6).

This is the project storage format on the PC side. It is read and written
with System.Text.Json, property names are PascalCase, and enumerations
are represented as strings.

| Subject | Main items and default values |
|---|---|
| ProjectFile | List of sequences, list of regions, signal definitions and bindings |
| SequenceModel | SeqId, ArbPrio, BudgetMaxEvents, ProgressWindow (default 1,024), Events |
| EventModel | EvId, TimeKind (default Abs), Action (default Present), Cond (default Always), Time, Region, Prov (default Generated), Offset, Length, Target, Aux, SrcRef, CondVal, Generation (default 1) |
| RegionModel | RegionId, Generation (default 1), word sequence |
| SignalDef / Binding | Signal name, direction (In / Out), negative logic, bit width / binding of a signal to a pin and a peripheral function |

The default for Prov is Generated. When saving an event derived from an
actual measurement or a setting, specify Configured, etc. explicitly
(if it is left silent, the provenance may be mistaken).

# 6. IF-4: Command Interface of the Cli

Device execution has the following form.

```
BusSim.Cli device <host> <project.json> [port] [timeoutSec]
             [verify-stage6min]
```

The default for port is 5000, and the default for timeoutSec is 30. The
output is the number of frames sent and both CRC32 values, the number of
execution records and whether completion occurred, and the records up to
the first 5 items. The exit code is 0 when it completed, and 2 when it
did not complete.

If verify-stage6min is appended at the end, cross-checking against the
expected values of the Stage 6 minimum sequence is performed. The content
of the cross-checking is that the execution records are 3 items, that
ev_id is 1 / 2 / 3, that action is 1 (PRESENT) / 2 (IRQ_SET) / 9 (END),
that the result of all items is 0, and that termination is established,
and OK / MISMATCH is displayed for each line and PASS / FAIL at the end.
If the cross-checking does not match, it ends with exit code 3.
Execution of Stage 6 is performed with this interface (the normative
source for the procedure is
stage6-lan-connectivity-procedure-2026-11-25-r3).

# 7. IF-5: Interface of the Counterpart Prototype (Internal to the Test Environment)

This is a format internal to the test environment, used by fw-comm-test.
It is independent of IF-1, and is not an interface on the product side.

- UDP for communication tests: port 50021. A frame is 20 bytes consisting
  of a magic (0x4354), a serial number, and a message of 7 words.
- Distribution of packet definitions: port 50022. Magic 0xDF10,
  version 1, 24 bytes. The generation methods for the payload are the
  3 kinds of incremental / fixed (0xA55A) / counter.
- External bus: reading is from the base of the CS region (0x80000000),
  and writing is from that +0x200, in units of 7 words.

# 8. IF-6: Observation Interface

The state of the actual device is observed from the following surfaces.
These are interfaces for evaluation and diagnosis, and are not a function
of the product.

- Start-up state: s_boot_stage (stages 0–5) and s_boot_result (0 is
  normal, a negative value is BOOT_ERR_*). Read by a debugger.
- Network state: the state returned by ra8d_udp_shim_status (LISTENING=2
  is able to receive) and the point of failure.
- Observation of execution: EXECLOG (IF-1), the statistics of the engine
  (engine_stats), the minimum remaining amount of the heap and the amount
  of stack used (read out by a debugger. The procedure follows the
  initial start-up procedure document).
- Start delay: the difference between the time at which START was
  accepted and the start of execution (sim_app_start_delay).

# 9. Undetermined Matters

- The IP address and port on the RA8D side (192.168.1.200, 5000) are
  provisional values.
- HW-10 to HW-13 are documents not obtained. The write side of the
  physical layer of IF-2 remains undetermined as a cycle of the
  counterpart FPGA, but the procedure of this bench was defined in
  §4.4.2. The polarity of HC is specification unconfirmed.
- RUNCFG / CFGCOMMIT are not implemented (Stage 5.5). Stage 5.5 is an
  independent extension stage, and is not a premise of Stage 6.
- STOP (0x21) has been implemented on both sides, and the device side
  accepts it even during execution. Defect A-5 (the device side accepting
  STOP without CRC verification) was corrected on 2026-11-25 (host
  tested). Reflection in the actual device is to be made at the next
  formal build.
- The packet definition of 7 words per 1 message is provisional v0.1.
