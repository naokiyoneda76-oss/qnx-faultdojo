# FaultDojo — Monitoring-Point Instrumentation Specification

This specification describes how an application exposes its
synchronization behaviour to FaultDojo, and how FaultDojo turns that
exposure into a diagnosis. It is a deliverable in its own right: the
claim made for it is that, followed on the bundled sample, it
reproduces the diagnostic loop end to end (verified as part of the
submission's gate checks). Nothing in this specification claims that
adopting it into a different system is effortless, or that it will
have any particular effect there — those are outside the verified
scope.

## 1. Architecture

Three parts, all QNX-native:

1. **Monitor** — a separate process that runs a resource manager at
   `/dev/faultdojo`. It stores only the registration record: per lock,
   the current holder (name, thread id) and up to 4 waiters, plus at
   most one registered "continuer" (spinner). The monitor **must be a
   separate process** from the diagnosed application: opening the
   resource manager from inside the same process does not work in
   this design (measured during development).
2. **Registration points** — small call sites inside the diagnosed
   application that report lock events to the monitor (section 2).
3. **Diagnoser** — reads the registration record back from the
   monitor, and cross-checks every reported link against the kernel's
   actual thread state via procfs (`DCMD_PROC_TIDSTATUS`), including
   the sync-object address each thread is blocked on. A per-mutex
   calibration (section 4) maps each lock to its kernel sync address.

## 2. Registration protocol

Registration is by single text lines written to `/dev/faultdojo`
(open, write, close per event is acceptable). Grammar:

| Line | Meaning | When it must be emitted |
|---|---|---|
| `HOLD Mk <name> <tid>` | `<name>` now holds lock `Mk` | **After** the lock acquisition has completed (a post-fact, never an intent) |
| `WAIT Mk <name> <tid>` | `<name>` is about to block on lock `Mk` | **Before** the blocking call, and **before** any readiness signal that lets other threads start (see placement rules) |
| `GOT Mk <name> <tid>` | a waited-on acquisition completed | Immediately after the blocking call returns with the lock held |
| `REL Mk <name> <tid>` | `<name>` released lock `Mk` | After the release |
| `SPIN <name> <tid>` | `<name>` is an unrelated compute thread now running | When the thread starts spinning |
| `IDLE` | the spinner stopped | When it stops |
| `RESET` | clear the whole record | Before each measured scenario |

Reading `/dev/faultdojo` returns the current record, one line per
active lock plus the continuer:

```
LOCK M1 holder=fusion/3 waiters=plant/4
LOCK M2 holder=sampler/2 waiters=fusion/3
CONTINUER telemetry/6
```

Limits of the current implementation: locks are `M1`–`M3`; at most 4
waiters per lock; thread names up to 19 characters; one continuer.

## 3. Placement rules (each one is load-bearing)

1. **WAIT before the blocking call.** The registration is an intent
   and must exist before the thread actually blocks. Registered
   later, it can be lost entirely: the thread may be preempted
   between the call and the registration, and the diagnoser then sees
   a kernel-blocked thread with no intent on record (it reports
   UNCERTAIN, not a diagnosis).
2. **WAIT before the readiness signal.** If a fixture (or an
   orchestrator) starts other threads once a holder signals "ready",
   the WAIT registration must precede that signal for the same reason.
3. **HOLD only after acquisition.** A HOLD is a fact. Registering it
   before the acquisition completes makes the record claim a holder
   that the kernel does not confirm, and the cross-check reports
   INCONSISTENT.
4. **Start any injected spinner only after the chain is kernel-
   blocked.** If a spinner starts while a link is registered-but-not-
   yet-blocked, the cross-check sees registration and kernel state in
   legitimate disagreement mid-formation. In the bundled fixture the
   orchestrator waits until each link is observed blocked in the
   kernel before starting the spinner. (The cross-check catching this
   intermediate state is itself evidence the two-source design works.)
5. **Busy waits are clock-based.** Any spin/work loop whose duration
   carries meaning must measure time (`CLOCK_MONOTONIC`), not count
   iterations: iteration counts drift under host throttling and move
   the measured ratios.

## 4. Kernel cross-check and calibration

The diagnoser does not trust the record. For each reported link it
verifies, via `DCMD_PROC_TIDSTATUS` on the thread:

- **Waiter**: WAIT registration exists **and** the thread's kernel
  state is MUTEX-blocked **and** the sync-object address it is blocked
  on equals the calibrated address of that lock. All three must agree
  for the link to be CONFIRMED.
- **Holder who is also a waiter** (a middle link): HOLD registration
  plus the waiter checks for the next lock.
- **Root holder**: HOLD registration and a kernel state that is *not*
  mutex-blocked (READY/RUNNING). The root is the last holder: it is
  not waiting for any lock.
- **Continuer**: SPIN registration and a kernel state of READY/
  RUNNING, with a priority above the root holder's.

Calibration: before diagnosis, each lock's kernel sync address is
learned by having a helper thread deliberately block on that lock and
reading the blocked-on address from its kernel status. In this
implementation the calibrated blocked-on address equals the mutex
object's own address (measured on QNX 8.0, x86-64).

## 5. Verdicts — the diagnoser refuses to guess

| Verdict | Condition |
|---|---|
| `DIAGNOSED` (asserted) | A complete chain from the first lock to a root, every link CONFIRMED by registration **and** kernel state |
| `NO_CHAIN` | No registration persists (e.g. the run already finished) — no fault is asserted |
| `UNCERTAIN` | Registration missing or the chain does not close (e.g. a WAIT was never registered) — no naming is asserted |
| `INCONSISTENT` | Registration contradicts kernel state (e.g. a WAIT for a thread the kernel shows sleeping) — no naming is asserted |

When any item is non-confirmed, the diagnosis output lists each such
item individually (reasons), and no overall naming is asserted even if
other links are confirmed. Conservatism is deliberate: a wrong naming
is worse than no naming.

## 6. The fix and the recovery judgement

The fix FaultDojo applies is a protocol change on the named locks:
the mutex is re-created with `PTHREAD_PRIO_INHERIT`. Evidence that a
fix actually took effect is twofold — the configured value read back
from the mutex attributes, **and** the kernel state: with inheritance
in effect, a holder's effective priority (`st.priority` in
`DCMD_PROC_TIDSTATUS`, which carries the inheritance boost; the base
priority field does not move) rises to the blocked waiter's effective
priority. QNX 8.0 has no `pthread_mutex_getprotocol`, so this kernel
read-back is the direct observation that the boost travelled — and
where it stopped.

A recovery is **judged**, never assumed, by one rule:

> A re-run counts as *recovered into the judged range* only when
> (a) the fix was actually applied, (b) the re-run completed, and
> (c) its measured response is ≤ 1.5× the normal system's median
> response, measured for the same configuration in the same session.

If the configuration change itself fails (e.g. an invalid protocol
value) or the re-run does not complete, the verdict is NOT_CLAIMED —
the tool never reports a recovery it did not measure. If the re-run
completes above the range, the verdict is NOT_RECOVERED, and the
diagnoser names the remaining chain again.

## 7. Scope of this specification

Verified scope: the bundled sample (a small message-passing
real-time fixture with nested mutex chains of depth 2 and 3), on
QNX 8.0 under QEMU with a single vCPU. The specification describes a
method for systems that carry the monitoring points; it is not a
claim about uninstrumented or arbitrary existing applications.
