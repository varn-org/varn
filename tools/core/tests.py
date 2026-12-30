from __future__ import annotations

import shutil
import subprocess
import sys
from argparse import Namespace
from pathlib import Path

from . import helper

# These are the common Windows exception codes a crashing process reports as its exit status.
# A failure caused by a crash is told apart from a normal non-zero exit or an assertion.
_WINDOWS_EXIT_CODES = {
    0xC0000005: "access violation",
    0xC00000FD: "stack overflow",
    0xC0000374: "heap corruption",
    0xC0000409: "stack buffer overrun",
    0xC000013A: "interrupted (ctrl-c)",
}


def _describe_exit(code: int) -> str:
    # The module `subprocess` reports a POSIX signal as a negative code and a Windows exception as a large unsigned one.
    if code < 0:
        return f"exit {code} (killed by signal {-code})"

    description = _WINDOWS_EXIT_CODES.get(code & 0xFFFFFFFF)
    if description:
        return f"exit {code} (0x{code & 0xFFFFFFFF:08X} {description})"

    return f"exit {code}"


def _binary(build_dir: str, stem: str) -> Path:
    base = helper.PROJECT_DIR / build_dir / "bin"
    for name in (stem, f"{stem}.exe"):
        candidate = base / name
        if candidate.exists():
            return candidate
    return base / stem


def run_cpp(args: Namespace) -> None:
    build_dir = args.build_dir or "build/test"

    configure = ["cmake", "-B", build_dir, "-S", ".", f"-DCMAKE_BUILD_TYPE={args.config}", "-DVARN_BUILD_TESTS=ON"]
    for define in args.define:
        configure.append(f"-D{define}")
    helper.run(configure)

    # The tests of the scheduler link only the runtime without Lua, the C++ tests link the Lua runtime with every module, and the tests of the trusted roots need a process of their own, which Windows with its store of roots does not have.
    targets = ["varn-scheduler-tests", "varn-tests"]
    if sys.platform != "win32":
        targets.append("varn-trust-tests")
    helper.run(["cmake", "--build", build_dir, "--target", *targets, "-j", str(args.jobs)])

    # A crash ends a target without a summary of its own, so its exit status is named the way the Lua suite names it.
    for target in targets:
        result = subprocess.run([str(_binary(build_dir, target))], cwd=str(helper.PROJECT_DIR))
        if result.returncode != 0:
            print(f"The C++ tests of \"{target}\" failed with {_describe_exit(result.returncode)}.", flush=True)
            raise SystemExit(1)


def run(args: Namespace) -> None:
    build_dir = args.build_dir or "build"
    binary = _binary(build_dir, "varn")
    if not binary.exists():
        print(f"The \"varn\" binary was not found under \"{build_dir}/bin\". Build it first with \"python3 varn.py build\".")
        raise SystemExit(1)

    tests = sorted((helper.PROJECT_DIR / "modules").glob("*/lua/tests/*.lua"))
    if not tests:
        print("No Lua tests found under \"modules/*/lua/tests\".")
        raise SystemExit(1)

    # Each test receives a fresh scratch directory through `VARN_TEST_DIR`, created and cleaned here.
    scratch = helper.PROJECT_DIR / build_dir / "test-scratch"

    passed = 0
    failed: list[Path] = []
    for test in tests:
        relative = test.relative_to(helper.PROJECT_DIR)

        if scratch.exists():
            shutil.rmtree(scratch)
        scratch.mkdir(parents=True)

        env = helper.environ_with(VARN_TEST_DIR=str(scratch))
        try:
            result = subprocess.run(
                [str(binary), str(test)],
                cwd=str(helper.PROJECT_DIR),
                capture_output=True,
                text=True,
                env=env,
                timeout=args.timeout,
            )
        except subprocess.TimeoutExpired:
            # A test that hangs fails on its own instead of holding the rest of the suite.
            print(f"FAIL  {relative}  [timed out after {args.timeout} s]")
            failed.append(relative)
            continue

        if result.returncode == 0:
            print(f"PASS  {relative}")
            passed += 1
            continue

        print(f"FAIL  {relative}  [{_describe_exit(result.returncode)}]")
        output = (result.stdout + result.stderr).strip().splitlines()
        if not output:
            print("      (No output. The process produced nothing before exiting, which is typical of a crash.)")
        # Enough tail is kept to hold a crash summary plus its backtrace.
        for line in output[-40:]:
            print(f"      {line}")
        failed.append(relative)

    if scratch.exists():
        shutil.rmtree(scratch)

    print(f"\n{passed} passed, {len(failed)} failed")
    if failed:
        raise SystemExit(1)
