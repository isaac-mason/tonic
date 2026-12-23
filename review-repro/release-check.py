"""Run from an export of the repository: python3 -B release-check.py <repository>
Both cases ought to be refused by `provenance.py verify-release`; both are accepted."""
import sys, unittest
repository = sys.argv.pop(1)
sys.path.insert(0, repository + "/.github/tests")
import provenance
class Case(provenance.Release):
    def test_release_without_any_archive(self):
        proc = self.release()
        archives = [p for p in (self.work / "packages").rglob("*") if p.suffix in (".xz", ".zip")]
        print("archives:", len(archives), "exit:", proc.returncode, proc.stdout.strip().splitlines()[-1])
    def test_run_of_a_scratch_branch(self):
        self.runs["9001"].update(head_branch="scratch", event="workflow_dispatch"); self.runs["77"].update(head_branch="scratch")
        proc = self.release()
        print("branch scratch, exit:", proc.returncode, proc.stdout.strip().splitlines()[-1])
suite = unittest.TestSuite([Case("test_release_without_any_archive"), Case("test_run_of_a_scratch_branch")])
unittest.TextTestRunner(verbosity=0).run(suite)
