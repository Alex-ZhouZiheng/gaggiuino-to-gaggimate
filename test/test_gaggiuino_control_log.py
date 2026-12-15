import base64
import contextlib
import io
import re
import tempfile
import types
import unittest
import zlib
from pathlib import Path
from unittest.mock import patch

from scripts import gaggiuino_control_log as cl


def _load_golden_frames():
    hdr = Path(__file__).resolve().parent / "test_gaggiuino_control_log" / "golden_frames.h"
    text = hdr.read_text(encoding="utf-8")
    m_c1 = re.search(r'kGoldenC1\s*=\s*"([^"]+)"', text)
    m_c2 = re.search(r'kGoldenC2\s*=\s*"([^"]+)"', text)
    m_ce1 = re.search(r'kGoldenCE1\s*=\s*"([^"]+)"', text)
    if not m_c1 or not m_c2 or not m_ce1:
        raise RuntimeError(f"Could not parse golden frames from {hdr}")
    return m_c1.group(1), m_c2.group(1), m_ce1.group(1)


GOLDEN_C1, GOLDEN_C2, GOLDEN_CE1 = _load_golden_frames()


def build_c1_frame(records, boot_id=1, lost_total=0, version=1, corrupt_crc=False):
    hdr = cl.DATA_HDR_STRUCT.pack(version, len(records), 0, boot_id, lost_total)
    body = hdr + b"".join(cl.RECORD_STRUCT.pack(*r) for r in records)
    crc = zlib.crc32(body) & 0xFFFFFFFF
    if corrupt_crc:
        crc ^= 0x1
    frame = body + cl.CRC_STRUCT.pack(crc)
    return "@C1 " + base64.b64encode(frame).decode("ascii")


def build_c2_frame(records, boot_id=1, lost_total=0):
    """records: make_rec() tuples extended with (sample_age_us, newest_age_us)."""
    hdr = cl.DATA_HDR_STRUCT.pack(2, len(records), 0, boot_id, lost_total)
    body = hdr + b"".join(cl.RECORD_V2_STRUCT.pack(*r) for r in records)
    frame = body + cl.CRC_STRUCT.pack(zlib.crc32(body) & 0xFFFFFFFF)
    return "@C2 " + base64.b64encode(frame).decode("ascii")


FLAG_SAMPLE_AGE_VALID = 1 << 15


def make_rec_v2(seq, sample_age_us, newest_age_us, age_valid=True, **kw):
    rec = list(make_rec(seq, **kw))
    if age_valid:
        rec[17] |= FLAG_SAMPLE_AGE_VALID
    return tuple(rec) + (sample_age_us, newest_age_us)


def build_ce1_frame(boot_id, first_seq, last_seq, lost_total=0, sink_drop=0, high_water=0):
    body = cl.END_BODY_STRUCT.pack(1, 0, 0, boot_id, first_seq, last_seq, lost_total, sink_drop, high_water)
    crc = zlib.crc32(body) & 0xFFFFFFFF
    frame = body + cl.CRC_STRUCT.pack(crc)
    return "@CE1 " + base64.b64encode(frame).decode("ascii")


FLAG_RESET = 1 << 2
FLAG_UPDATED = 1 << 4
FLAG_COUNTERS_VALID = 1 << 11


def make_rec(
    seq,
    time_us=0,
    elapsed_us=17000,
    sample_time_us=17000,
    p_avg=3.0,
    p_ctrl=3.0,
    tgt_p=6.0,
    tgt_f=0.0,
    filt_t=5.0,
    deriv=2.0,
    req=30.0,
    mode=1,
    duty=30,
    fired=2,
    skipped=3,
    busy=0,
    reason=0,
    flags=FLAG_UPDATED | FLAG_COUNTERS_VALID | 0x0003,
):
    return (
        time_us & 0xFFFFFFFF,
        seq & 0xFFFFFFFF,
        elapsed_us,
        sample_time_us,
        p_avg,
        p_ctrl,
        tgt_p,
        tgt_f,
        filt_t,
        deriv,
        req,
        mode,
        duty,
        fired,
        skipped,
        busy,
        reason,
        flags,
    )


class DecodeTest(unittest.TestCase):
    def test_golden_c2_vector_shared_with_cpp_header(self):
        res = cl.decode_lines([GOLDEN_C2, GOLDEN_CE1])
        self.assertEqual((res.crc_errors, res.base64_errors, res.length_errors, res.version_errors), (0, 0, 0, 0))
        self.assertEqual(len(res.records), 1)
        r = res.records[0]
        self.assertEqual((r.boot_id, r.lost_total, r.seq, r.time_us), (7, 2, 42, 0x12345678))
        self.assertEqual(r.pressure_avg, 3.25)
        self.assertEqual(r.flags, 0x9F33)
        self.assertEqual((r.sample_age_us, r.newest_age_us), (9500, 1200))
        row = cl.records_to_rows(res.records)[0]
        self.assertEqual((row["sample_age_us"], row["newest_age_us"], row["sample_age_valid"]), ("9500", "1200", "1"))

    def test_c1_records_have_empty_age_columns(self):
        res = cl.decode_lines([GOLDEN_C1])
        self.assertIsNone(res.records[0].sample_age_us)
        row = cl.records_to_rows(res.records)[0]
        self.assertEqual((row["sample_age_us"], row["newest_age_us"], row["sample_age_valid"]), ("", "", "0"))

    def test_c2_version_and_length_checked(self):
        good = build_c2_frame([make_rec_v2(1, 9000, 1000)])
        raw = base64.b64decode(good[4:])
        body = bytes([1]) + raw[1:-4]  # claims version 1 inside a @C2 frame
        bad_version = "@C2 " + base64.b64encode(body + cl.CRC_STRUCT.pack(zlib.crc32(body) & 0xFFFFFFFF)).decode()
        # A V1-sized body in a @C2 frame has the wrong length.
        v1_as_c2 = "@C2 " + build_c1_frame([make_rec(2)], version=2)[4:]
        res = cl.decode_lines([bad_version, v1_as_c2, good])
        self.assertEqual(res.version_errors, 1)
        self.assertEqual(res.length_errors, 1)
        self.assertEqual([r.seq for r in res.records], [1])

    def test_sample_age_summary(self):
        recs = [make_rec_v2(i, 9000 + 100 * i, 500 + 10 * i, time_us=i * 20000) for i in range(1, 101)]
        recs.append(make_rec_v2(101, 60000, 60000, age_valid=False, time_us=101 * 20000))
        lines = [build_c2_frame(recs[i:i + 8]) for i in range(0, len(recs), 8)]
        res = cl.decode_lines(lines)
        s = cl.compute_summary(cl.records_to_rows(res.records), res)
        self.assertEqual(s["sample_age"]["n"], 100)
        self.assertAlmostEqual(s["sample_age"]["p50_ms"], 14.0)
        self.assertAlmostEqual(s["sample_age"]["p99_ms"], 18.9)
        self.assertAlmostEqual(s["sample_age"]["max_ms"], 19.0)
        self.assertAlmostEqual(s["newest_age"]["max_ms"], 1.5)
        self.assertIn("Sample age (window mean): P50=14.000 ms", cl.format_summary(s))

    def test_summary_of_csv_without_age_columns(self):
        res = cl.decode_lines([GOLDEN_C1, GOLDEN_CE1])
        rows = cl.records_to_rows(res.records)
        for row in rows:
            for key in ("sample_age_us", "newest_age_us", "sample_age_valid"):
                del row[key]
        s = cl.compute_summary(rows, res)
        self.assertIsNone(s["sample_age"])
        self.assertIn("N/A (needs @C2 records)", cl.format_summary(s))

    def test_golden_vectors_shared_with_cpp_header(self):
        res = cl.decode_lines([GOLDEN_C1, GOLDEN_CE1])
        self.assertEqual(res.crc_errors, 0)
        self.assertEqual(res.base64_errors, 0)
        self.assertEqual(res.length_errors, 0)
        self.assertEqual(len(res.records), 1)
        r = res.records[0]
        self.assertEqual(r.session, 1)
        self.assertEqual(r.window, 1)
        self.assertEqual(r.boot_id, 7)
        self.assertEqual(r.lost_total, 2)
        self.assertEqual(r.time_us, 0x12345678)
        self.assertEqual(r.seq, 42)
        self.assertEqual(r.elapsed_us, 17000)
        self.assertEqual(r.sample_time_us, 16850)
        self.assertEqual(r.pressure_avg, 3.25)
        self.assertEqual(r.pressure_ctrl, 3.125)
        self.assertEqual(r.target_pressure, 6.5)
        self.assertEqual(r.target_flow, 2.25)
        self.assertEqual(r.filtered_target, 4.75)
        self.assertEqual(r.target_derivative, -1.5)
        self.assertEqual(r.requested_power, 37.5)
        self.assertEqual(r.mode, 1)
        self.assertEqual(r.duty, 37)
        self.assertEqual(r.fired, 2)
        self.assertEqual(r.skipped, 3)
        self.assertEqual(r.busy, 1)
        self.assertEqual(r.reason, 0)
        self.assertEqual(r.flags, 0x1F33)

        self.assertEqual(len(res.window_ends), 1)
        e = res.window_ends[0]
        self.assertEqual(e.boot_id, 7)
        self.assertEqual(e.first_seq, 10)
        self.assertEqual(e.last_seq, 42)
        self.assertEqual(e.lost_total, 2)
        self.assertEqual(e.sink_drop_total, 1)
        self.assertEqual(e.ring_high_water, 128)

    def test_crc_base64_length_errors(self):
        bad_crc = build_c1_frame([make_rec(1)], corrupt_crc=True)
        bad_b64 = "@C1 !!!not_base64!!!"
        short_raw = base64.b64encode(b"\x01\x01\x00\x00").decode("ascii")
        bad_len = f"@C1 {short_raw}"
        res = cl.decode_lines([bad_crc, bad_b64, bad_len])
        self.assertEqual(len(res.records), 0)
        self.assertEqual(res.crc_errors, 1)
        self.assertEqual(res.base64_errors, 1)
        self.assertEqual(res.length_errors, 1)

    def test_timestamp_prefix_and_dedup(self):
        lines = [
            "12:34:56 I (1000) PSM: normal log line",
            f"12:34:56 {GOLDEN_C1}",
            f"12:34:57 {GOLDEN_C1}",
            f"12:34:58 {GOLDEN_CE1}",
            f"12:34:58 {GOLDEN_CE1}",
        ]
        res = cl.decode_lines(lines)
        self.assertEqual(len(res.records), 1)
        self.assertEqual(len(res.window_ends), 1)
        self.assertEqual(res.duplicates, 2)

    def test_cold_boot_same_boot_id_starts_new_session(self):
        # Cold power cycle resets diag().boots back to 1 and seq back to 1 with new timestamps.
        f1 = build_c1_frame([make_rec(1, time_us=1000000), make_rec(2, time_us=1017000)], boot_id=1)
        f2 = build_c1_frame([make_rec(1, time_us=500000), make_rec(2, time_us=517000)], boot_id=1)
        res = cl.decode_lines([f1, f2])
        self.assertEqual(res.duplicates, 0)
        self.assertEqual(len(res.records), 4)
        self.assertEqual([r.session for r in res.records], [1, 1, 2, 2])

    def test_seq_wrap_and_gap_and_interval_duty(self):
        # Sequences: 0xFFFFFFFE, 0xFFFFFFFF, 0x00000000 (contiguous wrap), then jump to 0x00000003 (gap of 2).
        recs = [
            make_rec(0xFFFFFFFE, time_us=0, duty=10),
            make_rec(0xFFFFFFFF, time_us=17000, duty=20),
            make_rec(0x00000000, time_us=34000, duty=30),
            make_rec(0x00000003, time_us=85000, duty=40),
        ]
        frame = build_c1_frame(recs, boot_id=5)
        res = cl.decode_lines([frame])
        rows = cl.records_to_rows(res.records)
        self.assertEqual([r["interval_duty"] for r in rows], ["", "10", "20", ""])

        summary = cl.compute_summary(rows, decode_result=res)
        self.assertEqual(summary["records"], 4)
        self.assertEqual(summary["seq_gaps"], 2)

    def test_long_idle_40min_and_2hours_same_session_and_seq_regression(self):
        # Same boot_id=3:
        #   Shot 1: t=10s, seq=600
        #   Idle 40 min (+2400s): 60 Hz -> +144000 cycles -> seq=144600, t=2410s
        #   Idle 2 hours (+7200s): 60 Hz -> +432000 cycles -> seq=576600, t=9610s (crosses 2^32 us rollover!)
        #   Cold reboot: seq regresses to 10 -> MUST start session 2.
        t0 = 10_000_000
        t1 = t0 + 2400_000_000          # +40 min
        t2 = t1 + 7200_000_000          # +2 hours (total +9600 s > 2 * 4294.97 s)
        recs_s1 = [
            make_rec(600, time_us=t0),
            make_rec(600 + 144_000, time_us=t1),
            make_rec(600 + 144_000 + 432_000, time_us=t2),
        ]
        recs_s2 = [make_rec(10, time_us=500_000)]
        res = cl.decode_lines([
            build_c1_frame(recs_s1, boot_id=3),
            build_c1_frame(recs_s2, boot_id=3),
        ])
        self.assertEqual([r.session for r in res.records], [1, 1, 1, 2])
        rows = cl.records_to_rows(res.records)
        self.assertAlmostEqual(float(rows[0]["time_s"]), 0.0, places=3)
        self.assertAlmostEqual(float(rows[1]["time_s"]), 2400.0, places=3)
        self.assertAlmostEqual(float(rows[2]["time_s"]), 9600.0, places=3)
        self.assertAlmostEqual(float(rows[3]["time_s"]), 0.0, places=3)

    def test_window_assignment_by_seq_range_missing_ce1_and_dataless_ce1(self):
        # Shot 1 (seq 10..12) loses BOTH @CE1 frames -> incomplete window 1.
        # Idle gap > 64 -> Shot 2 (seq 100..102) has @CE1(100, 102) -> complete window 2 (not merged into Shot 1).
        # Shot 3 has ONLY @CE1(500, 509) with zero data records -> window 3 reported as all_missing=10.
        lines = [
            "12:00:00 [log lines lost: poll too slow]",
            build_c1_frame([make_rec(10, time_us=100000), make_rec(11, time_us=117000), make_rec(12, time_us=134000)], boot_id=2),
            build_c1_frame([make_rec(100, time_us=2000000), make_rec(101, time_us=2017000)], boot_id=2),
            build_ce1_frame(boot_id=2, first_seq=100, last_seq=102, lost_total=1, sink_drop=2, high_water=33),
            build_ce1_frame(boot_id=2, first_seq=500, last_seq=509, lost_total=1, sink_drop=5, high_water=40),
        ]
        res = cl.decode_lines(lines)
        rows = cl.records_to_rows(res.records)
        s = cl.compute_summary(rows, decode_result=res)
        self.assertEqual(s["seq_gaps"], 0)
        self.assertEqual(s["http_lost_events"], 1)
        self.assertEqual(len(s["windows"]), 3)

        w1, w2, w3 = s["windows"]
        self.assertFalse(w1["complete"])
        self.assertEqual(w1["count"], 3)
        self.assertIsNone(w1["head_missing"])
        self.assertIsNone(w1["tail_missing"])

        self.assertTrue(w2["complete"])
        self.assertEqual(w2["count"], 2)
        self.assertEqual(w2["head_missing"], 0)
        self.assertEqual(w2["tail_missing"], 1)

        self.assertTrue(w3["complete"])
        self.assertEqual(w3["count"], 0)
        self.assertEqual(w3["all_missing"], 10)
        self.assertIn("all_missing=10", cl.format_summary(s))

    def test_csv_preserves_window_completeness_and_summary_matches_decode(self):
        lines = [
            build_c1_frame([make_rec(12, time_us=100000), make_rec(13, time_us=117000)], boot_id=2),
            build_ce1_frame(boot_id=2, first_seq=10, last_seq=15, lost_total=1, sink_drop=2, high_water=33),
            build_c1_frame([make_rec(200, time_us=5000000), make_rec(201, time_us=5017000)], boot_id=2),
        ]
        res = cl.decode_lines(lines)
        rows_mem = cl.records_to_rows(res.records)
        s_decode = cl.compute_summary(rows_mem, decode_result=res)

        with tempfile.TemporaryDirectory() as td:
            csv_path = str(Path(td) / "out.csv")
            cl.write_csv(csv_path, res.records)
            rows_csv = cl.read_csv_rows(csv_path)

        # Verify CSV columns directly.
        self.assertEqual(rows_csv[0]["window_first_seq"], "10")
        self.assertEqual(rows_csv[0]["window_last_seq"], "15")
        self.assertEqual(rows_csv[0]["window_complete"], "1")
        self.assertEqual(rows_csv[2]["window_first_seq"], "")
        self.assertEqual(rows_csv[2]["window_last_seq"], "")
        self.assertEqual(rows_csv[2]["window_complete"], "0")

        s_csv = cl.compute_summary(rows_csv)
        for key in ("records", "seq_gaps", "p50_ms", "p99_ms", "max_ms", "longest_nofire_ms", "windows"):
            self.assertEqual(s_csv[key], s_decode[key])
        self.assertIn("HTTP loss events require decoding the raw log", cl.format_summary(s_csv))


class FollowerTest(unittest.TestCase):
    def test_split_line_x_log_lost_and_full_chunk(self):
        half1 = GOLDEN_C1[:25].encode("ascii")
        half2 = (GOLDEN_C1[25:] + "\n" + GOLDEN_CE1 + "\n").encode("ascii")
        chunks = [
            (half1, {"X-Log-Next": str(len(half1)), "X-Log-Lost": "0"}),
            (half2, {"X-Log-Next": str(len(half1) + len(half2)), "X-Log-Lost": "0"}),
            (b"truncated", {"X-Log-Next": "99999", "X-Log-Lost": "1"}),
            (b"x" * cl.LOG_MAX_RESPONSE, {"X-Log-Next": str(99999 + cl.LOG_MAX_RESPONSE), "X-Log-Lost": "0"}),
        ]
        urls = []

        def fake_get(url, timeout=10.0):
            urls.append(url)
            return chunks.pop(0)

        follower = cl.LogFollower("screen.local", getter=fake_get)

        ev1, lines1, full1 = follower.poll_once()
        self.assertEqual(ev1, [])
        self.assertEqual(lines1, [])
        self.assertFalse(full1)

        ev2, lines2, full2 = follower.poll_once()
        self.assertEqual(ev2, [])
        self.assertEqual(lines2, [GOLDEN_C1, GOLDEN_CE1])
        self.assertFalse(full2)
        self.assertIn(f"from={len(half1)}", urls[1])

        ev3, lines3, full3 = follower.poll_once()
        self.assertEqual(len(ev3), 1)
        self.assertIn("log lines lost", ev3[0])
        self.assertEqual(lines3, [])
        self.assertFalse(full3)

        ev4, lines4, full4 = follower.poll_once()
        self.assertEqual(ev4, [])
        self.assertTrue(full4)

    def test_until_end_ignores_prior_window_tail_and_stops_before_next_window_in_same_response(self):
        # Start follow during the 2s tail of a prior window (first_seq=10, last_seq=50):
        #   - Response 0 (seek_live): old backlog discarded.
        #   - Response 1 (live): tail @C1(seq=48,49,50) + @CE1(first_seq=10, last_seq=50).
        #     first_seen_data=(1,48), but @CE1.first_seq=10 < 48 -> MUST NOT stop!
        #   - Response 2 (live): new window @C1(seq=200,201) + @CE1(200,201) + next window @C1(seq=300)
        #     all in the SAME HTTP response!
        #     @CE1(200,201) has first_seq=200 >= 48 -> MUST stop; seq=300 stays in raw log but NOT in CSV/summary!
        old_tail_data = build_c1_frame([make_rec(48, time_us=800000), make_rec(49, time_us=817000), make_rec(50, time_us=834000)], boot_id=1)
        old_tail_end = build_ce1_frame(boot_id=1, first_seq=10, last_seq=50)
        new_data = build_c1_frame([make_rec(200, time_us=3400000), make_rec(201, time_us=3417000)], boot_id=1)
        new_end = build_ce1_frame(boot_id=1, first_seq=200, last_seq=201)
        next_win_data = build_c1_frame([make_rec(300, time_us=5100000)], boot_id=1)

        resp1 = (old_tail_data + "\n" + old_tail_end + "\n").encode("ascii")
        resp2 = (new_data + "\n" + new_end + "\n" + next_win_data + "\n").encode("ascii")
        responses = [
            (b"old backlog\n", {"X-Log-Next": "500", "X-Log-Lost": "0"}),
            (resp1, {"X-Log-Next": str(500 + len(resp1)), "X-Log-Lost": "0"}),
            (resp2, {"X-Log-Next": str(500 + len(resp1) + len(resp2)), "X-Log-Lost": "0"}),
        ]

        def fake_get(url, timeout=10.0):
            return responses.pop(0)

        with tempfile.TemporaryDirectory() as td:
            raw_path = Path(td) / "live.log"
            csv_path = Path(td) / "live.csv"
            args = types.SimpleNamespace(
                host="screen.local",
                raw=str(raw_path),
                csv=str(csv_path),
                poll=0.0,
                minutes=0.0,
                until_end=True,
                from_start=False,
            )
            with patch.object(cl.time, "sleep"), contextlib.redirect_stdout(io.StringIO()):
                rc = cl.cmd_follow(args, getter=fake_get)
            self.assertEqual(rc, 0)
            self.assertEqual(len(responses), 0)
            rows = cl.read_csv_rows(str(csv_path))
            self.assertEqual([int(r["seq"]) for r in rows], [48, 49, 50, 200, 201])
            # seq=300 was written to raw log, but NOT included in CSV.
            self.assertIn(next_win_data, raw_path.read_text(encoding="utf-8"))


class SummaryTest(unittest.TestCase):
    def test_interval_alignment_ratios_nofire_and_reset(self):
        # Interval alignment derivation:
        # Row n's (fired, skipped, busy, elapsed_us) describes interval (n-1 -> n), governed by row n-1's
        # requested_power and mode (only when contiguous in same session/window and row n has counters_valid=1).
        #
        #   seq 1: POWER,    p_ctrl=10.5, req=0.0,  elapsed=0,     fired=0, skipped=0
        #   seq 2: PRESSURE, p_ctrl=10.4, req=0.0,  elapsed=17000, fired=0, skipped=0 (interval 1->2: POWER, req=0)
        #          RESET=1, tgt=1.1, filt=1.1, deriv=99.0 (excluded by reset)
        #   seq 3: PRESSURE, p_ctrl=1.3,  req=20.0, elapsed=17000, fired=0, skipped=2 (interval 2->3: PRESSURE, prev_req=0 -> NOT nofire)
        #          deriv=4.5
        #   seq 4: PRESSURE, p_ctrl=1.0,  req=20.0, elapsed=20000, fired=0, skipped=2 (interval 3->4: PRESSURE, prev_req=20 > 0, fired=0 -> nofire += 20ms)
        #          deriv=-6.0
        #   seq 5: PRESSURE, p_ctrl=1.1,  req=20.0, elapsed=25000, fired=0, skipped=2 (interval 4->5: PRESSURE, prev_req=20 > 0, fired=0 -> nofire += 25ms => 45ms)
        #          deriv=1.0
        #   seq 6: PRESSURE, p_ctrl=1.1,  req=20.0, elapsed=18000, fired=2, skipped=2 (interval 5->6: PRESSURE, prev_req=20 > 0, fired=2 -> resets nofire)
        #          deriv=0.5
        #
        # Therefore:
        # - Longest non-firing under prev_req > 0 = 20ms (3->4) + 25ms (4->5) = 45.0 ms.
        # - POWER segment (seq 1): owns interval 1->2 -> dur=17ms, fired=0, skipped=0.
        # - PRESSURE segment (seq 2..6): owns intervals 2->3, 3->4, 4->5, 5->6 -> dur=17+20+25+18=80ms,
        #   fired=0+0+0+2=2, skipped=2+2+2+2=8 -> Fire% = 20.0%.
        flag_upd = FLAG_UPDATED | FLAG_COUNTERS_VALID
        flag_rst = FLAG_RESET | flag_upd
        recs = [
            make_rec(1, time_us=0, elapsed_us=0, p_ctrl=10.5, tgt_p=0.0, filt_t=0.0, deriv=0.0, req=0.0, mode=0, duty=0, fired=0, skipped=0, flags=flag_upd),
            make_rec(2, time_us=17000, elapsed_us=17000, p_ctrl=10.4, tgt_p=1.1, filt_t=1.1, deriv=99.0, req=0.0, mode=1, duty=0, fired=0, skipped=0, flags=flag_rst),
            make_rec(3, time_us=34000, elapsed_us=17000, p_ctrl=1.3, tgt_p=1.1, filt_t=1.1, deriv=4.5, req=20.0, mode=1, duty=20, fired=0, skipped=2, flags=flag_upd),
            make_rec(4, time_us=54000, elapsed_us=20000, p_ctrl=1.0, tgt_p=1.1, filt_t=1.1, deriv=-6.0, req=20.0, mode=1, duty=20, fired=0, skipped=2, flags=flag_upd),
            make_rec(5, time_us=79000, elapsed_us=25000, p_ctrl=1.1, tgt_p=1.1, filt_t=1.1, deriv=1.0, req=20.0, mode=1, duty=20, fired=0, skipped=2, flags=flag_upd),
            make_rec(6, time_us=97000, elapsed_us=18000, p_ctrl=1.1, tgt_p=1.1, filt_t=1.1, deriv=0.5, req=20.0, mode=1, duty=20, fired=2, skipped=2, flags=flag_upd),
        ]
        frame = build_c1_frame(recs, boot_id=2, lost_total=3)
        res = cl.decode_lines([frame])
        with tempfile.TemporaryDirectory() as td:
            csv_path = Path(td) / "shot.csv"
            cl.write_csv(str(csv_path), res.records)
            rows = cl.read_csv_rows(str(csv_path))

        s = cl.compute_summary(rows, decode_result=res)
        self.assertEqual(s["records"], 6)
        self.assertEqual(s["lost_total"], 3)
        self.assertAlmostEqual(s["p50_ms"], 18.0, places=3)
        self.assertAlmostEqual(s["p99_ms"], 25.0, places=3)
        self.assertAlmostEqual(s["max_ms"], 25.0, places=3)
        self.assertAlmostEqual(s["max_abs_target_derivative"], 6.0, places=3)
        self.assertAlmostEqual(s["longest_nofire_ms"], 45.0, places=3)

        self.assertEqual(len(s["segments"]), 2)
        pow_seg, p_seg = s["segments"]
        self.assertEqual(pow_seg["mode_name"], "POWER")
        self.assertEqual(pow_seg["duration_us"], 17000)
        self.assertEqual(p_seg["mode_name"], "PRESSURE")
        self.assertEqual(p_seg["duration_us"], 80000)
        self.assertEqual(p_seg["fired"], 2)
        self.assertEqual(p_seg["skipped"], 8)
        self.assertAlmostEqual(p_seg["req_sum"] / p_seg["req_n"], 16.0, places=3)

        self.assertEqual(len(s["reset_events"]), 1)
        ev = s["reset_events"][0]
        self.assertAlmostEqual(ev["prev_pressure_ctrl"], 10.5, places=3)
        self.assertAlmostEqual(ev["first_filtered_target"], 1.1, places=3)
        self.assertEqual(len(ev["following"]), 4)
        self.assertTrue(ev["following_truncated"])

    def test_reset_and_segments_break_on_gap_and_invalid_counters(self):
        recs = [
            make_rec(1, time_us=0, elapsed_us=17000, p_ctrl=9.5, req=20.0, mode=1, fired=0, skipped=5, flags=FLAG_UPDATED | FLAG_COUNTERS_VALID),
            make_rec(5, time_us=68000, elapsed_us=17000, p_ctrl=1.2, req=20.0, mode=1, fired=0, skipped=5, flags=FLAG_RESET | FLAG_UPDATED | FLAG_COUNTERS_VALID),
            make_rec(6, time_us=85000, elapsed_us=17000, p_ctrl=1.1, req=20.0, mode=1, fired=0, skipped=5, flags=FLAG_UPDATED),  # counters_valid=0
            make_rec(9, time_us=136000, elapsed_us=17000, p_ctrl=1.1, req=20.0, mode=1, fired=0, skipped=5, flags=FLAG_UPDATED | FLAG_COUNTERS_VALID),
        ]
        res = cl.decode_lines([build_c1_frame(recs, boot_id=1)])
        rows = cl.records_to_rows(res.records)
        s = cl.compute_summary(rows, decode_result=res)

        self.assertEqual(len(s["segments"]), 3)
        self.assertAlmostEqual(s["longest_nofire_ms"], 0.0, places=3)
        self.assertEqual(s["segments"][1]["fired"], 0)
        self.assertEqual(s["segments"][1]["skipped"], 0)

        self.assertEqual(len(s["reset_events"]), 1)
        ev = s["reset_events"][0]
        self.assertIsNone(ev["prev_pressure_ctrl"])
        self.assertEqual([f["seq"] for f in ev["following"]], [6])
        self.assertTrue(ev["following_truncated"])
        text = cl.format_summary(s)
        self.assertIn("prev_pCtrl=unavailable", text)
        self.assertIn("only 1 contiguous cycles after reset", text)


if __name__ == "__main__":
    unittest.main()
