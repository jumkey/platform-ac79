#!/usr/bin/env python3
"""Capture 3-channel (mic, ref, out) 16 kHz AEC recordings from AC79 via USB CDC
and compute RMS, clipping, ref->mic cross-correlation lag, and ERLE metrics.

Usage:
    python3 tools/aec_capture.py [--port /dev/cu.usbmodem...] [--out-dir /tmp/aec_capture]
"""

import argparse
import base64
import glob
import math
import os
import re
import struct
import sys
import time
import wave
import zlib

try:
    import serial
except ImportError:
    sys.stderr.write("Missing pyserial. Run with PlatformIO python or: pip3 install pyserial\n")
    sys.exit(1)


def find_port(explicit):
    if explicit:
        return explicit
    ports = sorted(glob.glob("/dev/cu.usbmodem*"))
    if not ports:
        raise RuntimeError("No /dev/cu.usbmodem* device found")
    for pref in ("/dev/cu.usbmodemAC79APP11", "/dev/cu.usbmodemWL8200011"):
        if pref in ports:
            return pref
    return ports[0]


def write_wav(path, samples, sr=16000):
    with wave.open(path, "wb") as wf:
        wf.setnchannels(1)
        wf.setsampwidth(2)
        wf.setframerate(sr)
        wf.writeframes(struct.pack(f"<{len(samples)}h", *samples))


def channel_stats(xs):
    if not xs:
        return 0.0, 0.0, 0, 0
    mean = sum(xs) / len(xs)
    sq = sum((x - mean) * (x - mean) for x in xs)
    rms = math.sqrt(sq / len(xs))
    peak = max(abs(x) for x in xs)
    clips = sum(1 for x in xs if abs(x) >= 32000)
    return mean, rms, peak, clips


def rms_slice(xs, start, end):
    seg = xs[start:end]
    if not seg:
        return 0.0
    mean = sum(seg) / len(seg)
    return math.sqrt(sum((x - mean) * (x - mean) for x in seg) / len(seg))


def estimate_lag(ref, mic, sr=16000, min_lag=-64, max_lag=512):
    """Estimate lag (in samples) where mic[n] aligns with ref[n - lag]."""
    n = min(len(ref), len(mic))
    start = max(sr // 4, max_lag)  # skip initial 250 ms transient
    end = min(n - max(0, -min_lag), start + 8000)  # 0.5 s window
    if end <= start + 1000:
        return 0, 0.0

    r_mean = sum(ref[start:end]) / (end - start)
    m_mean = sum(mic[start:end]) / (end - start)
    r_zero = [ref[i] - r_mean for i in range(n)]
    m_zero = [mic[i] - m_mean for i in range(n)]

    m_norm = math.sqrt(sum(m_zero[i] * m_zero[i] for i in range(start, end)))
    if m_norm < 1e-6:
        return 0, 0.0

    best_lag = 0
    best_corr = 0.0
    # Coarse stride-2 pass over [-64, 512], then refine +/-4 around peak.
    for lag in range(min_lag, max_lag + 1, 2):
        dot = 0.0
        r_sq = 0.0
        for i in range(start, end, 2):
            rv = r_zero[i - lag]
            dot += m_zero[i] * rv
            r_sq += rv * rv
        denom = m_norm * math.sqrt(r_sq * 2.0) if r_sq > 0 else 0.0
        corr = abs(dot * 2.0 / denom) if denom > 1e-6 else 0.0
        if corr > best_corr:
            best_corr = corr
            best_lag = lag

    ref_best_lag = best_lag
    ref_best_corr = 0.0
    ref_best_sign = 1.0
    for lag in range(max(min_lag, best_lag - 4), min(max_lag, best_lag + 4) + 1):
        dot = 0.0
        r_sq = 0.0
        for i in range(start, end):
            rv = r_zero[i - lag]
            dot += m_zero[i] * rv
            r_sq += rv * rv
        denom = m_norm * math.sqrt(r_sq) if r_sq > 0 else 0.0
        corr = (dot / denom) if denom > 1e-6 else 0.0
        if abs(corr) > ref_best_corr:
            ref_best_corr = abs(corr)
            ref_best_lag = lag
            ref_best_sign = 1.0 if corr >= 0 else -1.0

    return ref_best_lag, ref_best_corr * ref_best_sign


def main():
    ap = argparse.ArgumentParser(description="Capture AC79 3-ch AEC PCM over USB CDC")
    ap.add_argument("--port", default="", help="Serial port (default: auto /dev/cu.usbmodem*)")
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--out-dir", default="/tmp/aec_capture", help="Directory for WAV outputs")
    args = ap.parse_args()

    port = find_port(args.port)
    print(f"[HOST] Opening {port}...")
    ser = serial.Serial(port, args.baud, timeout=0.5)
    time.sleep(0.2)
    ser.reset_input_buffer()

    print("[HOST] Triggering 'E' (1.6s AEC playback + capture + dump)...")
    ser.write(b"E")
    ser.flush()

    sr = 16000
    expected_bytes = 0
    expected_crc = None
    in_dump = False
    raw_chunks = []
    t_start = time.time()

    bad_lines = 0
    while time.time() - t_start < 45.0:
        line_b = ser.readline()
        if not line_b:
            continue
        line = line_b.decode("utf-8", errors="replace").strip()
        if not line:
            continue

        if line.startswith("[AEC-DUMP-BEGIN]"):
            m_sr = re.search(r"sr=(\d+)", line)
            m_bytes = re.search(r"bytes=(\d+)", line)
            m_crc = re.search(r"crc32=([0-9a-fA-F]+)", line)
            if m_sr:
                sr = int(m_sr.group(1))
            if m_bytes:
                expected_bytes = int(m_bytes.group(1))
            if m_crc:
                expected_crc = int(m_crc.group(1), 16)
            in_dump = True
            print(f"[HOST] Receiving dump ({expected_bytes} bytes)...")
        elif line.startswith("[AEC-DUMP] ") and in_dump:
            b64 = line[len("[AEC-DUMP] "):].strip()
            try:
                raw_chunks.append(base64.b64decode(b64, validate=True))
            except Exception:
                bad_lines += 1
        elif line.startswith("[AEC-DUMP-END]"):
            in_dump = False
            print(f"[HOST] {line}" + (f" (bad_lines={bad_lines})" if bad_lines else ""))
            break
        else:
            print(line)

    ser.close()

    raw = b"".join(raw_chunks)
    if not raw:
        sys.stderr.write("[HOST] Error: no AEC dump received\n")
        return 1

    got_crc = zlib.crc32(raw) & 0xFFFFFFFF
    if expected_bytes and len(raw) != expected_bytes:
        sys.stderr.write(f"[HOST] Warning: length mismatch got={len(raw)} expect={expected_bytes}\n")
    if expected_crc is not None and got_crc != expected_crc:
        sys.stderr.write(f"[HOST] Warning: CRC32 mismatch got={got_crc:08x} expect={expected_crc:08x}\n")
    else:
        print(f"[HOST] Transfer verified OK: {len(raw)} bytes, crc32={got_crc:08x}")

    n_samples = len(raw) // 6
    vals = struct.unpack(f"<{n_samples * 3}h", raw[:n_samples * 6])
    mic = vals[0::3]
    ref = vals[1::3]
    out = vals[2::3]

    os.makedirs(args.out_dir, exist_ok=True)
    mic_wav = os.path.join(args.out_dir, "aec_mic.wav")
    ref_wav = os.path.join(args.out_dir, "aec_ref.wav")
    out_wav = os.path.join(args.out_dir, "aec_out.wav")
    write_wav(mic_wav, mic, sr)
    write_wav(ref_wav, ref, sr)
    write_wav(out_wav, out, sr)

    print(f"\n=== AEC Analysis ({n_samples} samples, {n_samples / sr:.2f}s @ {sr} Hz) ===")
    for name, ch in (("mic (MIC1)", mic), ("ref (AUX3)", ref), ("out (AEC) ", out)):
        dc, rms, pk, clips = channel_stats(ch)
        print(f"  {name}: dc={dc:7.1f}  rms={rms:7.1f}  peak={pk:5d}  clips={clips}")

    lag, corr = estimate_lag(ref, mic, sr)
    print(f"  ref -> mic lag: {lag} samples ({lag * 1000.0 / sr:.2f} ms), corr={corr:+.3f}")

    # Compare early (0..0.4s) vs steady-state (0.4..1.6s) ERLE
    for label, s0, s1 in (
        ("0.0-0.4s (converging)", 0, min(n_samples, int(0.4 * sr))),
        ("0.4-1.6s (steady)    ", int(0.4 * sr), n_samples),
    ):
        rm = rms_slice(mic, s0, s1)
        ro = rms_slice(out, s0, s1)
        erle = 20.0 * math.log10(rm / ro) if (rm > 1.0 and ro > 1.0) else 0.0
        print(f"  ERLE {label}: mic_rms={rm:6.1f}  out_rms={ro:6.1f}  ERLE={erle:5.1f} dB")

    print(f"\nSaved WAVs:\n  {mic_wav}\n  {ref_wav}\n  {out_wav}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
