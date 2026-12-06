# Deliverable 4: Execution Results Display and Comparison Specification

Positioning: P-72. The principle is not to mix the provenance of
data. Each waveform and value displayed carries a distinction of its
provenance (execution record of the RA8D / measurements of the RA8P
counterpart device / external measuring instrument / scheduled =
planned values).

## 1. Data sources and measurability

| Item | Provenance | Remarks |
|---|---|---|
| Scheduled time, execution time, delay and result of events | Execution record of the RA8D (exec log) | By the device's own logical time. Measured |
| FLAG dwell time | RA8D execution record (from presentation start to consumption complete) | Can be measured by the device itself |
| Time until reading completes | RA8D execution record (duration of WAIT_SERVED) + the record of the counterpart device | Because the two sides' time bases differ, collation is by counts and order |
| The waveform of RD and the actual timing between words | Input capture of the counterpart device, or an LA / oscilloscope | The RA8D itself does not measure "between edges" of RD. Where it has not been measured, display "not measured"; a scheduled waveform is not substituted |
| Data match / mismatch | Collation result of the counterpart device (counts by kind, positions of mismatches) | Displayed paired with the RA8D's transmission record |
| Buffer starvation | RA8D execution record (underrun count, time of occurrence) | |

## 2. Display functions

1. **Scheduled / executed timing chart**: scheduled (planned) and
   executed (recorded) are overlaid on the same time axis. Events
   that shifted are colour-coded by the amount of delay.
2. **Event table (actuals)**: for each event, the scheduled time,
   execution time, delay and result (normal / contended / stalled /
   starved / deadline exceeded / mismatch) in a list. Filtering by
   result code is possible.
3. **Contention and arbitration results**: a list of the
   presentations serialized by arbitration, and an indication of
   whether they were processed in accordance with the arbitration
   priorities.
4. **FLAG dwell**: the distribution of dwell times (maximum, mean,
   identification of the presentations that dwelled). A dwell is
   treated not as an abnormality but as an observed fact.
5. **Read completion time**: the distribution of the time from
   presentation to completion of reading (the conditions of the
   counterpart device are stated alongside. If the conditions of the
   counterpart device differ, the values are not treated as objects
   of comparison).
6. **Data collation**: the match rate between the transmitted column
   and the received column, and the positions of mismatches (scan,
   sequence number, word position).
7. **Saving and comparing test conditions and results**: a run
   record (conditions = profile, hash of the event table, task
   configuration, counterpart device conditions, presence or absence
   of warnings) and the result are saved as one set. In a comparison
   with past runs, values are placed side by side only for items
   whose conditions are the same; where the conditions differ, that
   fact is displayed.

## 3. Prohibitions in display

- A signal transition that cannot be measured on the RA8D is not
  drawn as a measured waveform (the scheduled form is distinguished
  as scheduled, with a thin line and a different colour).
- Measurements of the RA8P counterpart device are not displayed as
  the performance of the device under test. The conditions of the
  counterpart device (read waits, the set values of delay injection)
  are always stated alongside.
- A gap in measurement is not filled in by interpolation to make the
  waveform look smooth. A gap is displayed as a gap.

## 4. Correspondence to existing assets

- The format of the execution record (exec log) is settled in
  fw-engine. This specification is the display side of it and does
  not call for a change to the record format.
- Saving of run records is an extension of P-45 (saving of execution
  records); when the record function of the existing PC application
  is ported to the C# side, it is to be matched to this
  specification.
