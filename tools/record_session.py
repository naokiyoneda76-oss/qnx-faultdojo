#!/usr/bin/env python3
"""record_session.py — boot a FaultDojo QEMU image with the serial console
on a unix socket, and record the session with per-line timestamps.

Usage: record_session.py <disk> <ifs> <out_prefix> [timeout_s] [answers_file]

Outputs:
  <out_prefix>_serial.log   raw serial text exactly as received
  <out_prefix>_timed.jsonl  {"t": seconds_since_boot, "line": "..."} per line
If answers_file is given, each line of it is sent to the console when a
line containing "Your call:" appears (one answer per prompt, in order).
The recording stops when "AUTORUN END" appears in the serial stream.
Nothing is edited, filtered or re-timed: this is the raw session.
"""
import json
import os
import socket
import subprocess
import sys
import time

def main():
    disk, ifs, prefix = sys.argv[1], sys.argv[2], sys.argv[3]
    timeout = float(sys.argv[4]) if len(sys.argv) > 4 else 600.0
    answers = []
    if len(sys.argv) > 5:
        with open(sys.argv[5]) as f:
            answers = [l.rstrip("\n") for l in f if l.strip()]
    sock_path = f"/tmp/fd_serial_{os.getpid()}.sock"
    if os.path.exists(sock_path):
        os.unlink(sock_path)
    cmd = [
        "/usr/bin/qemu-system-x86_64",
        "-smp", "1", "-cpu", "max", "-m", "1G",
        "-drive", f"file={disk},format=raw,if=ide,index=0",
        "-kernel", ifs,
        "-netdev", "user,id=n0", "-device", "virtio-net-pci,netdev=n0",
        "-chardev", f"socket,path={sock_path},server=on,wait=off,id=ser0",
        "-serial", "chardev:ser0",
        "-display", "none", "-monitor", "none",
    ]
    proc = subprocess.Popen(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    # wait for the socket, then connect
    cli = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    for _ in range(100):
        try:
            cli.connect(sock_path)
            break
        except OSError:
            time.sleep(0.1)
    cli.settimeout(0.5)
    raw = open(prefix + "_serial.log", "wb")
    timed = open(prefix + "_timed.jsonl", "w")
    t0 = time.monotonic()
    buf = b""
    done = False
    ai = 0
    try:
        while time.monotonic() - t0 < timeout and not done:
            try:
                data = cli.recv(65536)
            except socket.timeout:
                data = b""
            if data:
                raw.write(data)
                raw.flush()
                buf += data
                while b"\n" in buf:
                    line, buf = buf.split(b"\n", 1)
                    t = time.monotonic() - t0
                    text = line.decode("utf-8", "replace").rstrip("\r")
                    timed.write(json.dumps({"t": round(t, 3), "line": text}) + "\n")
                    timed.flush()
                    if "Your call:" in text and ai < len(answers):
                        time.sleep(0.3)
                        cli.sendall((answers[ai] + "\n").encode())
                        ai += 1
                    if "AUTORUN END" in text:
                        done = True
            if proc.poll() is not None:
                break
    finally:
        raw.close()
        timed.close()
        try:
            proc.terminate()
            proc.wait(timeout=10)
        except Exception:
            proc.kill()
        if os.path.exists(sock_path):
            os.unlink(sock_path)
    print(f"recorded: done={done} answers_sent={ai} elapsed={time.monotonic()-t0:.1f}s")
    return 0 if done else 3

if __name__ == "__main__":
    sys.exit(main())
