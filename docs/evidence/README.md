# Test evidence

Representative run logs for the current version. Each log is tied to a
procedure so that the same run can be repeated and the result collated.

## stub-irq-run-log-2026-12-06.txt

Unit test of the receiver stub inside the simulator device
(`bussim_sim_stub/`), run on the real RA8D board on 2026-12-06.

- Form: the real interrupt form. The backend drives FLAG (P509, active
  low while serving); the ICU external interrupt (instance
  `g_ext_irq_notify`, channel 2, both edges) gives a task notification
  (`vTaskNotifyGiveFromISR`) to the stub task; the stub task waits on
  `ulTaskNotifyTake`, waits until the backend has driven the data, then
  takes each word through the bus I/O into the receiver core
  (`fw-ra8p-receiver/`).
- Input: AUTO_SEQ, 4 messages x 7 words (reply x2, sweep x2).
- Result: stub took 28/28 words; receiver core verified 4/4 messages
  (per-kind sequences in sync, lost 0). Two consecutive runs on the
  final build. Build: ELF SHA-256
  A0D0EE71718744EEC7F184BC4088DC799E8DA6040B103E9F27891E52718DF380.
- Absolute paths of the bench PC in the raw log were replaced with
  project-relative paths.

## host-interop-run-2026-12-06.txt

Host-form interop check of the PC side and the device side
(`fw-transfer/host-interop/`, `run_host_interop.sh`), run 2026-12-06.

- Composition: a PC-side stub sender and the device-side stack (the
  real RA8D backend against host mocks, the receiver stub and the
  receiver core) over a local datagram transport.
- Cases: stage6-min (EXECLOG 3 records; backend 1/1 presentations,
  7 words served; stub verified 1 message) and pc-stub-check
  (EXECLOG 9 records; backend 4/4 presentations, 28 words served;
  stub verified 4 messages, lost 0). All checks PASS.
- Scope note: the host form verifies counts, headers and per-kind
  sequence checking exactly; word-value fidelity and the real media
  layer (device Ethernet and UDP) are verified on the real board (see
  the stub log above).

## Addendum (2026-12-06, design review)

The unit test design was reviewed by ChatGPT on 2026-12-06
(provisional judgement: conditional pass; no objection to starting
the stage 09-1 isolation work). The reviewer fetched this log from
the repository and verified the counts and the received word values
independently. The points the review asked to have recorded are
answered here.

- What is verified, by what: the message count, the headers and the
  per-kind sequence numbers are verified by the receiver core. The
  values of all 28 words were collated individually against the
  AUTO_SEQ expectations: message headers C001, 8001, C002, 8002
  (kind in the high nibble, per-kind sequence 1 then 2) and words
  1-6 equal to 0x1111, 0x2222, 0x3333, 0x4444, 0x5555, 0x6666 in
  every message. COUNTER_CHECK is out of scope for this test
  (vflags 0), because words 1-2 of AUTO_SEQ are pattern fills.
- The single-reader gate: with stub mode on, `rd_irq_callback`
  returns immediately (`backend_ra8d_set_stub_mode` /
  `s_stub_mode` in `fw-ra8d-backend/backend_ra8d.c`). Stub mode
  changes nothing else: the presentation logic and the completion
  conditions are shared with the RD path.
- `arm_miss = 4`: this counter records presentation commits that
  arrived without prior arming and were taken in immediately.
  AUTO_SEQ commits its four presentations internally, without the
  arming step used for LAN-supplied sequences, so 4 is the expected
  value here; all four presentations completed and all words were
  served.
- The GDB errors in the log are in the diagnostic read steps of the
  debug session (a thread-group listing and register/expression
  reads the session did not support). The run records and the
  collated values were obtained through the successful reads; the
  errors do not affect the judgement.
- Linkage: source project `bussim_sim_stub/` in this repository
  (development commit 1f2fc11); ELF SHA-256
  A0D0EE71718744EEC7F184BC4088DC799E8DA6040B103E9F27891E52718DF380;
  procedure: run AUTO_SEQ with `g_rx_stub_enable = 1` set from the
  debugger; judgement from the receiver-core statistics read after
  the run.
- Release note: the evidence files were added to the repository
  after the v0.5.0 tag was created; they are included from v0.5.1.
