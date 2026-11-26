# FaultDojo

**Cause a priority inversion on QNX. Let the tool name it. Fix it. Prove it.**

FaultDojo is a diagnostic tool for priority inversion on QNX 8.0. It
works on a *running* system: it extracts the blocking chain from the
target application's own monitoring-point registrations, cross-checks
every link against the kernel's actual thread state, names the chain —
holder, waiter, and the root cause — then applies the fix (priority
inheritance) to the named locks one at a time and verifies, by
re-running the same scenario, whether the response returned **inside
the judged range (≤ 1.5× the normal response)**.

The submission's main deliverables are the diagnostic tool itself
(`src/faultdojo2.c`, with the presentation/exercise driver
`src/faultdojo_demo.c`) and the **monitoring-point instrumentation
specification** ([docs/INSTRUMENTATION_SPEC.md](docs/INSTRUMENTATION_SPEC.md))
that lets you connect the tool to a system of your own. The real-time
fixture in the same sources is the bundled sample the specification is
demonstrated on. The [codelab](docs/CODELAB.md) is the tool's manual:
it walks you through the whole loop, and through adding the
monitoring points to the bundled sample yourself.

## The loop, with measured numbers

One boot of the bundled fixture (nested two-stage chain), recorded
unedited in [video/materialA_unedited.mp4](video/materialA_unedited.mp4):

| Stage | Frame response | Verdict |
|---|---|---|
| Normal system (median of 3) | 425.1 ms | — (judged-range limit: 637.6 ms) |
| Fault injected (no inheritance + unrelated spinner) | 3,068.1 ms (7.22×) | chain named: `M1 holder=fusion waiter=plant \| M2 holder=sampler waiter=fusion \| CONT telemetry` |
| Fix stage 1: inheritance on the outer lock (M1) only | 3,080.6 ms | **NOT RECOVERED** — the remaining inner chain is named again |
| Fix stage 2: inheritance on the inner lock (M2) too | 424.3 ms | **RECOVERED INTO THE JUDGED RANGE** (≤ 1.5× normal); follow-up diagnosis: NO_CHAIN |

Reproducibility (verification suite, 2 fresh-image boots, n = 10 per
condition, zero failed or discarded trials): diagnosis and exact
chain match 10/10; fix stage 1 judged not recovered 10/10; fix stage 2
judged recovered 10/10; inner-lock-only fix also judged not recovered
10/10; a deliberately failed fix application is never claimed as a
recovery (NOT_CLAIMED 4/4). Full record: the suite prints its own
results (`FAULTDOJO2` groups in the boot log); see the codelab, step 5.

## Build instructions

- **Toolchain**: QNX SDP 8.0 (QNX Software Development Platform),
  `qcc` driver, target `gcc_ntox86_64` (x86-64).
- **Target**: QNX 8.0 on QEMU (x86-64, single vCPU — see
  "Verification scope" below). No physical hardware is required.

```sh
source <your-sdp-install>/qnxsdp-env.sh   # puts qcc on PATH
make                                       # builds faultdojo2, faultdojo_demo
```

To build the bootable QEMU image used for the recordings, use
`mkqnximage` (part of the SDP) with the snippets in
[qemu/snippets/](qemu/snippets/) (they place the binaries in
`/data/bin/` and auto-run the demonstration), then boot with:

```sh
qemu-system-x86_64 -smp 1 -cpu max -m 1G \
  -drive file=<output>/disk-qemu,format=raw,if=ide,index=0 \
  -kernel <output>/ifs.bin \
  -netdev user,id=n0 -device virtio-net-pci,netdev=n0 \
  -serial stdio -display none -monitor none
```

The [codelab](docs/CODELAB.md) spells out every step, including the
interactive `steps` mode — run `faultdojo_demo steps` from the
console shell after boot — where *you* choose which lock to fix at
each step.

## Verification scope

All results in this repository were obtained on **QNX 8.0 running
under QEMU with a single vCPU** (`-smp 1`), with the fixture threads
pinned to CPU 0 by runmask. Statements about behaviour are made for
this environment.

## Applicability — stated plainly

FaultDojo's method obtains the target application's synchronization-
event **registrations** (holds/waits recorded by the instrumented
application at its monitoring points) and cross-checks them against
the kernel's actual thread state (procfs, `DCMD_PROC_TIDSTATUS`).
**It does not diagnose arbitrary existing applications without
modification**: an application must be built with the monitoring-point
registration to be diagnosed by this method. What this project claims
for real-world use is exactly this: the instrumentation specification
is provided as a deliverable, and its procedure is verified to be
reproducible on the bundled sample. The effort of adopting it into a
different system, and any effect after adoption, are outside the
verified scope and are not claimed.

## Known environment constraint

In the QEMU image used here, the **sshd daemon faults once at every
boot** ("Memory fault (core dumped)" right after "Starting sshd"; an
`sshd.core` is left in `/data/var/dumper`). SSH login is therefore
unavailable in this image. FaultDojo does not depend on sshd or the
network — it uses only the local resource manager and procfs — and
all suites complete with this constraint present. It is recorded here
as a known constraint of the provided image, separate from the tool
itself.

## Repository layout

- `src/` — the tool (`faultdojo2.c`) and the demo/exercise driver
  (`faultdojo_demo.c`, which reuses the tool's machinery verbatim).
- `docs/CODELAB.md` — the codelab (start here to run the loop).
- `docs/INSTRUMENTATION_SPEC.md` — the monitoring-point
  instrumentation specification (registration protocol, placement
  rules, diagnosis and recovery-judgement rules).
- `docs/WRITEUP.md` — the submission write-up.
- `docs/VIDEO_SCRIPT.md`, `docs/STORYBOARD.md`, `storyboard/` — the
  demo video's script and storyboard.
- `video/` — the edited demo video, the unedited material-A recording
  and its raw/timestamped transcripts.
- `tools/` — the session recorder and terminal-playback renderer used
  to produce the recordings.
- `qemu/` — `mkqnximage` snippets for the demo image.

## License

MIT — see [LICENSE](LICENSE).
