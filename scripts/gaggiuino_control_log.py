#!/usr/bin/env python3
"""Gaggiuino development-build per-cycle control log tool.

  gaggiuino_control_log.py follow HOST --raw FILE --csv FILE [--poll 0.5] [--minutes N] [--until-end] [--from-start]
  gaggiuino_control_log.py decode RAW --csv FILE
  gaggiuino_control_log.py summary CSV

Standard library only.
"""
import argparse
import base64
import binascii
import csv
from dataclasses import dataclass, field
import math
import struct
import sys
import time
import urllib.error
import urllib.request
import zlib

FRAME_VERSION = 1  # @CE1, and the legacy @C1 data frame
MAX_BATCH_RECORDS = 8
RECORD_STRUCT = struct.Struct("<IIHH7f6BH")  # V1 record in @C1 frames (firmware before the sample ages)
assert RECORD_STRUCT.size == 48
RECORD_V2_STRUCT = struct.Struct("<IIHH7f6BHHH")  # V2 record in @C2 frames: V1 + sample_age_us, newest_age_us
assert RECORD_V2_STRUCT.size == 52
# Data frame tag -> (header version, record struct)
DATA_FRAMES = {
    "@C1 ": (1, RECORD_STRUCT),
    "@C2 ": (2, RECORD_V2_STRUCT),
}
V1_FIELD_COUNT = 18
DATA_HDR_STRUCT = struct.Struct("<BBHII")
END_BODY_STRUCT = struct.Struct("<BBH6I")
CRC_STRUCT = struct.Struct("<I")
LOG_MAX_RESPONSE = 16384
NOMINAL_CYCLE_US = 17000
INCOMPLETE_WINDOW_GAP_THRESHOLD = 64
U32_MOD = 1 << 32

MODE_NAMES = {
    0: "POWER",
    1: "PRESSURE",
    2: "FLOW",
}

REASON_NAMES = {
    0: "APPLIED",
    1: "FAULT",
    2: "STALE_TOKEN",
    3: "INVALID_PRESSURE",
    4: "INVALID_POWER",
    5: "PSM_REJECTED",
}

FLAG_BITS = [
    (0, "fresh"),
    (1, "pressure_valid"),
    (2, "reset"),
    (3, "tare"),
    (4, "updated"),
    (5, "committed"),
    (6, "token_mismatch"),
    (7, "fault_active"),
    (8, "psm_qualified"),
    (9, "psm_authorized"),
    (10, "valve_open"),
    (11, "counters_valid"),
    (12, "sample_time_valid"),
    (13, "config_changed"),
    (14, "counter_saturated"),
    (15, "sample_age_valid"),
]

CSV_COLUMNS = [
    "session",
    "window",
    "window_first_seq",
    "window_last_seq",
    "window_complete",
    "boot_id",
    "time_us",
    "time_s",
    "seq",
    "elapsed_us",
    "elapsed_ms",
    "sample_time_us",
    "sample_age_us",
    "newest_age_us",
    "pressure_avg",
    "pressure_ctrl",
    "target_pressure",
    "target_flow",
    "filtered_target",
    "target_derivative",
    "requested_power",
    "mode",
    "mode_name",
    "duty",
    "interval_duty",
    "fired",
    "skipped",
    "busy",
    "reason",
    "reason_name",
    "flags",
    "lost_total",
] + [name for _, name in FLAG_BITS]


@dataclass
class ControlRecord:
    session: int
    window: int
    boot_id: int
    lost_total: int
    unwrapped_time_us: int
    time_us: int
    seq: int
    elapsed_us: int
    sample_time_us: int
    pressure_avg: float
    pressure_ctrl: float
    target_pressure: float
    target_flow: float
    filtered_target: float
    target_derivative: float
    requested_power: float
    mode: int
    duty: int
    fired: int
    skipped: int
    busy: int
    reason: int
    flags: int
    window_first_seq: int = None
    window_last_seq: int = None
    window_complete: bool = False
    # V2 (@C2) only; None for @C1 records.
    sample_age_us: int = None
    newest_age_us: int = None


@dataclass
class WindowEnd:
    session: int
    window: int
    boot_id: int
    first_seq: int
    last_seq: int
    lost_total: int
    sink_drop_total: int
    ring_high_water: int


@dataclass
class DecodeResult:
    records: list = field(default_factory=list)
    window_ends: list = field(default_factory=list)
    crc_errors: int = 0
    base64_errors: int = 0
    length_errors: int = 0
    version_errors: int = 0
    duplicates: int = 0
    http_lost_events: int = 0


def seq_diff_u32(cur: int, prev: int) -> int:
    return (cur - prev) & 0xFFFFFFFF


def seq_in_range(seq: int, first_seq: int, last_seq: int) -> bool:
    span = seq_diff_u32(last_seq, first_seq)
    return span < 0x80000000 and seq_diff_u32(seq, first_seq) <= span


def unwrap_time_delta_us(cur_time_u32: int, prev_time_u32: int, d_seq: int) -> int:
    """Compute monotonic elapsed microseconds across 32-bit timeUs rollovers using seq delta * 17 ms."""
    dt_mod = (cur_time_u32 - prev_time_u32) & 0xFFFFFFFF
    est_us = d_seq * NOMINAL_CYCLE_US
    if est_us <= dt_mod:
        k = 0
    else:
        k = (est_us - dt_mod + (U32_MOD // 2)) // U32_MOD
    return dt_mod + k * U32_MOD


def _extract_payload(line: str, tag: str):
    idx = line.find(tag)
    if idx < 0:
        return None
    rest = line[idx + len(tag):].strip()
    if not rest:
        return ""
    return rest.split()[0]


def _decode_b64(token: str):
    try:
        return base64.b64decode(token.encode("ascii"), validate=True)
    except (binascii.Error, ValueError, UnicodeEncodeError):
        return None


def _check_crc(raw: bytes) -> bool:
    if len(raw) < 4:
        return False
    expected = CRC_STRUCT.unpack_from(raw, len(raw) - 4)[0]
    actual = zlib.crc32(raw[:-4]) & 0xFFFFFFFF
    return actual == expected


class StreamDecoder:
    """Stateful decoder tracking sessions (cold-boot safe, long-idle safe) and unwrapped time."""

    def __init__(self):
        self.result = DecodeResult()
        self.last_end = None
        self._session = 0
        self._last_boot_id = None
        self._last_seq = None
        self._last_time_u32 = None
        self._unwrapped_us = 0
        # (session, boot_id, seq) -> time_us (to distinguish true duplicates from cold-boot seq reuse)
        self._seen_records = {}
        # (session, boot_id, first_seq, last_seq) -> WindowEnd
        self._seen_ends = {}

    def _start_new_session(self, boot_id: int, time_us: int):
        self._session += 1
        self._last_boot_id = boot_id
        self._last_seq = None
        self._last_time_u32 = time_us
        self._unwrapped_us = 0

    def feed_line(self, line: str):
        self.last_end = None
        token = None
        for tag, (frame_version, record_struct) in DATA_FRAMES.items():
            token = _extract_payload(line, tag)
            if token is not None:
                break
        if token is not None:
            raw = _decode_b64(token)
            if raw is None:
                self.result.base64_errors += 1
                return "error"
            if len(raw) < DATA_HDR_STRUCT.size + 4:
                self.result.length_errors += 1
                return "error"
            if not _check_crc(raw):
                self.result.crc_errors += 1
                return "error"
            version, count, _reserved, boot_id, lost_total = DATA_HDR_STRUCT.unpack_from(raw, 0)
            if version != frame_version:
                self.result.version_errors += 1
                return "error"
            expected_len = DATA_HDR_STRUCT.size + count * record_struct.size + 4
            if count < 1 or count > MAX_BATCH_RECORDS or len(raw) != expected_len:
                self.result.length_errors += 1
                return "error"

            offset = DATA_HDR_STRUCT.size
            added = 0
            for _ in range(count):
                fields = record_struct.unpack_from(raw, offset)
                offset += record_struct.size
                time_us, seq = fields[0], fields[1]

                if self._session == 0:
                    self._start_new_session(boot_id, time_us)
                else:
                    # Exact duplicate in current session (same time_us -> true duplicate).
                    cur_key = (self._session, boot_id, seq)
                    if cur_key in self._seen_records and self._seen_records[cur_key] == time_us:
                        self.result.duplicates += 1
                        continue

                    # New session ONLY on boot_id change, same seq with different timestamp,
                    # or seq regression (not u32 wrap). Long idle with forward seq stays in same session.
                    new_session = False
                    if boot_id != self._last_boot_id:
                        new_session = True
                    elif cur_key in self._seen_records:
                        new_session = True
                    elif self._last_seq is not None and seq_diff_u32(seq, self._last_seq) >= 0x80000000:
                        new_session = True

                    if new_session:
                        self._start_new_session(boot_id, time_us)
                    else:
                        d_seq = seq_diff_u32(seq, self._last_seq) if self._last_seq is not None else 0
                        self._unwrapped_us += unwrap_time_delta_us(time_us, self._last_time_u32, d_seq)
                        self._last_time_u32 = time_us

                self._seen_records[(self._session, boot_id, seq)] = time_us
                self._last_boot_id = boot_id
                self._last_seq = seq
                record = ControlRecord(
                    self._session,
                    0,  # assigned by assign_windows()
                    boot_id,
                    lost_total,
                    self._unwrapped_us,
                    *fields[:V1_FIELD_COUNT],
                )
                if len(fields) > V1_FIELD_COUNT:
                    record.sample_age_us, record.newest_age_us = fields[V1_FIELD_COUNT:]
                self.result.records.append(record)
                added += 1
            return "data" if added > 0 else "data_dup"

        token = _extract_payload(line, "@CE1 ")
        if token is not None:
            raw = _decode_b64(token)
            if raw is None:
                self.result.base64_errors += 1
                return "error"
            if len(raw) != END_BODY_STRUCT.size + 4:
                self.result.length_errors += 1
                return "error"
            if not _check_crc(raw):
                self.result.crc_errors += 1
                return "error"
            version, _r0, _r1, boot_id, first_seq, last_seq, lost_total, sink_drop, high_water = (
                END_BODY_STRUCT.unpack_from(raw, 0)
            )
            if version != FRAME_VERSION:
                self.result.version_errors += 1
                return "error"

            if self._session == 0 or self._last_boot_id != boot_id:
                self._session += 1
                self._last_boot_id = boot_id
                self._last_seq = None
                self._last_time_u32 = None
                self._unwrapped_us = 0
            sess = self._session

            key = (sess, boot_id, first_seq, last_seq)
            if key in self._seen_ends:
                existing = self._seen_ends[key]
                existing.lost_total = max(existing.lost_total, lost_total)
                existing.sink_drop_total = max(existing.sink_drop_total, sink_drop)
                existing.ring_high_water = max(existing.ring_high_water, high_water)
                self.result.duplicates += 1
                self.last_end = existing
                return "end_dup"

            end_obj = WindowEnd(
                session=sess,
                window=0,  # assigned by assign_windows()
                boot_id=boot_id,
                first_seq=first_seq,
                last_seq=last_seq,
                lost_total=lost_total,
                sink_drop_total=sink_drop,
                ring_high_water=high_water,
            )
            self._seen_ends[key] = end_obj
            self.result.window_ends.append(end_obj)
            self.last_end = end_obj
            return "end"

        if "[log lines lost" in line or "[cursor reset" in line:
            self.result.http_lost_events += 1
        return None


def assign_windows(result: DecodeResult):
    """Assign 1-based window IDs per session using @CE1 [firstSeq, lastSeq] ranges.

    Records not covered by any @CE1 are grouped into incomplete windows, splitting whenever
    the sequence gap exceeds INCOMPLETE_WINDOW_GAP_THRESHOLD (64). Data-less @CE1 windows
    also receive window IDs so they appear in summaries as completely missing.
    """
    sessions = []
    seen_s = set()
    for r in result.records:
        if r.session not in seen_s:
            seen_s.add(r.session)
            sessions.append(r.session)
    for e in result.window_ends:
        if e.session not in seen_s:
            seen_s.add(e.session)
            sessions.append(e.session)

    for sess in sessions:
        s_recs = [r for r in result.records if r.session == sess]
        s_ends = [e for e in result.window_ends if e.session == sess]

        # Build sequence-ordered buckets: each @CE1 defines a complete bucket; unmatched records
        # form incomplete buckets split on >64 seq gaps or intervening @CE1 buckets.
        end_buckets = {id(e): {"end": e, "recs": [], "ref_seq": e.first_seq} for e in s_ends}
        buckets = []
        active_unmatched = None
        matched_end_ids = set()

        for r in s_recs:
            matched = None
            for e in s_ends:
                if seq_in_range(r.seq, e.first_seq, e.last_seq):
                    matched = e
                    break
            if matched is not None:
                active_unmatched = None
                b = end_buckets[id(matched)]
                if id(matched) not in matched_end_ids:
                    matched_end_ids.add(id(matched))
                    buckets.append(b)
                b["recs"].append(r)
            else:
                if (
                    active_unmatched is None
                    or seq_diff_u32(r.seq, active_unmatched["recs"][-1].seq) > INCOMPLETE_WINDOW_GAP_THRESHOLD
                ):
                    active_unmatched = {"end": None, "recs": [], "ref_seq": r.seq}
                    buckets.append(active_unmatched)
                active_unmatched["recs"].append(r)

        # Include data-less @CE1 windows in sequence order relative to existing buckets.
        for e in s_ends:
            if id(e) not in matched_end_ids:
                b = end_buckets[id(e)]
                inserted = False
                for idx, existing in enumerate(buckets):
                    if seq_diff_u32(existing["ref_seq"], b["ref_seq"]) < 0x80000000 and existing["ref_seq"] != b["ref_seq"]:
                        buckets.insert(idx, b)
                        inserted = True
                        break
                if not inserted:
                    buckets.append(b)

        for win_id, b in enumerate(buckets, 1):
            e = b["end"]
            if e is not None:
                e.window = win_id
            for r in b["recs"]:
                r.window = win_id
                if e is not None:
                    r.window_first_seq = e.first_seq
                    r.window_last_seq = e.last_seq
                    r.window_complete = True
                else:
                    r.window_first_seq = None
                    r.window_last_seq = None
                    r.window_complete = False


def decode_lines(lines) -> DecodeResult:
    dec = StreamDecoder()
    for line in lines:
        dec.feed_line(line)
    assign_windows(dec.result)
    return dec.result


def _fmt_float(val: float) -> str:
    if math.isnan(val):
        return ""
    return f"{val:.6g}"


def records_to_rows(records: list) -> list:
    rows = []
    if not records:
        return rows
    prev_key = None
    prev_seq = None
    prev_duty = None
    for r in records:
        cur_key = (r.session, r.window, r.boot_id)
        interval_duty = ""
        if prev_key == cur_key and prev_seq is not None and seq_diff_u32(r.seq, prev_seq) == 1:
            interval_duty = str(prev_duty)
        row = {
            "session": str(r.session),
            "window": str(r.window),
            "window_first_seq": "" if r.window_first_seq is None else str(r.window_first_seq),
            "window_last_seq": "" if r.window_last_seq is None else str(r.window_last_seq),
            "window_complete": "1" if r.window_complete else "0",
            "boot_id": str(r.boot_id),
            "time_us": str(r.time_us),
            "time_s": f"{r.unwrapped_time_us / 1e6:.6f}",
            "seq": str(r.seq),
            "elapsed_us": str(r.elapsed_us),
            "elapsed_ms": f"{r.elapsed_us / 1000.0:.3f}",
            "sample_time_us": str(r.sample_time_us),
            "sample_age_us": "" if r.sample_age_us is None else str(r.sample_age_us),
            "newest_age_us": "" if r.newest_age_us is None else str(r.newest_age_us),
            "pressure_avg": _fmt_float(r.pressure_avg),
            "pressure_ctrl": _fmt_float(r.pressure_ctrl),
            "target_pressure": _fmt_float(r.target_pressure),
            "target_flow": _fmt_float(r.target_flow),
            "filtered_target": _fmt_float(r.filtered_target),
            "target_derivative": _fmt_float(r.target_derivative),
            "requested_power": _fmt_float(r.requested_power),
            "mode": str(r.mode),
            "mode_name": MODE_NAMES.get(r.mode, f"UNKNOWN({r.mode})"),
            "duty": str(r.duty),
            "interval_duty": interval_duty,
            "fired": str(r.fired),
            "skipped": str(r.skipped),
            "busy": str(r.busy),
            "reason": str(r.reason),
            "reason_name": REASON_NAMES.get(r.reason, f"UNKNOWN({r.reason})"),
            "flags": str(r.flags),
            "lost_total": str(r.lost_total),
        }
        for bit, name in FLAG_BITS:
            row[name] = "1" if (r.flags & (1 << bit)) else "0"
        rows.append(row)
        prev_key = cur_key
        prev_seq = r.seq
        prev_duty = r.duty
    return rows


def write_csv(path: str, records: list):
    rows = records_to_rows(records)
    with open(path, "w", newline="", encoding="utf-8") as f:
        writer = csv.DictWriter(f, fieldnames=CSV_COLUMNS)
        writer.writeheader()
        writer.writerows(rows)


def read_csv_rows(path: str) -> list:
    with open(path, "r", newline="", encoding="utf-8") as f:
        return list(csv.DictReader(f))


def _parse_float(s: str) -> float:
    if s is None or s == "":
        return float("nan")
    return float(s)


def nearest_rank_percentile(values: list, pct: float) -> float:
    if not values:
        return 0.0
    ordered = sorted(values)
    idx = max(0, min(len(ordered) - 1, math.ceil(pct * len(ordered) / 100.0) - 1))
    return ordered[idx]


def compute_summary(rows: list, decode_result: DecodeResult = None) -> dict:
    n = len(rows)
    seq_gaps = 0
    elapsed_ms_list = []
    max_lost_total = 0
    max_abs_deriv = 0.0
    have_deriv = False

    longest_nofire_us = 0
    cur_nofire_us = 0

    sample_age_us_list = []
    newest_age_us_list = []

    segments = []
    row_to_seg = []
    cur_seg = None

    reset_events = []

    window_rows = {}
    prev_swb = None
    prev_seq = None

    for i, row in enumerate(rows):
        session = int(row.get("session", "1"))
        window = int(row.get("window", "1"))
        boot = int(row["boot_id"])
        seq = int(row["seq"])
        elapsed_us = int(row["elapsed_us"])
        lost = int(row["lost_total"])
        if lost > max_lost_total:
            max_lost_total = lost

        swb = (session, window, boot)
        window_rows.setdefault((session, window), []).append(i)

        contiguous = False
        if prev_swb == swb and prev_seq is not None:
            diff = seq_diff_u32(seq, prev_seq)
            if diff == 1:
                contiguous = True
            elif 1 < diff < 0x80000000:
                seq_gaps += diff - 1
        prev_swb = swb
        prev_seq = seq

        if elapsed_us > 0:
            elapsed_ms_list.append(elapsed_us / 1000.0)
        # Older CSVs have no age columns; V1 rows leave them empty.
        if row.get("sample_age_valid") == "1" and row.get("sample_age_us") and row.get("newest_age_us"):
            sample_age_us_list.append(int(row["sample_age_us"]))
            newest_age_us_list.append(int(row["newest_age_us"]))

        mode = int(row["mode"])
        mode_name = row["mode_name"]
        p_ctrl = _parse_float(row["pressure_ctrl"])
        p_tgt = _parse_float(row["target_pressure"])
        f_tgt = _parse_float(row["filtered_target"])
        deriv = _parse_float(row["target_derivative"])
        req = _parse_float(row["requested_power"])
        fired = int(row["fired"])
        skipped = int(row["skipped"])
        busy = int(row["busy"])
        is_reset = row.get("reset") == "1"
        is_updated = row.get("updated") == "1"
        counters_valid = row.get("counters_valid", "1") == "1"

        if is_updated and not is_reset and math.isfinite(deriv):
            ad = abs(deriv)
            if not have_deriv or ad > max_abs_deriv:
                max_abs_deriv = ad
                have_deriv = True

        # Row i's fired/skipped/busy and elapsed_us describe interval (i-1 -> i),
        # governed by row i-1's requested_power and mode.
        if contiguous and counters_valid:
            prev_req = _parse_float(rows[i - 1]["requested_power"])
            if math.isfinite(prev_req) and prev_req > 0.0 and fired == 0:
                cur_nofire_us += elapsed_us
                if cur_nofire_us > longest_nofire_us:
                    longest_nofire_us = cur_nofire_us
            else:
                cur_nofire_us = 0
        else:
            cur_nofire_us = 0

        # Mode segments break on session/window/boot change, mode change, or any sequence gap.
        if cur_seg is None or not contiguous or cur_seg["mode"] != mode:
            cur_seg = {
                "session": session,
                "window": window,
                "boot_id": boot,
                "mode": mode,
                "mode_name": mode_name,
                "start_seq": seq,
                "end_seq": seq,
                "count": 0,
                "duration_us": 0,
                "raw_err_sum": 0.0,
                "raw_err_n": 0,
                "filt_err_sum": 0.0,
                "filt_err_n": 0,
                "req_sum": 0.0,
                "req_n": 0,
                "fired": 0,
                "skipped": 0,
                "busy": 0,
            }
            segments.append(cur_seg)

        # Attribute interval (i-1 -> i) to row i-1's segment.
        if contiguous:
            prev_seg = row_to_seg[i - 1]
            prev_seg["duration_us"] += elapsed_us
            if counters_valid:
                prev_seg["fired"] += fired
                prev_seg["skipped"] += skipped
                prev_seg["busy"] += busy

        cur_seg["end_seq"] = seq
        cur_seg["count"] += 1
        if math.isfinite(p_ctrl) and math.isfinite(p_tgt):
            cur_seg["raw_err_sum"] += abs(p_ctrl - p_tgt)
            cur_seg["raw_err_n"] += 1
        if math.isfinite(p_ctrl) and math.isfinite(f_tgt):
            cur_seg["filt_err_sum"] += abs(p_ctrl - f_tgt)
            cur_seg["filt_err_n"] += 1
        if math.isfinite(req):
            cur_seg["req_sum"] += req
            cur_seg["req_n"] += 1
        row_to_seg.append(cur_seg)

        if is_reset:
            prev_p_ctrl = _parse_float(rows[i - 1]["pressure_ctrl"]) if contiguous else None
            following = []
            for j in range(i + 1, min(n, i + 6)):
                j_swb = (
                    int(rows[j].get("session", "1")),
                    int(rows[j].get("window", "1")),
                    int(rows[j]["boot_id"]),
                )
                if j_swb != swb or seq_diff_u32(int(rows[j]["seq"]), int(rows[j - 1]["seq"])) != 1:
                    break
                following.append(
                    {
                        "seq": int(rows[j]["seq"]),
                        "target_pressure": _parse_float(rows[j]["target_pressure"]),
                        "filtered_target": _parse_float(rows[j]["filtered_target"]),
                        "pressure_ctrl": _parse_float(rows[j]["pressure_ctrl"]),
                        "requested_power": _parse_float(rows[j]["requested_power"]),
                    }
                )
            reset_events.append(
                {
                    "session": session,
                    "window": window,
                    "seq": seq,
                    "mode_name": mode_name,
                    "target_pressure": p_tgt,
                    "prev_pressure_ctrl": prev_p_ctrl,
                    "first_filtered_target": f_tgt,
                    "first_requested_power": req,
                    "following": following,
                    "following_truncated": len(following) < 5,
                }
            )

    # Reconstruct per-window report from CSV columns + any data-less @CE1 windows in decode_result.
    end_by_sw = {}
    if decode_result is not None:
        for e in decode_result.window_ends:
            end_by_sw[(e.session, e.window)] = e

    all_sw = sorted(set(window_rows.keys()) | set(end_by_sw.keys()))
    windows_info = []
    for sess, win in all_sw:
        idxs = window_rows.get((sess, win), [])
        end_obj = end_by_sw.get((sess, win))
        if idxs:
            first_got = int(rows[idxs[0]]["seq"])
            last_got = int(rows[idxs[-1]]["seq"])
            internal_gaps = 0
            for k in range(1, len(idxs)):
                d = seq_diff_u32(int(rows[idxs[k]]["seq"]), int(rows[idxs[k - 1]]["seq"]))
                if 1 < d < 0x80000000:
                    internal_gaps += d - 1

            wf_str = rows[idxs[0]].get("window_first_seq", "")
            wl_str = rows[idxs[0]].get("window_last_seq", "")
            wc_str = rows[idxs[0]].get("window_complete", "")
            if end_obj is not None:
                wf, wl, complete = end_obj.first_seq, end_obj.last_seq, True
            elif wc_str == "1" and wf_str != "" and wl_str != "":
                wf, wl, complete = int(wf_str), int(wl_str), True
            else:
                wf, wl, complete = None, None, False

            if complete:
                hm = seq_diff_u32(first_got, wf)
                tm = seq_diff_u32(wl, last_got)
                head_missing = hm if hm < 0x80000000 else 0
                tail_missing = tm if tm < 0x80000000 else 0
                all_missing = 0
            else:
                head_missing = None
                tail_missing = None
                all_missing = 0

            windows_info.append(
                {
                    "session": sess,
                    "window": win,
                    "count": len(idxs),
                    "first_seq": first_got,
                    "last_seq": last_got,
                    "window_first_seq": wf,
                    "window_last_seq": wl,
                    "internal_gaps": internal_gaps,
                    "head_missing": head_missing,
                    "tail_missing": tail_missing,
                    "all_missing": all_missing,
                    "complete": complete,
                }
            )
        elif end_obj is not None:
            # Data-less @CE1 window: all expected records were lost.
            expected = seq_diff_u32(end_obj.last_seq, end_obj.first_seq) + 1
            windows_info.append(
                {
                    "session": sess,
                    "window": win,
                    "count": 0,
                    "first_seq": end_obj.first_seq,
                    "last_seq": end_obj.last_seq,
                    "window_first_seq": end_obj.first_seq,
                    "window_last_seq": end_obj.last_seq,
                    "internal_gaps": 0,
                    "head_missing": expected,
                    "tail_missing": 0,
                    "all_missing": expected,
                    "complete": True,
                }
            )

    sink_drop = None
    crc_errors = None
    ring_high_water = None
    http_lost_events = None
    if decode_result is not None:
        crc_errors = decode_result.crc_errors
        http_lost_events = decode_result.http_lost_events
        if decode_result.window_ends:
            sink_drop = max(e.sink_drop_total for e in decode_result.window_ends)
            ring_high_water = max(e.ring_high_water for e in decode_result.window_ends)
            max_lost_total = max(max_lost_total, max(e.lost_total for e in decode_result.window_ends))

    return {
        "records": n,
        "seq_gaps": seq_gaps,
        "crc_errors": crc_errors,
        "lost_total": max_lost_total,
        "sink_drop": sink_drop,
        "ring_high_water": ring_high_water,
        "http_lost_events": http_lost_events,
        "windows": windows_info,
        "p50_ms": nearest_rank_percentile(elapsed_ms_list, 50.0),
        "p99_ms": nearest_rank_percentile(elapsed_ms_list, 99.0),
        "max_ms": max(elapsed_ms_list) if elapsed_ms_list else 0.0,
        "segments": segments,
        "longest_nofire_ms": longest_nofire_us / 1000.0,
        "max_abs_target_derivative": max_abs_deriv if have_deriv else float("nan"),
        "reset_events": reset_events,
        "sample_age": _percentiles_us(sample_age_us_list),
        "newest_age": _percentiles_us(newest_age_us_list),
    }


def _percentiles_us(values: list) -> dict:
    if not values:
        return None
    return {
        "n": len(values),
        "p50_ms": nearest_rank_percentile(values, 50.0) / 1000.0,
        "p99_ms": nearest_rank_percentile(values, 99.0) / 1000.0,
        "max_ms": max(values) / 1000.0,
    }


def format_summary(s: dict) -> str:
    lines = []
    lines.append("=== Control Log Summary ===")
    lines.append(f"Records:        {s['records']}")
    lines.append(f"Seq gaps:       {s['seq_gaps']}")
    lines.append(f"CRC errors:     {s['crc_errors'] if s['crc_errors'] is not None else 'N/A'}")
    lines.append(f"Ring lostTotal: {s['lost_total']}")
    lines.append(f"Sink drops:     {s['sink_drop'] if s['sink_drop'] is not None else 'N/A'}")
    if s["http_lost_events"] is not None:
        lines.append(f"HTTP lost:      {s['http_lost_events']}")
    else:
        lines.append("HTTP lost:      N/A (HTTP loss events require decoding the raw log)")
    if s["ring_high_water"] is not None:
        lines.append(f"Ring highWater: {s['ring_high_water']}")
    lines.append(
        f"Cycle interval: P50={s['p50_ms']:.3f} ms  P99={s['p99_ms']:.3f} ms  Max={s['max_ms']:.3f} ms"
    )
    deriv = s["max_abs_target_derivative"]
    deriv_str = f"{deriv:.3f} bar/s" if math.isfinite(deriv) else "N/A"
    lines.append(f"Max |targetDerivative| (excl. reset): {deriv_str}")
    lines.append(f"Longest non-firing (req > 0):         {s['longest_nofire_ms']:.1f} ms")
    for key, label in (("sample_age", "Sample age (window mean):"), ("newest_age", "Sample age (newest):     ")):
        a = s.get(key)
        if a is None:
            lines.append(f"{label} N/A (needs @C2 records)")
        else:
            lines.append(
                f"{label} P50={a['p50_ms']:.3f} ms  P99={a['p99_ms']:.3f} ms  Max={a['max_ms']:.3f} ms  (n={a['n']})"
            )

    if s["windows"]:
        lines.append("")
        lines.append("Windows:")
        for w in s["windows"]:
            if w["count"] == 0:
                lines.append(
                    f"  S{w['session']}W{w['window']} n=0 seq={w['first_seq']}..{w['last_seq']}"
                    f" all_missing={w['all_missing']} [complete (no data records)]"
                )
            else:
                status = "complete" if w["complete"] else "incomplete (no @CE1)"
                hm = str(w["head_missing"]) if w["head_missing"] is not None else "N/A"
                tm = str(w["tail_missing"]) if w["tail_missing"] is not None else "N/A"
                lines.append(
                    f"  S{w['session']}W{w['window']} n={w['count']} seq={w['first_seq']}..{w['last_seq']}"
                    f" gaps={w['internal_gaps']} head_missing={hm} tail_missing={tm} [{status}]"
                )

    if s["segments"]:
        lines.append("")
        lines.append("Mode segments:")
        lines.append(
            f"  {'#':>2} {'Mode':<8} {'N':>5} {'Dur(s)':>7} {'RawMAE':>7} {'FiltMAE':>7} {'AvgReq%':>8} {'Fire%':>7} {'F/S/B':>13}"
        )
        for idx, seg in enumerate(s["segments"], 1):
            raw_mae = seg["raw_err_sum"] / seg["raw_err_n"] if seg["raw_err_n"] else float("nan")
            filt_mae = seg["filt_err_sum"] / seg["filt_err_n"] if seg["filt_err_n"] else float("nan")
            avg_req = seg["req_sum"] / seg["req_n"] if seg["req_n"] else float("nan")
            denom = seg["fired"] + seg["skipped"]
            fire_pct = f"{100.0 * seg['fired'] / denom:6.1f}%" if denom > 0 else "    N/A"
            fsb = f"{seg['fired']}/{seg['skipped']}/{seg['busy']}"
            lines.append(
                f"  {idx:>2} {seg['mode_name']:<8} {seg['count']:>5} {seg['duration_us']/1e6:>7.2f}"
                f" {raw_mae:>7.3f} {filt_mae:>7.3f} {avg_req:>8.2f} {fire_pct:>7} {fsb:>13}"
            )

    if s["reset_events"]:
        lines.append("")
        lines.append("RESET events:")
        for ev in s["reset_events"]:
            prev_str = (
                f"{ev['prev_pressure_ctrl']:.3f}"
                if ev["prev_pressure_ctrl"] is not None and math.isfinite(ev["prev_pressure_ctrl"])
                else "unavailable"
            )
            lines.append(
                f"  S{ev['session']}W{ev['window']} seq={ev['seq']} mode={ev['mode_name']}"
                f" tgtP={ev['target_pressure']:.2f} prev_pCtrl={prev_str}"
                f" first_filtTgt={ev['first_filtered_target']:.3f} first_req={ev['first_requested_power']:.2f}"
            )
            for f in ev["following"]:
                lines.append(
                    f"    +seq={f['seq']} filtTgt={f['filtered_target']:.3f}"
                    f" pCtrl={f['pressure_ctrl']:.3f} req={f['requested_power']:.2f}"
                )
            if ev["following_truncated"]:
                lines.append(f"    (only {len(ev['following'])} contiguous cycles after reset)")
    return "\n".join(lines)


def http_get(url: str, timeout: float = 10.0):
    with urllib.request.urlopen(url, timeout=timeout) as r:
        return r.read(), r.headers


class LogFollower:
    def __init__(self, host: str, getter=http_get):
        self.host = host
        self.getter = getter
        self.pos = None
        self.partial = ""

    def seek_live(self):
        """Advance cursor to the live tail of /api/controller-log, discarding buffered backlog."""
        while True:
            url = f"http://{self.host}/api/controller-log" + (f"?from={self.pos}" if self.pos is not None else "")
            body, headers = self.getter(url, timeout=10.0)
            self.pos = int(headers.get("X-Log-Next", "0"))
            self.partial = ""
            if len(body) < LOG_MAX_RESPONSE:
                return self.pos

    def poll_once(self):
        url = f"http://{self.host}/api/controller-log" + (f"?from={self.pos}" if self.pos is not None else "")
        body, headers = self.getter(url, timeout=10.0)
        events = []
        lost_hdr = headers.get("X-Log-Lost") == "1"
        next_pos = int(headers.get("X-Log-Next", "0"))
        discontinuity = False

        if self.pos is not None:
            if lost_hdr:
                events.append("[log lines lost: poll too slow]")
                discontinuity = True
            elif next_pos < self.pos or (next_pos - self.pos) != len(body):
                events.append(f"[cursor reset: from={self.pos} next={next_pos} len={len(body)}]")
                discontinuity = True

        self.pos = next_pos
        if discontinuity:
            self.partial = ""

        text = self.partial + body.decode("utf-8", errors="replace")
        lines = text.split("\n")
        self.partial = lines.pop()
        return events, lines, len(body) >= LOG_MAX_RESPONSE


def _end_started_after_follow(end_obj: WindowEnd, first_seen_data) -> bool:
    if first_seen_data is None:
        return False
    first_sess, first_seq = first_seen_data
    if end_obj.session > first_sess:
        return True
    if end_obj.session == first_sess:
        return seq_diff_u32(end_obj.first_seq, first_seq) < 0x80000000
    return False


def cmd_follow(args, getter=http_get) -> int:
    follower = LogFollower(args.host, getter=getter)
    decoder = StreamDecoder()
    end_time = time.monotonic() + args.minutes * 60.0 if args.minutes else None
    raw_file = open(args.raw, "a", encoding="utf-8", buffering=1) if args.raw else None
    first_seen_data = None
    live_ready = getattr(args, "from_start", False)

    try:
        while end_time is None or time.monotonic() < end_time:
            try:
                if not live_ready:
                    follower.seek_live()
                    live_ready = True
                events, lines, full_chunk = follower.poll_once()
                stamp = time.strftime("%H:%M:%S")
                for ev in events:
                    decoder.result.http_lost_events += 1
                    msg = f"{stamp} {ev}"
                    if raw_file:
                        raw_file.write(msg + "\n")
                    else:
                        print(msg)
                stop_now = False
                for line in lines:
                    if raw_file:
                        raw_file.write(f"{stamp} {line}\n")
                    if stop_now:
                        continue
                    prev_len = len(decoder.result.records)
                    kind = decoder.feed_line(line)
                    if kind == "data" and first_seen_data is None and len(decoder.result.records) > prev_len:
                        first_rec = decoder.result.records[prev_len]
                        first_seen_data = (first_rec.session, first_rec.seq)
                    elif kind == "end" and args.until_end and decoder.last_end is not None:
                        if _end_started_after_follow(decoder.last_end, first_seen_data):
                            stop_now = True
                if stop_now:
                    break
                if full_chunk:
                    continue
            except (urllib.error.URLError, OSError) as e:
                msg = f"{time.strftime('%H:%M:%S')} [display unreachable: {e}]"
                if raw_file:
                    raw_file.write(msg + "\n")
                else:
                    print(msg, file=sys.stderr)
                time.sleep(max(args.poll, 1.0))
                continue
            time.sleep(args.poll)
    except KeyboardInterrupt:
        pass
    finally:
        if raw_file:
            raw_file.close()

    assign_windows(decoder.result)
    if args.csv:
        write_csv(args.csv, decoder.result.records)
    rows = records_to_rows(decoder.result.records)
    summary = compute_summary(rows, decode_result=decoder.result)
    print(format_summary(summary))
    return 0


def cmd_decode(args) -> int:
    with open(args.raw, "r", encoding="utf-8", errors="replace") as f:
        result = decode_lines(f)
    write_csv(args.csv, result.records)
    rows = records_to_rows(result.records)
    summary = compute_summary(rows, decode_result=result)
    print(format_summary(summary))
    return 0


def cmd_summary(args) -> int:
    rows = read_csv_rows(args.csv)
    summary = compute_summary(rows)
    print(format_summary(summary))
    return 0


def build_parser() -> argparse.ArgumentParser:
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest="cmd", required=True)

    fp = sub.add_parser("follow", help="Poll /api/controller-log, save raw log and CSV, print summary")
    fp.add_argument("host", help="Display hostname or IP")
    fp.add_argument("--raw", required=True, help="Output raw log file")
    fp.add_argument("--csv", required=True, help="Output decoded CSV file")
    fp.add_argument("--poll", type=float, default=0.5, help="Poll interval in seconds (default 0.5)")
    fp.add_argument("--minutes", type=float, default=0.0, help="Stop after N minutes (0 = until Ctrl+C)")
    fp.add_argument("--until-end", action="store_true", help="Stop after a window started during this run ends (@CE1)")
    fp.add_argument("--from-start", action="store_true", help="Read existing buffered backlog instead of seeking to live tail")

    dp = sub.add_parser("decode", help="Decode raw log file into CSV and print summary")
    dp.add_argument("raw", help="Input raw log file")
    dp.add_argument("--csv", required=True, help="Output decoded CSV file")

    sp = sub.add_parser("summary", help="Print summary from decoded CSV")
    sp.add_argument("csv", help="Input decoded CSV file")
    return p


def main(argv=None) -> int:
    args = build_parser().parse_args(argv)
    if args.cmd == "follow":
        return cmd_follow(args)
    if args.cmd == "decode":
        return cmd_decode(args)
    return cmd_summary(args)


if __name__ == "__main__":
    sys.exit(main())
