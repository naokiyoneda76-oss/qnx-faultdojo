# FaultDojo Codelab — cause it, name it, fix it, prove it

**What you will do.** Starting from this repository alone, you will
build FaultDojo, boot it on QNX 8.0 under QEMU, watch it diagnose a
nested priority inversion on a running system, then drive the fix
yourself — choosing which lock gets priority inheritance at each
step — and judge the result the way the tool does. Finally, you will
add the monitoring points to the bundled sample yourself, following
the instrumentation specification.

**Time:** about 60–90 minutes, most of it reading output.
**You need:** a Linux host, the QNX SDP 8.0 (free non-commercial
licence via QNX Everywhere), and QEMU (`qemu-system-x86_64`). No
physical hardware.

A note on wording before we start: FaultDojo never says "fully
recovered". A fix counts as recovery only when a re-run lands
**inside the judged range — ≤ 1.5× the normal system's median
response**, measured in the same session. Watch for that phrasing in
every verdict; it is the whole point of the exercise.

---

## Step 0 — Build

```sh
source <your-sdp-install>/qnxsdp-env.sh   # puts qcc on PATH
make
```

You should get two x86-64 QNX binaries: `faultdojo2` (the tool and
its verification suite) and `faultdojo_demo` (the one-loop
demonstration / exercise driver — it reuses the tool's machinery
verbatim; nothing is re-implemented for show).

## Step 1 — Build the QEMU image and boot it

The image is assembled with `mkqnximage` (part of the SDP). Copy the
snippets from this repo's `qemu/snippets/` into the `local/snippets/`
directory of an mkqnximage working directory, after editing
`data_files.custom` so the two paths point at *your* freshly built
`faultdojo2` and `faultdojo_demo`. Then:

```sh
mkqnximage --clean --noprompt
qemu-system-x86_64 -smp 1 -cpu max -m 1G \
  -drive file=output/disk-qemu,format=raw,if=ide,index=0 \
  -kernel output/ifs.bin \
  -netdev user,id=n0 -device virtio-net-pci,netdev=n0 \
  -serial stdio -display none -monitor none
```

Two things to know about this image:

- **Single vCPU is deliberate.** The fixture's scheduling semantics
  (and every number in this codelab) are defined for `-smp 1` with
  the fixture threads pinned to CPU 0.
- **sshd will fault once during boot** ("Memory fault (core dumped)"
  right after "Starting sshd"). That is a known constraint of this
  provided image, unrelated to FaultDojo (which needs no network).
  Ignore it; the boot completes regardless.

On boot, the demonstration runs automatically. Let it finish
(~20 seconds) before continuing.

## Step 2 — Read the loop

The automatic run narrates one full loop. Read it in five beats:

1. **STEP 0 — the normal system.** Three clean runs give the normal
   median (≈ 425 ms in our recordings; yours will be close, not
   identical — everything is judged against *this boot's* median).
   The run also prints the judgement range: ≤ 1.5× that median. The
   diagnosis of a clean run says `NO_CHAIN`: no fault is asserted.
2. **STEP 1 — the fault, and the first naming.** With the fault
   injected (locks without inheritance, plus an unrelated spinner),
   the response jumps to ≈ 3,060 ms. The `DIAG` block shows how the
   tool works: a `REGISTRATION` dump, then one `CHECK` line per link,
   each confirmed by *two* sources — the application's monitoring-
   point registration **and** the kernel's real thread state — then a
   `CAUSE` paragraph, the `VERDICT DIAGNOSED`, and the chain:

   ```
   CHAIN M1 holder=fusion waiter=plant | M2 holder=sampler waiter=fusion | CONT telemetry
   ```

   Read the chain right to left: `sampler` holds M2 and waits for
   nothing — it is the **root**. It is not blocked; it is being
   *starved* by `telemetry`, the unrelated spinner that outranks it.
3. **FIX STEP 1 — the outer lock only.** The tool applies priority
   inheritance to M1 and says so plainly, including that M2 is still
   without inheritance and that a separate chain remains. The re-run
   lands at ≈ 3,080 ms: **NOT RECOVERED**. Look at the `BOOST` line:
   fusion's effective priority rose 15 → 28 (the boost arrived), but
   sampler stayed at 10 — the boost stops where inheritance ends.
   The tool then names the remaining chain again (`NAMING #2`).
4. **FIX STEP 2 — the inner lock.** Inheritance on M2 as well; the
   boost now reaches the root (sampler 10 → 28). The re-run measures
   ≈ 424 ms: **RECOVERED INTO THE JUDGED RANGE**. The diagnosis of
   the fixed run reads `NO_CHAIN` — the chain itself is gone.
5. **SUMMARY.** Four bars — normal / injected / fix 1 / fix 2 — with
   the 1.5× limit line, all measured in this boot. After it, the
   `APPLICABILITY AND ENVIRONMENT` block states the method's scope.
   Read it; step 4 is about exactly those preconditions.

**Check your understanding.** Why didn't fix step 1 work — was the
fix wrong? (No: the kernel read-back proves the boost travelled. It
simply could not cross M2, which had no inheritance, so it never
reached the root holder. One lock was never going to be enough for a
two-link chain.)

## Step 3 — Drive it yourself (steps mode)

After the automatic run, the console gives you a shell prompt
(`#`). Run:

```sh
/data/bin/faultdojo_demo steps
```

The scenario runs again, but at each fix step the tool stops and
asks:

```
Your call: which lock should receive priority inheritance next?
Remaining: M1 M2
Type a lock (e.g. M1) and press Enter:
```

Choose for yourself, using the naming as your evidence. Things worth
trying:

- Pick **M1 first** (the outer lock): you will reproduce the demo —
  not recovered, second naming, then M2.
- Pick **M2 first** (the inner lock): also not recovered — the boost
  reaches sampler but plant still waits behind fusion at M1. The
  suite's measurements agree (inner-only fix: not recovered, 10/10).
  Then apply M1 and watch it close.

Either way, the loop only closes when inheritance reaches the root
holder's lock — and the verdict is always the measured response
against the judged range, never the fact that you "applied a fix".

## Step 4 — Add the monitoring points yourself

This is the part the instrumentation specification exists for. Open
`docs/INSTRUMENTATION_SPEC.md` and `src/faultdojo2.c` side by side.

1. **Find the registration points.** In the fixture threads
   (`sampler_fn`, `fusion_fn`, `plant_fn`, `telemetry_fn`), every
   monitoring point is an `ev_lock(...)` call, or a direct
   `mon_event(...)` for the spinner. List them and match each against
   the protocol table in the spec (§2): `HOLD`, `WAIT`, `GOT`, `REL`,
   `SPIN`, `IDLE`.
2. **Check the placement rules against the code** (spec §3). In
   `fusion_fn`, notice the order: lock M1 → `HOLD M1` (a post-fact) →
   `WAIT M2` registered **before** the readiness signal
   (`sem_post(&g_b_ready)`) and **before** the blocking
   `pthread_mutex_lock(&g_m2)` call → `GOT M2` after it returns.
   In `plant_fn`, `WAIT M1` precedes its blocking call the same way.
   Each rule in the spec corresponds to a failure that actually
   happened during development when the rule was violated (a lost
   registration reads as UNCERTAIN; a premature HOLD reads as
   INCONSISTENT — the tool refuses to name in both cases).
3. **Trace the read path.** `mon_extract()` reads `/dev/faultdojo`;
   the diagnoser then verifies each link against procfs
   (`DCMD_PROC_TIDSTATUS`): the waiter's kernel state must be
   MUTEX-blocked on exactly the sync address that `calibrate_lock()`
   learned for that mutex. Find `calibrate_lock()` and see how the
   calibration works — a helper thread blocks on the lock on purpose
   so its blocked-on address can be read from the kernel.
4. **The exercise.** The fixture is your sample: if you moved one
   registration point to the wrong side of its blocking call, which
   verdict would you expect, and why? The spec's verdict table (§5)
   has the answer. (The suite's sabotage tests 3a/3b demonstrate both
   failure shapes; see step 5.)

When you can explain every registration point in the sample and
predict the verdict for a misplaced one, you have reproduced what
the specification promises: the procedure, followed on the bundled
sample, reaches the naming.

## Step 5 — Run the verification suite

The automatic image ran the demo. To run the full gate-2
verification suite instead, change the one line in
`post_start.custom` from `/data/bin/faultdojo_demo` to
`/data/bin/faultdojo2`, rebuild the image (`mkqnximage --clean
--noprompt`), and boot again. The suite runs each condition five
times in one boot (baseline / injected / fix1 / fix2 / inner-only /
failed-fix / missing-registration / phantom-registration) and prints
a `RESULT` line per group, the kernel boost read-back table, the
CHAIN VIEW, and the applicability block. Two boots give the n = 10
figures quoted in the README.

## Troubleshooting

- **Diagnosis says UNCERTAIN or INCONSISTENT.** That is the tool
  working as designed: some link's registration and kernel state did
  not agree. The `REASONS` block lists each non-confirmed item.
- **Numbers differ from this codelab's.** Expected — response times
  are measured live. The *ratios* and every verdict should match;
  absolute times move with host load.
- **The demo seems to hang at a prompt in steps mode.** You are
  probably reading output from the boot-time autorun instead of a
  shell you own. Steps mode must be started from the console shell
  prompt after boot (step 3); the boot-time startup processes do not
  own console input in this image.
- **sshd fault during boot.** Known image constraint; see step 1.

## Where to go next

- The full protocol, placement rules, and judgement rules:
  [INSTRUMENTATION_SPEC.md](INSTRUMENTATION_SPEC.md).
- How the pieces map to QNX mechanisms, and how the approach differs
  from trace-based analysis: [WRITEUP.md](WRITEUP.md).
