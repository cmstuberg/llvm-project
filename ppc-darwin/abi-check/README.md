# Darwin PowerPC ABI cross-check

Checks the revived clang against Apple's gcc-4.0 on Mac OS X 10.5.8.

* `gen.py OUTDIR` writes `types.h`, `layout.c`, `caller.c` and `callee.c`
  (122 cases: scalar mixes that spill past r10/f13, structs by value,
  struct and scalar returns, varargs).
* Compile `layout.c`, `caller.c` and `callee.c` to `.s` with clang
  (`-arch ppc7400 -isysroot MacOSX10.5.sdk -O1 -S`), copy everything to a
  PowerPC Mac, then run `run.sh` there (edit its `cd` line). It compares
  layouts and runs gcc->gcc, clang->gcc, gcc->clang and clang->clang.

Long doubles inside structs compare by value: clang writes the zero low
half of an exact negative double-double as -0.0, gcc as +0.0.
