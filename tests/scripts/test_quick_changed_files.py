"""Checks scripts/quick-changed-files.sh, the step of `scripts/check.sh quick` that lists the
files a quick run checks.

Each case builds a small git repository in a temporary directory and runs the script in it, with
every GIT_* variable of the caller's environment removed. The cases cover:

- the changed and the new C sources and headers, which are listed with their count and their names,
  while the vendored and build trees, other file types and deleted files are left out;
- a repository with no change, which lists nothing and passes;
- a git command that fails, which fails the script, names the command and removes a stale list;
- a submodule whose gitdir is missing, which breaks a plain `git diff` and does not stop the listing
  of the files of the main repository."""

import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SCRIPT = ROOT / "scripts" / "quick-changed-files.sh"
GIT_ENV = {key: value for key, value in os.environ.items() if not key.startswith("GIT_")}
GIT_ENV.update(
    GIT_AUTHOR_NAME="test",
    GIT_AUTHOR_EMAIL="test@example.invalid",
    GIT_COMMITTER_NAME="test",
    GIT_COMMITTER_EMAIL="test@example.invalid",
)
DIFF_COMMAND = "git -c diff.ignoreSubmodules=all diff --name-only HEAD"


def git(repo, *args):
    return subprocess.run(["git", *args], cwd=repo, env=GIT_ENV, check=True, capture_output=True,
                          text=True)


def write(repo, relative_path, text):
    path = repo / relative_path
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding="utf-8")


class QuickChangedFilesTest(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.root = Path(self.temporary.name)
        self.repo = self.root / "repo"
        self.repo.mkdir()
        self.list_path = self.root / "changed.txt"
        git(self.repo, "init", "-q", "-b", "main")
        write(self.repo, "engine/a.c", "int a;\n")
        write(self.repo, "engine/include/b.h", "int b;\n")
        write(self.repo, "third_party/vendor/v.c", "int v;\n")
        write(self.repo, "README.md", "readme\n")
        git(self.repo, "add", "-A")
        git(self.repo, "commit", "-q", "-m", "initial")

    def tearDown(self):
        self.temporary.cleanup()

    def run_script(self):
        return subprocess.run(["bash", str(SCRIPT), str(self.list_path)], cwd=self.repo,
                              env=GIT_ENV, capture_output=True, text=True)

    def test_quick_changed_files_lists_changed_and_new_sources_with_their_count(self):
        write(self.repo, "engine/a.c", "int a = 1;\n")
        write(self.repo, "engine/include/c.h", "int c;\n")
        write(self.repo, "tests/x/test_new.c", "int t;\n")
        write(self.repo, "README.md", "changed readme\n")
        write(self.repo, "third_party/vendor/v.c", "int v = 1;\n")
        write(self.repo, "build/gen.c", "int g;\n")

        result = self.run_script()

        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(
            self.list_path.read_text(encoding="utf-8"),
            "./engine/a.c\n./engine/include/c.h\n./tests/x/test_new.c\n",
        )
        self.assertEqual(
            result.stdout,
            "quick: changed files: 3\n"
            "  ./engine/a.c\n"
            "  ./engine/include/c.h\n"
            "  ./tests/x/test_new.c\n",
        )

    def test_quick_changed_files_leaves_out_a_deleted_source(self):
        (self.repo / "engine/a.c").unlink()

        result = self.run_script()

        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(self.list_path.read_text(encoding="utf-8"), "")
        self.assertEqual(
            result.stdout, "quick: no changed files, so the quick steps have nothing to check\n")

    def test_quick_changed_files_with_no_change_lists_nothing_and_passes(self):
        result = self.run_script()

        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(self.list_path.read_text(encoding="utf-8"), "")
        self.assertEqual(
            result.stdout, "quick: no changed files, so the quick steps have nothing to check\n")

    def test_quick_changed_files_fails_and_names_the_git_command_when_git_cannot_list(self):
        self.list_path.write_text("./stale.c\n", encoding="utf-8")
        shutil.move(str(self.repo / ".git"), str(self.root / "saved-git"))
        (self.repo / ".git").write_text("gitdir: " + str(self.root / "missing") + "\n",
                                        encoding="utf-8")

        result = self.run_script()

        self.assertEqual(result.returncode, 1)
        self.assertEqual(result.stderr.splitlines()[-1],
                         f"quick: cannot list the changed files: '{DIFF_COMMAND}' failed")
        self.assertFalse(self.list_path.exists())

    def test_quick_changed_files_lists_the_main_files_when_a_submodule_gitdir_is_missing(self):
        submodule = self.root / "submodule"
        submodule.mkdir()
        git(submodule, "init", "-q", "-b", "main")
        write(submodule, "s.c", "int s;\n")
        git(submodule, "add", "-A")
        git(submodule, "commit", "-q", "-m", "submodule")
        git(self.repo, "-c", "protocol.file.allow=always", "submodule", "add", "-q",
            str(submodule), "third_party/sub")
        git(self.repo, "commit", "-q", "-m", "add submodule")
        shutil.rmtree(self.repo / ".git" / "modules" / "third_party" / "sub")
        write(self.repo, "engine/a.c", "int a = 2;\n")

        plain = subprocess.run(["git", "diff", "--name-only", "HEAD"], cwd=self.repo,
                               env=GIT_ENV, capture_output=True, text=True)
        self.assertEqual(plain.returncode, 128)

        result = self.run_script()

        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(self.list_path.read_text(encoding="utf-8"), "./engine/a.c\n")
        self.assertEqual(result.stdout, "quick: changed files: 1\n  ./engine/a.c\n")

    def test_quick_changed_files_without_a_list_argument_exits_two(self):
        result = subprocess.run(["bash", str(SCRIPT)], cwd=self.repo, env=GIT_ENV,
                                capture_output=True, text=True)

        self.assertEqual(result.returncode, 2)
        self.assertEqual(result.stderr, "usage: quick-changed-files.sh <list file>\n")


if __name__ == "__main__":
    unittest.main()
