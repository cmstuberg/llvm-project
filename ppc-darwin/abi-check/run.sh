cd ~/scratch/llvm-ppc/abi
G="/usr/bin/gcc-4.0 -arch ppc -mcpu=7400 -O1"
$G layout.c -o layout-gcc && ./layout-gcc > layout-gcc.txt
for f in layout caller callee; do /usr/bin/as -arch ppc7400 $f-clang.s -o $f-clang.o || echo "AS FAIL $f"; done
$G layout-clang.o -o layout-clang && ./layout-clang > layout-clang.txt
echo "== layout diff (gcc vs clang)"; diff layout-gcc.txt layout-clang.txt && echo IDENTICAL
$G -c caller.c -o caller-gcc.o; $G -c callee.c -o callee-gcc.o
$G caller-gcc.o callee-gcc.o -o gg && echo "== gcc->gcc" && ./gg | tail -3
$G caller-clang.o callee-gcc.o -o cg && echo "== clang caller -> gcc callee" && ./cg | tail -30
$G caller-gcc.o callee-clang.o -o gc && echo "== gcc caller -> clang callee" && ./gc | tail -30
$G caller-clang.o callee-clang.o -o cc && echo "== clang->clang" && ./cc | tail -10
