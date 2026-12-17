#!/usr/bin/env python3
"""Generate an ABI cross-check between Apple gcc-4.0 and the revived clang
for 32-bit Darwin PowerPC.

Outputs (into the directory given as argv[1]):
  types.h   - shared type definitions
  layout.c  - prints sizeof/alignof/offsetof for every type (run per compiler)
  callee.c  - functions that check their arguments and return known values
  caller.c  - main(): calls every callee function and checks the results

Build caller and callee with different compilers to test both directions.
"""
import os, sys, random

out = sys.argv[1]
os.makedirs(out, exist_ok=True)
rnd = random.Random(1059)

# ---------------------------------------------------------------- types
STRUCTS = {
    "S1":   [("char", "a")],
    "S2":   [("short", "a")],
    "S3":   [("char", "a"), ("char", "b"), ("char", "c")],
    "S4":   [("int", "a")],
    "S5":   [("char", "a[5]")],
    "S6":   [("short", "a"), ("short", "b"), ("short", "c")],
    "S8":   [("int", "a"), ("int", "b")],
    "SF":   [("float", "a")],
    "SFF":  [("float", "a"), ("float", "b")],
    "SD":   [("double", "a")],
    "SID":  [("int", "a"), ("double", "b")],
    "SDI":  [("double", "a"), ("int", "b")],
    "SCD":  [("char", "a"), ("double", "b"), ("char", "c")],
    "SLL":  [("int", "a"), ("long long", "b")],
    "SLLI": [("long long", "a"), ("int", "b")],
    "S12":  [("int", "a[3]")],
    "S20":  [("char", "a[20]")],
    "SLD":  [("long double", "a")],
    "SILD": [("int", "a"), ("long double", "b")],
    "SB":   [("_Bool", "a"), ("char", "b")],
    "SNEST":[("char", "a"), ("struct SD", "d"), ("short", "b")],
    "SPTR": [("char", "a"), ("void *", "p")],
}
UNIONS = {
    "UDI": [("double", "d"), ("int", "i")],
    "UCS": [("char", "c[3]"), ("short", "s")],
}
SCALARS = ["_Bool", "char", "short", "int", "long", "long long", "float",
           "double", "long double", "void *", "wchar_t", "size_t"]

def fields_decl(fs):
    return " ".join(f"{t} {n};" for t, n in fs)

types_h = ["#include <stddef.h>", "#include <stdarg.h>", ""]
for n, fs in STRUCTS.items():
    types_h.append(f"struct {n} {{ {fields_decl(fs)} }};")
for n, fs in UNIONS.items():
    types_h.append(f"union {n} {{ {fields_decl(fs)} }};")
open(os.path.join(out, "types.h"), "w").write("\n".join(types_h) + "\n")

# ---------------------------------------------------------------- layout
lay = ['#include <stdio.h>', '#include "types.h"',
       '#define ALIGNOF(t) __alignof__(t)', 'int main(void) {']
for t in SCALARS:
    lay.append(f'  printf("%-14s size %2lu align %2lu\\n", "{t}", '
               f'(unsigned long)sizeof({t}), (unsigned long)ALIGNOF({t}));')
for kind, table in (("struct", STRUCTS), ("union", UNIONS)):
    for n, fs in table.items():
        lay.append(f'  printf("{kind} {n:<8} size %2lu align %2lu", '
                   f'(unsigned long)sizeof({kind} {n}), '
                   f'(unsigned long)ALIGNOF({kind} {n}));')
        for t, f in fs:
            fname = f.split("[")[0]
            lay.append(f'  printf(" {fname}@%lu", (unsigned long)offsetof({kind} {n}, {fname}));')
        lay.append('  printf("\\n");')
# arrays of the tricky structs: element stride
lay.append('  { struct SDI a[2]; printf("stride SDI %ld\\n", (long)((char*)&a[1]-(char*)&a[0])); }')
lay.append('  { struct SCD a[2]; printf("stride SCD %ld\\n", (long)((char*)&a[1]-(char*)&a[0])); }')
lay.append('  return 0;\n}')
open(os.path.join(out, "layout.c"), "w").write("\n".join(lay) + "\n")

# ---------------------------------------------------------------- values
def scalar_val(t):
    if t == "_Bool": return "1"
    if t == "char": return str(rnd.choice([-100, -3, 7, 99]))
    if t == "unsigned char": return str(rnd.randint(128, 255))
    if t == "short": return str(rnd.choice([-30000, -5, 1234]))
    if t == "unsigned short": return str(rnd.randint(40000, 65000))
    if t == "int": return str(rnd.randint(-2**31 + 1, 2**31 - 1))
    if t == "long long": return f"{rnd.randint(-2**62, 2**62)}LL"
    if t == "float": return f"{rnd.randint(-5000, 5000)}.25f"
    if t == "double": return f"{rnd.randint(-10**9, 10**9)}.125"
    if t == "long double": return f"{rnd.randint(-10**9, 10**9)}.0625L"
    raise ValueError(t)

def struct_init(n):
    fs = STRUCTS[n]
    parts = []
    for t, f in fs:
        if "[" in f:
            cnt = int(f.split("[")[1][:-1])
            parts.append("{" + ",".join(scalar_val(t) for _ in range(cnt)) + "}")
        elif t.startswith("struct "):
            parts.append("{" + scalar_val("double") + "}")
        elif t == "void *":
            parts.append("(void*)0x1234")
        else:
            parts.append(scalar_val(t))
    return "{" + ", ".join(parts) + "}"

def struct_eq(n, a, b):
    # Long doubles compare by value: clang and gcc may encode the zero low
    # half of an exact double-double with different signs.
    if n in ("SLD", "SILD"):
        return " && ".join(f"({a}.{f.split('[')[0]} == {b}.{f.split('[')[0]})"
                           for t, f in STRUCTS[n])
    return f"(memcmp(&{a}, &{b}, sizeof({a})) == 0)"

# ---------------------------------------------------------------- functions
ARGPOOL = ["char", "short", "int", "long long", "float", "double",
           "long double", "_Bool", "unsigned char", "unsigned short"]
SPOOL = list(STRUCTS)

cases = []   # (name, rettype, [(type, valexpr)], variadic_fixed_count or None)

# 1. scalar mixes, short and long (spilling past r10 / f13)
for i in range(30):
    n = rnd.choice([1, 2, 3, 5, 9, 12, 16])
    args = [rnd.choice(ARGPOOL) for _ in range(n)]
    cases.append((f"mix{i}", "int", args, None))
# 2. lots of doubles (more than 13 FPRs) and interleaved ints
cases.append(("fp15", "int", ["double"] * 15, None))
cases.append(("fpint", "int", ["double", "int", "double", "int", "double",
                               "int", "double", "int", "double", "int"], None))
cases.append(("ldmix", "int", ["int", "long double", "int", "long double",
                               "double", "long double"], None))
# 2b. bools that spill to the parameter area (a whole zero-extended word each)
cases.append(("boolspill0", "int", ["int"] * 8 + ["_Bool", "int", "_Bool"], None))
cases.append(("boolspill1", "int", ["long long"] * 4 + ["_Bool"] * 3, None))
cases.append(("boolspill2", "int", ["double"] * 14 + ["_Bool", "double", "_Bool"], None))
cases.append(("boolspill3", "int", ["int"] * 7 + ["long long", "_Bool", "short", "_Bool"], None))
# 3. structs by value, alone and mixed
for s in SPOOL:
    cases.append((f"by_{s}", "int", [f"struct {s}"], None))
    cases.append((f"by2_{s}", "int", ["int", f"struct {s}", "double", f"struct {s}"], None))
cases.append(("bymany", "int", ["struct S20", "struct S20", "int", "struct SID", "double"], None))

# 4. return types
RETS = ["char", "unsigned char", "short", "unsigned short", "_Bool", "int",
        "long long", "float", "double", "long double"] + [f"struct {s}" for s in SPOOL]
for i, r in enumerate(RETS):
    cases.append((f"ret{i}", r, ["int", "double"], None))

# 5. varargs (fixed int count first)
VPOOL = ["int", "long long", "double", "long double", "struct S8", "struct SID", "struct S3"]
for i in range(12):
    n = rnd.choice([1, 2, 4, 7, 10])
    args = ["int"] + [rnd.choice(VPOOL) for _ in range(n)]
    cases.append((f"va{i}", "int", args, 1))

def ctype_val(t):
    if t.startswith("struct "):
        return struct_init(t.split()[1])
    return scalar_val(t)

callee = ['#include <string.h>', '#include <stdarg.h>', '#include "types.h"', '']
caller = ['#include <stdio.h>', '#include <string.h>', '#include "types.h"', '']
proto = []
main_body = ['int main(void) {', '  int fails = 0, r;']

for name, ret, args, vfixed in cases:
    vals = [ctype_val(t) for t in args]
    # globals holding expected values (initialised the same in both files)
    decls = []
    for k, (t, v) in enumerate(zip(args, vals)):
        decls.append(f"static {t} {name}_e{k} = {v};")
    retval = ctype_val(ret) if ret != "int" else None
    if retval is not None:
        decls.append(f"static {ret} {name}_r = {retval};")
    callee += decls
    caller += decls

    if vfixed is None:
        params = ", ".join(f"{t} a{k}" for k, t in enumerate(args))
    else:
        params = ", ".join(f"{t} a{k}" for k, t in enumerate(args[:vfixed])) + ", ..."
    sig = f"{ret} {name}({params})"
    proto.append(sig + ";")

    body = [sig + " {", "  int bad = 0;"]
    if vfixed is not None:
        body.append("  va_list ap;")
        body.append(f"  va_start(ap, a{vfixed-1});")
        for k in range(vfixed, len(args)):
            t = args[k]
            body.append(f"  {t} a{k} = va_arg(ap, {t});")
        body.append("  va_end(ap);")
    for k, t in enumerate(args):
        if t.startswith("struct "):
            cond = struct_eq(t.split()[1], f"a{k}", f"{name}_e{k}")
        else:
            cond = f"(a{k} == {name}_e{k})"
        body.append(f"  if (!{cond} && !bad) bad = {k+1};")
    if ret == "int":
        body.append("  return bad;")
    else:
        # report argument failures through a global, return the known value
        body.append("  callee_bad = bad;")
        body.append(f"  return {name}_r;")
    body.append("}")
    callee += body

    call = f"{name}({', '.join(f'{name}_e{k}' for k in range(len(args)))})"
    if ret == "int":
        main_body.append(f'  r = {call};')
        main_body.append(f'  if (r) {{ printf("FAIL {name}: arg %d\\n", r); fails++; }}')
    else:
        main_body.append(f'  {{ {ret} v = {call};')
        if ret.startswith("struct "):
            eq = struct_eq(ret.split()[1], "v", f"{name}_r")
        else:
            eq = f"v == {name}_r"
        main_body.append(f'    if (!({eq})) {{ printf("FAIL {name}: return value\\n"); fails++; }}')
        main_body.append(f'    if (callee_bad) {{ printf("FAIL {name}: arg %d\\n", callee_bad); fails++; callee_bad = 0; }} }}')

callee.insert(3, "int callee_bad;")
caller.insert(3, "extern int callee_bad;")
caller += proto
main_body.append(f'  printf("%d of {len(cases)} cases failed\\n", fails);')
main_body.append('  return fails != 0;\n}')
caller += main_body
open(os.path.join(out, "callee.c"), "w").write("\n".join(callee) + "\n")
open(os.path.join(out, "caller.c"), "w").write("\n".join(caller) + "\n")
print(f"{len(cases)} cases")
