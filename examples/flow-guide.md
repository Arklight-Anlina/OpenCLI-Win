# OpenCLI Flow — Visual Guide

> **Flow** is a small, readable scripting layer on top of a familiar POSIX-style shell.
> It adds visual pipes, named captures, exit-status branching and data-driven loops.

## Flow at a glance

| Construct | Purpose | Example |
|-----------|---------|---------|
| `|>` | visual pipeline | `ls |> grep ocl |> sort` |
| `let $x = ...` | capture pipeline stdout | `let $count = ls |> wc -l` |
| `A => $x` | postfix capture | `echo hello => $x` |
| `when TEST { ... }` | branch on exit code | `when test -f README.md { ... }` |
| `for $x in ... { ... }` | loop over words or globs | `for $f in *.md { head -n 1 $f }` |
| `for $x in [ ... ] { ... }` | loop over pipeline lines | `for $l in [ls |> sort] { echo $l }` |

## Everyday shell features

- Quotes: `'raw text'`, `"expanded $VAR text"`, and backslash escapes.
- Variables: `$NAME`, `${NAME}`, `${#NAME}`, `$1` .. `$9`, `$#`, `$?`, `$*`, `$@`, `$$`.
- Command substitution: `let $now = echo $(echo nested works)`.
- Redirections: `>`, `>>`, `<`, `2>`, `2>>`, `2>&1`, `&>`, `&>>`.
- Chains: `&&`, `||`, and `;`.
- Slash actions: every builtin can be written as `/name`, e.g. `/md`, `/json`, `/ls`, `/grep`.

## Task list

- [x] Parse and execute pipelines
- [x] Render Markdown with ANSI colour
- [x] Validate and pretty-print JSON
- [ ] Try your own Flow script

## Fenced code

```cpp
let $count = ls |> wc -l
when test $count -gt 0 {
    echo "Found $count entries"
}
```

```json
{"name":"OpenCLI","version":"1.0.0","flow":true}
```

## A taste of CJK and emoji

OpenCLI 全程使用 UTF-8：变量、文件名、Markdown 和 JSON 都能正确显示中文。

🎉 Happy scripting!

---

*Tip: run `ocl examples/demo.ocl` to see this page rendered with colour.*
