import subprocess
from pathlib import Path
import sys

try:
    Import("env")  # type: ignore
except NameError:
    env = None

if env is not None and env.get("PROJECT_DIR"):
    ROOT = Path(env.get("PROJECT_DIR"))
else:
    ROOT = Path(__file__).resolve().parent.parent

SUBMODULE_CMD = ["git", "submodule", "update", "--init", "--recursive"]


def run_command(cmd, cwd):
    result = subprocess.run(cmd, cwd=cwd, capture_output=True, text=True)
    if result.returncode != 0:
        print(f"Command failed: {' '.join(cmd)}")
        print(result.stdout)
        print(result.stderr)
        sys.exit(result.returncode)
    return result.stdout.strip()


print("Checking submodules...")
if not (ROOT / ".git").exists():
    print("No Git metadata found; using the checked-out libraries.")
else:
    # Avoid network and shell calls in a fully populated checkout.
    for row in run_command(["git", "ls-files", "--stage"], ROOT).splitlines():
        if not row.startswith("160000 "):
            continue
        spec, path = row.split("\t", 1)
        if not (ROOT / path / ".git").exists() or run_command(
            ["git", "rev-parse", "HEAD"], ROOT / path
        ) != spec.split()[1]:
            run_command(SUBMODULE_CMD, ROOT)
            break
    print("Submodules are ready.")

    # Restore the CYD glyph renderer on a fresh checkout. Do not overwrite
    # local driver edits if the patch is already applied.
    display_dir = ROOT / "lib" / "DisplayDrivers"
    patch = ROOT / "support_files" / "material-display.patch"
    applied = subprocess.run(
        ["git", "apply", "--reverse", "--check", str(patch)], cwd=display_dir, capture_output=True
    )
    if applied.returncode:
        run_command(["git", "apply", str(patch)], display_dir)
