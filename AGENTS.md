# Repository instructions

- Format C and headers in Allman style: opening braces on their own line,
  closing braces on their own line, and four-space indentation.
- Always use braces for `if`, `else`, `for`, `while`, `do`, and `switch`
  bodies, even when they contain only one statement.
- Leave a blank line after a closing brace unless the next line is another
  brace, including before `else` when it is on a separate line. Do not
  collapse control statements onto one line.
- Keep process helpers context-free: use `process_printf`, `process_sleep`,
  `process_getchar`, `process_cancelled`, and related helpers without passing
  `struct process_context`. Process entry points are static `int main(int argc, char **argv)`.
- Do not add `q` as a quit shortcut to apps. Use Ctrl-C for foreground
  cancellation and `kill` for process termination.
- Use `.clang-format` for C formatting; preserve assembly instruction
  alignment and linker-script layout.
