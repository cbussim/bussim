# Deliverable 2: Sequence Editor Functional Specification

Positioning: P-70 (GUI construction), P-55 (GUI settings for the
FreeRTOS configuration), P-56 (the GUI side of measured-data import).
The basic policy is that the PC-side GUI is C# (.NET / WPF). The
existing Python application is kept as a porting asset and reference
implementation.

## 1. Principles of the data model

- The object of editing is **the event table itself, in the common
  event format**; the editor has no internal format of its own. The
  saved format holds the same information as the transfer format (the
  contents of SEQ / TASKCFG of protocol v0.5).
- The event table view and the timing chart view are **two views of
  the same event table object**. An edit in one is reflected
  immediately in the other, and the two cannot diverge by
  construction.
- A project file (saved on the PC side) brings together, in a single
  file, the event table + profile references + task configuration +
  conversion profile (import settings).

## 2. Event table view

- Rows = events; columns = ID / sequence / time specification
  (absolute, relative, sector-relative, wait-for-condition) / action
  / target signal or region / condition / provenance
- Add, delete, duplicate, and move rows (reordering). Batch editing
  of multiple rows (batch time shift, re-assignment of IDs)
- The choices for an action are only the actions defined in the event
  format (PRESENT, IRQ_SET, WAIT_TIME, WAIT_SERVED, WAIT_SYNC,
  BRANCH, LOOP, MARK, END). Arbitrary scripts are not admitted.

## 3. Timing chart view

- Horizontal axis = logical time; lanes = sequence × signal. Events
  are shown as bands and points.
- Time change by dragging (absolute-time events), stretching of
  intervals (changing WAIT_TIME), moving an event between lanes
  (changing its sequence)
- Display-only auxiliary information: intervals expected to be
  serialized by arbitration, and the points where validation
  warnings occur (the results of validation-rules overlaid on the
  chart)
- Items that cannot be changed directly from the chart (such as the
  condition expressions of conditional branches) are edited on the
  event table side and shown on the chart as references.

## 4. Multiple sequences and synchronization

- Simultaneous display of multiple sequences, and adding,
  duplicating and deleting sequences
- Editing of synchronization conditions: creating barriers
  (synchronization points of WAIT_SYNC), selecting the participating
  sequences, and setting the timeout value (mandatory. P-63)
- The arbitration priority (P-62) is edited as a property of the
  sequence. It is placed in a separate field from the FreeRTOS task
  priority, in a UI that does not invite confusion between the two.

## 5. Editing the FreeRTOS configuration (P-55)

- Edit the number of execution tasks, each task's priority and stack
  size, the assignment of logical sequences, the start conditions,
  and the synchronization conditions.
- That changing the task assignment does not change the order of bus
  arbitration is confirmed by the validation at save time (the
  independence check of P-62).
- The interrupt priorities of the backend are not an object of
  editing (display only).

## 6. Importing measured data (P-56)

- A wizard for reading tabular formats such as CSV and signal
  transition logs: mapping of columns (time column, signal column,
  data column, sector column), and saving and reusing conversion
  profiles
- Imported events retain their provenance (measured / configured /
  estimated / generated) and are shown colour-coded in the editor.
  Where a timing not present in the record has been filled in, it is
  explicitly marked as "configured" or "estimated".
- The correspondence to the original data (the hash of the original
  file, and line numbers / record IDs) is retained in each event, so
  that it can be traced back later.
- After import, events can be edited as ordinary events (it is made
  explicit that editing an event changes its provenance to
  "generated (edited)").

## 7. Saving, loading and transfer

- Saving and loading of projects (version management by file name
  and a history field)
- Validation (validation-rules) is always run before transfer; if
  there are errors, transfer is not possible. For warnings, the
  contents are displayed and the user chooses whether to continue.
- Transfer uses the existing protocol (SEQ / TASKCFG frames). The
  editor has no transfer method of its own.

## 8. Reuse of existing assets

| Asset | How it is reused |
|---|---|
| The frame processing and self-tests of pc-app (Python) | Used as the specification for the port to C#. The self-test cases (generation of 3,037 messages, etc.) are carried over to the tests on the C# side |
| The validation logic of fw-engine (engine_validate) | The authoritative source of the rules for PC-side validation. When porting to C#, the document (validation-rules) is authoritative for the rules |
| The definitions of protocol v0.5 | Used as they are |
