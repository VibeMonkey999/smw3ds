#!/usr/bin/env python3
"""Compares two DSP write logs (and optionally the two runs' WAV files).

  dsplog_cmp.py A.log B.log [--wav A.wav B.wav] [--skip-in-frame] [--mismatches N]
                [--tol SAMPLES] [--max-shift SAMPLES] [--label NAME]

Prints the report, ending in one "SUMMARY:" line (tools/amk-driver-check.sh shows those).

Log format (written by tools/ppu-check/ppu_check.c --dsp-log, a -DDSP_WRITE_LOG build),
little-endian:
  header, 16 bytes: b"DSPLOG1\\n", u32 samples per block (534), u32 0
  one 8-byte record per DSP register write, in the order they happened:
    u32 pos    sample position: audio blocks rendered before * 534 + the DSP's
               sampleOffset at the write (the next sample the write can affect)
    u8  reg    DSP register, 0x00-0x7F
    u8  val    the value written ($7C/ENDX: the value written, though the DSP stores 0)
    u8  flags  bit 0: the APU's DSP (else the C sound player's own); bit 1: written while
               the game's frame ran (RtlRunFrame, e.g. the 65816's song upload with the
               APU in step), not while the frame's audio block was rendered
    u8  0
Positions are 32000 per "second" here (the WAV files' rate; one block of 534 per frame).

Method: the writes are split per register (so writes of different registers may change
their order, e.g. within a tick; only each register's own order counts) and each
register's writes in A are aligned with B's by value and time (align() below): in order,
pairing equal values whose sample shift is nearest the running shift (within --tol samples,
default 96, 1.5 AMK ticks), skipping up to 2 writes on a side when that pairs better, so a
write left out of a run of equal values is found by its time; close in time with different
values: a changed value; nothing close: the earlier write is only on its side. After a few
misses, a resync on the nearest offset (up to 32 writes on either side) after which 4 values
agree, at most --max-shift samples apart (default 2136, 4 blocks; e.g. a song that starts a
few frames later). Matched writes give the sample shift (B's position - A's).

Exit status: 0 = logs (and WAVs) identical, 1 = differences, 2 = bad input.
"""
import argparse
import sys
import wave

import numpy as np

SPB = 534        # samples per block
RATE = 32000     # samples per second (the WAVs' rate)
TICK = 64        # one 2 ms SPC700 timer-0 tick at 8 kHz (AMK's tempo timer) in samples
REC = np.dtype([("pos", "<u4"), ("reg", "u1"), ("val", "u1"), ("flags", "u1"), ("pad", "u1")])

VOICE_REGS = ["VOLL", "VOLR", "PL", "PH", "SRCN", "ADSR1", "ADSR2", "GAIN", "ENVX", "OUTX"]
GLOBAL_REGS = {0x0C: "MVOLL", 0x1C: "MVOLR", 0x2C: "EVOLL", 0x3C: "EVOLR", 0x4C: "KON",
               0x5C: "KOFF", 0x6C: "FLG", 0x7C: "ENDX", 0x0D: "EFB", 0x2D: "PMON",
               0x3D: "NON", 0x4D: "EON", 0x5D: "DIR", 0x6D: "ESA", 0x7D: "EDL"}


def die(msg):
    print("dsplog_cmp.py: " + msg, file=sys.stderr)
    sys.exit(2)


def reg_name(r):
    lo = r & 0x0F
    if lo < 10:
        return "V%d%s" % (r >> 4, VOICE_REGS[lo])
    if lo == 0x0F:
        return "FIR%d" % (r >> 4)
    return GLOBAL_REGS.get(r, "R%02X" % r)


def read_log(path):
    with open(path, "rb") as f:
        hdr = f.read(16)
        if len(hdr) != 16 or hdr[:8] != b"DSPLOG1\n":
            die("%s: not a DSP write log (header)" % path)
        spb = int.from_bytes(hdr[8:12], "little")
        if spb != SPB:
            die("%s: %d samples per block, expected %d" % (path, spb, SPB))
        data = f.read()
    if len(data) % REC.itemsize:
        print("warning: %s ends in a partial record (truncated)" % path)
        data = data[: len(data) // REC.itemsize * REC.itemsize]
    return np.frombuffer(data, dtype=REC)


def first_diff(a, b, i, j):
    """Length of the common run of a[i:] and b[j:] (bytes): growing steps, then halving."""
    n = min(len(a) - i, len(b) - j)
    lo, step = 0, 16  # a[i:i+lo] == b[j:j+lo] holds
    while True:
        hi = min(lo + step, n)
        if hi == lo:
            return lo
        if a[i + lo:i + hi] != b[j + lo:j + hi]:
            break
        lo, step = hi, step * 2
    while hi - lo > 1:
        mid = (lo + hi) // 2
        if a[i + lo:i + mid] == b[j + lo:j + mid]:
            lo = mid
        else:
            hi = mid
    return lo


def align(a, b, qa, qb, maxs, tol=96, window=32, need=4, penalty=32):
    """Aligns one register's writes: values a, b (bytes) at sample positions qa, qb (int64
    arrays). Returns index arrays (matched_a, matched_b, only_a, only_b, changed_a,
    changed_b): matched writes, writes only in A, only in B, aligned pairs whose values differ.

    Walks both in order with an expected shift `off` (B - A; a slow running average of the
    matched pairs' shifts). Next pair: of A[i]-B[j] and the pairs that skip up to 2 writes
    on one side, the one with equal values whose shift is nearest off (within tol samples;
    `penalty` samples added per skipped write), so a write left out of a run of equal values
    is found by its time. No such pair: different values close in time are a changed value,
    otherwise the write that comes first is only on its side. Stretches with the same shift
    throughout go at once. After a few misses in a row, a resync: the nearest offsets (up to
    `window` writes each side) after which `need` values agree, at most maxs samples apart;
    off is taken from there (e.g. a song that starts later in B)."""
    ma, mb, oa, ob, ca, cb = [], [], [], [], [], []
    i = j = 0
    na, nb = len(a), len(b)
    off = 0.0
    miss = 0
    steps = ((0, 0), (0, 1), (1, 0), (0, 2), (2, 0))

    def resync():
        for s in range(0, 2 * window + 1):  # di + dj = s, small skips first
            for di in range(max(0, s - window), min(s, window) + 1):
                ii, jj = i + di, j + s - di
                m = min(need, na - ii, nb - jj)
                if (m > 0 and a[ii:ii + m] == b[jj:jj + m] and (m == need or (ii + m == na and jj + m == nb))
                        and abs(int(qb[jj]) - int(qa[ii])) <= maxs):
                    return ii, jj
        return None
    while i < na and j < nb:
        k = first_diff(a, b, i, j)
        if k >= 8:  # a stretch with one shift throughout, near off
            sh = qb[j:j + k] - qa[i:i + k]
            if abs(sh[0] - off) <= tol:
                t = int(np.argmax(sh != sh[0])) if (sh != sh[0]).any() else k
                if t >= 8:
                    ma.append((i, i + t))
                    mb.append((j, j + t))
                    off = float(sh[0])
                    i += t
                    j += t
                    miss = 0
                    continue
        best = None
        for di, dj in steps:
            ii, jj = i + di, j + dj
            if ii < na and jj < nb and a[ii] == b[jj]:
                c = abs(int(qb[jj]) - int(qa[ii]) - off)
                if c <= tol:
                    c += penalty * (di + dj)
                    if best is None or c < best[0]:
                        best = (c, ii, jj)
        if best:
            _, ii, jj = best
            oa.extend(range(i, ii))
            ob.extend(range(j, jj))
            ma.append((ii, ii + 1))
            mb.append((jj, jj + 1))
            off += (int(qb[jj]) - int(qa[ii]) - off) / 32
            i, j, miss = ii + 1, jj + 1, 0
            continue
        miss += 1
        if miss == 4 or (miss > 4 and miss % 16 == 0):
            r = resync()
            if r and r != (i, j):
                ii, jj = r
                c = min(ii - i, jj - j)  # the common part: changed values where close, else only-in
                for t in range(c):
                    if abs(int(qb[j + t]) - int(qa[i + t]) - off) <= tol:
                        ca.append(i + t)
                        cb.append(j + t)
                    else:
                        oa.append(i + t)
                        ob.append(j + t)
                oa.extend(range(i + c, ii))
                ob.extend(range(j + c, jj))
                off = float(int(qb[jj]) - int(qa[ii]))
                i, j, miss = ii, jj, 0
                continue
        d = int(qb[j]) - int(qa[i]) - off
        if abs(d) <= tol:  # a value changed
            ca.append(i)
            cb.append(j)
            i += 1
            j += 1
        elif d < 0:
            ob.append(j)
            j += 1
        else:
            oa.append(i)
            i += 1
    oa.extend(range(i, na))
    ob.extend(range(j, nb))

    def ranges(rs):
        return np.concatenate([np.arange(s, e) for s, e in rs]) if rs else np.zeros(0, np.int64)
    return (ranges(ma), ranges(mb), np.array(oa, np.int64), np.array(ob, np.int64),
            np.array(ca, np.int64), np.array(cb, np.int64))


def where(pos):
    return "%9d (%7.3f s, block %5d +%3d)" % (pos, pos / RATE, pos // SPB, pos % SPB)


def compare_logs(A, B, nshow, maxs, tol):
    out = []
    pa, pb = A["pos"].astype(np.int64), B["pos"].astype(np.int64)
    out.append("writes: A %d, B %d (A in frame: %d, B in frame: %d; to the APU's DSP: A %d, B %d)" % (
        len(A), len(B), int((A["flags"] & 2).astype(bool).sum()), int((B["flags"] & 2).astype(bool).sum()),
        int((A["flags"] & 1).sum()), int((B["flags"] & 1).sum())))
    same_seq = len(A) == len(B) and np.array_equal(A["reg"], B["reg"]) and np.array_equal(A["val"], B["val"])
    exact = same_seq and np.array_equal(A["pos"], B["pos"])
    out.append("whole sequence (register, value) in the same order: %s; with the same positions: %s; flags too: %s" % (
        "yes" if same_seq else "no", "yes" if exact else "no",
        "yes" if exact and np.array_equal(A["flags"], B["flags"]) else "no"))

    matched = 0
    shifts = []
    mism = []  # (pos, text)
    bad_pos = []
    ia_all, ib_all = np.arange(len(A)), np.arange(len(B))
    for r in range(0x80):
        sa, sb = ia_all[A["reg"] == r], ib_all[B["reg"] == r]
        if not len(sa) and not len(sb):
            continue
        va, vb = A["val"][sa].tobytes(), B["val"][sb].tobytes()
        if va == vb and (not len(sa) or np.abs(pb[sb] - pa[sa]).max() <= tol):
            ma, mb, oa, ob, ca, cb = np.arange(len(sa)), np.arange(len(sb)), *([np.zeros(0, np.int64)] * 4)
        else:
            ma, mb, oa, ob, ca, cb = align(va, vb, pa[sa], pb[sb], maxs, tol)
        matched += len(ma)
        shifts.append(pb[sb[mb]] - pa[sa[ma]])
        name = reg_name(r)
        for k in oa:
            p = int(pa[sa[k]])
            mism.append((p, "%s %-8s A=%02X  B: missing" % (where(p), name, va[k])))
            bad_pos.append(p)
        for k in ob:
            p = int(pb[sb[k]])
            mism.append((p, "%s %-8s A: missing  B=%02X" % (where(p), name, vb[k])))
            bad_pos.append(p)
        for ka, kb in zip(ca, cb):
            p = int(pa[sa[ka]])
            mism.append((p, "%s %-8s A=%02X  B=%02X (B at %+d)" % (
                where(p), name, va[ka], vb[kb], int(pb[sb[kb]]) - p)))
            bad_pos.append(p)
    shifts = np.concatenate(shifts) if shifts else np.zeros(0, np.int64)
    total = max(len(A), len(B))
    out.append("per-register alignment: %d matched (%.3f %% of max(A, B)), %d only in A, %d only in B, %d changed values" % (
        matched, 100.0 * matched / total if total else 100.0,
        sum(1 for m in mism if "B: missing" in m[1]), sum(1 for m in mism if "A: missing" in m[1]),
        sum(1 for m in mism if "(B at" in m[1])))
    sh = np.abs(shifts)
    if len(sh):
        edges = [(0, 0, "0"), (1, 8, "<=8"), (9, 32, "<=32"), (33, 64, "<=64"), (65, 128, "<=128"), (129, None, ">128")]
        hist = ["%s: %d" % (lab, int(((sh >= lo) & ((sh <= hi) if hi is not None else True)).sum())) for lo, hi, lab in edges]
        out.append("sample shift of matched writes (B - A; %d samples = one 2 ms tick): max %d, mean |shift| %.2f, "
                   "mean %+.2f; %s" % (TICK, int(sh.max()), float(sh.mean()), float(shifts.mean()), ", ".join(hist)))
    mism.sort(key=lambda m: m[0])
    if mism:
        out.append("first %d of %d mismatches:" % (min(nshow, len(mism)), len(mism)))
        out.extend("  " + t for _, t in mism[:nshow])
        secs = np.bincount(np.array(bad_pos) // RATE)
        out.append("mismatches per second: " + " ".join(
            "%d:%d" % (s, n) for s, n in enumerate(secs) if n))
    stats = {
        "writes_a": len(A), "writes_b": len(B), "matched_pct": 100.0 * matched / total if total else 100.0,
        "exact": exact, "mismatches": len(mism), "max_shift": int(sh.max()) if len(sh) else 0,
        "mism_secs": int((np.bincount(np.array(bad_pos) // RATE) > 0).sum()) if bad_pos else 0,
    }
    return out, stats


def read_wav(path):
    with wave.open(path, "rb") as w:
        if w.getsampwidth() != 2 or w.getnchannels() != 2:
            die("%s: 16-bit stereo expected" % path)
        rate = w.getframerate()
        x = np.frombuffer(w.readframes(w.getnframes()), dtype="<i2").reshape(-1, 2)
    return x, rate


def band_spectrum(x, rate, nbands=24):
    """log10 power in 24 log-spaced bands (50 Hz - 15 kHz) of a mono mix, Welch-averaged."""
    m = x.astype(np.float64).mean(axis=1)
    n = 2048
    if len(m) < n:
        return None
    win = np.hanning(n)
    segs = [m[s:s + n] * win for s in range(0, len(m) - n + 1, n // 2)]
    p = np.mean([np.abs(np.fft.rfft(s)) ** 2 for s in segs], axis=0)
    f = np.fft.rfftfreq(n, 1.0 / rate)
    edges = np.geomspace(50, min(15000, rate / 2), nbands + 1)
    bands = np.array([p[(f >= lo) & (f < hi)].sum() for lo, hi in zip(edges[:-1], edges[1:])])
    return np.log10(bands + 1e-3)


def compare_wavs(pa, pb):
    out = []
    a, ra = read_wav(pa)
    b, rb = read_wav(pb)
    if ra != rb:
        out.append("WAV rates differ: %d / %d" % (ra, rb))
    n = min(len(a), len(b))
    if len(a) != len(b):
        out.append("WAV lengths differ: %d / %d samples (compared: the first %d)" % (len(a), len(b), n))
    a, b = a[:n], b[:n]
    ident = len(a) == len(b) and np.array_equal(a, b)
    d = a.astype(np.int64) - b.astype(np.int64)
    sig = float((a.astype(np.float64) ** 2).sum())
    noise = float((d.astype(np.float64) ** 2).sum())
    snr = "inf" if noise == 0 else "%.1f dB" % (10 * np.log10(sig / noise) if sig else -np.inf)
    out.append("audio: %s; max |A - B| %d, SNR (A against A - B) %s, %d of %d samples differ" % (
        "identical" if ident else "DIFFERENT", int(np.abs(d).max()) if n else 0, snr,
        int((d != 0).any(axis=1).sum()), n))
    out.append("per second: rms A / rms B, shape (correlation of 24 log-band spectra; '-' = silent), "
               "max |A - B|, SNR")
    shapes = []
    diff_secs = 0
    for s in range(0, n, ra):
        xa, xb = a[s:s + ra], b[s:s + ra]
        rms_a = float(np.sqrt((xa.astype(np.float64) ** 2).mean()))
        rms_b = float(np.sqrt((xb.astype(np.float64) ** 2).mean()))
        sa, sb = band_spectrum(xa, ra), band_spectrum(xb, ra)
        shape = None
        if sa is not None and rms_a > 30 and rms_b > 30:
            if np.std(sa) > 0 and np.std(sb) > 0:
                shape = float(np.corrcoef(sa, sb)[0, 1])
                shapes.append(shape)
        dd = xa.astype(np.int64) - xb.astype(np.int64)
        nz = float((dd.astype(np.float64) ** 2).sum())
        sg = float((xa.astype(np.float64) ** 2).sum())
        diff_secs += nz != 0
        out.append("  %3d s: rms %7.1f / %7.1f  shape %s  max %5d  SNR %s" % (
            s // ra, rms_a, rms_b, "%.3f" % shape if shape is not None else "  -  ",
            int(np.abs(dd).max()) if len(dd) else 0,
            "  inf" if nz == 0 else ("%5.1f dB" % (10 * np.log10(sg / nz)) if sg else " -inf")))
    stats = {"wav_identical": ident, "shape_min": min(shapes) if shapes else None,
             "shape_mean": float(np.mean(shapes)) if shapes else None, "wav_diff_secs": diff_secs,
             "snr": snr, "secs": (n + ra - 1) // ra}
    return out, stats


def main():
    ap = argparse.ArgumentParser(description="Compare two DSP write logs (ppu_check --dsp-log).")
    ap.add_argument("a")
    ap.add_argument("b")
    ap.add_argument("--wav", nargs=2, metavar=("A.wav", "B.wav"))
    ap.add_argument("--skip-in-frame", action="store_true",
                    help="leave out writes made while the game's frame ran (flag bit 1: e.g. a song upload)")
    ap.add_argument("--mismatches", type=int, default=20, help="how many mismatches to list (default 20)")
    ap.add_argument("--max-shift", type=int, default=4 * SPB,
                    help="writes further apart than this many samples never pair up (default %d, 4 blocks)" % (4 * SPB))
    ap.add_argument("--tol", type=int, default=96,
                    help="how far (samples) a pair's shift may move from the last pair's (default 96)")
    ap.add_argument("--label", default="", help="name for the SUMMARY line")
    args = ap.parse_args()
    A, B = read_log(args.a), read_log(args.b)
    if args.skip_in_frame:
        A, B = A[(A["flags"] & 2) == 0], B[(B["flags"] & 2) == 0]
        print("(writes made while the game's frame ran left out)")
    lines, st = compare_logs(A, B, args.mismatches, args.max_shift, args.tol)
    print("\n".join(lines))
    differ = not st["exact"]
    summ = "writes %d/%d, %.2f %% matched, %d mismatches in %d s, max shift %d" % (
        st["writes_a"], st["writes_b"], st["matched_pct"], st["mismatches"], st["mism_secs"], st["max_shift"])
    if st["exact"]:
        summ = "writes %d/%d identical (same order, positions)" % (st["writes_a"], st["writes_b"])
    if args.wav:
        wl, ws = compare_wavs(*args.wav)
        print("\n".join(wl))
        differ |= not ws["wav_identical"]
        if ws["wav_identical"]:
            summ += "; audio identical"
        else:
            summ += "; audio differs in %d of %d s, SNR %s, shape min %s mean %s" % (
                ws["wav_diff_secs"], ws["secs"], ws["snr"],
                "%.3f" % ws["shape_min"] if ws["shape_min"] is not None else "-",
                "%.3f" % ws["shape_mean"] if ws["shape_mean"] is not None else "-")
    print("SUMMARY: %s%s%s" % (args.label, ": " if args.label else "", summ))
    sys.exit(1 if differ else 0)


if __name__ == "__main__":
    main()
