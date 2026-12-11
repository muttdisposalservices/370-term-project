"""soakcheck's kernel-rcu and xruns checks, on synthetic journals in the
line formats seen on the Pi (ARCHIVE.md/BringUpNeeds.md §6-8)."""
import contextlib
import io
import os
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))

import soakcheck as sc  # noqa: E402

HOST = "audioPiCS370"


def line(sec, ident, msg, pid=None):
    """One `journalctl -o short-iso-precise` line, sec seconds into the run."""
    m, s = divmod(sec, 60)
    h, m = divmod(m, 60)
    tag = f"{ident}[{pid}]" if pid else ident
    return f"2026-12-10T{h:02d}:{m:02d}:{s:02d}.000000-0700 {HOST} {tag}: {msg}"


def audiod(sec, msg, pid=100):
    return line(sec, "audiod", f"audiod: {msg}", pid)


def hb(sec, uptime, xruns, pid=100):
    return audiod(sec, f"heartbeat uptime={uptime}s rss_kb=6460 fds=5 "
                       f"periods={uptime * 2000} xruns={xruns} rej_param=0 "
                       f"rej_coeff=0 mute=2", pid)


START = "shm ready, gen 13614693 (seeded)"
OVERRUN = "xhci-hcd xhci-hcd.1: WARN: buffer overrun event for slot 1 ep 4 on endpoint"
STALL_SELF = "rcu: INFO: rcu_preempt self-detected stall on CPU"
STALL_WHO = ("CPU: 3 UID: 985 PID: 852 Comm: audiod Not tainted "
             "6.18.65+rpt-rpi-v8-rt #1 PREEMPT_RT")
STALL_GP = "rcu: INFO: rcu_preempt detected stalls on CPUs/tasks:"


def entries(*lines):
    return sc.parse_journal("\n".join(lines), ("audiod",))


def xruns(*lines, xrun_max=0):
    (res,) = sc.check_xruns(entries(*lines), ("audiod",), xrun_max)
    return res


def kernel(*msgs):
    text = "\n".join(line(i, "kernel", m) for i, m in enumerate(msgs))
    (res,) = sc.check_kernel(sc.parse_kernel(text))
    return res


class TestKernelRcu(unittest.TestCase):
    def test_self_detected_stall_fails_and_names_cpu(self):
        ok, name, detail = kernel(OVERRUN, STALL_SELF, STALL_WHO, STALL_GP)
        self.assertIs(ok, False)
        self.assertEqual(name, "kernel-rcu")
        self.assertIn("2 RCU stall lines", detail)
        self.assertIn("CPU: 3 UID: 985 PID: 852 Comm: audiod", detail)

    def test_gp_stall_alone_fails(self):
        ok, _, detail = kernel(STALL_GP)
        self.assertIs(ok, False)
        self.assertIn("1 RCU stall lines", detail)

    def test_startup_overrun_transient_passes(self):
        ok, _, detail = kernel(*[OVERRUN] * 8)
        self.assertIs(ok, True)
        self.assertIn("8 kernel lines", detail)

    def test_non_kernel_lines_ignored(self):
        text = "\n".join([audiod(1, STALL_SELF), "-- Boot abc --"])
        self.assertEqual(sc.parse_kernel(text), [])

    def test_missing_log_skips(self):
        ((ok, _, _),) = sc.check_kernel(None)
        self.assertIsNone(ok)

    def test_unreadable_log_fails(self):
        ((ok, _, detail),) = sc.check_kernel("journalctl -k failed")
        self.assertIs(ok, False)
        self.assertIn("journalctl -k failed", detail)


class TestXruns(unittest.TestCase):
    def test_flat_passes(self):
        ok, _, detail = xruns(audiod(0, START), hb(30, 30, 0), hb(630, 630, 0))
        self.assertIs(ok, True)
        self.assertIn("+0", detail)

    def test_growth_fails(self):
        ok, _, detail = xruns(audiod(0, START), hb(30, 30, 0), hb(630, 630, 880),
                              hb(1230, 1230, 900))
        self.assertIs(ok, False)
        self.assertIn("+900", detail)
        self.assertIn("worst +880", detail)

    def test_startup_xruns_before_first_heartbeat_not_counted(self):
        ok, _, _ = xruns(audiod(0, START), hb(30, 30, 3), hb(630, 630, 3))
        self.assertIs(ok, True)

    def test_reset_across_restart_not_counted(self):
        ok, _, detail = xruns(audiod(0, START), hb(30, 30, 2), hb(630, 630, 2),
                              audiod(700, START, pid=200), hb(730, 30, 1, pid=200),
                              hb(1330, 630, 1, pid=200))
        self.assertIs(ok, True)
        self.assertIn("2 instance(s)", detail)

    def test_restart_with_equal_uptime_split_by_startup_line(self):
        # A restart whose first heartbeat has the same uptime as the old
        # instance's last must not be diffed against it.
        ok, _, _ = xruns(audiod(0, START), hb(30, 30, 0),
                         audiod(40, START, pid=200), hb(70, 30, 5, pid=200))
        self.assertIs(ok, True)

    def test_xrun_max_allows(self):
        lines = (audiod(0, START), hb(30, 30, 0), hb(630, 630, 4))
        self.assertIs(xruns(*lines, xrun_max=3)[0], False)
        self.assertIs(xruns(*lines, xrun_max=4)[0], True)

    def test_no_counter_fails(self):
        ok, _, _ = xruns(audiod(0, START),
                         audiod(30, "heartbeat uptime=30s rss_kb=6460 fds=5"))
        self.assertIs(ok, False)

    def test_skipped_without_audiod(self):
        self.assertEqual(sc.check_xruns([], ("ctld",), 0), [])


class TestCheckLogCli(unittest.TestCase):
    """--check-log with --check-kernel-log, through main()."""

    def run_main(self, journal, kern, extra=()):
        with tempfile.TemporaryDirectory() as d:
            jp, kp = os.path.join(d, "journal.log"), os.path.join(d, "kernel.log")
            with open(jp, "w") as f:
                f.write("\n".join(journal) + "\n")
            with open(kp, "w") as f:
                f.write("\n".join(kern) + "\n")
            argv = ["soakcheck", "--check-log", jp, "--check-kernel-log", kp,
                    "--units", "audiod", "--fault", "none", *extra]
            out = io.StringIO()
            old = sys.argv
            sys.argv = argv
            try:
                with contextlib.redirect_stdout(out), \
                        contextlib.redirect_stderr(io.StringIO()):
                    code = sc.main()
            finally:
                sys.argv = old
        return code, out.getvalue()

    JOURNAL = (audiod(0, START), hb(30, 30, 0), hb(630, 630, 0))

    def test_clean_run_passes(self):
        code, out = self.run_main(self.JOURNAL, [line(5, "kernel", OVERRUN)])
        self.assertEqual(code, 0, out)
        self.assertIn("PASS kernel-rcu", out)
        self.assertIn("PASS xruns", out)

    def test_rcu_stall_fails_run(self):
        code, out = self.run_main(self.JOURNAL, [line(28, "kernel", STALL_SELF),
                                                 line(28, "kernel", STALL_WHO)])
        self.assertEqual(code, 1)
        self.assertIn("FAIL kernel-rcu", out)

    def test_kernel_log_needs_check_log(self):
        old = sys.argv
        sys.argv = ["soakcheck", "--check-kernel-log", "k.log"]
        try:
            with contextlib.redirect_stderr(io.StringIO()):
                self.assertEqual(sc.main(), 2)
        finally:
            sys.argv = old


if __name__ == "__main__":
    unittest.main()
