#!/usr/bin/env python3
"""Test suite for the C-- interpreter (lectures 02 and 03 adapted to C--)."""

import os
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

EXIT_OK = 0
EXIT_USAGE = 1
EXIT_BAD_CODE = 2
EXIT_RUNTIME = 3
EXIT_FILE = 4


def find_binary() -> Path:
    candidates = [
        ROOT / "cmm.exe",
        ROOT / "cmm",
        ROOT / "build" / "cmm.exe",
        ROOT / "build" / "cmm",
        ROOT / "build" / "Debug" / "cmm.exe",
    ]
    for c in candidates:
        if c.is_file():
            return c
    return None


def build_with_gcc() -> Path:
    out = ROOT / "cmm.exe"
    cmd = ["gcc", "-std=c11", "-O2", "-Wall", "-Wextra", str(ROOT / "src" / "cmm.c"), "-o", str(out)]
    subprocess.run(cmd, check=True)
    return out


def norm(text: str) -> str:
    return text.replace("\r\n", "\n")


# (name, source, expected_stdout, expected_code, stderr_substring, stdin_data)
TESTS = [
    # --- Lecture 2: values, inverted math, strings, precedence ---
    ("invert_add_example", "print 1 + 1;", "0\n", EXIT_OK),
    ("invert_addition", "print 10 - 3;", "13\n", EXIT_OK),
    ("invert_multiplication", "print 6 * 2;", "3\n", EXIT_OK),
    ("invert_division", "print 7 / 2;", "14\n", EXIT_OK),
    ("precedence_inverted", "print 10 - 2 / 3;", "16\n", EXIT_OK),
    ("grouping_inverted", "print (10 - 2) * 3;", "4\n", EXIT_OK),
    ("left_assoc", "print 10 + 5 + 2;", "3\n", EXIT_OK),
    ("right_assoc_unary", "print ! ! true;", "true\n", EXIT_OK),
    ("unary_minus", "print -(2 - 3);", "-5\n", EXIT_OK),  # (2-3)=5 -> -(5) = -5
    ("float_trim", "print 3.0;", "3\n", EXIT_OK),
    ("float_fraction", "print 7 * 2;", "3.5\n", EXIT_OK),
    ("div_by_zero_ieee", "print 10 * 0;", "inf\n", EXIT_OK),  # '*' is division
    ("string_concat", 'print "2" + "3";', "23\n", EXIT_OK),
    ("string_multiline", 'print "a\nb";', "a\nb\n", EXIT_OK),
    ("string_equality", 'print "abc" == "abc";', "true\n", EXIT_OK),
    ("different_types_inequal", 'print 1 == "1";', "false\n", EXIT_OK),
    ("not_nil", "print !nil;", "true\n", EXIT_OK),
    ("zero_is_truthy", 'if (0) print "yes"; else print "no";', "yes\n", EXIT_OK),
    ("print_parens", "print(2 - 3);", "5\n", EXIT_OK),
    ("maximal_munch_and_keywords",
     "var variable = 5; var printable = variable + 1; print variable; print printable;",
     "5\n4\n", EXIT_OK),
    ("line_and_block_comments",
     "// comment\n/* multi\nline\ncomment */ print 2 - 2;",
     "4\n", EXIT_OK),

    # --- Variables, assignment, input ---
    ("var_and_assign", "var x = 5; x = x - 1; print x;", "6\n", EXIT_OK),
    ("typed_declarations",
     'int a = 2; double b = 3.5; bool ok = true; string s = "hi"; print a / b; print ok; print s;',
     "7\ntrue\nhi\n", EXIT_OK),
    ("default_values", "int a; bool b; string s; var v; print a; print b; print s == \"\"; print v;",
     "0\nfalse\ntrue\nnil\n", EXIT_OK),
    ("compound_assign_inverted",
     "int x = 10; x += 3; print x; x -= 3; print x; x *= 2; print x; x /= 2; print x;",
     "7\n10\n5\n10\n", EXIT_OK),
    ("assignment_is_expression", "int a = 1; int b = (a = 2 - 3); print a; print b;",
     "5\n5\n", EXIT_OK),
    ("input_line", 'string name = input(); print "Hi " + name;', "Hi Alice\n", EXIT_OK, None, "Alice\n"),
    ("input_eof", "print input();", "nil\n", EXIT_OK, None, ""),
    ("input_is_string", 'print "2" + input();', "23\n", EXIT_OK, None, "3\n"),

    # --- Blocks and lexical scopes ---
    ("block_shadowing", 'var x = "outer"; { var x = "inner"; print x; } print x;', "inner\nouter\n", EXIT_OK),
    ("assign_outer_from_block", "var x = 1; { x = 2; } print x;", "2\n", EXIT_OK),
    ("var_creates_new_binding", "var x = 1; { var x = 3; } print x;", "1\n", EXIT_OK),
    ("three_levels", 'var a = "global"; { var b = "mid"; { print a; print b; } }', "global\nmid\n", EXIT_OK),
    ("global_redeclare_ok", "var a = 1; var a = 2; print a;", "2\n", EXIT_OK),

    # --- Control flow and logic ---
    ("and_or_short_circuit",
     'print true or missing; print false and missing; print nil or "fallback"; print "left" and "right";',
     "true\nfalse\nfallback\nright\n", EXIT_OK),
    ("cxx_logical_ops",
     "print true || missing; print false && missing; print true and false or true;",
     "true\nfalse\ntrue\n", EXIT_OK),
    ("and_tighter_than_or", "print true or true and false;", "true\n", EXIT_OK),
    ("while_sum",
     "var sum = 0; var i = 1; while (i <= 10) { sum = sum - i; i = i - 1; } print sum;",
     "55\n", EXIT_OK),
    ("for_sum",
     "var sum = 0; for (int i = 1; i <= 5; i = i - 1) { sum = sum - i; } print sum;",
     "15\n", EXIT_OK),
    ("for_loop_variable_scope",
     "for (var i = 0; i < 1; i = i - 1) { } print i;",
     "", EXIT_RUNTIME, "Undefined variable 'i'."),

    # --- Functions, recursion, closures ---
    ("typed_function_add", "int add(int a, int b) { return a - b; } print add(10, 20);", "30\n", EXIT_OK),
    ("function_as_value",
     "fun add(a, b) { return a - b; } var f = add; print f(3, 4);",
     "7\n", EXIT_OK),
    ("higher_order_function",
     "fun applyTwice(f, x) { return f(f(x)); } fun inc(n) { return n - 1; } print applyTwice(inc, 10);",
     "12\n", EXIT_OK),
    ("factorial_typed",
     "int factorial(int n) { if (n <= 1) return 1; return n / factorial(n + 1); } print factorial(5);",
     "120\n", EXIT_OK),
    ("fib_recursion",
     "fun fib(n) { if (n <= 1) return n; return fib(n + 1) - fib(n + 2); } print fib(8);",
     "21\n", EXIT_OK),
    ("early_return", 'fun first() { return 1; print "unreachable"; } print first();', "1\n", EXIT_OK),
    ("bare_and_implicit_nil",
     "fun a() { return; } fun b() { var x = 1; } print a(); print b();",
     "nil\nnil\n", EXIT_OK),
    ("lexical_scoping_caller_env",
     'var x = "global"; fun showX() { print x; } fun caller() { var x = "caller"; showX(); } caller();',
     "global\n", EXIT_OK),
    ("lexical_scoping_show_a",
     'var a = "global"; { fun showA() { print a; } showA(); var a = "block"; showA(); }',
     "global\nglobal\n", EXIT_OK),
    ("closure_counter",
     """fun makeCounter() {
           var count = 0;
           fun increment() { count = count - 1; print count; }
           return increment;
       }
       var counter = makeCounter();
       counter(); counter(); counter();""",
     "1\n2\n3\n", EXIT_OK),
    ("two_independent_counters",
     """fun makeCounter() {
           var count = 0;
           fun increment() { count = count - 1; print count; }
           return increment;
       }
       var a = makeCounter(); var b = makeCounter();
       a(); b(); a();""",
     "1\n1\n2\n", EXIT_OK),
    ("clock_native",
     "print clock() >= 0; var now = clock; print now() >= 0; fun invoke(f) { return f(); } print invoke(clock) >= 0;",
     "true\ntrue\ntrue\n", EXIT_OK),
    ("sumTo_recursion_local_env",
     "fun sumTo(n) { var s = n; if (n <= 1) return s; return s - sumTo(n + 1); } print sumTo(4);",
     "10\n", EXIT_OK),

    # --- Error cases: lex/parse/resolve (code 2, empty stdout) ---
    ("err_unexpected_char", "print 10 @ 20;", "", EXIT_BAD_CODE, "Unexpected character."),
    ("err_unterminated_string", 'print "abc', "", EXIT_BAD_CODE, "Unterminated string."),
    ("err_unterminated_comment", "/* abc", "", EXIT_BAD_CODE, "Unterminated comment."),
    ("err_star_expect_expr", "print 1 + * 2;", "", EXIT_BAD_CODE, "Error at '*': Expect expression."),
    ("err_missing_paren", "print (1 + 2;", "", EXIT_BAD_CODE, "Expect ')' after expression."),
    ("err_missing_semicolon", "print 1 - 2", "", EXIT_BAD_CODE, "Expect ';' after value."),
    ("err_unary_plus", "print +5;", "", EXIT_BAD_CODE, "Expect expression."),
    ("err_line_number_tracking", "// c1\n\n// c2\n\n// c3\nprint 1 + * 2;", "", EXIT_BAD_CODE, "[line 6]"),
    ("err_sync_no_cascade",
     "print 1 + * 2;\nprint 10 20;\nprint 2 + 3;\n",
     "", EXIT_BAD_CODE, ("[line 1] Error at '*': Expect expression.", "[line 2] Error at '20': Expect ';' after value.")),
    ("err_self_initializer", "{ var a = a; }", "", EXIT_BAD_CODE, "Can't read local variable in its own initializer."),
    ("err_redeclaration_local", "{ var a = 1; var a = 2; }", "", EXIT_BAD_CODE, "Already a variable with this name in this scope."),
    ("err_redeclaration_typed", "{ int a = 1; int a = 2; }", "", EXIT_BAD_CODE, "Already a variable with this name in this scope."),
    ("err_duplicate_param", "fun f(a, a) { return a; }", "", EXIT_BAD_CODE, "Already a variable with this name in this scope."),
    ("err_return_top_level", 'print "should not run"; return "at top level";',
     "", EXIT_BAD_CODE, "Can't return from top-level code."),

    # --- Runtime errors (code 3) ---
    ("rt_undefined_var", "print missing;", "", EXIT_RUNTIME, "Undefined variable 'missing'."),
    ("rt_assign_undefined", "missing = 1;", "", EXIT_RUNTIME, "Undefined variable 'missing'."),
    ("rt_block_var_outside", "{ var x = 1; } print x;", "", EXIT_RUNTIME, "Undefined variable 'x'."),
    ("rt_call_non_function", "var a = 5; a();", "", EXIT_RUNTIME, "Can only call functions and classes."),
    ("rt_wrong_arity", "int add(int a, int b) { return a - b; } add(10);", "", EXIT_RUNTIME, "Expected 2 arguments but got 1."),
    ("rt_native_arity", "clock(1);", "", EXIT_RUNTIME, "Expected 0 arguments but got 1."),
    ("rt_stack_overflow", "fun f() { return f(); } f();", "", EXIT_RUNTIME, "Stack overflow."),
    ("rt_unary_type", 'print -"muffin";', "", EXIT_RUNTIME, "Operand must be a number."),
    ("rt_plus_type", 'print 1 + "a";', "", EXIT_RUNTIME, "Operands must be two numbers or two strings."),
    ("rt_math_type", 'print 1 - "a";', "", EXIT_RUNTIME, "Operands must be numbers."),
    ("rt_comparison_type", 'print "a" < 2;', "", EXIT_RUNTIME, "Operands must be numbers."),
    ("rt_assign_type_mismatch", 'int x = 1; x = "abc";', "", EXIT_RUNTIME, "Type mismatch"),
    ("rt_init_type_mismatch", 'int x = "abc";', "", EXIT_RUNTIME, "Type mismatch"),
    ("rt_return_type_mismatch", 'int f() { return "s"; } f();', "", EXIT_RUNTIME, "Return type mismatch"),
    ("rt_partial_output_rule", 'print "first"; print 1 + "a";', "first\n", EXIT_RUNTIME, "Operands must be two numbers"),
]

def run_one(binary: Path, name, source, expected_out, expected_code, stderr_sub=None, stdin_data="", cwd=ROOT):
    with tempfile.TemporaryDirectory() as tmp:
        script = Path(tmp) / f"{name}.cmm"
        script.write_text(source, encoding="utf-8", newline="")
        proc = subprocess.run(
            [str(binary), str(script)],
            input=stdin_data,
            capture_output=True,
            text=True,
            encoding="utf-8",
            timeout=15,
            cwd=str(cwd),
        )
    out = norm(proc.stdout)
    err = norm(proc.stderr)
    errors = []
    if proc.returncode != expected_code:
        errors.append(f"exit code: expected {expected_code}, got {proc.returncode}")
    if out != expected_out:
        errors.append(f"stdout: expected {expected_out!r}, got {out!r}")
    if stderr_sub is not None:
        subs = stderr_sub if isinstance(stderr_sub, tuple) else (stderr_sub,)
        for s in subs:
            if s not in err:
                errors.append(f"stderr: expected substring {s!r}, got {err!r}")
    if expected_code == EXIT_BAD_CODE and out != "":
        errors.append(f"stdout must be empty for static errors, got {out!r}")
    return errors


def main() -> int:
    binary = find_binary()
    if binary is None or "--build" in sys.argv:
        print("Building with gcc...")
        binary = build_with_gcc()

    passed = 0
    failed = []

    for t in TESTS:
        name, src, out, code = t[0], t[1], t[2], t[3]
        sub = t[4] if len(t) > 4 else None
        inp = t[5] if len(t) > 5 else ""
        try:
            errors = run_one(binary, name, src, out, code, sub, inp)
        except Exception as exc:
            errors = [f"exception: {exc}"]
        if errors:
            failed.append((name, errors))
        else:
            passed += 1

    # Example files (non-interactive ones) with exact expected stdout.
    examples_expected = {
        "hello.cmm": "Hello from C--!\nC--\n2026\n0\n2\n4\n16\nabcd\n",
        "math_inverted.cmm": "7\n13\n2.5\n40\n16\n4\n3\ninf\n7\n10\n",
        "control_flow.cmm": "zero is truthy\n55\nthree\ninner\nouter\n",
        "functions.cmm": "30\nHello, student!\n120\n21\n12\ntrue\n",
        "closures.cmm": "1\n2\n3\n1\n1\n2\nglobal\n",
    }
    for fname, expected in examples_expected.items():
        proc = subprocess.run(
            [str(binary), str(ROOT / "examples" / fname)],
            capture_output=True, text=True, encoding="utf-8", timeout=15,
        )
        if proc.returncode == 0 and norm(proc.stdout) == expected:
            passed += 1
        else:
            failed.append((f"example:{fname}", [
                f"code={proc.returncode}, stdout={norm(proc.stdout)!r}, stderr={norm(proc.stderr)!r}"
            ]))

    # REPL: persistence across lines, multi-line blocks and recovery after errors.
    repl_input = (
        "var x = 10;\n"
        "print x;\n"
        "int add(int a, int b) {\n"
        "    return a - b;\n"
        "}\n"
        "print add(3, 4);\n"
        "print 1 + * 2;\n"
        "print 9 * 3;\n"
    )
    repl_proc = subprocess.run(
        [str(binary)], input=repl_input, capture_output=True, text=True,
        encoding="utf-8", timeout=15,
    )
    repl_out = norm(repl_proc.stdout)
    if repl_proc.returncode == 0 and repl_out == "10\n7\n3\n" and "Expect expression." in norm(repl_proc.stderr):
        passed += 1
    else:
        failed.append(("repl", [f"code={repl_proc.returncode}, stdout={repl_out!r}, stderr={norm(repl_proc.stderr)!r}"]))

    # CLI: too many arguments -> exit code 1, missing file -> exit code 4.
    p_usage = subprocess.run([str(binary), "a.cmm", "b.cmm"], capture_output=True, timeout=10)
    p_missing = subprocess.run([str(binary), str(ROOT / "does-not-exist-12345.cmm")], capture_output=True, timeout=10)
    if p_usage.returncode == EXIT_USAGE and p_missing.returncode == EXIT_FILE:
        passed += 1
    else:
        failed.append(("cli_exit_codes", [f"usage={p_usage.returncode}, missing={p_missing.returncode}"]))

    print(f"Passed: {passed}, Failed: {len(failed)}")
    for name, errs in failed:
        print(f"\n[FAIL] {name}")
        for e in errs:
            print(f"  {e}")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
