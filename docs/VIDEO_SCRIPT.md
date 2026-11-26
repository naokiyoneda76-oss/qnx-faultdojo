# FaultDojo — demo video script (≤ 3 minutes)

Status: script v1 (2026-11-27, phase 3). Structure is fixed by the
proposal (kikakusho v10 §4): symptom only -> first naming within 30 s
-> fix + re-run, with the fix's scope and the existence of a remaining
chain shown on screen -> second naming -> recovery into the judged
range, with the measured value and the range on the same screen ->
short pointer to the codelab. No Mars Pathfinder mention in the video
(it gets exactly one line in the write-up). Recovery is always worded
as "back inside the judged range (<= 1.5x the normal response)" —
never as unconditional "full recovery".

All numbers on screen are the values measured in the recorded demo
session (material A take, fresh image, 2026-11-27): normal median
~0.42 s, injected ~3.06 s (7.2x), after fix stage 1 ~3.05 s (not
recovered), after fix stage 2 ~0.42 s (inside the judged range).
Terminal footage is the real tool output from that session.

| # | Time | Picture | On-screen text / caption |
|---|------|---------|--------------------------|
| 1 | 0:00–0:08 | Black screen, a single response bar grows and sticks: "frame response: 3,056 ms". A second, grey bar: "normal: 423 ms". | Title small in corner: "FaultDojo — QNX 8.0". Caption: "A control loop asks for a frame. The answer takes 7x too long. Nothing crashes. Nothing logs an error." |
| 2 | 0:08–0:18 | The fixture diagram fades in: control -> plant, and plant is blocked. The chain below plant is dimmed/unknown (question marks). | "The requester is waiting on a lock. Who holds it — and who is holding them? Reading this by hand in a trace is the usual, slow way." |
| 3 | 0:18–0:30 | Terminal: the real diagnosis block scrolls; the CHAIN line lands highlighted: "M1 holder=fusion waiter=plant \| M2 holder=sampler waiter=fusion \| CONT telemetry". The diagram lights up link by link; sampler is marked CHAIN ROOT, telemetry marked "unrelated spinner". | **FIRST NAMING (before 0:30).** "FaultDojo names it, live, on the running system: plant waits on fusion's lock; fusion waits on sampler's lock; sampler — the root — is not blocked at all. It is being starved by an unrelated spinner, telemetry." |
| 4 | 0:30–0:48 | Zoom on the CHECK lines: each link "CONFIRMED" twice — registration + kernel state. Boost read-back line: fusion 15 -> 15, sampler 10 -> 10 (no inheritance yet). | "Every link is confirmed twice: the application's own monitoring-point registrations, cross-checked against the kernel's real thread state. No registration, no assertion — the tool says UNCERTAIN instead of guessing." |
| 5 | 0:48–1:08 | Terminal: "FIX STEP 1: priority inheritance -> M1 ONLY". A banner stays on screen: "Fix applied to the OUTER lock (M1) only. A separate chain remains beyond it." Re-run: response bar lands at ~3,054 ms. Verdict card: "NOT RECOVERED — still outside the judged range (limit 635 ms)". Boost line: fusion 15 -> 28, sampler 10 -> 10. | "The obvious fix: priority inheritance on the outer lock. The boost now reaches fusion — and stops. The response does not move. The fix worked; it just does not reach the root." |
| 6 | 1:08–1:28 | The diagram: the M1 link turns green, the M2 link pulses red. Terminal: "NAMING #2 (remaining chain): M2 holder=sampler waiter=fusion". | **SECOND NAMING.** "FaultDojo names what is left: the inner chain. Sampler still holds M2 at base priority, still starved by the spinner. One lock was never going to be enough." |
| 7 | 1:28–1:50 | Terminal: "FIX STEP 2: priority inheritance -> M2". Re-run. Response bar falls to ~423 ms, next to the range band drawn at 635 ms (1.5x normal). Verdict card: "RECOVERED INTO THE JUDGED RANGE — 423 ms <= 635 ms (1.5x normal)". Diagnosis of the fixed run: NO_CHAIN. | "Inheritance on the inner lock too — the boost now reaches the root. Same scenario, re-run on the same system: 423 ms, inside the judged range. And the tool confirms the chain itself is gone." |
| 8 | 1:50–2:12 | Summary card: the four bars (normal / injected / fix 1 / fix 2) with the 1.5x line. Below: scope lines. | "Cause it. Name it. Fix it. Prove it — one loop, on the running system. Scope, stated plainly: the target application carries monitoring points (registrations); FaultDojo cross-checks them against kernel state. Verified on QNX 8.0 under QEMU, single vCPU." |
| 9 | 2:12–2:30 | End card: "FaultDojo" + repo URL + "Codelab: run this loop yourself, then instrument the bundled sample." | "The codelab in the repository walks you through this exact loop — and through adding the monitoring points to the sample yourself." |

Total: ~2:30 (limit 3:00).

Production notes:
- Terminal footage: rendered from the timed transcript of the
  material-A session (real output, real measured values). Waiting
  time inside runs is compressed in scenes 5 and 7 only; the verdict
  values are the session's own.
- The scene-5 banner ("fix applied to the outer lock only; a separate
  chain remains") is the proposal's fixed anti-misreading device:
  existence of the remainder is shown at fix time; its identity is
  revealed only at the second naming (scene 6).
- No claim of "first/only automatic extraction" anywhere. No claim of
  unmodified applicability. Recovery wording per the claims discipline.
