"""Exercise the execution planner with explicit synthetic fixture programs."""
from contextlib import redirect_stdout
import io
import os
import shlex
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

from r2_cognitive_runtime_plan import (Job, fixture_plan, select_jobs, prepared_jobs,
    DATABASE_PAIRS, OPTIONAL_ARGUMENTS, PREPARE, SEED, SINGLE, REPLAY, AUX, FORMATION, BOUNDED, CUMULATIVE,
    NATIVE_RECEIPT, NATIVE_RECEIPT_DRIVER, ARCHIVED_COMPONENTS, ARCHIVED_HOST_DRIVERS, archive_owners)
import run_cognitive_runtime as runner
from run_cognitive_runtime import checked, execute


class RuntimePlanTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory(prefix="r2-runner-plan-")
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.tests = self.root / "tests"
        self.tests.mkdir()
        self.output = self.root / "output"
        self.output.mkdir()

    def file(self, name, text):
        path = self.tests / name
        path.write_text(text, encoding="utf-8")
        return path

    def skeleton(self):
        for job in prepared_jobs():
            self.file(job.driver, "# synthetic driver\n")
            for source in job.sources:
                self.file(source + ".c", "int main(int argc,char **argv)\n")
        for name in DATABASE_PAIRS | OPTIONAL_ARGUMENTS | {PREPARE, SINGLE, REPLAY}:
            self.file(name + ".c", "int main(int argc,char **argv)\n")
        self.file("cognitive_example_runtime.c", "int main(void) {return 0;}\n")
        for name, driver in ARCHIVED_COMPONENTS.items():
            self.file(name + ".c", "int main(int argc,char **argv)\n")
            self.file(driver, "# archived fixture owner: " + name + ".c\n")
        for driver in ARCHIVED_HOST_DRIVERS:
            self.file(driver, "# separate archived host driver\n")

    def test_registered_execution_coverage_and_selection(self):
        self.skeleton()
        jobs = fixture_plan(self.root)
        selected = select_jobs(jobs, ["cognitive_prepared_set_checkpoint_runtime",
                                      "cognitive_prepared_knowledge_lane_runtime"])
        self.assertEqual(len(selected), 2)
        checkpoint = next(job for job in selected if "set_checkpoint" in job.name)
        extended = "cognitive_prepared_extended_lane_runtime"
        self.assertEqual(checkpoint.sources, (AUX, SEED, extended))
        self.assertEqual(checkpoint.arguments, ("@" + AUX, "--seed-builder", "@" + SEED,
                                                "--extended-binary", "@" + extended))
        self.assertIn(extended, {job.name for job in jobs})
        knowledge = next(job for job in selected if "knowledge_lane" in job.name)
        self.assertIn(REPLAY, knowledge.sources)
        self.assertEqual(knowledge.arguments[-2:], ("--replay-binary", "@" + REPLAY))
        self.assertNotIn(REPLAY, {job.name for job in jobs})
        single, = select_jobs(jobs, [SINGLE])
        self.assertEqual(single.sources, (SINGLE, PREPARE, SEED, BOUNDED, CUMULATIVE))
        self.assertEqual(len([job for job in jobs if job.mode == "database-pair"]), len(DATABASE_PAIRS))
        with self.assertRaisesRegex(ValueError, "unknown cognitive jobs"):
            select_jobs(jobs, ["nonexistent"])

    def test_cross_language_job_reuses_native_cut_and_preserves_original(self):
        self.skeleton()
        jobs = fixture_plan(self.root)
        cut = "cognitive_prepared_cut_runtime"
        cross = "cognitive_group_receipt_cross_language"
        selected = {job.name: job for job in select_jobs(jobs, [cut, cross])}
        self.assertEqual(set(selected), {cut, cross})
        self.assertEqual(selected[cut].sources, (cut,))
        self.assertEqual(selected[cross].sources, (cut,))
        self.assertEqual(selected[cross].arguments, ("@" + cut,))
        self.assertEqual(selected[cross].driver, "r2_cognitive_group_receipt_cross_language.py")
        (self.tests / selected[cross].driver).unlink()
        with self.assertRaisesRegex(ValueError, "driver inventory differs"):
            fixture_plan(self.root)

    def test_native_receipt_probe_is_registered_and_reuses_runner_binary(self):
        self.skeleton()
        selected, = select_jobs(fixture_plan(self.root), [NATIVE_RECEIPT])
        self.assertEqual(selected.sources, (NATIVE_RECEIPT,))
        self.assertEqual(selected.arguments, ("--binary", "@" + NATIVE_RECEIPT))
        self.assertEqual(selected.driver, NATIVE_RECEIPT_DRIVER)
        (self.tests / NATIVE_RECEIPT_DRIVER).unlink()
        with self.assertRaisesRegex(ValueError, "driver inventory differs"):
            fixture_plan(self.root)

    def test_missing_or_unregistered_driver_is_not_silently_skipped(self):
        self.skeleton()
        driver = self.tests / "r2_cognitive_prepared_role_runtime.py"
        driver.unlink()
        with self.assertRaisesRegex(ValueError, "driver inventory differs"):
            fixture_plan(self.root)
        driver.touch()
        extra = self.file("r2_cognitive_prepared_unknown_runtime.py", "")
        with self.assertRaisesRegex(ValueError, "unregistered"):
            fixture_plan(self.root)
        extra.unlink()
        (self.tests / (FORMATION + ".c")).unlink()
        with self.assertRaisesRegex(ValueError, "missing C fixture dependency"):
            fixture_plan(self.root)

    def test_archived_fixtures_have_explicit_independent_owners(self):
        self.skeleton()
        jobs = fixture_plan(self.root)
        self.assertEqual(archive_owners(self.root), ARCHIVED_COMPONENTS)
        self.assertFalse(set(ARCHIVED_COMPONENTS) & {source for job in jobs for source in job.sources})
        for name, driver in ARCHIVED_COMPONENTS.items():
            with self.assertRaisesRegex(ValueError, "archive driver required:.*" + driver):
                select_jobs(jobs, [name])
        name, driver = next(iter(ARCHIVED_COMPONENTS.items()))
        (self.tests / driver).write_text("# no owner reference")
        with self.assertRaisesRegex(ValueError, "archived fixture ownership differs: " + name):
            fixture_plan(self.root)
        (self.tests / driver).unlink()
        with self.assertRaisesRegex(ValueError, "missing archived fixture driver: " + driver):
            fixture_plan(self.root)

    def test_missing_archived_host_driver_is_not_ignored(self):
        self.skeleton()
        driver = next(iter(ARCHIVED_HOST_DRIVERS))
        (self.tests / driver).unlink()
        with self.assertRaisesRegex(ValueError, "missing archived fixture driver"):
            fixture_plan(self.root)

    def test_unknown_argument_contract_requires_registration(self):
        self.skeleton()
        self.file("cognitive_unknown_runtime.c", "int main(int argc,char **argv)\n")
        with self.assertRaisesRegex(ValueError, "argument contract"):
            fixture_plan(self.root)

    def execute_jobs(self, jobs, compile_only=False):
        output = io.StringIO()
        with redirect_stdout(output):
            result = execute(jobs, self.root, self.output, shlex.split(os.environ.get("CC", "cc")),
                             ["-std=c11", "-Wall", "-Wextra", "-Werror"], os.environ.copy(),
                             30, 30, compile_only)
        return result, output.getvalue()

    def test_compile_dependencies_once_and_pass_exact_driver_arguments(self):
        self.file("primary.c", "int main(void){return 0;}\n")
        self.file("seed.c", "int main(void){return 0;}\n")
        self.file("driver.py", "import pathlib,subprocess,sys\n"
                  "assert len(sys.argv)==4 and sys.argv[2]=='--seed-builder'\n"
                  "assert pathlib.Path(sys.argv[1]).name=='primary'\n"
                  "assert pathlib.Path(sys.argv[3]).name=='seed'\n"
                  "for binary in (sys.argv[1],sys.argv[3]): subprocess.run([binary],check=True)\n"
                  "pathlib.Path('ran').touch()\n")
        jobs = [Job(name, "python", ("primary", "seed"), "driver.py",
                    ("@primary", "--seed-builder", "@seed")) for name in ("first", "second")]
        status, report = self.execute_jobs(jobs)
        self.assertEqual(status, 0)
        self.assertEqual(report.count("BUILD PASS seed\n"), 1)
        self.assertIn("Passed 2/2 execution jobs", report)
        self.assertTrue(all((self.output / name / "ran").is_file() for name in ("first", "second")))

    def test_compile_failure_blocks_only_dependent_jobs(self):
        self.file("broken.c", "#error deliberately broken\n")
        self.file("bad.c", "int main(void){return 3;}\n")
        self.file("good.c", "int main(void){return 0;}\n")
        jobs = [Job("blocked", "direct", ("broken",)), Job("bad", "direct", ("bad",)),
                Job("good", "direct", ("good",))]
        status, report = self.execute_jobs(jobs)
        self.assertEqual(status, 1)
        self.assertIn("BUILD FAIL broken", report)
        self.assertIn("BLOCKED blocked", report)
        self.assertIn("FAIL bad", report)
        self.assertIn("PASS good", report)
        self.assertIn("Passed 1/3 execution jobs; 1 failed, 1 blocked", report)

    def test_compile_only_never_invokes_program(self):
        self.file("bad.c", "int main(void){return 9;}\n")
        status, report = self.execute_jobs([Job("bad", "direct", ("bad",))], True)
        self.assertEqual(status, 0)
        self.assertIn("Compiled 1/1", report)
        self.assertIn("no fixture execution", report)
        self.assertFalse((self.output / "bad").exists())

    def test_database_pair_and_mixed_modes_use_private_paths(self):
        self.file("pair.c", "#include <assert.h>\n#include <stdio.h>\n"
                  "int main(int argc,char **argv){assert(argc==3);for(int i=1;i<3;i++){"
                  "FILE *f=fopen(argv[i],\"w\");assert(f);assert(!fclose(f));}return 0;}\n")
        self.file("mixed.c", "#include <assert.h>\n#include <stdio.h>\n#include <string.h>\n"
                  "int main(int argc,char **argv){assert(argc==1 || (argc==2 && !strcmp(argv[1],\"--coordinator\")));"
                  "FILE *f=fopen(\"ran\",\"w\");assert(f);assert(!fclose(f));return 0;}\n")
        status, report = self.execute_jobs([Job("pair", "database-pair", ("pair",)),
                                            Job("mixed", "mixed", ("mixed",))])
        self.assertEqual(status, 0)
        self.assertTrue((self.output / "pair" / "delete.db").is_file())
        self.assertTrue((self.output / "pair" / "wal.db").is_file())
        self.assertTrue((self.output / "mixed" / "ran").is_file())
        self.assertTrue((self.output / "mixed" / "coordinator" / "ran").is_file())
        self.assertIn("Passed 2/2 execution jobs", report)

    def test_classification_seed_uses_original_filename_contract(self):
        self.file(SEED + ".c", '#include <assert.h>\n#include <stdio.h>\n#include <string.h>\n'
                  'int main(int argc,char **argv){assert(argc==4 && !strcmp(argv[1],"--seed-compatibility") && !strcmp(argv[3],"1"));'
                  'const char *names[]={"index","queue","work","native.db"};char path[4096];'
                  'for(int i=0;i<4;i++){assert(snprintf(path,sizeof(path),"%s/%s",argv[2],names[i])>0);'
                  'FILE *f=fopen(path,"w");assert(f);assert(!fclose(f));}return 0;}\n')
        self.file("classification.c", "int main(void){return 0;}\n")
        self.file("classification.py", "import pathlib,sys\n"
                  "assert len(sys.argv)==10\n"
                  "assert pathlib.Path(sys.argv[1]).name=='classification'\n"
                  "assert sys.argv[2::2]==['--prepared-index','--prepared-queue','--prepared-workspace','--prepared-native']\n"
                  "paths=list(map(pathlib.Path,sys.argv[3::2]))\n"
                  "assert [p.name for p in paths]==['index','queue','work','native.db'] and all(p.is_file() for p in paths)\n")
        status, report = self.execute_jobs([Job("classification", "classification",
                                              ("classification", SEED), "classification.py")])
        self.assertEqual(status, 0)
        self.assertIn("Passed 1/1 execution jobs", report)

    def test_single_file_helper_is_a_child_with_private_output(self):
        for name in (SINGLE, PREPARE, SEED):
            self.file(name + ".c", "int main(void){return 0;}\n")
        self.file("r2_cognitive_single_file_runtime.py", "import pathlib,sys\n"
                  "assert sys.argv[1::2]==['--prepare','--probe','--seed-builder','--output-dir','--timeout']\n"
                  f"assert [pathlib.Path(p).name for p in sys.argv[2:7:2]]=={[PREPARE,SINGLE,SEED]!r}\n"
                  "out=pathlib.Path(sys.argv[8]);assert out==pathlib.Path.cwd() and not list(out.iterdir())\n"
                  "assert int(sys.argv[10])>0\n"
                  "(out/'ran').touch()\n")
        status, report = self.execute_jobs([Job(SINGLE, "single-file", (SINGLE, PREPARE, SEED))])
        self.assertEqual(status, 0)
        self.assertTrue((self.output / SINGLE / "ran").exists())
        self.assertIn("Passed 1/1 execution jobs", report)

    def test_single_file_knowledge_receives_both_original_builders(self):
        names = (SINGLE, PREPARE, SEED, BOUNDED, CUMULATIVE)
        for name in names:
            self.file(name + ".c", "int main(void){return 0;}\n")
        self.file("r2_cognitive_single_file_runtime.py", "import pathlib,sys\n"
                  "args=dict(zip(sys.argv[1::2],sys.argv[2::2]))\n"
                  f"assert pathlib.Path(args['--bounded-seed']).name=={BOUNDED!r}\n"
                  f"assert pathlib.Path(args['--cumulative-seed']).name=={CUMULATIVE!r}\n"
                  "out=pathlib.Path(args['--output-dir']);assert out==pathlib.Path.cwd()\n"
                  "(out/'knowledge-ran').touch()\n")
        status, report = self.execute_jobs([Job(SINGLE, "single-file", names)])
        self.assertEqual(status, 0)
        self.assertTrue((self.output / SINGLE / "knowledge-ran").exists())
        self.assertIn("Passed 1/1 execution jobs", report)

    def test_inherited_optimization_does_not_disable_fixture_assertions(self):
        self.file("assertions.c", "#ifdef NDEBUG\n#error assertions disabled\n#endif\nint main(void){return 0;}\n")
        self.file("assertions.py", "assert __debug__\nassert False, 'expected assertion failure'\n")
        job = Job("assertions", "python", ("assertions",), "assertions.py", ("@assertions",))
        output = io.StringIO()
        with redirect_stdout(output):
            status = execute([job], self.root, self.output, shlex.split(os.environ.get("CC", "cc")),
                             ["-std=c11", "-Wall", "-Wextra", "-Werror", "-DNDEBUG"],
                             {**os.environ, "PYTHONOPTIMIZE": "1"}, 30, 30)
        self.assertEqual(status, 1)
        self.assertIn("BUILD PASS assertions", output.getvalue())
        self.assertIn("FAIL assertions", output.getvalue())
        self.assertIn("Passed 0/1 execution jobs; 1 failed, 0 blocked", output.getvalue())

    def test_explicit_output_retains_success_and_failure_artifacts(self):
        job = Job("example", "direct", ("example",))
        for status in (0, 1):
            with self.subTest(status=status):
                destination = self.output / str(status)
                destination.mkdir()
                def retain(jobs, root, output, *args):
                    self.assertEqual(output, destination)
                    self.assertEqual(jobs, [job])
                    (output / "receipt").write_text(str(status), encoding="utf-8")
                    return status
                with (patch.object(sys, "argv", ["runner", "--output-dir", str(destination)]),
                      patch.object(runner, "fixture_plan", return_value=[job]),
                      patch.object(runner, "execute", side_effect=retain),
                      redirect_stdout(io.StringIO())):
                    self.assertEqual(runner.main(), status)
                self.assertEqual((destination / "receipt").read_text(), str(status))

    def test_explicit_output_refuses_existing_artifacts_and_symlinks(self):
        occupied = self.output / "occupied"
        occupied.mkdir()
        (occupied / "evidence").touch()
        target = self.output / "empty"
        target.mkdir()
        alias = self.output / "alias"
        alias.symlink_to(target, target_is_directory=True)
        for destination in (occupied, alias, self.output / "missing"):
            with self.subTest(destination=destination):
                with (patch.object(sys, "argv", ["runner", "--output-dir", str(destination)]),
                      patch.object(runner, "execute") as execute_mock,
                      self.assertRaises(SystemExit) as failure):
                    runner.main()
                self.assertEqual(failure.exception.code, 2)
                execute_mock.assert_not_called()
        self.assertTrue((occupied / "evidence").is_file())
        self.assertFalse(any(target.iterdir()))

    def test_timeout_reports_incomplete_child(self):
        with self.assertRaises(subprocess.TimeoutExpired):
            checked([sys.executable, "-c", "import time;time.sleep(10)"], self.root,
                    os.environ.copy(), .1)


if __name__ == "__main__":
    unittest.main()
