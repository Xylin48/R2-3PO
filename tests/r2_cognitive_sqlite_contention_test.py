"""Regression of contention receipts, including unknown versus zero."""
import unittest

from r2_cognitive_sqlite_contention import summarize_sqlite_contention


class ContentionTest(unittest.TestCase):
    def receipt(self, available=1, explicit=0, counts="calls=7 busy=1 locked=1 sleeps=5 sleep_us=25000 sleep_ns=25500000 invalid=0"):
        return (f"[R2 SQLite Contention] available={available} explicit_vfs={explicit}\n"
                f"[R2 SQLite Contention Role] role=native-memory {counts}\n")

    def test_successful_retry_without_busy_return(self):
        result = summarize_sqlite_contention(self.receipt(counts="calls=5 busy=0 locked=0 sleeps=8 sleep_us=103000 sleep_ns=104000000 invalid=0"), True)
        self.assertEqual(result["roles"]["native-memory"]["busy"], 0)
        self.assertGreater(result["retry_sleep"]["native-memory"]["sleep_ns"], 0)

    def test_unavailable_retry_is_not_zero(self):
        result = summarize_sqlite_contention(self.receipt(explicit=1), True)
        self.assertIsNone(result["retry_sleep"])
        self.assertEqual(result["roles"]["native-memory"]["busy"], 1)
        self.assertFalse(result["retry_sleep_available"])
        result = summarize_sqlite_contention(self.receipt(counts="calls=7 busy=1 locked=1 sleeps=1 sleep_us=1000 sleep_ns=0 invalid=1"), True)
        self.assertIsNone(result["retry_sleep"])

    def test_measured_zero_and_uninstrumented_differ(self):
        result = summarize_sqlite_contention(self.receipt(counts="calls=7 busy=0 locked=0 sleeps=0 sleep_us=0 sleep_ns=0 invalid=0"), True)
        self.assertEqual(result["retry_sleep"]["native-memory"]["sleep_ns"], 0)
        self.assertIsNone(summarize_sqlite_contention("", False))
        with self.assertRaises(ValueError):
            summarize_sqlite_contention("", True)

    def test_reject_bad_receipts(self):
        for bad in (self.receipt() * 2, self.receipt(available=0),
                    self.receipt(counts="calls=1 busy=1 locked=1 sleeps=0 sleep_us=0 sleep_ns=0 invalid=0")):
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                summarize_sqlite_contention(bad, True)


if __name__ == "__main__":
    unittest.main()
