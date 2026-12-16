import unittest
from r2_cognitive_sqlite_profile import summarize_sqlite_profiles

def line(role="native-memory",valid=1,cache_valid=1):
    cache=2 if cache_valid else -1
    return (f"[R2 SQLite Profile] role={role} valid={valid} cache_valid={cache_valid} "
            "statements=3 readonly=2 elapsed_ns=8 vm_steps=9 fullscan_steps=4 sorts=1 readonly_rows=5 "
            f"cache_hits={cache} cache_misses={cache} cache_writes={cache} cache_spills={cache} cache_bytes={cache}\n")

class ProfileTest(unittest.TestCase):
    def test_per_role_and_gauge(self):
        report=summarize_sqlite_profiles(line()+line("foreground-index")+line("foreground-index"),True)
        self.assertEqual(report["foreground-index"]["profile_totals"]["statements"],6)
        self.assertEqual(report["foreground-index"]["max_connection_end_cache_bytes"],2)
        self.assertEqual(report["foreground-index"]["readonly_result_rows"],10)
        self.assertEqual(report["foreground-index"]["page_cache_hit_fraction"],0.5)
        old=summarize_sqlite_profiles(line().replace(" readonly_rows=5",""),True)
        self.assertIsNone(old["native-memory"]["readonly_result_rows"])
    def test_unavailable_not_zero(self):
        report=summarize_sqlite_profiles(line(valid=0,cache_valid=0),True)
        self.assertIsNone(report["native-memory"]["profile_totals"])
        self.assertIsNone(report["native-memory"]["cache_totals"])
    def test_missing_or_invalid_profile(self):
        for log in ("",line()+line(),line().replace("readonly=2","readonly=4"),
                    line().replace("cache_valid=1","cache_valid=0"),line("not-a-role")):
            with self.subTest(log=log), self.assertRaises(ValueError):
                summarize_sqlite_profiles(log,True)
        self.assertIsNone(summarize_sqlite_profiles("",False))
        with self.assertRaises(ValueError):
            summarize_sqlite_profiles(line(),False)

if __name__=="__main__":
    unittest.main()
