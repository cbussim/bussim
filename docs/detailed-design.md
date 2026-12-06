---
title: "BusSim Detailed Design Document"
subtitle: "Function Specifications (First Edition)"
date: "2026-11-25"
lang: en
---

# 1. Position of This Document

This document fixes the detailed design of BusSim, that is, the internal data structures of the modules and their function specifications. Functional requirements are covered by the Functional Specification (first edition, 2026-11-24); overall configuration, interrupt priorities, and memory design are covered by the Basic Design Document (first edition, 2026-11-24); and the formats between modules are covered by the Interface Specification (first edition, 2026-11-25). This document covers the specifications of each module at the function level.

The source code is the authoritative original. This document was prepared by reading and fixing the function specifications as they stood at the reference commit 1dffbcb (with the firmware code as at c70f7d3). If the implementation and this document differ, the source code takes precedence and this document is to be revised.

Status is expressed using the distinctions: design only / implemented in source / host-tested / formally built / verified on the actual device. The function specifications in principle cover the scope implemented in source, and any function that has not been implemented is identified as such.

# 2. Layers and Boundaries

Each module in this document is placed inside the boundaries of the following layers. The overall picture of the boundaries and the details of their discipline are fixed in §2 of the Interface Specification; only the points relevant to the detailed design are recorded here.

- The application core (ra8d_sim_app) and the execution engine (fw-engine) do not depend on FSP or FreeRTOS headers. Differences in medium and backend are confined to the boundary formed by function pointers and backend_t. The fact that the code can be executed as-is on a host is the verification of this boundary.
- Only the backend (fw-ra8d-backend) touches the hardware, and the boundary below it is the FSP driver API and the generated code. Generated products are not edited directly (registered item A-2).
- The UDP shim takes the FreeRTOS+TCP socket API as its boundary, and nothing above it knows the medium. FreeRTOS APIs are not called from an interrupt context (the RD interrupt performs only the advance of words and the increment of the completion counter).
- On the PC side, only DeviceClient handles sockets directly, and the wire format is confined to FrameCodec and SequenceFrames. The .NET UdpClient is the boundary below them.

- Boundary with OSS: the FreeRTOS kernel and FreeRTOS+TCP are OSS (MIT, bundled with FSP), and the code written for this project interacts with them only through public APIs and configuration values. The FSP drivers and generated code are under the Renesas restricted licence and are not copied into the repository. Details of the publication boundary follow §2.4 of the Interface Specification and the OSS Publication Specification.
- The specification for the board side has the manufacturer's instruction manual (hardware manual) as its authoritative original, and this document does not redefine the board specification. The descriptions of pins and signals that appear in this document are quotations from that manual.

![Figure: Layer configuration and boundaries on the device side](figures/fig-layers-device.svg)

The figure shows the layer configuration on the device side. The colours indicate the distinction between providers (project-written code / OSS / Renesas / board).

# 3. Execution Engine (fw-engine)

This is the hardware-independent execution core. It does not depend on GPIO or FSP, and the actual processing on the bus side is performed through the function table of backend_t. All times are 64-bit logical times, and extending the wrap-around of the 32-bit counter is the responsibility of the backend.

## 3.1 Principal Constants

| Constant | Value | Meaning |
|---|---|---|
| ENGINE_MAX_SEQ | 8 | Number of sequences that can be held simultaneously |
| ENGINE_MAX_BARRIER | 8 | Number of barriers |
| ENGINE_MAX_REGION | 8 | Number of data regions |
| ENGINE_RESP_QUEUE | 8 | Insertion depth for dynamic presentation (request/response) |
| ENGINE_LOG_MAX | 8,192 | Number of execution log entries retained. For handling when this is exceeded, see the known defect A-3 in §12 |
| ENGINE_DEFAULT_PROGRESS_WINDOW | 1,024 | Default value of the time progress window |
| ENGINE_DEFAULT_STEP_BUDGET | 4,096 | Default value of the execution budget |
| ENGINE_STORAGE_SIZE | 329,944 bytes | Fixed size of engine_t on the actual-device target (ARM EABI). Used for static allocation |

## 3.2 Data Types

- ev_t: the logical form of an event. It carries ev_id, the time specification method (TK_ABS=0 / TK_REL=1 / TK_NONE=2), the action type (EV_PRESENT=1, EV_IRQ_SET, EV_WAIT_TIME, EV_WAIT_SERVED, EV_WAIT_SYNC, EV_BRANCH, EV_LOOP, EV_MARK, EV_END=9), the condition type (COND_ALWAYS=0, COND_SERVED_GE=1, COND_TIME_GE=2), a 64-bit logical time, region, offset, word count, and generation (for PRESENT), the branch destination, the condition threshold cond_val, aux, src_ref, and the provenance prov. For the correspondence with the wire format (48 bytes), see IF-1 of the Interface Specification. generation is not included in the wire record and is supplied from the region declaration.
- seq_desc_t: a sequence descriptor. It carries seq_id, the arbitration priority arb_prio (independent of the task priority), a pointer to the event sequence, the number of events, the execution budget budget_max_events (0 means the engine default), and the time progress window progress_window (0 means the default of 1,024).
- barrier_desc_t: a barrier definition. It carries the list of participating sequences and a timeout (a logical count from the first arrival). timeout=0 (unlimited) is permitted only when allow_infinite is true.
- region_desc_t: a data region. It carries the capacity (in words), the high-water mark of sequential transfer loaded_words, the generation, and the owning sequence (-1 means shared).
- backend_t: the function table for now64 (64-bit logical time), present_arm (advance presentation; 0 means preparation is complete, and if it is non-zero the engine retries at the next step), present, present_clear, served_total (the cumulative number of words read by the counterpart), and irq_set.
- exec_log_t: an execution log entry. It carries ev_id, seq_id, action, result (RES_*, §11), the scheduled time, the execution time, the delay (signed), src_ref, and prov. The wire format is a fixed length of 40 bytes.

## 3.3 Function Specifications

| Function | Specification |
|---|---|
| engine_create | Creation using dynamic allocation. The descriptors must remain valid for as long as the engine exists |
| engine_create_static | Creation using static allocation (for the actual device; malloc is not used). The required size is obtained from engine_storage_size(). On the target, agreement with ENGINE_STORAGE_SIZE is verified statically |
| engine_set_timing | Sets late_tol, the permitted delay that is logged as a deadline overrun, and arm_lead, the advance width for advance presentation of a PRESENT (0 disables arming) |
| engine_validate | Validation at load time. Checks the ranges of PRESENT entries, the initial consistency of generations, branch and loop targets, the existence of barrier participants, and whether timeouts are mandatory, and returns the number of problems. Details are obtained with engine_last_errors() |
| engine_start_check | Pre-start check. Confirms whether the generation of every PRESENT agrees with the current region generation |
| engine_start | Starts execution. Gives the logical time of the start |
| engine_step | Runs the scheduling once |
| engine_stop | Breaks all barriers and releases all sequences |
| engine_queue_present | Inserts a dynamic presentation. Independently of the sequence table, presents the word sequence of a region at the specified time. Return value 0 means the insertion succeeded, -1 means the queue is full, and -2 means there is no such region |
| engine_resp_pending | Returns the number of pending dynamic presentations |
| engine_region_write | Notifies the write range for a region |
| engine_region_extend_load | Advances the high-water mark of sequential transfer |
| engine_region_bump_generation | Advances the generation of a region |
| engine_all_done | Returns whether all sequences are complete |
| engine_seq_state | Returns the state of a sequence (-1 means there is no such sequence) |
| engine_log_count / engine_log | The number of execution log entries, and their retrieval |
| engine_stats | Diagnostics and measurement. Aggregates and returns the number of executions, the number of log entries and whether overflow has occurred, the number of completed sequences, the counts by result code, and the maximum delay |
| engine_region_status | Returns the capacity of a region, its high-water mark, its generation, and whether it is being presented (write-locked) |

# 4. Request/Response Transaction Layer (fw-txn)

This layer assembles logical received word sequences into messages, interprets them in accordance with packet definitions, selects a response using a request/response correspondence table, and inserts the response into the dynamic presentation queue of the engine. Its input is at the boundary of the logical layer, and connection to a physical write cycle (HW-10, source material not obtained) is not included in the premises of this layer. The method of extracting the type, the number of words assembled, the correspondence table, and the response packets are all parameters and tables, and device-specific packet structures are not embedded in the code (data-driven).

## 4.1 Principal Constants and Structures

| Constant | Value | Meaning |
|---|---|---|
| BUS_TXN_MAX_RULES | 16 | Number of rules in the correspondence table |
| BUS_TXN_MAX_PACKETS | 16 | Number of response packet definitions |
| BUS_TXN_MAX_PKT_WORDS | 32 | Maximum number of words in one packet |
| BUS_TXN_FIFO_DEPTH | 256 | Depth of the receive FIFO (in words) |
| BUS_TXN_MAX_PENDING | 8 | Upper limit on the number of request/response pairs that can be held pending. This is an implementation limit and is not a specification value |
| BUS_TXN_RESP_REGION | 7 | Region ID for responses (the highest region is reserved) |
| BUS_TXN_RESP_SLOTS | 4 | Number of response slots |
| BUS_TXN_LOG_MAX | 128 | Number of transaction log entries retained |

The receive FIFO is a single-producer, single-consumer ring. Only the producer (interrupt context) updates the tail, and only the consumer (task context) updates the head, and there is no shared counter that counts the number of elements. Fullness is determined by leaving one element empty. Each element is given a type, and in addition to data it can carry a loss marker. A consumer that detects a loss invalidates the packet being assembled and enters the resynchronisation state. Resynchronisation ends when a certain period with no reception has continued. The length of this period without reception is a provisionally placed parameter on the safe side, and it is to be replaced once the formal boundary specification is fixed. A response pair is registered in the correspondence table at the point where the response is selected, and is removed once the execution log entry for the response has been confirmed. A response timeout is not implemented (a decision recorded in the Basic Design Document).

## 4.2 Function Specifications

| Function | Specification |
|---|---|
| bus_txn_init | Initialisation of the layer |
| bus_txn_set_rules | Sets the correspondence table (the list of rules). A rule carries the type, the matching mask and expected value for the sub-command, the response packet ID, the response delay, and an enable flag |
| bus_txn_define_packet | Defines a response packet (word sequence) by ID |
| bus_txn_attach_engine | Connection for response presentation. Passes the entity of the response region (number of slots × number of words per slot). The entity must already be registered as BUS_TXN_RESP_REGION in both the engine descriptor and the backend |
| bus_txn_feed (intake) | Called from an interrupt context. It only places one word into the receive FIFO, and performs no assembly or matching |

Assembly, matching, and response insertion are performed by polling in a task context, and the processing results are left in the transaction log (the events for reception / match / response insertion / mismatch / overflow / drop / loss / resynchronisation) and in statistics (the number received, the number matched, the number of responses, the number of losses, and others).

# 5. Transfer Layer (fw-transfer)

## 5.1 Frame Encoding (seq_codec)

| Function | Specification |
|---|---|
| seq_put_u16 / u32 / u64, seq_get_u16 / u32 / u64 | Little-endian reading and writing |
| seq_frame_build | Builds a frame (synchronisation, type, length, CRC-16/CCITT) |
| seq_frame_parse | Parses a frame. Return values are SEQ_OK=0, SEQ_ERR_SHORT=-1 (insufficient buffer), SEQ_ERR_SYNC=-2, SEQ_ERR_LENGTH=-3, and SEQ_ERR_CRC=-4 |
| seq_rec_pack / unpack | Conversion between an event record (48 bytes) and ev_t |
| seq_logrec_pack / unpack | Conversion between an execution log record (40 bytes) and exec_log_t |
| seq_begin_encode / decode | Encoding and decoding of the SEQ_BEGIN payload (which includes descriptors and region declarations) |

The generator for the definition examples is `docs/design/examples/packet_examples_gen.c`, and the generated examples form the example collection `packet-parameter-examples-2026-11-19.md`. The generator for the minimum sequence of Stage 6 is `stage6_min_gen.c`, and its project file is `stage6-min.json`; both are in the same examples folder.

## 5.2 Table Construction (table_builder)

From a received sequence of frames, this builds a validated event table and region data. There are four states: TB_ST_IDLE, TB_ST_RECEIVING, TB_ST_COMMITTED, and TB_ST_ERROR.

| Function | Specification |
|---|---|
| tb_init | Initialisation of the builder. Gives the storage destination and capacity for events, and the storage destination for region data |
| tb_frame | Processes one frame and returns the result (tb_result_t). On BEGIN it receives the total counts and both CRC32 values; on DATA it verifies the continuity of the start position and agreement of the seq_id with the section; on RDATA it places words into a region; and on END it performs the commit determination |
| tb_descs / tb_seq_events | Retrieval of the committed descriptors and the event sequences by sequence |
| tb_region_id / capacity / generation / words | Retrieval of the declared contents of a region and its word sequence |

The condition for a commit is that all of the following agree: the declaration in END (the total number of events received and the total number of words), the total counts in BEGIN, the table CRC32, and the data CRC32. If they do not agree, execution stops safely and a partial table is not passed to execution.

## 5.3 Sequence Validation (seq_validate)

This is a static validation of sequences and board conditions. Findings are returned with a severity (VF_ERROR / VF_WARNING / VF_INFO).

| Function | Specification |
|---|---|
| seq_validate | Performs validation on the input (sequences, regions, and the binding of signals to pins) and returns the number of findings |
| sv_check_bindings | Validates the appropriateness of the binding of signals to pins |
| sv_board_ra8d | Returns the pin capability table for the RA8D board |
| sv_binding_ssr_bus16 | Returns the standard binding for the BUS-16 16-bit bus |

## 5.4 Sequence Generator (seqgen)

This is a single generator that takes the placement in EMS SPEC-189 §6 as its authoritative original. Its output consists of three sequences (supply, sector, and health) and the word sequence of region 0, and the content of the words is the packet-definition Proposal A (the logical form in IF-2 of the Interface Specification). The discrepancy in the generator of the first-generation Python application (a form that placed small peaks in every sector) has not been carried over.

| Item | Specification |
|---|---|
| seqgen_default_cfg | Returns the default configuration for 900 items, §6, and standard conditions |
| seqgen_generate | From a configuration, generates three descriptors, all event sequences, and the word sequence of region 0 |

The principal items of the configuration (seqgen_cfg_t) are: the number of items; the number of replies per item (default 3); the number of words per message (default 7); the sweep frequency (by default one in eight messages, and 0 disables it); one scan (default 4,000,000 counts, corresponding to 15 RPM); the interval between messages for the same item (default corresponding to 60 µs); the sector period (by default one sixty-fourth of one scan); the health period (default 500,000); the seed for the placement random numbers; and the type of placement (SEQGEN_EMS6 = the §6 placement, SEQGEN_UNIFORM = uniform placement). The specification for the flood test (flood, flood_cycle_us, default 50 µs) is handled distinctly from the normal capability evaluation. The regression golden values take §6 of the Functional Specification as authoritative.

## 5.5 Host-Side UDP (udp_io)

This is UDP input/output for host testing. It provides udp_bind_port (waiting for reception), udp_set_target (setting the destination), udp_send_frame, udp_recv_frame, udp_close, and udp_peer_token (a token identifying the sender; used to fix a session).

# 6. Device-Side Application Core (ra8d_sim_app)

This core is responsible for receiving a sequence of frames, validation and construction by table_builder, acceptance of START, notification of the start to the caller, and sending out execution log entries. It does not depend on the medium (file / UDP / FSP Ethernet) or on the execution backend (host simulation / RA8D actual device).

| Function | Specification |
|---|---|
| app_init | Initialisation of the core. Gives the storage destination and capacity for events |
| app_feed / app_feed_from | Passes one frame and returns an app_event_t. app_feed_from is the form accompanied by a sender token |
| app_session_close | Ends a session (to be called only after sending out is complete) |
| app_expire_staging | Discards a transfer that has been left uncommitted (the receptacle for a reception timeout). A session that has already started cannot be expired |
| app_emit_execlog / app_emit_execlog2 | Sends out execution log entries from the specified position. Sending out is performed through the function pointer app_emit_t |

The values of app_event_t are as follows: APP_EV_NONE (reception continues), APP_EV_COMMITTED (the table has been committed), APP_EV_STARTED (START accepted; the caller starts execution), APP_EV_REJECTED (a validation failure by the session peer itself), APP_EV_WRONG_PEER (a frame from a different peer; the state is unchanged), APP_EV_BUSY (an additional frame during execution; the state is unchanged), and APP_EV_STOPPED (STOP accepted).

The discipline for sessions is as follows. A transfer is in units of a session, and the session is fixed by the sender that sent the first BEGIN. The destination for sending out EXECLOG entries is also that sender. A frame from a different sender during a session is rejected without touching the state at all. After START has been accepted, the session is treated as executing, and an additional frame even from the same sender is rejected without changing the state, and the current execution continues. A rejection does not destroy the existing execution state.

As a known defect, immediately after a transfer is interrupted, the first BEGIN may be consumed by the session-closing processing. Procedurally this is handled by one retransmission, and a successful retransmission is not recorded as the defect having been resolved.

# 7. RA8D Backend (fw-ra8d-backend)

This layer implements backend_t for the RA8D actual device. The assignment of output lines is: the sector line = P206 (CN2.35), the notification line = P509 (CN2.18, provisionally placed for combined use as FLAG / IRQ2), and the HC response line = P510 (CN2.17). Completion detection for RD uses method (a), in which the RD interrupt (IPL 2) is responsible for the advance of words and, on the final word, only increments the completion counter, and no FreeRTOS API is called inside the interrupt.

| Function | Specification |
|---|---|
| backend_ra8d_cfg_defaults | Returns the default values of the configuration |
| backend_ra8d_init | Initialises the backend and returns a backend_t |
| backend_ra8d_init_status / init_error | Retrieval of whether initialisation succeeded and of the point of failure |
| backend_ra8d_region_define | Registers the entity and capacity of a region |
| backend_ra8d_region_set_loaded | Sets the high-water mark of a region |
| backend_ra8d_completion_count | Retrieval of the RD completion counter |
| backend_ra8d_now_counts | The current value of the logical timer |
| backend_ra8d_poll | Polling processing in a task context |
| backend_ra8d_sample_addr / sample_data | Retrieval of the most recently observed address and data (for diagnostics) |
| backend_ra8d_write_capture | Retrieval of the captured result of a write cycle (the physical write path is to be connected after HW-10 is fixed) |
| backend_ra8d_status | Retrieval of the backend state |

# 8. Integration on the Actual Device (bussim_sim, sim_app, Glue)

## 8.1 Start-Up (hal_entry)

Start-up proceeds in order from Stage 0 to Stage 5, and the result of each stage is left in s_boot_stage and s_boot_result. Stage 0 is the application of the pin configuration (R_IOPORT_Open); on 2026-11-23 the omission of this call was identified as the cause of a problem and was corrected (commit c70f7d3). The result codes on failure are BOOT_ERR_IOPORT_OPEN=-9 (Stage 0), BOOT_ERR_NET_INIT=-10 (network initialisation in Stage 3), and BOOT_ERR_SHIM_START=-11 (shim start in Stage 4). Reaching Stage 5 with a result of 0 is the completion of start-up.

## 8.2 Network (net_init, ra8d_udp_shim)

| Function | Specification |
|---|---|
| net_init / net_init_status | Network initialisation, and retrieval of its state |
| ra8d_udp_shim_start | Starts the UDP shim. The reception task creates the socket, performs bind, and advances the state |
| ra8d_udp_shim_status | Retrieval of the shim state. The network states are SHIM_NET_NOT_STARTED=0, SHIM_NET_WAITING=1, SHIM_NET_LISTENING=2, and SHIM_NET_FAILED=3. The points of failure are SHIM_NET_FAIL_SOCKET=1 and SHIM_NET_FAIL_BIND=2 |

## 8.3 Execution Integration (sim_app)

| Function | Specification |
|---|---|
| sim_app_init | Gives the static storage of the engine and initialises the integration part |
| sim_app_load_table | Loads a committed table (the list of descriptors) into the engine |
| sim_app_start | Starts execution. Gives the logical time of the start |
| sim_app_stop | Stops execution |
| sim_app_engine_lock / unlock | Exclusion of access to the engine |
| sim_app_write_word | The entry point that passes a word written from the counterpart side to the transaction layer |
| sim_app_note_accept | Records the time at which START was accepted |
| sim_app_start_delay | Returns the delay from acceptance to the start of execution (the start delay). Acceptance of START and the start of execution are measured as separate events |
| sim_record_sink | The receptacle for execution log entries |

The Ethernet glue (ra8d_ether_glue) passes the received byte sequence on the FSP side to app_feed, receives the start notification and drives the engine in real time, and after completion sends out the log entries with app_emit_execlog.

# 9. PC Side (BusSim.Core, BusSim.Cli, BusSim.App)

## 9.1 BusSim.Core

| Item | Specification |
|---|---|
| FrameCodec | Building (Build) and parsing (TryParse) of frames. The maximum payload is 4,096 and the overhead is 7 bytes. The constants for the type and the sub-type agree with the wire format |
| Crc | CRC-16/CCITT and CRC-32 (the check values are in IF-1 of the Interface Specification) |
| SequenceFrames.BuildTransfer | Builds the transfer frame sequence (BEGIN, DATA, RDATA, END) from a project. The maximum number of DATA entries, 80, and the maximum number of words in RDATA, 2,000, agree with the upper limits of the wire format |
| DeviceClient | Communication with the device. The default port is 5000. It provides SendFramesAsync (sending a frame sequence), SendStartAsync (a start accompanied by both CRC32 values), SendStopAsync, and retrieval of execution log entries (returning the list of records and a completion flag) |
| ProjectModel | The data model of a project. It provides SignalDef (a signal definition), Binding (the binding of a signal to a pin), EventModel (an event; converted to and from a wire record with ToRecord / FromRecord), SequenceModel (the default ProgressWindow is 1,024), RegionModel, and ProjectFile |
| BussimNative | Connection to the native components (calling the validation components) |

The default value of EventModel is that Prov is Generated. For an event derived from a measurement or from configuration, Configured or another such value is to be specified explicitly. The default of ProgressWindow in SequenceModel is 1,024, which agrees with the default on the engine side. If 0 is given, the default on the engine side is applied.

## 9.2 BusSim.Cli

This is the command-line execution part. The device mode performs, in one operation, transfer to the device, START, and retrieval and restoration of execution log entries (for the calling form and the exit codes, see IF-4 of the Interface Specification). Execution of the minimum sequence of Stage 6 is performed in this mode. When the argument verify-stage6min (added on 2026-11-25) is given, the retrieved execution log entries are checked against the expected values for Stage 6 (3 entries, ev_id 1 / 2 / 3, action 1 / 2 / 9, result 0 for all entries, and establishment of the terminator), and if there is a mismatch the program ends with exit code 3. The check is performed only on the retrieved entries, and the communication procedure itself is not changed.

## 9.3 BusSim.App

This is the screen application (WPF). It has editing of projects and sequences, a generation dialogue, and a device dialogue. The DeviceClient for device communication is wired to the screen side in the order in which the path has been demonstrated with the Cli first, and device execution from the screen is not complete at the time of this document.

# 10. Counterpart Prototype (fw-comm-test)

This is the prototype for Stage 9a (simulation of the counterpart side using an RA8P). The communication test core (comm_test_core) does not depend on the board, and provides reception and validation of packet definitions, generation of packets based on the definitions, building and parsing of UDP frames, and retention of statistics. The board side (comm_board_ra8p) provides reading and writing of the external bus (in units of 7 words) and UDP sending and receiving. The detailed formats are recorded in IF-5 of the Interface Specification. This prototype is a component on the test-environment side and is not a specification for the device under test.

# 11. Key Points of the State Transitions

- Table construction: IDLE → (BEGIN) → RECEIVING → (the commit conditions for END are satisfied) → COMMITTED. If validation fails, the state becomes ERROR, and a partial table is not passed to execution.
- Session: the sender is fixed by BEGIN, the session becomes executing when START is accepted, and it ends with app_session_close after sending out of the EXECLOG entries is complete. Rejections (WRONG_PEER, BUSY, REJECTED) do not change the existing state in any case.
- Network: NOT_STARTED → WAITING → LISTENING. If a failure occurs, the state becomes FAILED and the point of failure is retained.
- Start-up: proceeds from Stage 0 to Stage 5, and if a stage fails it stops at that stage and retains the result code.

![Figure: State transitions](figures/fig-states.svg)

The figure shows the state transitions for table construction, session, network, and start-up.

# 12. Abnormal Cases and Known Defects

The execution result codes (RES_*) are RES_OK=0, RES_CONTENTION (serialised by arbitration and delayed), RES_SYNC_TIMEOUT, RES_SYNC_ERROR, RES_SYNC_DEADLOCK, RES_BUDGET, RES_DATA_STALE (generation mismatch), RES_DATA_UNDERRUN (waited for sequential transfer that had not arrived), RES_RANGE, and RES_LATE (deadline overrun).

The known defects and their handling are as follows.

- A-1: leakage of pending request/response pairs. Corrected on 2026-11-25 (host-tested). At attach time the log cursor and uncollected pairs are cleared, and in poll, if the number of log entries falls below the cursor, the cursor is moved back. Path C (a case that cannot be collected because the log capacity overflows) is handled together with A-3.
- A-3: silent loss when the number of execution log entries exceeds 8,192. A minimum countermeasure was implemented on 2026-11-25 (host-tested): before sending out, the log_overflow flag in the engine statistics is checked, and if it is set the case is treated as a divergence. With this, a case is not misrecognised as "a complete log at 8,192 entries". A permanent countermeasure that reflects the total number of executions in EXECLOG requires a protocol decision and is a separate item for consideration. Confirmation in an actual scenario that overflows during bus coupling is a test condition for Stage 9.
- A-4 + C-2 (session / staging): corrected on 2026-11-25 (host-tested). A-4 was a problem in which, with a BEGIN from a different sender while a session was being established, the destination for EXECLOG moved; this was changed so that the medium layer updates the destination only after confirming the session peer. C-2 was a problem in which staging left over from an interrupted transfer consumed the next BEGIN; this was changed so that the staging expires autonomously after 10 seconds with no reception (a value selected in the implementation). In a retransmission before expiry (within 10 seconds), the first BEGIN may still be consumed, as before.

# 13. Verification Status

The function specifications in this document have been host-tested within the scope of the host test suite (18 suites), and the firmware as a whole has been formally built (2026-11-19), while start-up has been verified on the actual device (Stage 5, 2026-11-23). Confirmation on the actual device of communication between the PC and the RA8D is Stage 6, and at the time of this document it has not been carried out. The regression golden values take §6 of the Functional Specification as authoritative.

# 14. Items Not Yet Fixed

- HW-10 (write cycle), HW-11 (address selection), HW-12 (bus arbitration), and HW-13 (wiring diagram of the base board) are cases where the source material has not been obtained, and the arguments and connections of functions that touch the physical layer are not based on a fixed specification.
- The polarity of HC is unconfirmed in the specification, and the corresponding part of the backend is provisionally placed.
- RUNCFG / CFGCOMMIT (types 0x1B / 0x1C) are handled in Stage 5.5 and have not been implemented.
- The length of the period with no reception that ends resynchronisation (§3.1) is a provisionally placed parameter, and is to be replaced after the boundary specification is fixed.

