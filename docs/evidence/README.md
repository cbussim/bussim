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
