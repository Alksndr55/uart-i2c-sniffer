#!/usr/bin/env python3
"""Full-duplex TCP↔UART loopback stress with byte-for-byte PRNG verification."""
import argparse
import select
import socket
import sys
import threading
import time


class ByteStream:
    def __init__(self, seed):
        self.state = seed & 0xFFFFFFFF or 1

    def next_byte(self):
        x = self.state
        x ^= (x << 13) & 0xFFFFFFFF
        x ^= x >> 17
        x ^= (x << 5) & 0xFFFFFFFF
        self.state = x
        return x & 0xFF


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="192.168.1.50")
    ap.add_argument("--port", type=int, default=8881)
    ap.add_argument("--bytes", type=int, default=2_000_000)
    ap.add_argument("--seed", type=int, default=0xC0FFEE11)
    ap.add_argument("--idle-timeout", type=float, default=15.0)
    ap.add_argument("--max-seconds", type=float, default=420.0)
    args = ap.parse_args()

    target = args.bytes
    sock = socket.create_connection((args.host, args.port), timeout=10)
    sock.setblocking(True)
    # Drain anything that arrived before the test started.
    sock.setblocking(False)
    try:
        while sock.recv(4096):
            pass
    except BlockingIOError:
        pass
    sock.setblocking(True)

    started = time.monotonic()
    state = {"sent": 0, "recv": 0, "mismatches": 0, "first_mismatch": None,
             "writer_done": False, "writer_error": None, "reader_error": None}
    lock = threading.Lock()

    def writer():
        gen = ByteStream(args.seed)
        try:
            buf = bytearray(4096)
            while state["sent"] < target:
                n = min(len(buf), target - state["sent"])
                for i in range(n):
                    buf[i] = gen.next_byte()
                sock.sendall(memoryview(buf)[:n])
                with lock:
                    state["sent"] += n
        except Exception as exc:  # noqa: BLE001 - report exact socket failure
            state["writer_error"] = f"{type(exc).__name__}: {exc}"
        finally:
            state["writer_done"] = True

    def reader():
        gen = ByteStream(args.seed)
        last_data = time.monotonic()
        try:
            while state["recv"] < target:
                timeout = 1.0
                if state["writer_done"]:
                    remaining = args.idle_timeout - (time.monotonic() - last_data)
                    if remaining <= 0:
                        state["reader_error"] = "idle timeout waiting for echo"
                        break
                    timeout = min(1.0, max(0.05, remaining))
                if time.monotonic() - started > args.max_seconds:
                    state["reader_error"] = "max test duration exceeded"
                    break
                ready, _, _ = select.select([sock], [], [], timeout)
                if not ready:
                    continue
                data = sock.recv(8192)
                if not data:
                    state["reader_error"] = "socket closed by peer"
                    break
                last_data = time.monotonic()
                for b in data:
                    expected = gen.next_byte()
                    if b != expected and state["mismatches"] == 0:
                        state["first_mismatch"] = (state["recv"], expected, b)
                    if b != expected:
                        state["mismatches"] += 1
                    state["recv"] += 1
                    if state["recv"] >= target:
                        break
        except Exception as exc:  # noqa: BLE001
            state["reader_error"] = f"{type(exc).__name__}: {exc}"

    rt = threading.Thread(target=reader, name="uart-echo-reader", daemon=True)
    wt = threading.Thread(target=writer, name="uart-stream-writer", daemon=True)
    rt.start()
    wt.start()
    next_report = started
    while wt.is_alive() or rt.is_alive():
        wt.join(timeout=0.5)
        rt.join(timeout=0.0)
        now = time.monotonic()
        if now >= next_report or not (wt.is_alive() or rt.is_alive()):
            elapsed = now - started
            with lock:
                sent, recv, mism = state["sent"], state["recv"], state["mismatches"]
            rate = recv / elapsed if elapsed > 0 else 0
            print(f"[{elapsed:6.1f}s] sent={sent} recv={recv} rate={rate:.0f} B/s mismatches={mism} "
                  f"writer_done={state['writer_done']}", flush=True)
            next_report = now + 10.0
    try:
        sock.close()
    except OSError:
        pass
    elapsed = time.monotonic() - started
    ok = (state["sent"] == target and state["recv"] == target and state["mismatches"] == 0
          and state["writer_error"] is None and state["reader_error"] is None)
    avg = state["recv"] / elapsed if elapsed > 0 else 0
    print("SUMMARY", f"ok={ok} sent={state['sent']} recv={state['recv']} mismatches={state['mismatches']} "
                     f"elapsed={elapsed:.2f}s avg={avg:.1f} B/s writer_error={state['writer_error']} "
                     f"reader_error={state['reader_error']} first_mismatch={state['first_mismatch']}", flush=True)
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
