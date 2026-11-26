# FaultDojo — storyboard version for the gate-2b advance session

Purpose: this is the 絵コンテ版 (storyboard version) of the demo video,
prepared for the gate-2b advance session (先行実施, ~12/9) under the
proposal (kikakusho v10 §6/§7) and the gate-2b plan
(~/workspace/makefun/qnx_gate2b_plan.md §2.4). The advance judge reviews
the video's composition and presentation order in storyboard form,
before the finished video exists. Axis 1 (the diagnostic mechanism)
is recorded before axis 2 (presentation / teaching material), exactly
as in the main session.

Panels: `storyboard/panel1.png` … `panel9.png` (schematic frames —
composition and on-screen text, not final frames). The full script
with captions is `video_script.md`. All measured values in the panels
are from the recorded material-A session (fresh image, 2026-11-27):
normal median 425.1 ms; injected 3,068.1 ms (7.22x); after fix stage 1
3,080.6 ms (not recovered; judged-range limit 637.6 ms); after fix
stage 2 424.3 ms (inside the judged range).

## Presentation order (what the advance judge sees, in order)

1. **Panel 1 — symptom only (0:00–0:08).** A frame response stuck at
   ~3,068 ms against a normal ~425 ms. No culprit, no chain. The
   video opens with the symptom alone, as decided in the proposal.
2. **Panel 2 — the unknown chain (0:08–0:18).** The fixture diagram:
   the requester waits on a lock; who holds it, and who holds them,
   is hidden. Establishes the question the tool will answer.
3. **Panel 3 — first naming, inside 30 s (0:18–0:30).** The chain
   lights up: M1 holder=fusion / waiter=plant, M2 holder=sampler /
   waiter=fusion, continuer telemetry. Sampler is marked CHAIN ROOT;
   the point that the root is *starved, not blocked* is stated.
4. **Panel 4 — double confirmation (0:30–0:48).** Each link is
   CONFIRMED by two independent sources (monitoring-point
   registration + kernel thread state). The tool's refusal to assert
   without agreement (UNCERTAIN / INCONSISTENT) is stated — this is
   axis-1 substance, shown before any presentation polish.
5. **Panel 5 — fix stage 1 + existence banner (0:48–1:08).** Priority
   inheritance is applied to the OUTER lock (M1) only. The banner
   ("fix applied to the outer lock only; a separate chain remains")
   is shown at fix time — the proposal's fixed anti-misreading
   device: the *existence* of a remainder is disclosed immediately,
   its *identity* is not. The re-run lands at ~3,081 ms:
   NOT RECOVERED, with the judged-range limit on the same screen.
6. **Panel 6 — second naming (1:08–1:28).** The remaining inner chain
   is named (M2: holder sampler, waiter fusion). This is the video's
   second peak: the audience's expectation "one fix was enough" is
   what breaks — not the tool.
7. **Panel 7 — fix stage 2 + verification (1:28–1:50).** Inheritance
   on M2; the boost reaches the root. The same scenario re-runs to
   424.3 ms, shown next to the judged-range limit (637.6 ms) on the
   same screen, worded as "recovered into the judged range
   (<= 1.5x normal)". The follow-up diagnosis reads NO_CHAIN.
8. **Panel 8 — summary + honest scope (1:50–2:12).** The four
   measured bars with the 1.5x line; the scope stated plainly
   (monitoring-point registrations are a precondition; verified on
   QNX 8.0 under QEMU, single vCPU).
9. **Panel 9 — end card (2:12–2:30).** Pointer to the codelab: run
   the loop, then add the monitoring points to the bundled sample
   yourself.

Total planned length ~2:30 (limit 3:00).

## What the advance session checks (per the gate-2b plan)

- Whether the two-stage naming reads as a designed experience
  (expectation set at panel 5, broken at panel 6) rather than as a
  failed first fix.
- Whether the difference from a textbook demo can be stated by the
  judge in their own words (gate-2b pass condition (ii) is pre-checked
  here, in storyboard form).
- Axis-1 impressions are recorded before axis-2 impressions.

## Notes / limits

- The storyboard is schematic: final frames use the real terminal
  output of the recorded session (material A) and the same diagrams.
- Material B for the main session (the System Profiler official-
  procedure walkthrough) is a document, not an IDE recording — the
  asymmetry is disclosed to judges in the scoring sheet header
  (gate-2b plan §2.5). The same disclosure applies to the advance
  session.
