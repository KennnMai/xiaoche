"""Compile the actual motor functions against a small host-side timer model."""
import argparse
import pathlib
import re
import subprocess
import sys


def function(text, name):
    match = re.search(r"^(?:static )?(?:void|uint32_t) " + re.escape(name)
                      + r"\([^\n]*\)\s*\{", text, re.M)
    if not match:
        raise ValueError(f"Function not found: {name}")
    start = text.index("{", match.start())
    depth = 1
    end = start + 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[match.start():end]


def main():
    tests = pathlib.Path(__file__).resolve().parent
    parser = argparse.ArgumentParser()
    parser.add_argument("--board", type=pathlib.Path, default=tests.parent / "App" / "board.c")
    parser.add_argument("--cc", default="gcc")
    parser.add_argument("--expect-old-bug", action="store_true")
    args = parser.parse_args()
    source = args.board.read_text(encoding="utf-8-sig")
    functions = "\n\n".join(function(source, name) for name in (
        "pwm_values", "SysTick_Handler", "Board_Drive", "Board_Coast", "Board_Brake"))
    generated = tests.joinpath("pwm_harness.c").read_text(encoding="utf-8")
    generated = generated.replace("/* PRODUCTION_FUNCTIONS */", functions)
    build = tests.parents[1] / "build" / "host-tests"
    build.mkdir(parents=True, exist_ok=True)
    stem = "old_pwm" if args.expect_old_bug else "fixed_pwm"
    c_file, executable = build / (stem + ".c"), build / (stem + ".exe")
    c_file.write_text(generated, encoding="utf-8")
    subprocess.run([args.cc, "-std=c99", "-O2", "-Wall", "-Wextra", "-Werror",
                    str(c_file), "-o", str(executable)], check=True)
    result = subprocess.run([str(executable)], text=True, capture_output=True)
    print(result.stdout, end="")
    if result.stderr:
        print(result.stderr, file=sys.stderr, end="")
    if args.expect_old_bug:
        if result.returncode != 1 or "PWM counter reset by duty update" not in result.stdout:
            raise RuntimeError("The baseline did not reproduce the expected counter-reset defect")
        print("PASS regression detects the original firmware defect")
    elif result.returncode:
        raise RuntimeError("Fixed PWM regression failed")


if __name__ == "__main__":
    main()
