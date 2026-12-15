# PlatformIO pre-build hook: fail the build when scripts/check_invariants.py finds a violation.
import subprocess
import sys

Import("env")  # noqa: F821

root = env.subst("$PROJECT_DIR")  # noqa: F821
if subprocess.run([sys.executable, root + "/scripts/check_invariants.py", root]).returncode:
    env.Exit(1)  # noqa: F821
