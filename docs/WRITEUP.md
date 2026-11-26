# FaultDojo — a priority-inversion diagnostic loop for QNX 8.0

**What this is.** FaultDojo is a diagnostic tool for priority
inversion, plus the monitoring-point instrumentation specification
that connects it to a target system. The bundled real-time fixture is
the sample the specification is demonstrated on; the codelab is the
tool's manual. The tool works in one loop, live on the running
system: **cause it → name it → fix it → prove it.**

- Repository: https://github.com/naokiyoneda76-oss/qnx-faultdojo
- Codelab: https://github.com/naokiyoneda76-oss/qnx-faultdojo/blob/main/docs/CODELAB.md
- Demo video (≤ 3 min): _to be added — YouTube upload pending_
- Category: Developer Tooling & Host Tools

## The symptom

A control task sends a frame request to a message-passing server.
Normally the round trip takes ~425 ms. Under a nested priority
inversion it takes ~3,068 ms — 7.2× longer. Nothing crashes, nothing
logs an error; the system just quietly misses its timing. The classic
question — *who is holding up the requester, and who is holding them
up?* — is exactly what a developer has to answer by hand today.

## The naming

FaultDojo answers it on the running system. The target application
carries **monitoring points**: tiny registrations (`WAIT` before
blocking on a lock, `HOLD` after acquiring it, and so on) reported to
a resource-manager monitor at `/dev/faultdojo`. The diagnoser reads
that record back and **cross-checks every link against the kernel's
actual thread state** (procfs, `DCMD_PROC_TIDSTATUS`, including the
sync address each thread is blocked on, calibrated per lock). A link
is only certified when registration and kernel state agree.

For the bundled nested scenario, the tool names:

```
M1 holder=fusion waiter=plant | M2 holder=sampler waiter=fusion | CONT telemetry
```

— and, crucially, identifies the *root*: sampler, the innermost
holder, is not blocked on any lock at all. It is being starved by
telemetry, an unrelated spinner that outranks it. Where the two
sources disagree or a registration is missing, the tool refuses to
assert: it reports UNCERTAIN or INCONSISTENT, with each reason listed,
instead of guessing a culprit.

## The fix — and the second naming

Naming makes the fix decidable, and FaultDojo applies it: priority
inheritance on the named locks, one at a time, re-running the same
scenario after each step and judging the result against the range
measured for the normal system (≤ 1.5× its median response).

- **Fix stage 1** — inheritance on the outer lock (M1) only. The
  kernel read-back shows the boost reaching fusion (effective
  priority 15 → 28) and stopping at M2; sampler stays at 10. The
  re-run measures 3,080.6 ms: **not recovered**. The tool names the
  remaining chain again — the inner link, M2, whose holder is the
  starved root. This second naming is the heart of the demo: the
  first fix was not wrong, it was incomplete, and the tool says so
  with evidence instead of declaring success.
- **Fix stage 2** — inheritance on M2 as well. The boost now reaches
  the root (sampler 10 → 28). The same scenario re-runs at 424.3 ms —
  **recovered into the judged range** (limit 637.6 ms) — and the
  follow-up diagnosis reads NO_CHAIN.

A recovery is only ever claimed from a completed re-run measured
after a fix that was actually applied: when the configuration change
itself is made to fail in testing, the verdict is NOT_CLAIMED, 4/4.
Across two fresh-image boots (n = 10 per condition, zero failed or
discarded trials), diagnosis and exact chain match were 10/10, fix
stage 1 was judged not recovered 10/10, fix stage 2 recovered 10/10,
and an inner-lock-only fix was likewise judged not recovered 10/10.

## How it maps to QNX

| Mechanism | Use in FaultDojo |
|---|---|
| Priority-inheritance mutexes (`PTHREAD_PRIO_INHERIT`) | The fix itself — and the measured variable |
| Message passing (channels, `MsgSend`/`MsgReceive`) | The fixture's request path; the symptom is a message round trip. (QNX's own message priority inheritance is also visible in the measurements: the waiter's effective priority follows its requester.) |
| Resource managers (`/dev/faultdojo`) | The monitor: registration intake and record read-back |
| procfs (`DCMD_PROC_TIDSTATUS`) | The independent kernel-state cross-check, and the boost read-back (`st.priority` carries the inheritance boost) |
| Thread priorities & runmask | Deterministic fixture scheduling on a single vCPU |

## How this differs from the built-in tooling

QNX's System Profiler is a trace *display and analysis* tool:
Timeline panes, event tables, search and filtering over a recorded
kernel trace. QNX's own documentation teaches priority-inversion
investigation as a manual procedure on that trace — find the degraded
moment, inspect thread states, walk events backwards one by one,
match thread ids and sync addresses by eye, corroborate with CPU
usage. The profiler does not assemble the blocking chain, name the
root, apply a fix, or re-verify. FaultDojo's contribution is the
automated loop around the same ground truth — extraction, naming,
fix application, and re-verification, on the live system — within
the scope stated below. (We verified this positioning against the
official documentation for System Profiler and the "Detecting
priority inversion" procedure; the comparison in our evaluation plan
uses the official procedure itself, worked on the same task, as the
baseline material.)

**Related work.** *Pathfinder* (Devpost, November 2026) analyses
recorded QNX kernel traces offline and extracts priority-inversion
blocking chains from them, with A/B trace comparisons between
separate bug/fix programs. FaultDojo does not claim to be the first
or only automatic chain extraction on QNX. The difference is the
input and the loop: FaultDojo works on the live running system, and
the same tool applies the fix to the diagnosed target and re-runs it
to verify recovery, in one session.

Priority inversion has bitten real spacecraft before — Mars
Pathfinder's 1997 resets are the famous case — which is one reason it
remains worth practising on purpose.

## Who it is for, and the codelab

QNX Everywhere has brought a large new developer population to QNX
(30,000+ non-commercial licences issued, per QNX's own announcement).
Concept-level learning assets exist; what we could not find in the
official learning catalogue is a *diagnostic exercise*: deliberately
cause the failure, let a tool name it, fix it, and verify the fix.
FaultDojo's codelab is built to be that exercise. It takes a reader
from this repository to the full loop — build, boot, watch the
naming, then drive the fix steps themselves in the interactive mode —
and finishes by walking through adding the monitoring points to the
bundled sample, following the instrumentation specification.

## Scope and limits — stated plainly

- The method requires the target application to carry the
  monitoring-point registrations. **It does not diagnose arbitrary
  existing applications without modification.** What is claimed for
  adoption is that the specification is provided and its procedure
  reproduces on the bundled sample; adoption effort and post-adoption
  effect on other systems are not verified and not claimed.
- All verification was performed on **QNX 8.0 under QEMU, single
  vCPU**. 
- The QEMU image used here has a known constraint: its sshd faults
  once per boot (SSH unavailable in the image). FaultDojo does not
  depend on sshd or the network and is unaffected; the constraint is
  documented in the README so that "the tool works" and "the provided
  image is fully healthy" are never conflated.

## Try it

The repository contains everything: the tool, the fixture, the
instrumentation specification, the codelab, the verification suite,
the unedited recording of the loop (material A) with its raw
transcripts, and the demo video's script and storyboard.
